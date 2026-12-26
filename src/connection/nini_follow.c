#include "nini_follow.h"

static bool nini_follow_elapsed(int64_t now, int64_t since, int64_t duration)
{
	return now >= since && now - since >= duration;
}

void nini_follow_queue_init_locked(struct nini_follow_queue *q)
{
	*q = (struct nini_follow_queue){0};
}

uint32_t nini_follow_queue_invalidate_locked(struct nini_follow_queue *q)
{
	q->epoch++;
	q->head = 0;
	q->count = 0;
	q->overflow = false;
	return q->epoch;
}

bool nini_follow_queue_push_locked(struct nini_follow_queue *q, uint8_t kind,
				   uint8_t target, uint8_t stored, uint8_t channel,
				   int64_t at_ms)
{
	if (q->count >= NINI_FOLLOW_EVENT_DEPTH) {
		q->overflow = true;
		return false;
	}
	uint8_t tail = (uint8_t)((q->head + q->count) % NINI_FOLLOW_EVENT_DEPTH);
	q->events[tail] = (struct nini_follow_event){
		.at_ms = at_ms,
		.epoch = q->epoch,
		.kind = kind,
		.target = target,
		.stored = stored,
		.channel = channel,
	};
	q->count++;
	return true;
}

bool nini_follow_queue_pop_locked(struct nini_follow_queue *q,
				  struct nini_follow_event *event)
{
	if (q->count == 0) {
		return false;
	}
	*event = q->events[q->head];
	q->head = (uint8_t)((q->head + 1) % NINI_FOLLOW_EVENT_DEPTH);
	q->count--;
	return true;
}

void nini_follow_init(struct nini_follow *f, uint32_t epoch)
{
	*f = (struct nini_follow){.state = NINI_FOLLOW_IDLE, .epoch = epoch};
}

static void nini_follow_confirm(struct nini_follow *f)
{
	f->state = NINI_FOLLOW_CONFIRMED;
	f->persist_attempts = 0;
	f->persist_retry_ms = 0;
}

static void nini_follow_save_pending(struct nini_follow *f,
				     const struct nini_follow_event *event)
{
	/* 只保留最新目标；当前确认/持久化事务始终有自己的 target/stored。 */
	f->pending = *event;
	f->pending_valid = true;
}

static void nini_follow_promote_pending(struct nini_follow *f, int64_t now)
{
	struct nini_follow_event pending = f->pending;
	bool valid = f->pending_valid;
	uint32_t epoch = f->epoch;

	*f = (struct nini_follow){.state = NINI_FOLLOW_IDLE, .epoch = epoch};
	if (!valid || now < pending.at_ms || now - pending.at_ms > NINI_FOLLOW_ARMED_MS) {
		return;
	}
	f->state = NINI_FOLLOW_ARMED;
	f->target = pending.target;
	f->stored = pending.stored;
	f->old_channel = pending.channel;
	f->armed_ms = pending.at_ms;
	f->last_announce_ms = pending.at_ms;
}

static void nini_follow_armed_event(struct nini_follow *f,
				    const struct nini_follow_event *event)
{
	switch (event->kind) {
	case NINI_FOLLOW_EV_SET:
	case NINI_FOLLOW_EV_CLEAR:
		if (f->target != event->target || f->old_channel != event->channel) {
			f->armed_ms = event->at_ms;
		}
		f->target = event->target;
		f->stored = event->stored;
		f->old_channel = event->channel;
		f->last_announce_ms = event->at_ms;
		f->missed_pings = 0;
		break;
	case NINI_FOLLOW_EV_PONG:
		if (event->channel != f->old_channel) {
			break;
		}
		f->missed_pings = 0;
		/* receiver 通告目标就是当前信道：不做 RF，只在通告结束后的
		 * 非通告 PONG 上完成 SET/CLEAR 各自的持久化语义。 */
		if (f->target == f->old_channel
		    && nini_follow_elapsed(event->at_ms, f->armed_ms, NINI_FOLLOW_COMMIT_MS)
		    && nini_follow_elapsed(event->at_ms, f->last_announce_ms,
					   NINI_FOLLOW_QUIET_MS)) {
			nini_follow_confirm(f);
		}
		break;
	case NINI_FOLLOW_EV_PING_MISS:
		if (event->channel == f->old_channel && event->at_ms >= f->armed_ms
		    && f->missed_pings < UINT32_MAX) {
			f->missed_pings++;
		}
		break;
	default:
		break;
	}
}

void nini_follow_handle_event(struct nini_follow *f,
			      const struct nini_follow_event *event)
{
	if (event->epoch != f->epoch) {
		return;
	}
	if ((event->kind == NINI_FOLLOW_EV_SET || event->kind == NINI_FOLLOW_EV_CLEAR)
	    && event->target > 100) {
		return;
	}
	if (f->state == NINI_FOLLOW_RETUNING) {
		/* 事件发生在设频前。退回 ARMED，让调用方重新做完整判定；
		 * 若只是又一个 MISS 且条件仍成立，下一轮可重新进入 RETUNING。 */
		f->state = NINI_FOLLOW_ARMED;
	}

	switch (f->state) {
	case NINI_FOLLOW_IDLE:
		if (event->kind == NINI_FOLLOW_EV_SET || event->kind == NINI_FOLLOW_EV_CLEAR) {
			f->state = NINI_FOLLOW_ARMED;
			f->armed_ms = event->at_ms;
			f->target = event->target;
			f->stored = event->stored;
			f->old_channel = event->channel;
			f->last_announce_ms = event->at_ms;
			f->missed_pings = 0;
		}
		break;
	case NINI_FOLLOW_ARMED:
		nini_follow_armed_event(f, event);
		break;
	case NINI_FOLLOW_PROBING: {
		bool proof = event->kind != NINI_FOLLOW_EV_PING_MISS
			&& event->channel == f->target && event->at_ms >= f->switched_ms
			&& event->at_ms - f->switched_ms <= NINI_FOLLOW_PROBE_MS;
		if (!proof) {
			break;
		}
		nini_follow_confirm(f);
		if (event->kind == NINI_FOLLOW_EV_SET || event->kind == NINI_FOLLOW_EV_CLEAR) {
			if (event->target == f->target) {
				f->stored = event->stored;
				f->last_announce_ms = event->at_ms;
			} else {
				nini_follow_save_pending(f, event);
			}
		}
		break;
	}
	case NINI_FOLLOW_CONFIRMED:
		if ((event->kind == NINI_FOLLOW_EV_SET || event->kind == NINI_FOLLOW_EV_CLEAR)
		    && event->channel == f->target) {
			if (event->target == f->target) {
				f->stored = event->stored;
			} else {
				nini_follow_save_pending(f, event);
			}
		}
		break;
	default:
		break;
	}
}

enum nini_follow_action nini_follow_next_action(struct nini_follow *f, int64_t now,
						uint8_t current_channel, bool blocked,
						uint8_t *action_channel)
{
	switch (f->state) {
	case NINI_FOLLOW_ARMED:
		if (now >= f->armed_ms && now - f->armed_ms > NINI_FOLLOW_ARMED_MS) {
			(void)nini_follow_reset(f, f->epoch);
			return NINI_FOLLOW_ACTION_NONE;
		}
		if (blocked || f->target == f->old_channel
		    || f->missed_pings < NINI_FOLLOW_MISSED_PINGS
		    || !nini_follow_elapsed(now, f->last_announce_ms, NINI_FOLLOW_QUIET_MS)
		    || !nini_follow_elapsed(now, f->armed_ms, NINI_FOLLOW_COMMIT_MS)) {
			return NINI_FOLLOW_ACTION_NONE;
		}
		f->state = NINI_FOLLOW_RETUNING;
		*action_channel = f->target;
		return NINI_FOLLOW_ACTION_RETUNE;
	case NINI_FOLLOW_PROBING:
		if (current_channel != f->target) {
			(void)nini_follow_reset(f, f->epoch);
			return NINI_FOLLOW_ACTION_NONE;
		}
		if (now >= f->switched_ms && now - f->switched_ms > NINI_FOLLOW_PROBE_MS) {
			*action_channel = f->old_channel;
			(void)nini_follow_reset(f, f->epoch);
			return NINI_FOLLOW_ACTION_FALLBACK;
		}
		return NINI_FOLLOW_ACTION_NONE;
	case NINI_FOLLOW_CONFIRMED:
		if (current_channel != f->target) {
			(void)nini_follow_reset(f, f->epoch);
			return NINI_FOLLOW_ACTION_NONE;
		}
		if (f->persist_attempts == 0 || now >= f->persist_retry_ms) {
			*action_channel = f->target;
			return NINI_FOLLOW_ACTION_PERSIST;
		}
		return NINI_FOLLOW_ACTION_NONE;
	default:
		return NINI_FOLLOW_ACTION_NONE;
	}
}

bool nini_follow_retune_done(struct nini_follow *f, bool success,
			     uint8_t actual_channel, int64_t now)
{
	if (f->state != NINI_FOLLOW_RETUNING) {
		return false;
	}
	if (!success || actual_channel != f->target) {
		f->state = NINI_FOLLOW_ARMED;
		return false;
	}
	f->state = NINI_FOLLOW_PROBING;
	f->switched_ms = now;
	f->missed_pings = 0;
	return true;
}

enum nini_follow_persist_result nini_follow_persist_done(struct nini_follow *f,
							 bool success, int64_t now)
{
	if (f->state != NINI_FOLLOW_CONFIRMED) {
		return NINI_FOLLOW_PERSIST_INVALID;
	}
	if (f->persist_attempts < UINT8_MAX) {
		f->persist_attempts++;
	}
	if (success) {
		nini_follow_promote_pending(f, now);
		return NINI_FOLLOW_PERSIST_SUCCESS;
	}
	if (f->persist_attempts < NINI_FOLLOW_PERSIST_ATTEMPTS) {
		f->persist_retry_ms = now + (f->persist_attempts == 1
			? NINI_FOLLOW_RETRY_1_MS : NINI_FOLLOW_RETRY_2_MS);
		return NINI_FOLLOW_PERSIST_RETRY;
	}
	nini_follow_promote_pending(f, now);
	return NINI_FOLLOW_PERSIST_FAILED;
}

enum nini_follow_state nini_follow_reset(struct nini_follow *f, uint32_t epoch)
{
	enum nini_follow_state previous = f->state;
	*f = (struct nini_follow){.state = NINI_FOLLOW_IDLE, .epoch = epoch};
	return previous;
}
