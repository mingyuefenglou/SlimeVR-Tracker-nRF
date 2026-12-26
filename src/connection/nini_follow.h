/*
 * nini_follow — NiNi_Slime_5883 换信道跟随（armed-follow）纯逻辑。
 *
 * ESB 事件回调在 ISR 上下文运行。ISR 只把已经准入的 own PONG、SET/CLEAR
 * 通告以及真实 own PING 超时放进固定深度队列；connection 线程独占下面的
 * 状态机，并在持有 esb_radio_lock 时执行射频、NVS 与 LED 动作。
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

#define NINI_FOLLOW_EVENT_DEPTH 4U

/* 连续两个真实 own PING 超时；最后一个通告后还要静默这么久。 */
#define NINI_FOLLOW_MISSED_PINGS 2U
#define NINI_FOLLOW_QUIET_MS 1500
/* receiver 的 3 秒通告由 100ms housekeeping 提交，留 200ms 余量防提前切。 */
#define NINI_FOLLOW_COMMIT_MS 3200
#define NINI_FOLLOW_ARMED_MS 10000
#define NINI_FOLLOW_PROBE_MS 3000
#define NINI_FOLLOW_PERSIST_ATTEMPTS 3U
#define NINI_FOLLOW_RETRY_1_MS 250
#define NINI_FOLLOW_RETRY_2_MS 1000

enum nini_follow_event_kind {
	NINI_FOLLOW_EV_PONG,
	NINI_FOLLOW_EV_SET,
	NINI_FOLLOW_EV_CLEAR,
	NINI_FOLLOW_EV_PING_MISS,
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
	int64_t armed_ms;
	int64_t last_announce_ms;
	int64_t switched_ms;
	uint8_t persist_attempts;
	int64_t persist_retry_ms;
	bool pending_valid;
	struct nini_follow_event pending;
};

enum nini_follow_action {
	NINI_FOLLOW_ACTION_NONE,
	NINI_FOLLOW_ACTION_RETUNE,
	NINI_FOLLOW_ACTION_PERSIST,
	NINI_FOLLOW_ACTION_FALLBACK,
};

enum nini_follow_persist_result {
	NINI_FOLLOW_PERSIST_INVALID,
	NINI_FOLLOW_PERSIST_RETRY,
	NINI_FOLLOW_PERSIST_SUCCESS,
	NINI_FOLLOW_PERSIST_FAILED,
};

void nini_follow_init(struct nini_follow *f, uint32_t epoch);
/* 消费一个同代事件；RETUNING 中到来的旧信道事件会先把操作退回 ARMED，
 * 让 RF 前的最终复核重新判断，绝不沿用旧 target/静默快照。 */
void nini_follow_handle_event(struct nini_follow *f,
			      const struct nini_follow_event *event);
/* 返回本轮唯一动作，action_channel 分别为 target 或失败前的 old_channel。 */
enum nini_follow_action nini_follow_next_action(struct nini_follow *f, int64_t now,
						uint8_t current_channel, bool blocked,
						uint8_t *action_channel);
/* 只有同一代的 RETUNING 才能完成；成功后才以当前时间启动完整 PROBE。 */
bool nini_follow_retune_done(struct nini_follow *f, bool success,
			     uint8_t actual_channel, int64_t now);
/* 每次调用对应一次真实 sys_write 结果；成功后/最终失败后可提升 pending 通告。 */
enum nini_follow_persist_result nini_follow_persist_done(struct nini_follow *f,
							 bool success, int64_t now);
/* 清状态与 pending，返回此前状态；调用方据此决定是否需要 RF 回退。 */
enum nini_follow_state nini_follow_reset(struct nini_follow *f, uint32_t epoch);

#ifdef __cplusplus
}
#endif

#endif /* CONNECTION_NINI_FOLLOW_H */
