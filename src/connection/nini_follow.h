/*
 * nini_follow — NiNi_Slime_5883 换信道跟随（armed-follow）纯逻辑。
 *
 * ESB 事件回调在 ISR 上下文运行。ISR 只把已经准入的 own PONG、NORMAL、
 * SET/CLEAR 通告以及 own PING 超时放进固定深度队列；connection 线程独占
 * 下面的状态机，并在不持 esb_radio_lock 时执行 NVS 动作，短暂持锁执行
 * 射频与状态动作。
 *
 * 队列/状态机均不依赖 Zephyr，host 测试直接编译 nini_follow.c。队列函数
 * 名中的 locked 表示调用方负责用短 irq_lock（或 ISR 上下文）串行化。
 * 本文件绝不调用日志、mutex、NVS、LED、射频或等待原语。
 */
#ifndef CONNECTION_NINI_FOLLOW_H
#define CONNECTION_NINI_FOLLOW_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NINI_FOLLOW_EVENT_DEPTH 8U

/* 连续两个真实 own PING 短超时（探测 PING 用 110ms 阈值），最后通告后静默 350ms。 */
#define NINI_FOLLOW_MISSED_PINGS 2U
#define NINI_FOLLOW_QUIET_MS 350
/* 最小 arm 年龄下界（不再冒充精确 commit 时刻；receiver 3s 通告由事件驱动）。 */
#define NINI_FOLLOW_COMMIT_MS 1200
#define NINI_FOLLOW_ARMED_MS 10000
#define NINI_FOLLOW_PROBE_MS 3000
#define NINI_FOLLOW_MANUAL_PROBE_MS 2000
/* arm 满 1s 后在旧信道开启轻量快速探测（前 1s 不打扰正常 TDMA 节奏）。 */
#define NINI_FOLLOW_FAST_PROBE_START_MS 1000
#define NINI_FOLLOW_FAST_PROBE_INTERVAL_MS 120
/* follow 专用探测 PING 超时（普通 PING 仍用 get_ping_interval_ms()-100）。 */
#define NINI_FOLLOW_PROBE_TIMEOUT_MS 110
/* target 上 proof PING 间隔（仅 !ping_pending 时发）。 */
#define NINI_FOLLOW_PROOF_INTERVAL_MS 35
/* 进 CONFIRMED 后等待数据面 link_ready（!channel_wait_normal）的预算。 */
#define NINI_FOLLOW_LINK_READY_MS 2000
#define NINI_FOLLOW_RETUNE_RETRY_MS 100
#define NINI_FOLLOW_RETUNE_EAGAIN_MS 50
/* ARMED 连续收到旧信道 NORMAL PONG（中间无 SET/CLEAR）主动 disarm。 */
#define NINI_FOLLOW_NORMAL_DISARM_COUNT 3U
#define NINI_FOLLOW_PERSIST_ATTEMPTS 3U
#define NINI_FOLLOW_RETRY_1_MS 250
#define NINI_FOLLOW_RETRY_2_MS 1000
/* 手动事务在纯 FSM 内的总墙钟硬上界（console 等 8000ms > 本值）。 */
#define NINI_FOLLOW_MANUAL_TOTAL_MS 6500

enum nini_follow_event_kind {
	NINI_FOLLOW_EV_PONG,      /* 其它已准入 PONG（CHANNEL_CONFIRM / 命令 echo 等） */
	NINI_FOLLOW_EV_SET,       /* SET_CHANNEL，target<=100 已校验 */
	NINI_FOLLOW_EV_CLEAR,     /* CLEAR_CHANNEL，target=default, stored=0xFF */
	NINI_FOLLOW_EV_PING_MISS, /* follow 探测/证明 PING 超时（普通 legacy 超时不推） */
	NINI_FOLLOW_EV_NORMAL,    /* pong_flags == NORMAL 且过全部准入门 */
};

struct nini_follow_event {
	int64_t at_ms;
	uint32_t epoch;
	uint8_t kind;
	uint8_t target;
	uint8_t stored;
	uint8_t channel;
};

struct nini_follow_queue {
	struct nini_follow_event events[NINI_FOLLOW_EVENT_DEPTH];
	uint32_t epoch;
	uint8_t head;
	uint8_t count;
	bool overflow;
};

void nini_follow_queue_init_locked(struct nini_follow_queue *q);
/* 清掉旧事件并换代；返回新 epoch。 */
uint32_t nini_follow_queue_invalidate_locked(struct nini_follow_queue *q);
bool nini_follow_queue_push_locked(struct nini_follow_queue *q, uint8_t kind,
				   uint8_t target, uint8_t stored, uint8_t channel,
				   int64_t at_ms);
bool nini_follow_queue_pop_locked(struct nini_follow_queue *q,
				  struct nini_follow_event *event);

enum nini_follow_state {
	NINI_FOLLOW_IDLE,
	NINI_FOLLOW_ARMED,
	NINI_FOLLOW_RETUNING,
	NINI_FOLLOW_PROBING,
	NINI_FOLLOW_CONFIRMED,
};

struct nini_follow {
	enum nini_follow_state state;
	uint32_t epoch;
	uint8_t target;
	uint8_t stored;
	uint8_t old_channel;
	uint32_t missed_pings;
	uint8_t normal_streak;
	int64_t armed_ms;
	int64_t last_announce_ms;
	int64_t switched_ms;
	int64_t confirmed_ms;
	int64_t retune_retry_ms;
	uint8_t persist_attempts;
	int64_t persist_retry_ms;
	bool manual;
	bool persist_nvs;
	bool persist_saved;
	bool persist_failed;
	bool rf_moved;
	bool pending_valid;
	struct nini_follow_event pending;
};

enum nini_follow_action {
	NINI_FOLLOW_ACTION_NONE,
	NINI_FOLLOW_ACTION_RETUNE,
	NINI_FOLLOW_ACTION_PERSIST,
	NINI_FOLLOW_ACTION_FALLBACK,
	NINI_FOLLOW_ACTION_DISARM,
	/* link_ready（数据面恢复）之后才持久化；终态动作不自行清空 f 字段。 */
	NINI_FOLLOW_ACTION_FINISH_SAVED,
	NINI_FOLLOW_ACTION_FINISH_UNSAVED,
	NINI_FOLLOW_ACTION_FINISH_RAM,
	NINI_FOLLOW_ACTION_FINISH_LINK_TIMEOUT,
};

enum nini_follow_persist_result {
	NINI_FOLLOW_PERSIST_INVALID,
	NINI_FOLLOW_PERSIST_RETRY,
	NINI_FOLLOW_PERSIST_SUCCESS,
	NINI_FOLLOW_PERSIST_FAILED,
};

void nini_follow_init(struct nini_follow *f, uint32_t epoch);
/* 消费一个同代事件；RETUNING 中来的 SET/CLEAR 反证退回 ARMED 重新判定，
 * MISS 仍累加但不打断切换，普通 PONG 不打断；真正新通告由调用方
 * nini_announce_seq 终检拦截。 */
void nini_follow_handle_event(struct nini_follow *f,
			      const struct nini_follow_event *event);
/* 返回本轮唯一动作；link_ready 仅 CONFIRMED 使用（= !channel_wait_normal）。 */
enum nini_follow_action nini_follow_next_action(struct nini_follow *f, int64_t now,
						uint8_t current_channel, bool blocked,
						bool link_ready,
						uint8_t *action_channel);
/* 只有同一代的 RETUNING 才能完成；成功后启动 PROBING。 */
bool nini_follow_retune_done(struct nini_follow *f, bool success,
			     uint8_t actual_channel, int64_t now);
/* 每次调用对应一次真实 sys_write 结果（now 为写完成后的新时刻）。成功只置
 * persist_saved 留在 CONFIRMED，由 next_action 的 FINISH_* 统一收尾发灯。 */
enum nini_follow_persist_result nini_follow_persist_done(struct nini_follow *f,
							 bool success, int64_t now);
/* 手动事务：调用方已完成跨信道 retune（或同信道免 retune）后进入 PROBING。 */
void nini_follow_begin_manual(struct nini_follow *f, uint8_t target, uint8_t stored,
			      uint8_t old_channel, bool persist_nvs, int64_t now);
/* 终态收口：可选提升新鲜 pending 回 ARMED（armed_ms=now），否则 disarm。 */
void nini_follow_complete(struct nini_follow *f, int64_t now, bool allow_promote);
/* 清状态与 pending 回 IDLE（保留 epoch）。 */
void nini_follow_disarm(struct nini_follow *f);
/* 队列 overflow 重锚：只换 epoch，不改状态机与 RF。 */
void nini_follow_reepoch(struct nini_follow *f, uint32_t epoch);
/* ARMED 且跨信道且 arm 满 FAST_PROBE_START_MS 时开启旧信道快探测。 */
bool nini_follow_want_fast_probe(const struct nini_follow *f, int64_t now);
/* 清状态与 pending，返回此前状态（兼容既有测试/调用）。 */
enum nini_follow_state nini_follow_reset(struct nini_follow *f, uint32_t epoch);

#ifdef __cplusplus
}
#endif

#endif /* CONNECTION_NINI_FOLLOW_H */
