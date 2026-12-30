/* Cross-end pure-logic simulation: tracker nini_follow + receiver nini_channel. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nini_follow.h"
#include "nini_channel.h"

#define DEF_HOME 84U

/* ---- receiver helpers ---- */
static struct nini_channel_request recv_forward(uint32_t gen, uint8_t old_stored,
						 uint8_t command, uint8_t target)
{
	uint8_t home = nini_rf_resolve(nini_rf_decode(old_stored), DEF_HOME);
	struct nini_channel_quad quad = command == NINI_CHANNEL_SET
		? nini_quad_set(target, DEF_HOME) : nini_quad_clear(DEF_HOME);
	return (struct nini_channel_request){
		.generation = gen,
		.roster_revision = 7,
		.required_mask = 1,
		.command = quad.command,
		.encoded_target = quad.encoded_target,
		.wire_channel = quad.wire_channel,
		.expected_home = home,
		.resolved_target = quad.resolved_target,
		.old_stored = old_stored,
		.default_home = DEF_HOME,
		.kind = NINI_CHANNEL_FORWARD,
		.origin = NINI_CHANNEL_TEST,
	};
}

static void recv_commit(struct nini_channel *c, uint8_t outcome, int err, uint8_t actual,
			int64_t at)
{
	struct nini_channel_commit commit = {
		.generation = c->active.generation,
		.roster_revision = 7,
		.reset_epoch = 1,
		.layout_epoch = 2,
		.kind = c->active.kind,
		.expected_home = c->active.expected_home,
		.resolved_target = c->active.resolved_target,
		.actual_home = actual,
		.outcome = outcome,
		.commit_errno = err,
		.committed_at_ms = at,
	};
	(void)nini_channel_on_commit(c, &commit, at);
}

static struct nini_channel_snapshot recv_snap(uint8_t home, uint32_t ready,
					      uint32_t recv, uint32_t gaps)
{
	struct nini_channel_snapshot s = {0};
	s.active_mask = 1;
	s.ready_mask = ready;
	s.reset_epoch = 1;
	s.layout_epoch = 2;
	s.roster_revision = 7;
	s.home = home;
	s.eligible = false;
	s.cap_pending = true;
	s.received[0] = recv;
	s.gaps[0] = gaps;
	return s;
}

/* RECOVER → POSTCHECK → 10 个有效区间 → POSTCHECK_PASSED（含瞬态容忍）。 */
static void recv_finish_forward(struct nini_channel *c, int64_t commit_ms, uint8_t home)
{
	int64_t t = commit_ms;
	struct nini_channel_snapshot s = recv_snap(home, 1, 100, 0);
	s.eligible = false;
	s.cap_pending = true; /* 瞬态：仍按当前拍 ready 覆盖通过 */
	assert(nini_channel_tick(c, &s, t + 1) == NINI_CHANNEL_ACTION_NONE);
	assert(c->state == NINI_CHANNEL_POSTCHECK);
	t += 1;
	/* baseline/rebase（epoch 锚定；cap_pending 瞬态仅发生在 RECOVER 拍） */
	s.cap_pending = false;
	s.reset_epoch = 5;
	s.layout_epoch = 9;
	assert(nini_channel_tick(c, &s, t + 100) == NINI_CHANNEL_ACTION_REBASE);
	t += 100;
	for (int i = 0; i < 10; i++) {
		s.received[0] += 20;
		s.gaps[0] += 1;
		t += 1000;
		assert(nini_channel_tick(c, &s, t) == NINI_CHANNEL_ACTION_NONE);
	}
	assert(c->state == NINI_CHANNEL_IDLE);
	assert(c->last_result == NINI_CHANNEL_RESULT_POSTCHECK_PASSED);
}

/* ---- tracker helpers ---- */
static void fq_drain(struct nini_follow *f, struct nini_follow_queue *q)
{
	struct nini_follow_event ev;
	while (nini_follow_queue_pop_locked(q, &ev)) {
		nini_follow_handle_event(f, &ev);
	}
}

/* 接收端在 old_ch 通告 kind/target/stored 直到 t_c 前 200ms；t_c 后静默。
 * 返回 tracker 数据面恢复（link_ready 后 NVS 成功）时刻的模型值。 */
static int64_t follower_follow(struct nini_follow *f, struct nini_follow_queue *q,
			       uint8_t kind, uint8_t target, uint8_t stored,
			       uint8_t old_ch, int64_t arm_ms, int64_t t_c,
			       uint8_t *out_target, uint8_t *out_stored)
{
	nini_follow_queue_init_locked(q);
	nini_follow_init(f, q->epoch);
	assert(arm_ms < t_c);
	for (int64_t t = arm_ms; t < t_c; t += 200) {
		(void)nini_follow_queue_push_locked(q, kind, target, stored, old_ch, t);
		fq_drain(f, q);
	}
	assert(f->state == NINI_FOLLOW_ARMED);
	assert(f->target == target && f->old_channel == old_ch);
	uint8_t ch = 0;
	if (target == old_ch) {
		/* 同信道：不 retune，静默+最小 arm 后直接 CONFIRMED */
		assert(nini_follow_next_action(f, t_c + 200, old_ch, false, false, &ch)
		       == NINI_FOLLOW_ACTION_NONE);
		assert(f->state == NINI_FOLLOW_CONFIRMED);
	} else {
		(void)nini_follow_queue_push_locked(q, NINI_FOLLOW_EV_PING_MISS, 0, 0,
						    old_ch, t_c + 150);
		(void)nini_follow_queue_push_locked(q, NINI_FOLLOW_EV_PING_MISS, 0, 0,
						    old_ch, t_c + 300);
		fq_drain(f, q);
		assert(f->missed_pings == 2);
		assert(nini_follow_next_action(f, t_c + 350, old_ch, false, false, &ch)
		       == NINI_FOLLOW_ACTION_RETUNE);
		assert(ch == target && f->state == NINI_FOLLOW_RETUNING);
		assert(nini_follow_retune_done(f, true, target, t_c + 350));
		assert(f->state == NINI_FOLLOW_PROBING);
		/* target 上首枚 proof PONG（CHANNEL_CONFIRM）→ CONFIRMED */
		(void)nini_follow_queue_push_locked(q, NINI_FOLLOW_EV_PONG, 0, 0, target,
						    t_c + 400);
		fq_drain(f, q);
		assert(f->state == NINI_FOLLOW_CONFIRMED);
	}
	/* 数据面尚未恢复（link_ready=false）：不写 NVS */
	assert(nini_follow_next_action(f, t_c + 450, target, false, false, &ch)
	       == NINI_FOLLOW_ACTION_NONE);
	/* NORMAL tuple 到达 → link_ready → PERSIST → FINISH_SAVED */
	assert(nini_follow_next_action(f, t_c + 470, target, false, true, &ch)
	       == NINI_FOLLOW_ACTION_PERSIST);
	assert(nini_follow_persist_done(f, true, t_c + 470)
	       == NINI_FOLLOW_PERSIST_SUCCESS);
	assert(nini_follow_next_action(f, t_c + 471, target, false, true, &ch)
	       == NINI_FOLLOW_ACTION_FINISH_SAVED);
	assert(f->stored == stored && f->target == target);
	if (out_target) {
		*out_target = f->target;
	}
	if (out_stored) {
		*out_stored = f->stored;
	}
	nini_follow_complete(f, t_c + 471, true);
	assert(f->state == NINI_FOLLOW_IDLE);
	assert(t_c + 470 - t_c < 1000);
	assert(t_c + 470 - (t_c - 200) < 1000);
	return t_c + 470;
}

static void tracker_event_for_quad(const struct nini_channel_request *req,
				   uint8_t *kind, uint8_t *target, uint8_t *stored)
{
	if (req->command == NINI_CHANNEL_CLEAR) {
		*kind = NINI_FOLLOW_EV_CLEAR;
		*target = DEF_HOME;
		*stored = 0xFF;
	} else {
		*kind = NINI_FOLLOW_EV_SET;
		*target = req->wire_channel;
		*stored = req->encoded_target;
	}
}

static int check_forward_and_rollback(uint8_t old_stored, uint8_t command)
{
	struct nini_channel chan;
	nini_channel_init(&chan);
	uint8_t home = nini_rf_resolve(nini_rf_decode(old_stored), DEF_HOME);
	uint8_t target = command == NINI_CHANNEL_SET
		? (home == 52 ? 60 : 52) : DEF_HOME;
	struct nini_channel_request req = recv_forward(1, old_stored, command, target);
	int64_t t0 = 1000;
	int64_t t_c = t0 + NINI_CHANNEL_ANNOUNCE_MS;
	assert(nini_channel_begin(&chan, &req, t0) == 0);
	nini_channel_esb_registered(&chan, req.generation, t0);
	assert(nini_channel_tick(&chan, NULL, t_c - 1) == NINI_CHANNEL_ACTION_NONE);
	assert(nini_channel_tick(&chan, NULL, t_c) == NINI_CHANNEL_ACTION_APPLY_WAIT);
	/* tracker 在旧信道收到前向 SET/CLEAR 通告 */
	struct nini_follow f;
	struct nini_follow_queue q;
	uint8_t kind, wire, stored;
	uint8_t f_target = 0, f_stored = 0;
	tracker_event_for_quad(&req, &kind, &wire, &stored);
	/* 先模拟 receiver commit（t_c），tracker 在 t_c-200 收最后通告 */
	recv_commit(&chan, NINI_CHANNEL_ESB_COMMIT, 0, req.resolved_target, t_c);
	assert(chan.state == NINI_CHANNEL_RECOVER);
	int64_t ready_ms = follower_follow(&f, &q, kind, wire, stored, home,
					   t0, t_c, &f_target, &f_stored);
	(void)ready_ms;
	assert(f_stored == req.encoded_target);
	/* ch0 编码一致性 */
	if (command == NINI_CHANNEL_SET && target == 0) {
		assert(f_stored == 128 && req.encoded_target == 128);
	}

	/* receiver 前向校验通过（瞬态容忍） */
	recv_finish_forward(&chan, t_c, req.resolved_target);
	/* 前向存储/物理语义与 tracker 完全一致 */
	assert(chan.active.encoded_target == f_stored);
	assert(chan.active.resolved_target == req.resolved_target);

	/* ---- 回滚路径：RECOVER 超时 → 正确四元组 → 两端收敛回旧 HOME ---- */
	nini_channel_init(&chan);
	nini_follow_init(&f, 0);
	nini_channel_init(&chan);
	req = recv_forward(10, old_stored, command, target);
	assert(nini_channel_begin(&chan, &req, t0) == 0);
	nini_channel_esb_registered(&chan, req.generation, t0);
	assert(nini_channel_tick(&chan, NULL, t_c - 1) == NINI_CHANNEL_ACTION_NONE);
	assert(nini_channel_tick(&chan, NULL, t_c) == NINI_CHANNEL_ACTION_APPLY_WAIT);
	recv_commit(&chan, NINI_CHANNEL_ESB_COMMIT, 0, req.resolved_target, t_c);
	/* tracker 前向跟到目标并完成（与上段同） */
	tracker_event_for_quad(&req, &kind, &wire, &stored);
	assert(follower_follow(&f, &q, kind, wire, stored, home, t0, t_c,
			       &f_target, &f_stored) > 0);
	/* RECOVER 10s 无 ready → 回滚 */
	struct nini_channel_snapshot miss = recv_snap(req.resolved_target, 0, 0, 0);
	int64_t t_rb = t_c + NINI_CHANNEL_RECOVER_MS;
	assert(nini_channel_tick(&chan, &miss, t_rb) == NINI_CHANNEL_ACTION_ROLLBACK);
	assert(chan.state == NINI_CHANNEL_ROLLBACK_ANNOUNCE);
	assert(chan.root_result == NINI_CHANNEL_RESULT_RECOVERY_TIMEOUT);
	const struct nini_channel_request rb = chan.active;
	assert(rb.kind == NINI_CHANNEL_ROLLBACK && rb.old_stored == old_stored);
	/* 回滚通告在 forward 目标信道上持续 3s，然后 commit 回旧 HOME */
	int64_t rb_commit = t_rb + 10 + NINI_CHANNEL_ANNOUNCE_MS;
	uint8_t rb_kind, rb_wire, rb_stored;
	tracker_event_for_quad(&rb, &rb_kind, &rb_wire, &rb_stored);
	/* tracker 在 forward 目标信道收到回滚通告 */
	int64_t rb_ready = follower_follow(&f, &q, rb_kind, rb_wire, rb_stored,
					   req.resolved_target, t_rb + 10, rb_commit,
					   &f_target, &f_stored);
	(void)rb_ready;
	assert(f_target == rb.resolved_target);
	assert(f_stored == rb.encoded_target);
	assert(rb.resolved_target == home);
	/* receiver 回滚 commit/恢复成功，root 保留 */
	nini_channel_esb_registered(&chan, rb.generation, t_rb + 10);
	assert(nini_channel_tick(&chan, NULL, rb_commit - 1) == NINI_CHANNEL_ACTION_NONE);
	assert(nini_channel_tick(&chan, NULL, rb_commit) == NINI_CHANNEL_ACTION_APPLY_WAIT);
	recv_commit(&chan, NINI_CHANNEL_ESB_COMMIT, 0, rb.resolved_target, rb_commit);
	assert(chan.state == NINI_CHANNEL_ROLLBACK_RECOVER);
	struct nini_channel_snapshot rb_ready_snap = recv_snap(rb.resolved_target, 1, 0, 0);
	assert(nini_channel_tick(&chan, &rb_ready_snap, rb_commit + 10)
	       == NINI_CHANNEL_ACTION_NONE);
	assert(chan.state == NINI_CHANNEL_IDLE);
	assert(chan.last_result == NINI_CHANNEL_RESULT_ROLLBACK_RECOVERED);
	assert(chan.root_result == NINI_CHANNEL_RESULT_RECOVERY_TIMEOUT);
	/* 两端最终 stored/物理一致 */
	assert(chan.active.encoded_target == f_stored);
	assert(chan.active.resolved_target == f_target);
	return 0;
}

int main(void)
{
	static const uint8_t stores[] = {0xFF, 84, 128, 52};
	for (unsigned i = 0; i < sizeof(stores) / sizeof(stores[0]); i++) {
		if (check_forward_and_rollback(stores[i], NINI_CHANNEL_SET) != 0) {
			return 1;
		}
		if (check_forward_and_rollback(stores[i], NINI_CHANNEL_CLEAR) != 0) {
			return 1;
		}
	}
	printf("nini_follow_cross: all tests passed\n");
	return 0;
}
