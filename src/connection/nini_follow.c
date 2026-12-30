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

void nini_follow_disarm(struct nini_follow *f)
{
	uint32_t epoch = f->epoch;

	*f = (struct nini_follow){.state = NINI_FOLLOW_IDLE, .epoch = epoch};
}

void nini_follow_reepoch(struct nini_follow *f, uint32_t epoch)
{
	f->epoch = epoch;
}

bool nini_follow_want_fast_probe(const struct nini_follow *f, int64_t now)
{
	return f->state == NINI_FOLLOW_ARMED && f->target != f->old_channel
		&& nini_follow_elapsed(now, f->armed_ms, NINI_FOLLOW_FAST_PROBE_START_MS);
}

static void nini_follow_save_pending(struct nini_follow *f,
				     const struct nini_follow_event *event)
{
	/* 只保留最新目标；当前确认/持久化事务始终有自己的 target/stored。 */
	f->pending = *event;
	f->pending_valid = true;
}

static void nini_follow_enter_confirmed(struct nini_follow *f, int64_t at_ms)
{
	f->state = NINI_FOLLOW_CONFIRMED;
	f->missed_pings = 0;
	f->normal_streak = 0;
	f->persist_attempts = 0;
	f->persist_retry_ms = 0;
	f->persist_saved = false;
	f->persist_failed = false;
	f->confirmed_ms = at_ms >= f->switched_ms ? at_ms : f->switched_ms;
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
		f->normal_streak = 0;
		f->pending_valid = false;
		break;
	case NINI_FOLLOW_EV_NORMAL:
		if (event->channel != f->old_channel) {
			break;
		}
		f->missed_pings = 0;
		if (!f->manual && f->normal_streak < UINT8_MAX) {
			f->normal_streak++;
		}
		break;
	case NINI_FOLLOW_EV_PONG:
		if (event->channel == f->old_channel) {
			f->missed_pings = 0;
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
		/* SET/CLEAR 是 receiver 仍在旧信道通告的真实反证：退回 ARMED
		 * 重新判定；MISS 支持切换不打断；普通 PONG 不打断。 */
		if (event->kind == NINI_FOLLOW_EV_SET
		    || event->kind == NINI_FOLLOW_EV_CLEAR) {
			f->state = NINI_FOLLOW_ARMED;
			nini_follow_armed_event(f, event);
		} else if (event->kind == NINI_FOLLOW_EV_PING_MISS
			   && event->channel == f->old_channel
			   && event->at_ms >= f->armed_ms
			   && f->missed_pings < UINT32_MAX) {
			f->missed_pings++;
		}
		return;
	}

	switch (f->state) {
	case NINI_FOLLOW_IDLE:
		if (event->kind == NINI_FOLLOW_EV_SET
		    || event->kind == NINI_FOLLOW_EV_CLEAR) {
			f->state = NINI_FOLLOW_ARMED;
			f->armed_ms = event->at_ms;
			f->target = event->target;
			f->stored = event->stored;
			f->old_channel = event->channel;
			f->last_announce_ms = event->at_ms;
			f->missed_pings = 0;
			f->normal_streak = 0;
			f->manual = false;
			f->persist_nvs = true;
			f->persist_saved = false;
			f->persist_failed = false;
			f->rf_moved = false;
			f->pending_valid = false;
			f->persist_attempts = 0;
			f->persist_retry_ms = 0;
			f->retune_retry_ms = 0;
			f->switched_ms = 0;
			f->confirmed_ms = 0;
		}
		break;
	case NINI_FOLLOW_ARMED:
		nini_follow_armed_event(f, event);
		break;
	case NINI_FOLLOW_PROBING: {
		int64_t budget = f->manual ? NINI_FOLLOW_MANUAL_PROBE_MS
					   : NINI_FOLLOW_PROBE_MS;
		bool proof = event->kind != NINI_FOLLOW_EV_PING_MISS
			&& event->channel == f->target
			&& event->at_ms >= f->switched_ms
			&& event->at_ms - f->switched_ms <= budget;
		if (!proof) {
			break;
		}
		nini_follow_enter_confirmed(f, event->at_ms);
		if (event->kind == NINI_FOLLOW_EV_SET
		    || event->kind == NINI_FOLLOW_EV_CLEAR) {
			if (event->target == f->target) {
				f->stored = event->stored;
				f->last_announce_ms = event->at_ms;
				f->pending_valid = false;
			} else {
				nini_follow_save_pending(f, event);
			}
		}
		break;
	}
	case NINI_FOLLOW_CONFIRMED:
		if ((event->kind == NINI_FOLLOW_EV_SET
		     || event->kind == NINI_FOLLOW_EV_CLEAR)
		    && event->channel == f->target) {
			if (event->target == f->target) {
				if (!f->persist_saved) {
					f->stored = event->stored;
				}
				f->last_announce_ms = event->at_ms;
				f->pending_valid = false;
			} else {
				nini_follow_save_pending(f, event);
			}
		}
		break;
	default:
		break;
	}
}

static void nini_follow_confirm_same_channel(struct nini_follow *f, int64_t now)
{
	/* 同信道目标：不搬 RF，通告静默后直接进入持久化语义。 */
	f->switched_ms = now;
	nini_follow_enter_confirmed(f, now);
}

enum nini_follow_action nini_follow_next_action(struct nini_follow *f, int64_t now,
						uint8_t current_channel, bool blocked,
						bool link_ready,
						uint8_t *action_channel)
{
	switch (f->state) {
	case NINI_FOLLOW_ARMED:
		if (now > f->armed_ms && now - f->armed_ms > NINI_FOLLOW_ARMED_MS) {
			*action_channel = f->old_channel;
			return NINI_FOLLOW_ACTION_DISARM;
		}
		if (f->target != f->old_channel
		    && f->normal_streak >= NINI_FOLLOW_NORMAL_DISARM_COUNT) {
			*action_channel = f->old_channel;
			return NINI_FOLLOW_ACTION_DISARM;
		}
		if (blocked) {
			return NINI_FOLLOW_ACTION_NONE;
		}
		if (f->target == f->old_channel) {
			if (nini_follow_elapsed(now, f->last_announce_ms,
						NINI_FOLLOW_QUIET_MS)
			    && nini_follow_elapsed(now, f->armed_ms,
						   NINI_FOLLOW_COMMIT_MS)) {
				nini_follow_confirm_same_channel(f, now);
			}
			return NINI_FOLLOW_ACTION_NONE;
		}
		if (f->missed_pings < NINI_FOLLOW_MISSED_PINGS
		    || !nini_follow_elapsed(now, f->last_announce_ms,
					    NINI_FOLLOW_QUIET_MS)
		    || !nini_follow_elapsed(now, f->armed_ms,
					    NINI_FOLLOW_COMMIT_MS)
		    || now < f->retune_retry_ms) {
			return NINI_FOLLOW_ACTION_NONE;
		}
		f->state = NINI_FOLLOW_RETUNING;
		*action_channel = f->target;
		return NINI_FOLLOW_ACTION_RETUNE;
	case NINI_FOLLOW_PROBING: {
		int64_t budget = f->manual ? NINI_FOLLOW_MANUAL_PROBE_MS
					   : NINI_FOLLOW_PROBE_MS;
		if (f->manual && nini_follow_elapsed(now, f->armed_ms,
						     NINI_FOLLOW_MANUAL_TOTAL_MS)) {
			*action_channel = f->old_channel;
			return NINI_FOLLOW_ACTION_FALLBACK;
		}
		if (current_channel != f->target) {
			*action_channel = current_channel;
			return NINI_FOLLOW_ACTION_DISARM;
		}
		if (now >= f->switched_ms && now - f->switched_ms > budget) {
			*action_channel = f->old_channel;
			return NINI_FOLLOW_ACTION_FALLBACK;
		}
		return NINI_FOLLOW_ACTION_NONE;
	}
	case NINI_FOLLOW_CONFIRMED:
		if (!link_ready) {
			if (f->manual && nini_follow_elapsed(now, f->armed_ms,
							     NINI_FOLLOW_MANUAL_TOTAL_MS)) {
				return NINI_FOLLOW_ACTION_FINISH_LINK_TIMEOUT;
			}
			if (now >= f->confirmed_ms
			    && now - f->confirmed_ms >= NINI_FOLLOW_LINK_READY_MS) {
				return NINI_FOLLOW_ACTION_FINISH_LINK_TIMEOUT;
			}
			return NINI_FOLLOW_ACTION_NONE;
		}
		if (!f->persist_nvs) {
			return NINI_FOLLOW_ACTION_FINISH_RAM;
		}
		if (!f->persist_saved && !f->persist_failed) {
			if (f->persist_attempts == 0 || now >= f->persist_retry_ms) {
				*action_channel = f->target;
				return NINI_FOLLOW_ACTION_PERSIST;
			}
			return NINI_FOLLOW_ACTION_NONE;
		}
		return f->persist_saved
			? NINI_FOLLOW_ACTION_FINISH_SAVED
			: NINI_FOLLOW_ACTION_FINISH_UNSAVED;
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
		f->retune_retry_ms = now + NINI_FOLLOW_RETUNE_RETRY_MS;
		return false;
	}
	f->state = NINI_FOLLOW_PROBING;
	f->switched_ms = now;
	f->missed_pings = 0;
	f->normal_streak = 0;
	f->rf_moved = (f->target != f->old_channel);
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
		f->persist_saved = true;
		f->persist_failed = false;
		return NINI_FOLLOW_PERSIST_SUCCESS;
	}
	if (f->persist_attempts < NINI_FOLLOW_PERSIST_ATTEMPTS) {
		f->persist_retry_ms = now + (f->persist_attempts == 1
			? NINI_FOLLOW_RETRY_1_MS : NINI_FOLLOW_RETRY_2_MS);
		return NINI_FOLLOW_PERSIST_RETRY;
	}
	f->persist_failed = true;
	return NINI_FOLLOW_PERSIST_FAILED;
}

void nini_follow_begin_manual(struct nini_follow *f, uint8_t target, uint8_t stored,
			      uint8_t old_channel, bool persist_nvs, int64_t now)
{
	uint32_t epoch = f->epoch;

	*f = (struct nini_follow){
		.state = NINI_FOLLOW_PROBING,
		.epoch = epoch,
		.target = target,
		.stored = stored,
		.old_channel = old_channel,
		.switched_ms = now,
		.armed_ms = now,
		.manual = true,
		.persist_nvs = persist_nvs,
		.rf_moved = target != old_channel,
	};
}

void nini_follow_complete(struct nini_follow *f, int64_t now, bool allow_promote)
{
	if (allow_promote && f->pending_valid
	    && now >= f->pending.at_ms
	    && now - f->pending.at_ms <= NINI_FOLLOW_ARMED_MS) {
		struct nini_follow_event pending = f->pending;
		uint32_t epoch = f->epoch;

		*f = (struct nini_follow){
			.state = NINI_FOLLOW_ARMED,
			.epoch = epoch,
			.target = pending.target,
			.stored = pending.stored,
			.old_channel = pending.channel,
			/* 晋升时刻重新给 ARMED 预算，不以旧通告时刻提前过期。 */
			.armed_ms = now,
			.last_announce_ms = pending.at_ms,
			.persist_nvs = true,
		};
		return;
	}
	nini_follow_disarm(f);
}

enum nini_follow_state nini_follow_reset(struct nini_follow *f, uint32_t epoch)
{
	enum nini_follow_state previous = f->state;

	*f = (struct nini_follow){.state = NINI_FOLLOW_IDLE, .epoch = epoch};
	return previous;
}
