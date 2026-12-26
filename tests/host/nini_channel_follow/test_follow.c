/* nini_follow 生产纯逻辑 + 事件顺序/故障注入 host 测试。 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nini_follow.h"

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			return 1; \
		} \
	} while (0)

struct port {
	int retune_calls;
	int persist_calls;
	int fallback_calls;
	uint8_t last_retune;
	uint8_t last_persist;
	uint8_t last_stored;
	uint8_t last_fallback;
	bool retune_ok;
	int persist_rc[NINI_FOLLOW_PERSIST_ATTEMPTS];
	int led_success;
	int led_partial;
	int led_failed;
};

static void setup(struct nini_follow *f, struct nini_follow_queue *q, struct port *p)
{
	nini_follow_queue_init_locked(q);
	nini_follow_init(f, q->epoch);
	memset(p, 0, sizeof(*p));
	p->retune_ok = true;
}

static void push(struct nini_follow_queue *q, uint8_t kind, uint8_t target,
		 uint8_t stored, uint8_t channel, int64_t at)
{
	(void)nini_follow_queue_push_locked(q, kind, target, stored, channel, at);
}

static void drain(struct nini_follow *f, struct nini_follow_queue *q)
{
	struct nini_follow_event event;
	while (nini_follow_queue_pop_locked(q, &event)) {
		nini_follow_handle_event(f, &event);
	}
}

/* fake connection-thread poll + RF/NVS/LED 端口；队列溢出按“已切才回退”处理。 */
static enum nini_follow_action drive(struct nini_follow *f, struct nini_follow_queue *q,
				     int64_t now, uint8_t *radio_channel, bool blocked,
				     struct port *p)
{
	if (q->overflow) {
		uint8_t old = f->old_channel;
		uint32_t epoch = nini_follow_queue_invalidate_locked(q);
		if (nini_follow_reset(f, epoch) == NINI_FOLLOW_PROBING) {
			p->fallback_calls++;
			p->last_fallback = old;
			*radio_channel = old;
			return NINI_FOLLOW_ACTION_FALLBACK;
		}
	}
	drain(f, q);
	uint8_t channel = 0;
	enum nini_follow_action action = nini_follow_next_action(f, now, *radio_channel,
								blocked, &channel);
	switch (action) {
	case NINI_FOLLOW_ACTION_RETUNE:
		p->retune_calls++;
		p->last_retune = channel;
		if (p->retune_ok) {
			*radio_channel = channel;
		}
		(void)nini_follow_retune_done(f, p->retune_ok, *radio_channel, now);
		break;
	case NINI_FOLLOW_ACTION_PERSIST: {
		int index = p->persist_calls < (int)NINI_FOLLOW_PERSIST_ATTEMPTS
			? p->persist_calls : (int)NINI_FOLLOW_PERSIST_ATTEMPTS - 1;
		int rc = p->persist_rc[index];
		p->persist_calls++;
		p->last_persist = channel;
		p->last_stored = f->stored;
		enum nini_follow_persist_result result = nini_follow_persist_done(f, rc == 0, now);
		if (result == NINI_FOLLOW_PERSIST_RETRY && f->persist_attempts == 1) {
			p->led_partial++;
		} else if (result == NINI_FOLLOW_PERSIST_SUCCESS) {
			p->led_success++;
		} else if (result == NINI_FOLLOW_PERSIST_FAILED) {
			p->led_failed++;
		}
		break;
	}
	case NINI_FOLLOW_ACTION_FALLBACK:
		p->fallback_calls++;
		p->last_fallback = channel;
		*radio_channel = channel;
		break;
	default:
		break;
	}
	return action;
}

static void force_probing(struct nini_follow *f, uint8_t target, uint8_t old, int64_t switched)
{
	f->state = NINI_FOLLOW_PROBING;
	f->target = target;
	f->stored = target;
	f->old_channel = old;
	f->switched_ms = switched;
}

static int test_queue_order_epoch_overflow(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);

	for (uint8_t i = 0; i < NINI_FOLLOW_EVENT_DEPTH; i++) {
		push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1000 + i);
	}
	CHECK(q.count == NINI_FOLLOW_EVENT_DEPTH && !q.overflow);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 2000);
	CHECK(q.overflow);
	uint32_t old_epoch = q.epoch;
	(void)nini_follow_queue_invalidate_locked(&q);
	CHECK(q.epoch == old_epoch + 1 && q.count == 0 && !q.overflow);

	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 3000);
	push(&q, NINI_FOLLOW_EV_CLEAR, 84, 0xff, 84, 3001);
	struct nini_follow_event event;
	CHECK(nini_follow_queue_pop_locked(&q, &event));
	CHECK(event.kind == NINI_FOLLOW_EV_SET && event.target == 52 && event.epoch == q.epoch);
	CHECK(nini_follow_queue_pop_locked(&q, &event));
	CHECK(event.kind == NINI_FOLLOW_EV_CLEAR && event.stored == 0xff);
	CHECK(!nini_follow_queue_pop_locked(&q, &event));
	return 0;
}

static int test_announce_validation_and_refresh(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);

	push(&q, NINI_FOLLOW_EV_SET, 101, 101, 84, 1000);
	push(&q, NINI_FOLLOW_EV_SET, 255, 255, 84, 1001);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_IDLE);

	push(&q, NINI_FOLLOW_EV_SET, 0, 128, 84, 1000);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_ARMED && f.target == 0 && f.stored == 128);
	CHECK(f.old_channel == 84 && f.armed_ms == 1000);
	push(&q, NINI_FOLLOW_EV_SET, 0, 128, 84, 2000);
	drain(&f, &q);
	CHECK(f.armed_ms == 1000 && f.last_announce_ms == 2000);
	push(&q, NINI_FOLLOW_EV_SET, 100, 100, 84, 3000);
	drain(&f, &q);
	CHECK(f.target == 100 && f.armed_ms == 3000 && f.old_channel == 84);
	return 0;
}

static int test_miss_pong_order_and_commit_gate(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 84;

	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 1000);
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 2000);
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 3000);
	drain(&f, &q);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 3200);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 4000);
	/* commit=首次通告+3200，4000 时仍不能切。 */
	CHECK(drive(&f, &q, 4000, &radio, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.missed_pings == 2 && p.retune_calls == 0);
	CHECK(drive(&f, &q, 4500, &radio, false, &p) == NINI_FOLLOW_ACTION_RETUNE);
	CHECK(radio == 52 && f.state == NINI_FOLLOW_PROBING && f.switched_ms == 4500);

	/* MISS 后到达的 fresh PONG 清静默；反向顺序也成立。 */
	setup(&f, &q, &p);
	radio = 84;
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 3000);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 3100);
	CHECK(drive(&f, &q, 4000, &radio, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.missed_pings == 0 && p.retune_calls == 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 4000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 5000);
	CHECK(drive(&f, &q, 5000, &radio, false, &p) == NINI_FOLLOW_ACTION_RETUNE);
	return 0;
}

static int test_fresh_pong_invalidates_retune_snapshot(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 84;

	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 3000);
	drain(&f, &q);
	uint8_t channel = 0;
	CHECK(nini_follow_next_action(&f, 4000, radio, false, &channel)
	      == NINI_FOLLOW_ACTION_RETUNE);
	CHECK(f.state == NINI_FOLLOW_RETUNING && channel == 52);

	/* 模拟设频前再次 drain：旧信道 fresh PONG 必须撤销本次切换。 */
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 3999);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_ARMED && f.missed_pings == 0);
	CHECK(nini_follow_next_action(&f, 4000, radio, false, &channel)
	      == NINI_FOLLOW_ACTION_NONE);
	CHECK(!nini_follow_retune_done(&f, true, 52, 4000));

	/* RETUNING 中换目标也先回 ARMED，不可能继续用旧 A 的判定写 B。 */
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 5000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 6000);
	drain(&f, &q);
	CHECK(nini_follow_next_action(&f, 6000, radio, false, &channel)
	      == NINI_FOLLOW_ACTION_RETUNE);
	push(&q, NINI_FOLLOW_EV_SET, 60, 60, 84, 6001);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_ARMED && f.target == 60 && f.missed_pings == 0);
	CHECK(nini_follow_next_action(&f, 6001, radio, false, &channel)
	      == NINI_FOLLOW_ACTION_NONE);
	return 0;
}

static int test_probe_proof_and_deadline(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 52;
	force_probing(&f, 52, 84, 10000);

	/* 旧信道/切前事件均不能确认。 */
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 11000);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 52, 9999);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_PROBING);
	/* 按时到达但晚处理仍算证明；真实到达超过期限不算。 */
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 52, 13000);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED);

	setup(&f, &q, &p);
	force_probing(&f, 52, 84, 10000);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 52, 13001);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_PROBING);
	uint8_t channel = 0;
	CHECK(nini_follow_next_action(&f, 13002, radio, false, &channel)
	      == NINI_FOLLOW_ACTION_FALLBACK);
	CHECK(channel == 84 && f.state == NINI_FOLLOW_IDLE);
	return 0;
}

static int test_late_switch_gets_full_probe(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 84;

	/* 第 9.5 秒才满足条件；不能被首次通告+10秒截断。 */
	f.state = NINI_FOLLOW_ARMED;
	f.target = 52;
	f.stored = 52;
	f.old_channel = 84;
	f.armed_ms = 0;
	f.last_announce_ms = 0;
	f.missed_pings = 2;
	uint8_t channel = 0;
	CHECK(nini_follow_next_action(&f, 9500, radio, false, &channel)
	      == NINI_FOLLOW_ACTION_RETUNE);
	CHECK(nini_follow_retune_done(&f, true, 52, 9600));
	CHECK(f.state == NINI_FOLLOW_PROBING && f.switched_ms == 9600);
	CHECK(nini_follow_next_action(&f, 10001, 52, false, &channel)
	      == NINI_FOLLOW_ACTION_NONE);
	CHECK(nini_follow_next_action(&f, 12600, 52, false, &channel)
	      == NINI_FOLLOW_ACTION_NONE);
	CHECK(nini_follow_next_action(&f, 12601, 52, false, &channel)
	      == NINI_FOLLOW_ACTION_FALLBACK);
	CHECK(channel == 84);
	return 0;
}

static int test_pending_announce_and_persist_retry(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 52;
	force_probing(&f, 52, 84, 1000);
	p.persist_rc[0] = -1;

	/* 在目标上收到新目标：先确认 52，60 留作 pending；当前写仍写 52。 */
	push(&q, NINI_FOLLOW_EV_SET, 60, 60, 52, 1100);
	CHECK(drive(&f, &q, 1100, &radio, false, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED && f.persist_attempts == 1);
	CHECK(p.persist_calls == 1 && p.last_persist == 52 && p.last_stored == 52);
	CHECK(p.led_partial == 1 && p.led_success == 0);
	CHECK(f.pending_valid && f.pending.target == 60);
	CHECK(drive(&f, &q, 1200, &radio, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(drive(&f, &q, 1350, &radio, false, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(f.state == NINI_FOLLOW_ARMED && f.target == 60 && f.old_channel == 52);
	CHECK(!f.pending_valid && p.led_success == 1 && p.led_partial == 1);
	return 0;
}

static int test_persist_exhaustion_and_no_false_success(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 52;
	force_probing(&f, 52, 84, 0);
	for (unsigned i = 0; i < NINI_FOLLOW_PERSIST_ATTEMPTS; i++) {
		p.persist_rc[i] = -1;
	}
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 52, 1);
	CHECK(drive(&f, &q, 1, &radio, false, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(p.led_partial == 1 && f.persist_attempts == 1);
	CHECK(drive(&f, &q, 251, &radio, false, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(f.persist_attempts == 2);
	CHECK(drive(&f, &q, 1251, &radio, false, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(f.state == NINI_FOLLOW_IDLE);
	CHECK(p.persist_calls == 3 && p.led_failed == 1 && p.led_success == 0);
	return 0;
}

static int test_same_channel_set_vs_clear(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 84;

	push(&q, NINI_FOLLOW_EV_SET, 84, 84, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 5000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 6000);
	/* 同信道永不因 MISS 做 RF。 */
	CHECK(drive(&f, &q, 6000, &radio, false, &p) == NINI_FOLLOW_ACTION_NONE);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 6001);
	CHECK(drive(&f, &q, 6001, &radio, false, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(p.last_stored == 84 && p.led_success == 1 && p.retune_calls == 0);

	setup(&f, &q, &p);
	radio = 84;
	push(&q, NINI_FOLLOW_EV_CLEAR, 84, 0xff, 84, 0);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 5000);
	CHECK(drive(&f, &q, 5000, &radio, false, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(p.last_stored == 0xff && p.retune_calls == 0);
	return 0;
}

static int test_epoch_external_motion_and_overflow(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 52;
	force_probing(&f, 52, 84, 1000);

	/* 换代后旧证明无效。 */
	uint32_t epoch = nini_follow_queue_invalidate_locked(&q);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 52, 1100);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_PROBING && q.events[0].epoch == epoch);
	/* 实际 poll 先同步 epoch；不同代只取消，不写。 */
	CHECK(nini_follow_reset(&f, epoch) == NINI_FOLLOW_PROBING);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 52, 1200);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_IDLE && p.persist_calls == 0);

	/* 当前物理信道已不在 target：确认/超时均不得写。 */
	force_probing(&f, 52, 84, 1000);
	radio = 60;
	uint8_t channel = 0;
	CHECK(nini_follow_next_action(&f, 2000, radio, false, &channel)
	      == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.state == NINI_FOLLOW_IDLE);

	/* PROBING 溢出：有界回旧信道；IDLE 溢出不制造 RF。 */
	force_probing(&f, 52, 84, 1000);
	for (unsigned i = 0; i <= NINI_FOLLOW_EVENT_DEPTH; i++) {
		push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 52, 1000 + i);
	}
	CHECK(drive(&f, &q, 2000, &radio, false, &p) == NINI_FOLLOW_ACTION_FALLBACK);
	CHECK(p.last_fallback == 84 && radio == 84 && p.persist_calls == 0);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 2001);
	for (unsigned i = 0; i < NINI_FOLLOW_EVENT_DEPTH; i++) {
		push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2002 + i);
	}
	CHECK(drive(&f, &q, 3000, &radio, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(p.retune_calls == 0 && p.persist_calls == 0);
	return 0;
}

static int test_probe_same_target_updates_storage(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 84;
	force_probing(&f, 84, 52, 1000);

	/* 目标上的 CLEAR 同时证明 RF，并把显式 SET 84 改成 DEFAULT。 */
	push(&q, NINI_FOLLOW_EV_CLEAR, 84, 0xff, 84, 1100);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED && f.stored == 0xff);
	uint8_t channel = 0;
	CHECK(nini_follow_next_action(&f, 1100, radio, false, &channel)
	      == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(channel == 84);
	CHECK(nini_follow_persist_done(&f, true, 1100) == NINI_FOLLOW_PERSIST_SUCCESS);
	CHECK(f.state == NINI_FOLLOW_IDLE);
	return 0;
}

static int test_armed_expiry_and_blocked(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);
	uint8_t radio = 84;

	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 3000);
	CHECK(drive(&f, &q, 4000, &radio, true, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(p.retune_calls == 0 && f.state == NINI_FOLLOW_ARMED);
	CHECK(drive(&f, &q, 10000, &radio, true, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.state == NINI_FOLLOW_ARMED);
	CHECK(drive(&f, &q, 10001, &radio, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.state == NINI_FOLLOW_IDLE);
	return 0;
}

int main(void)
{
	if (test_queue_order_epoch_overflow() || test_announce_validation_and_refresh()
	    || test_miss_pong_order_and_commit_gate() || test_fresh_pong_invalidates_retune_snapshot()
	    || test_probe_proof_and_deadline() || test_late_switch_gets_full_probe()
	    || test_pending_announce_and_persist_retry() || test_persist_exhaustion_and_no_false_success()
	    || test_same_channel_set_vs_clear() || test_epoch_external_motion_and_overflow()
	    || test_probe_same_target_updates_storage() || test_armed_expiry_and_blocked()) {
		return 1;
	}
	printf("nini_channel_follow: all tests passed\n");
	return 0;
}
