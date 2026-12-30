/* nini_follow 生产纯逻辑 + 事件顺序/故障注入 host 测试（v39 语义）。 */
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
	int disarm_calls;
	int complete_saved_calls;
	int complete_unsaved_calls;
	int complete_ram_calls;
	int complete_link_timeout_calls;
	uint8_t last_retune;
	uint8_t last_persist;
	uint8_t last_stored;
	uint8_t last_fallback;
	uint8_t last_disarm_ch;
	bool retune_ok;
	int persist_rc[NINI_FOLLOW_PERSIST_ATTEMPTS];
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

/* 一次 connection-thread poll：先 drain 再执行唯一 next_action。 */
static enum nini_follow_action step(struct nini_follow *f, struct nini_follow_queue *q,
				    int64_t now, uint8_t *radio_channel, bool blocked,
				    bool link_ready, struct port *p)
{
	drain(f, q);
	uint8_t channel = 0;
	enum nini_follow_action action = nini_follow_next_action(f, now, *radio_channel,
								 blocked, link_ready, &channel);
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
		(void)nini_follow_persist_done(f, rc == 0, now);
		break;
	}
	case NINI_FOLLOW_ACTION_FALLBACK:
		p->fallback_calls++;
		p->last_fallback = channel;
		*radio_channel = channel;
		break;
	case NINI_FOLLOW_ACTION_DISARM:
		p->disarm_calls++;
		p->last_disarm_ch = channel;
		nini_follow_disarm(f);
		break;
	case NINI_FOLLOW_ACTION_FINISH_SAVED:
		p->complete_saved_calls++;
		break;
	case NINI_FOLLOW_ACTION_FINISH_UNSAVED:
		p->complete_unsaved_calls++;
		break;
	case NINI_FOLLOW_ACTION_FINISH_RAM:
		p->complete_ram_calls++;
		break;
	case NINI_FOLLOW_ACTION_FINISH_LINK_TIMEOUT:
		p->complete_link_timeout_calls++;
		break;
	default:
		break;
	}
	return action;
}

static void force_probing(struct nini_follow *f, uint8_t target, uint8_t old, int64_t switched)
{
	*f = (struct nini_follow){
		.state = NINI_FOLLOW_PROBING,
		.epoch = f->epoch,
		.target = target,
		.stored = target,
		.old_channel = old,
		.switched_ms = switched,
		.armed_ms = switched,
		.persist_nvs = true,
		.rf_moved = target != old,
	};
}

static int test_queue_and_epoch(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);

	CHECK(NINI_FOLLOW_EVENT_DEPTH == 8);
	for (uint8_t i = 0; i < NINI_FOLLOW_EVENT_DEPTH; i++) {
		push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1000 + i);
	}
	CHECK(q.count == NINI_FOLLOW_EVENT_DEPTH && !q.overflow);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 2000);
	CHECK(q.overflow);
	uint32_t old_epoch = q.epoch;
	(void)nini_follow_queue_invalidate_locked(&q);
	CHECK(q.epoch == old_epoch + 1 && q.count == 0 && !q.overflow);

	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 84, 3000);
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 3001);
	push(&q, NINI_FOLLOW_EV_CLEAR, 84, 0xff, 84, 3002);
	struct nini_follow_event event;
	CHECK(nini_follow_queue_pop_locked(&q, &event));
	CHECK(event.kind == NINI_FOLLOW_EV_NORMAL && event.epoch == q.epoch);
	CHECK(nini_follow_queue_pop_locked(&q, &event));
	CHECK(event.kind == NINI_FOLLOW_EV_SET && event.target == 52 && event.stored == 52);
	CHECK(nini_follow_queue_pop_locked(&q, &event));
	CHECK(event.kind == NINI_FOLLOW_EV_CLEAR && event.stored == 0xff && event.target == 84);
	CHECK(!nini_follow_queue_pop_locked(&q, &event));
	return 0;
}

static int test_announce_and_fast_thresholds(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	uint8_t radio = 84;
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

	/* 快阈值：QUIET=350、COMMIT=1200、2 个 prompt MISS 即 retune。 */
	setup(&f, &q, &p);
	radio = 84;
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1199);
	CHECK(step(&f, &q, 1199, &radio, false, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.missed_pings == 2 && p.retune_calls == 0);
	CHECK(step(&f, &q, 1200, &radio, false, false, &p) == NINI_FOLLOW_ACTION_RETUNE);
	CHECK(radio == 52 && f.state == NINI_FOLLOW_PROBING && f.switched_ms == 1200);

	/* 静默 350ms 边界：SET@0 后 1 次 SET 刷新(800) + 2 MISS(1300,1400)。 */
	setup(&f, &q, &p);
	radio = 84;
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 100);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 200);
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 800);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1300);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1400);
	CHECK(step(&f, &q, 1400, &radio, false, false, &p) == NINI_FOLLOW_ACTION_RETUNE);
	CHECK(radio == 52 && p.retune_calls == 1);

	setup(&f, &q, &p);
	radio = 84;
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 500);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 600);
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 800);
	/* 最后 SET 只到 1149(静默 349) 不切；1150(静默 350) 且 arm>=1200 才切。 */
	CHECK(step(&f, &q, 1149, &radio, false, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(step(&f, &q, 1150, &radio, false, false, &p) == NINI_FOLLOW_ACTION_NONE);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1160);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1170);
	CHECK(step(&f, &q, 1200, &radio, false, false, &p) == NINI_FOLLOW_ACTION_RETUNE);
	return 0;
}

static int test_normal_disarm_and_pending_clear(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	uint8_t radio = 84;
	setup(&f, &q, &p);

	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 84, 100);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 110);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 84, 120);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_ARMED && f.normal_streak == 2);
	/* SET 穿插重置连续计数。 */
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 130);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 84, 140);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 84, 150);
	drain(&f, &q);
	CHECK(f.normal_streak == 2 && f.state == NINI_FOLLOW_ARMED);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 52, 160);
	drain(&f, &q);
	CHECK(f.normal_streak == 2);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 84, 170);
	CHECK(step(&f, &q, 170, &radio, false, false, &p) == NINI_FOLLOW_ACTION_DISARM);
	CHECK(f.state == NINI_FOLLOW_IDLE && p.retune_calls == 0 && p.disarm_calls == 1);

	/* CONFIRMED 下同 target SET 清 stale pending。 */
	setup(&f, &q, &p);
	radio = 52;
	force_probing(&f, 52, 84, 1000);
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 52, 1100);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED);
	push(&q, NINI_FOLLOW_EV_SET, 60, 60, 52, 1150);
	drain(&f, &q);
	CHECK(f.pending_valid && f.pending.target == 60);
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 52, 1200);
	drain(&f, &q);
	CHECK(!f.pending_valid && f.stored == 52);
	return 0;
}

static int test_probe_proof_kinds_and_deadline(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	uint8_t radio = 52;
	setup(&f, &q, &p);
	force_probing(&f, 52, 84, 10000);

	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 84, 11000);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 52, 9999);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 52, 10500);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_PROBING);
	/* 精确 3000ms 边界仍算证明；13001 超期。 */
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 52, 13000);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED);

	setup(&f, &q, &p);
	force_probing(&f, 52, 84, 10000);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 52, 13001);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_PROBING);
	uint8_t channel = 0;
	CHECK(nini_follow_next_action(&f, 13001, radio, false, false, &channel)
	      == NINI_FOLLOW_ACTION_FALLBACK);
	CHECK(channel == 84);

	/* CHANNEL_CONFIRM（EV_PONG）同样能作 proof。 */
	setup(&f, &q, &p);
	force_probing(&f, 52, 84, 1000);
	push(&q, NINI_FOLLOW_EV_PONG, 0, 0, 52, 1050);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED && f.confirmed_ms == 1050);

	/* 手动 PROBING 2s 预算与 MANUAL_TOTAL。 */
	setup(&f, &q, &p);
	nini_follow_begin_manual(&f, 52, 52, 84, true, 10000);
	CHECK(f.state == NINI_FOLLOW_PROBING && f.rf_moved);
	CHECK(nini_follow_next_action(&f, 12000, radio, false, false, &channel)
	      == NINI_FOLLOW_ACTION_NONE);
	CHECK(nini_follow_next_action(&f, 12001, radio, false, false, &channel)
	      == NINI_FOLLOW_ACTION_FALLBACK);
	CHECK(channel == 84);
	return 0;
}

static int test_persist_gated_on_link_ready(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	uint8_t radio = 52;
	setup(&f, &q, &p);
	force_probing(&f, 52, 84, 1000);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 52, 1100);

	/* link_ready=false：不写 NVS，等 2000ms 超时 FINISH_LINK_TIMEOUT。 */
	CHECK(step(&f, &q, 1100, &radio, false, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(p.persist_calls == 0);
	CHECK(step(&f, &q, 3099, &radio, false, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(step(&f, &q, 3100, &radio, false, false, &p)
	      == NINI_FOLLOW_ACTION_FINISH_LINK_TIMEOUT);
	CHECK(p.complete_link_timeout_calls == 1 && p.persist_calls == 0);

	/* link_ready=true：先 PERSIST，成功留 CONFIRMED，下一拍 FINISH_SAVED。 */
	setup(&f, &q, &p);
	force_probing(&f, 52, 84, 1000);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 52, 1100);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 52, 1100);
	CHECK(step(&f, &q, 1100, &radio, false, true, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(p.persist_calls == 1 && p.last_persist == 52 && p.last_stored == 52);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED && f.persist_saved);
	CHECK(p.complete_saved_calls == 0);
	CHECK(step(&f, &q, 1105, &radio, false, true, &p) == NINI_FOLLOW_ACTION_FINISH_SAVED);
	CHECK(p.complete_saved_calls == 1);
	nini_follow_complete(&f, 1105, true);
	CHECK(f.state == NINI_FOLLOW_IDLE);

	/* 重试退避用传入的写后 now：失败 250/1000。 */
	setup(&f, &q, &p);
	force_probing(&f, 52, 84, 1000);
	p.persist_rc[0] = -1;
	p.persist_rc[1] = -1;
	p.persist_rc[2] = -1;
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 52, 1100);
	CHECK(step(&f, &q, 1100, &radio, false, true, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(f.persist_attempts == 1 && f.state == NINI_FOLLOW_CONFIRMED);
	CHECK(step(&f, &q, 1349, &radio, false, true, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(step(&f, &q, 1350, &radio, false, true, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(f.persist_attempts == 2);
	CHECK(step(&f, &q, 2349, &radio, false, true, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(step(&f, &q, 2350, &radio, false, true, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(f.persist_attempts == 3 && f.persist_failed && f.state == NINI_FOLLOW_CONFIRMED);
	CHECK(step(&f, &q, 2351, &radio, false, true, &p) == NINI_FOLLOW_ACTION_FINISH_UNSAVED);
	CHECK(p.complete_unsaved_calls == 1);
	return 0;
}

static int test_promote_pending_uses_now(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	setup(&f, &q, &p);

	force_probing(&f, 52, 84, 1000);
	push(&q, NINI_FOLLOW_EV_SET, 60, 60, 52, 3000);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED && f.pending_valid &&
	      f.pending.target == 60);
	nini_follow_complete(&f, 9000, true);
	CHECK(f.state == NINI_FOLLOW_ARMED && f.target == 60 && f.old_channel == 52);
	CHECK(f.armed_ms == 9000 && f.last_announce_ms == 3000 && !f.pending_valid);

	/* 陈旧 pending 不晋升。 */
	force_probing(&f, 52, 84, 1000);
	f.pending = (struct nini_follow_event){.at_ms = 0, .kind = NINI_FOLLOW_EV_SET,
					       .target = 60, .stored = 60, .channel = 52};
	f.pending_valid = true;
	nini_follow_complete(&f, 10500, true);
	CHECK(f.state == NINI_FOLLOW_IDLE);

	/* 失败终态不允许提升 pending。 */
	force_probing(&f, 52, 84, 1000);
	f.pending = (struct nini_follow_event){.at_ms = 1000, .kind = NINI_FOLLOW_EV_SET,
					       .target = 60, .stored = 60, .channel = 52};
	f.pending_valid = true;
	nini_follow_complete(&f, 1200, false);
	CHECK(f.state == NINI_FOLLOW_IDLE);
	return 0;
}

static int test_retune_done_and_retuning_events(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	uint8_t radio = 84;
	setup(&f, &q, &p);

	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1100);
	drain(&f, &q);
	uint8_t channel = 0;
	CHECK(nini_follow_next_action(&f, 1200, radio, false, true, &channel)
	      == NINI_FOLLOW_ACTION_RETUNE);
	CHECK(f.state == NINI_FOLLOW_RETUNING && channel == 52);

	/* RETUNING 中 MISS 不打断，仅累加；NORMAL 忽略。 */
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 84, 1201);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1202);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_RETUNING && f.missed_pings == 3);
	/* 新 SET 反证退回 ARMED 更新目标。 */
	push(&q, NINI_FOLLOW_EV_SET, 60, 60, 84, 1203);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_ARMED && f.target == 60 &&
	      f.last_announce_ms == 1203 && f.missed_pings == 0);

	/* retune_done 失败回 ARMED 并设 retry_ms=now+100，错误信道同样失败。 */
	setup(&f, &q, &p);
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1100);
	drain(&f, &q);
	CHECK(nini_follow_next_action(&f, 1200, radio, false, true, &channel)
	      == NINI_FOLLOW_ACTION_RETUNE);
	CHECK(!nini_follow_retune_done(&f, true, 60, 1250));
	CHECK(f.state == NINI_FOLLOW_ARMED && f.retune_retry_ms == 1350);
	CHECK(nini_follow_next_action(&f, 1349, radio, false, true, &channel)
	      == NINI_FOLLOW_ACTION_NONE);
	CHECK(nini_follow_next_action(&f, 1350, radio, false, true, &channel)
	      == NINI_FOLLOW_ACTION_RETUNE);
	CHECK(nini_follow_retune_done(&f, true, 52, 1400));
	CHECK(f.state == NINI_FOLLOW_PROBING && f.switched_ms == 1400 && f.rf_moved);
	return 0;
}

static int test_same_channel_no_retune(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	uint8_t radio = 84;
	setup(&f, &q, &p);

	push(&q, NINI_FOLLOW_EV_SET, 84, 84, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 5000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 6000);
	/* 同信道永不做 RF；静默+最小 arm 后直接进入持久化语义。 */
	CHECK(step(&f, &q, 1200, &radio, false, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED);
	CHECK(p.retune_calls == 0);
	CHECK(step(&f, &q, 1201, &radio, false, true, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(p.last_stored == 84 && p.retune_calls == 0);
	CHECK(step(&f, &q, 1202, &radio, false, true, &p) == NINI_FOLLOW_ACTION_FINISH_SAVED);

	/* 同信道 CLEAR 写 0xFF。 */
	setup(&f, &q, &p);
	radio = 84;
	push(&q, NINI_FOLLOW_EV_CLEAR, 84, 0xff, 84, 0);
	CHECK(step(&f, &q, 1200, &radio, false, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(step(&f, &q, 1201, &radio, false, true, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(p.last_stored == 0xff && p.retune_calls == 0);
	return 0;
}

static int test_manual_reepoch_and_fast_probe(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	uint8_t radio = 52;
	setup(&f, &q, &p);

	nini_follow_begin_manual(&f, 52, 52, 84, true, 1000);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 52, 1050);
	CHECK(step(&f, &q, 1050, &radio, false, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED && f.manual);
	CHECK(step(&f, &q, 1051, &radio, false, true, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(step(&f, &q, 1052, &radio, false, true, &p) == NINI_FOLLOW_ACTION_FINISH_SAVED);
	nini_follow_complete(&f, 1052, true);
	CHECK(f.state == NINI_FOLLOW_IDLE);

	/* 手动 persist=false（RAM-only）直接 FINISH_RAM，不写 NVS。 */
	setup(&f, &q, &p);
	radio = 84;
	nini_follow_begin_manual(&f, 84, 84, 84, false, 1000);
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 84, 1050);
	CHECK(step(&f, &q, 1050, &radio, false, true, &p) == NINI_FOLLOW_ACTION_FINISH_RAM);
	CHECK(p.persist_calls == 0 && p.complete_ram_calls == 1 && !f.rf_moved);

	/* reepoch 保状态；新 epoch 事件生效。 */
	setup(&f, &q, &p);
	radio = 52;
	force_probing(&f, 52, 84, 1000);
	nini_follow_reepoch(&f, 7);
	CHECK(f.state == NINI_FOLLOW_PROBING && f.epoch == 7);
	q.epoch = 7;
	push(&q, NINI_FOLLOW_EV_NORMAL, 0, 0, 52, 1100);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED);

	/* fast probe 门控。 */
	setup(&f, &q, &p);
	f.state = NINI_FOLLOW_ARMED;
	f.target = 52;
	f.old_channel = 84;
	f.armed_ms = 1000;
	CHECK(!nini_follow_want_fast_probe(&f, 1999));
	CHECK(nini_follow_want_fast_probe(&f, 2000));
	f.target = 84; /* same-channel */
	CHECK(!nini_follow_want_fast_probe(&f, 5000));
	f.state = NINI_FOLLOW_PROBING;
	f.target = 52;
	CHECK(!nini_follow_want_fast_probe(&f, 5000));
	return 0;
}

static int test_external_channel_armed_expiry_and_blocked(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	uint8_t radio = 84;
	setup(&f, &q, &p);

	/* PROBING 中物理信道被外部搬离 target → DISARM。 */
	force_probing(&f, 52, 84, 1000);
	uint8_t channel = 0;
	radio = 60;
	CHECK(nini_follow_next_action(&f, 2000, radio, false, false, &channel)
	      == NINI_FOLLOW_ACTION_DISARM);
	CHECK(channel == 60);

	/* ARMED 超时与 blocked。 */
	setup(&f, &q, &p);
	radio = 84;
	push(&q, NINI_FOLLOW_EV_SET, 52, 52, 84, 0);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1000);
	push(&q, NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 1100);
	CHECK(step(&f, &q, 1200, &radio, true, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.state == NINI_FOLLOW_ARMED && p.retune_calls == 0);
	CHECK(step(&f, &q, 10000, &radio, true, false, &p) == NINI_FOLLOW_ACTION_NONE);
	CHECK(f.state == NINI_FOLLOW_ARMED);
	CHECK(step(&f, &q, 10001, &radio, false, false, &p) == NINI_FOLLOW_ACTION_DISARM);
	CHECK(f.state == NINI_FOLLOW_IDLE && p.disarm_calls == 1);
	return 0;
}

static int test_probe_clear_and_storage(void)
{
	struct nini_follow f;
	struct nini_follow_queue q;
	struct port p;
	uint8_t radio = 84;
	setup(&f, &q, &p);
	force_probing(&f, 84, 52, 1000);

	push(&q, NINI_FOLLOW_EV_CLEAR, 84, 0xff, 84, 1100);
	drain(&f, &q);
	CHECK(f.state == NINI_FOLLOW_CONFIRMED && f.stored == 0xff);
	CHECK(step(&f, &q, 1100, &radio, false, true, &p) == NINI_FOLLOW_ACTION_PERSIST);
	CHECK(p.last_stored == 0xff && p.last_persist == 84);
	return 0;
}

int main(void)
{
	if (test_queue_and_epoch() || test_announce_and_fast_thresholds()
	    || test_normal_disarm_and_pending_clear() || test_probe_proof_kinds_and_deadline()
	    || test_persist_gated_on_link_ready() || test_promote_pending_uses_now()
	    || test_retune_done_and_retuning_events() || test_same_channel_no_retune()
	    || test_manual_reepoch_and_fast_probe()
	    || test_external_channel_armed_expiry_and_blocked()
	    || test_probe_clear_and_storage()) {
		return 1;
	}
	printf("nini_channel_follow: all tests passed\n");
	return 0;
}
