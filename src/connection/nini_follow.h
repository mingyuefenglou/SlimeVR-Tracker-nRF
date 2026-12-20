/*
 * nini_follow.h — NiNi_Slime_5883 换信道跟随（armed-follow）纯逻辑。
 *
 * 背景：上游 tracker 收到 receiver 的换信道通告（PONG 带 SET_CHANNEL /
 * CLEAR_CHANNEL）后约 100ms 就整模块重初始化并切走，而 receiver 要等 3 秒
 * 通告窗口结束才切 → tracker 提前离开，约 3–4 秒收不到数据。
 *
 * 我方做法（Phase 3 / H1a，研究/自适应换信道_融合优化方案.md §5.5）：
 *   IDLE   ──通告 PONG──▶ ARMED（只记目标；每条通告刷新时间戳；照常收发）
 *   ARMED  ──receiver 静默（连续 N 个 PING 无应答，且距最后通告 ≥ QUIET）──▶ 申请切换
 *   ARMED  ──超过 ARMED_MS 没动静──▶ 过期（调用方清掉）
 *   切换成功──▶ PROBING ──合法 PONG──▶ CONFIRMED（中断侧只改状态）
 *   CONFIRMED ──连接线程 nini_follow_finish()──▶ 写 NVS + 确认灯 + 清状态
 *   PROBING ──PROBE_MS 内无合法 PONG──▶ 超时（调用方清掉，既有失锁搜索兜底）
 *
 * 上下文约束（v37 修复）：nini_follow_announce() / nini_follow_confirm() 在 ESB
 * 事件中断（PONG 处理）里调用，**只许纯内存写**——不得落盘、加锁、打日志；
 * 落盘 / 确认灯 / 日志由连接线程（nini_follow_retune 的同一调用方）通过
 * nini_follow_finish() 收尾。H1a 的 v36 曾在这里调 sys_write()（NVS 写 + 互斥锁），
 * 在 2048B 中断栈上爆栈进 DFU。
 *
 * 本文件只有状态与判定（static inline、入参显式、无硬件依赖），可直接在 host
 * 上编译测试；射频动作（等空闲 → 让出 raw RX → flush → 设频 → 立即 PING）与
 * NVS/LED 由 esb.c 里的端口函数执行。
 */
#ifndef CONNECTION_NINI_FOLLOW_H
#define CONNECTION_NINI_FOLLOW_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 连续无应答的 PING 数（PING 周期 997ms，2 个 ≈ 2 秒）。 */
#define NINI_FOLLOW_MISSED_PONGS 2U
/* 最后一次听到通告后至少静默这么久，防止通告期间偶发丢 PONG 造成提前切换。 */
#define NINI_FOLLOW_QUIET_MS 1500
/* 从首次通告算起的 armed 有效期。 */
#define NINI_FOLLOW_ARMED_MS 10000
/* 轻量切换后等待合法 PONG 的期限。 */
#define NINI_FOLLOW_PROBE_MS 3000

enum nini_follow_state {
	NINI_FOLLOW_IDLE,
	NINI_FOLLOW_ARMED,
	NINI_FOLLOW_PROBING,
	NINI_FOLLOW_CONFIRMED,
};

struct nini_follow {
	enum nini_follow_state state;
	uint8_t target;
	int64_t armed_ms;
	int64_t last_announce_ms;
	int64_t switched_ms;
};

static inline void nini_follow_init(struct nini_follow *f)
{
	*f = (struct nini_follow){0};
}

static inline void nini_follow_consume(struct nini_follow *f)
{
	f->state = NINI_FOLLOW_IDLE;
	f->target = 0;
	f->armed_ms = 0;
	f->last_announce_ms = 0;
	f->switched_ms = 0;
}

static inline uint8_t nini_follow_target(const struct nini_follow *f)
{
	return f->target;
}

/* armed 窗口内（从首次通告起 ARMED_MS）。时间为单调毫秒，now 不会早于 armed_ms。 */
static inline bool nini_follow_armed_within(const struct nini_follow *f, int64_t now)
{
	return f->state != NINI_FOLLOW_IDLE && now >= f->armed_ms &&
	       now - f->armed_ms <= NINI_FOLLOW_ARMED_MS;
}

/* 超过 armed 窗口（ARMED 与 PROBING 都适用）。 */
static inline bool nini_follow_expired(const struct nini_follow *f, int64_t now)
{
	return f->state != NINI_FOLLOW_IDLE && now >= f->armed_ms &&
	       now - f->armed_ms > NINI_FOLLOW_ARMED_MS;
}

/* 收到换信道通告：记目标并刷新时间戳。target > 100 → false（不 arm，交回上游处理）。
 * 同一目标的重复通告只刷新 last_announce；目标变了或之前不在 ARMED → 重新起算 armed_ms。 */
static inline bool nini_follow_announce(struct nini_follow *f, uint32_t target, int64_t now)
{
	if (target > 100) {
		return false;
	}
	if (f->state != NINI_FOLLOW_ARMED || f->target != (uint8_t)target) {
		f->armed_ms = now;
	}
	f->state = NINI_FOLLOW_ARMED;
	f->target = (uint8_t)target;
	f->last_announce_ms = now;
	return true;
}

/* 命令执行点调用：已 armed 且未过期 → 拦截上游的立即执行（调用方按已受理回显）。 */
static inline bool nini_follow_intercept(const struct nini_follow *f, int64_t now)
{
	return f->state == NINI_FOLLOW_ARMED && nini_follow_armed_within(f, now);
}

/* 节拍判定：receiver 已静默，该切换了。 */
static inline bool nini_follow_wants_switch(const struct nini_follow *f, uint32_t ping_failures,
					    int64_t now, bool blocked)
{
	if (f->state != NINI_FOLLOW_ARMED || blocked || ping_failures < NINI_FOLLOW_MISSED_PONGS) {
		return false;
	}
	if (!nini_follow_armed_within(f, now)) {
		return false;
	}
	return now >= f->last_announce_ms && now - f->last_announce_ms >= NINI_FOLLOW_QUIET_MS;
}

/* 轻量切换成功后调用。 */
static inline bool nini_follow_mark_switched(struct nini_follow *f, int64_t now)
{
	if (f->state != NINI_FOLLOW_ARMED) {
		return false;
	}
	f->state = NINI_FOLLOW_PROBING;
	f->switched_ms = now;
	return true;
}

/* 合法的 PONG 到达（ESB 事件中断里调用，只改状态、不许任何副作用）：
 * PROBING → CONFIRMED。落盘 / 确认灯 / 日志由连接线程 nini_follow_finish() 收尾。 */
static inline bool nini_follow_confirm(struct nini_follow *f)
{
	if (f->state != NINI_FOLLOW_PROBING) {
		return false;
	}
	f->state = NINI_FOLLOW_CONFIRMED;
	return true;
}

/* 连接线程收尾：取回已确认的目标并清状态（只生效一次），调用方随后写 NVS + 确认灯。 */
static inline bool nini_follow_finish(struct nini_follow *f, uint8_t *target)
{
	if (f->state != NINI_FOLLOW_CONFIRMED) {
		return false;
	}
	if (target) {
		*target = f->target;
	}
	nini_follow_consume(f);
	return true;
}

/* 切换后 PROBE_MS 内没有合法 PONG（仅 PROBING；CONFIRMED 等线程收尾，不受此限）。 */
static inline bool nini_follow_timed_out(const struct nini_follow *f, int64_t now)
{
	return f->state == NINI_FOLLOW_PROBING && now >= f->switched_ms &&
	       now - f->switched_ms > NINI_FOLLOW_PROBE_MS;
}

#ifdef __cplusplus
}
#endif

#endif /* CONNECTION_NINI_FOLLOW_H */
