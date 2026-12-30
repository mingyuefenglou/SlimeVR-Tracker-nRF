#!/usr/bin/env python3
"""Extract tracker follow/poll glue + connection_service_ping and run fixture tests."""
from pathlib import Path
import os
import re
import shlex
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]  # Tracker/app
sys.path.insert(0, str(ROOT / "tests/host/harness/python"))
from c_extract import extract_block  # noqa: E402


def function(source, name):
    pattern = r'^[\w \t*]+\b' + re.escape(name) + r'\s*\([^;{}]*\)\s*\{'
    matches = list(re.finditer(pattern, source, re.MULTILINE))
    if len(matches) != 1:
        raise ValueError(f'Expected one production function {name}, found {len(matches)}')
    return extract_block(source, pattern)


ESB_FUNCTIONS = (
    'nini_follow_event_push_at',
    'nini_follow_hard_blocked',
    'nini_follow_external_rf',
    'nini_follow_drain',
    'nini_follow_led_begin_session',
    'nini_follow_led_terminal',
    'nini_follow_led_abort_no_led',
    'nini_follow_manual_finish_locked',
    'nini_follow_send_ping_now',
    'nini_follow_abort_locked',
    'nini_follow_fallback_locked',
    'nini_follow_persist_step',
    'nini_follow_try_claim_manual_locked',
    'nini_follow_poll',
    'esb_ping_timeout',
    'esb_queue_ping',
    'esb_prepare_ping',
    'esb_channel_search_poll',
    'nini_follow_radio_retune_locked',
    'nini_follow_persist',
    'esb_ping_is_pending',
)

CONNECTION_FUNCTIONS = (
    'connection_service_ping',
    'connection_note_external_ping_sent',
)

PRELUDE = r'''
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "nini_follow.h"

#define CONFIG_NINI_CHANNEL_FOLLOW 1
#define IS_ENABLED(x) 0
#define ARG_UNUSED(x) (void)(x)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define BIT(n) (1u << (n))
#define ESB_PING_TYPE 0xF0
#define ESB_PING_LEN 13
#define ESB_PING_FLAG_CHANNEL_CONFIRM 0x80
#define ESB_PONG_FLAG_NORMAL 0x00
#define ESB_PONG_FLAG_SET_CHANNEL 0x0A
#define ESB_PONG_FLAG_CLEAR_CHANNEL 0x0B
#define ESB_PING_FLAG_WOM_RESULT 0x29
#define ESB_PING_FLAG_WOM_ERROR 0x2A
#define ESB_RF_CHANNEL_DEFAULT 0xFF
#define RADIO_RF_CHANNEL 84
#define RF_CHANNEL_ID 0
#define PAIRED_ID 1
#define TX_ERROR_THRESHOLD 300
#define PING_HISTORY_SIZE 10
#define PING_QUEUE_RETRY_MS 50
#define LINK_PRESENCE_TIMEOUT_MS 2000
#define LINK_RELAYED_TIMEOUT_MS 4000
#define SYS_STATUS_CONNECTION_ERROR 0
#define K_FOREVER 0
#define PING_INTERVAL_MS 997

static inline uint8_t esb_rf_channel_encode(uint8_t channel)
{
	return channel == 0 ? 128 : channel;
}
static inline uint8_t esb_rf_channel_decode(uint8_t stored)
{
	if (stored == 128) { return 0; }
	if (stored == ESB_RF_CHANNEL_DEFAULT || stored == 0 || stored > 100) {
		return ESB_RF_CHANNEL_DEFAULT;
	}
	return stored;
}
static void order_push(char c);

typedef int atomic_t;
typedef int atomic_val_t;
static uint8_t tracker_id;
static atomic_t ota_rx_head, ota_rx_tail;
static inline atomic_val_t atomic_get(const atomic_t *p) { return *p; }
static inline void atomic_set(atomic_t *p, atomic_val_t v) { *p = v; }
static inline bool atomic_cas(atomic_t *p, atomic_val_t o, atomic_val_t n)
{
	if (*p != o) { return false; }
	*p = n;
	return true;
}
static inline void atomic_inc(atomic_t *p) { ++*p; }

struct k_mutex { int x; };
struct k_sem { int x; };
static struct k_mutex esb_radio_lock;
static struct k_sem nini_manual_done_sem;
static int radio_lock_depth;
static int irq_depth;
static inline void k_mutex_lock(struct k_mutex *m, int t)
{
	(void)t;
	assert(m == &esb_radio_lock);
	radio_lock_depth++;
}
static inline void k_mutex_unlock(struct k_mutex *m)
{
	assert(m == &esb_radio_lock);
	assert(radio_lock_depth > 0);
	radio_lock_depth--;
}
static inline void k_sem_give(struct k_sem *s) { (void)s; }
static inline int irq_lock(void) { return irq_depth++; }
static inline void irq_unlock(int key) { assert(irq_depth == key + 1); irq_depth = key; }

/* ---- logging capture ---- */
static char log_text[32768];
static size_t log_len;
static void append_log(const char *fmt, va_list ap)
{
	if (log_len + 1 < sizeof(log_text)) {
		int n = vsnprintf(log_text + log_len, sizeof(log_text) - log_len, fmt, ap);
		if (n > 0) {
			size_t add = (size_t)n;
			if (log_len + add >= sizeof(log_text)) {
				add = sizeof(log_text) - log_len - 1;
			}
			log_len += add;
			log_text[log_len++] = '\n';
			log_text[log_len] = 0;
		}
	}
}
static void fixture_log(int level, const char *fmt, ...)
{
	(void)level;
	va_list ap;
	va_start(ap, fmt);
	append_log(fmt, ap);
	va_end(ap);
}
#define LOG_INF(...) fixture_log(0, __VA_ARGS__)
#define LOG_WRN(...) fixture_log(1, __VA_ARGS__)
#define LOG_ERR(...) fixture_log(2, __VA_ARGS__)
#define LOG_DBG(...) fixture_log(3, __VA_ARGS__)
#define printk(...) fixture_log(9, __VA_ARGS__)

/* ---- time / atomic / platform stubs ---- */
static int64_t fixture_now = 1000;
static int64_t k_uptime_get(void) { return fixture_now; }
static uint32_t k_uptime_get_32(void) { return (uint32_t)fixture_now; }
static uint64_t k_uptime_ticks(void) { return (uint64_t)fixture_now * 32u; }
static uint32_t net_ticks_from_kernel64(uint64_t t) { return (uint32_t)t; }
static int64_t k_ticks_to_ms_floor64(uint64_t t) { return (int64_t)(t / 32u); }
static uint32_t k_cycle_get_32(void) { return 0; }

/* ---- ESB state fixtures ---- */
static bool esb_initialized = true;
static bool radio_user_disabled;
static int esb_conn_state = 1;
#define ESB_ST_PAIRING 0
#define ESB_ST_PAIRED 1
#define ESB_ST_RECOVERING 2
static bool pair_provisional;
static int64_t pair_confirm_deadline;
static void esb_deinitialize(void) {}
static bool pairing_search_active;
static uint8_t paired_addr[8];
static uint64_t paired_addr_stub;
static uint32_t radio_session_generation;
static uint8_t radio_channel = 84;
static bool channel_search;
static bool channel_wait_normal;
static atomic_t channel_found;
static atomic_t channel_heard;
static atomic_t channel_redirect_pending;
static uint8_t channel_redirect;
static bool channel_confirmed = true;
static bool channel_legacy_peer;
static bool channel_confirm_capable;
static bool ping_channel_confirm_sent;
static uint8_t received_remote_command = ESB_PONG_FLAG_NORMAL;
static uint8_t acked_remote_command = ESB_PONG_FLAG_NORMAL;
static uint32_t received_channel_value;
static uint32_t executing_channel_value;
static int64_t remote_command_receive_time;
static bool remote_command_rejected;
static uint32_t remote_command_generation;
static bool ping_pending;
static int64_t ping_send_time;
static uint32_t ping_ctr_sent;
static uint8_t ping_counter;
static uint32_t ping_success_streak;
static uint32_t ping_failures;
static int64_t own_pong_time;
static int64_t connection_error_start_time;
static bool shutdown_requested;
static bool layout_stale;
static uint8_t search_home;
static uint8_t search_index;
static uint32_t search_step;
static int64_t search_deadline;
static int64_t search_probe_at;
static bool ping_follow_probe;
static bool next_ping_is_follow_probe;
static int64_t nini_follow_next_ping_ms;
static bool nini_fast_probe_logged;
static int64_t nini_last_retune_done_ms;
static int64_t nini_retune_old_pong_ms;
static bool nini_link_ready_log_pending;
static bool nini_persist_inflight;
static struct led_token nini_follow_led_token;
static bool nini_follow_led_open;
static atomic_t nini_manual_slot_state;
static struct {
	uint8_t target;
	uint8_t stored;
	bool persist_nvs;
	int result_err;
	bool result_saved;
	int64_t first_ms;
	int64_t retune_next_ms;
	int retune_last_err;
} nini_manual_box;
static bool nini_manual_running;
static struct nini_follow nini_follow;
static struct nini_follow_queue nini_follow_queue;
static volatile uint32_t nini_announce_seq;
static uint32_t ping_sched_attempts_rate_max;

struct ping_history_entry {
	uint8_t counter;
	uint32_t ping_ticks;
	uint32_t ping_ticks_kernel;
	bool valid;
};
static struct ping_history_entry ping_history[PING_HISTORY_SIZE];
static uint8_t ping_history_idx;
static struct { uint8_t sent_flag; uint16_t sent_token; } wom_command;

struct link_inputs { uint32_t heard_age_ms; uint32_t relayed_age_ms; };
struct esb_payload { uint8_t data[64]; uint8_t length; uint8_t pipe; uint8_t noack; };
struct esb_network_clock { uint32_t receiver_ticks; uint64_t local_kernel_ticks; int64_t sync_age_ms; };

struct led_token { int x; };
enum led_owner { LED_OWNER_RADIO = 0 };
enum led_semantic {
	LED_NONE = 0, LED_SUCCESS = 1, LED_FAILED = 2, LED_PARTIAL = 3,
	LED_APPLIED_NOT_SAVED = 4,
};
enum led_admission { LED_ADMITTED = 0, LED_DUPLICATE, LED_STALE, LED_INVALID, LED_SHUTDOWN, LED_CONFLICT };

static int led_begin_calls;
static int led_result_calls;
static int led_success_calls;
static int led_failed_calls;
static int led_partial_calls;
static int led_applied_not_saved_calls;
static struct led_token pair_feedback;
static uint32_t led_next_id = 1;

static struct led_token led_begin(enum led_owner owner, uint32_t request_id)
{
	(void)owner;
	(void)request_id;
	led_begin_calls++;
	return (struct led_token){.x = ++led_next_id};
}
static enum led_admission led_result(struct led_token token, uint32_t event_id,
				     enum led_semantic semantic)
{
	(void)token;
	(void)event_id;
	led_result_calls++;
	if (semantic == LED_SUCCESS) {
		led_success_calls++;
		order_push('L');
	}
	if (semantic == LED_FAILED) { led_failed_calls++; }
	if (semantic == LED_PARTIAL) { led_partial_calls++; }
	if (semantic == LED_APPLIED_NOT_SAVED) { led_applied_not_saved_calls++; }
	return LED_ADMITTED;
}
static uint32_t led_request_id(void) { return led_next_id++; }
static uint32_t led_event_id(void) { return led_next_id++; }

/* ---- NVS / retained ---- */
struct retained_state { uint8_t rf_channel; uint8_t paired_addr[8]; };
static struct retained_state retained_storage = { .rf_channel = 0xFF };
static struct retained_state *retained = &retained_storage;
static int sys_write_calls;
static int sys_write_fail_remaining;
static uint8_t last_saved_stored;
static char order_log[512];
static size_t order_len;
static void order_push(char c)
{
	if (order_len + 1 < sizeof(order_log)) {
		order_log[order_len++] = c;
		order_log[order_len] = 0;
	}
}
static int sys_write(int id, const void *key, const void *value, size_t len)
{
	(void)id;
	(void)key;
	(void)len;
	assert(radio_lock_depth == 0);
	sys_write_calls++;
	order_push('W');
	if (sys_write_fail_remaining > 0) {
		sys_write_fail_remaining--;
		return -EIO;
	}
	last_saved_stored = *(const uint8_t *)value;
	retained_storage.rf_channel = last_saved_stored;
	return 0;
}

/* ---- radio / lifecycle stubs ---- */
static int rf_set_calls;
static uint8_t fixture_rf_channel = 84;
static bool fixture_idle = true;
static void (*quiesce_hook)(void);
static int presence_reset_calls;
static int clear_sync_calls;
static int flush_calls;
static int resync_requests;

static int esb_set_rf_channel(uint32_t channel)
{
	assert(irq_depth > 0);
	rf_set_calls++;
	fixture_rf_channel = (uint8_t)channel;
	return 0;
}
static bool esb_is_idle(void) { return fixture_idle; }
static int esb_raw_rx_quiesce(void)
{
	if (quiesce_hook) {
		quiesce_hook();
	}
	return 0;
}
static void esb_raw_rx_resume(void) {}
static void drop_failed_tx_payload_if_pending(void) {}
static int esb_flush_tx(void) { flush_calls++; return 0; }
static int esb_flush_rx(void) { flush_calls++; return 0; }
static void esb_clear_time_sync_state(void) { clear_sync_calls++; }
static void esb_presence_reset(void) { presence_reset_calls++; }
static bool esb_ota_is_active(void) { return false; }
static bool connection_get_ota_suppressed(void) { return false; }
static bool connection_get_data_collection(void) { return false; }
static bool connection_get_data_collection_batch(void) { return false; }
static bool tdma_profile_get(void) { return false; }
static void set_status(int s, bool v) { (void)s; (void)v; }
enum link_state { LINK_LOST = 0, LINK_OK = 1 };
static enum link_state link_classify(const struct link_inputs *in)
{
	(void)in;
	return LINK_OK;
}
static uint32_t fixture_link_heard_age;
static uint32_t fixture_link_relayed_age;
static struct link_inputs esb_link_inputs_locked(uint32_t now)
{
	(void)now;
	return (struct link_inputs){
		.heard_age_ms = fixture_link_heard_age,
		.relayed_age_ms = fixture_link_relayed_age,
	};
}
static uint8_t channel_candidate_count(uint8_t home) { (void)home; return 51; }
static uint8_t channel_candidate(uint8_t home, unsigned index)
{
	return index == 0 ? home : 0;
}
static bool link_search_step_is_home(uint32_t step) { return step == 6; }
static uint8_t link_search_step_candidate(uint32_t step, uint8_t count)
{
	(void)step;
	return count > 1 ? 1 : 0;
}

/* ---- PING stubs ---- */
static struct esb_payload fixture_last_payload;
static int write_ping_calls;
static int write_ping_depth;
static uint8_t last_ping_data[ESB_PING_LEN];
static bool write_ping_fail;

static void esb_prepare_ping(uint8_t *data);
static int esb_queue_ping(const struct esb_payload *payload);

static int esb_write_ping(uint8_t *data, bool force_resync)
{
	(void)force_resync;
	write_ping_depth = radio_lock_depth;
	write_ping_calls++;
	if (write_ping_fail) {
		return -EBUSY;
	}
	esb_prepare_ping(data);
	struct esb_payload payload = {0};
	payload.length = ESB_PING_LEN;
	memcpy(payload.data, data, ESB_PING_LEN);
	fixture_last_payload = payload;
	memcpy(last_ping_data, data, ESB_PING_LEN);
	int err = esb_queue_ping(&payload);
	order_push('P');
	return err;
}
static int esb_write_payload(const struct esb_payload *p)
{
	(void)p;
	return 0;
}
static uint8_t esb_get_ping_ack_flag(void)
{
	if (!channel_confirmed && !channel_legacy_peer) {
		return ESB_PING_FLAG_CHANNEL_CONFIRM;
	}
	return ESB_PONG_FLAG_NORMAL;
}
static void esb_get_ping_request_data(uint8_t out[4])
{
	memset(out, 0, 4);
}
static bool esb_get_network_clock(struct esb_network_clock *clock)
{
	(void)clock;
	return false;
}
static void esb_wom_prepare_ping(uint8_t *data) { (void)data; }
static uint8_t crc8_ccitt(uint8_t crc, const uint8_t *p, size_t n)
{
	while (n--) {
		crc ^= *p++;
		for (unsigned i = 0; i < 8; ++i) {
			crc = (uint8_t)((crc << 1) ^ ((crc & 0x80) ? 0x07 : 0));
		}
	}
	return crc;
}

static int get_ping_interval_ms(void) { return PING_INTERVAL_MS; }
static uint32_t ping_server_phase_delay_ms(uint32_t interval_ms)
{
	(void)interval_ms;
	return 0;
}
static bool tdma_ping_wake_delay_ms(uint32_t *delay_ms)
{
	(void)delay_ms;
	return false;
}
static void ping_build(uint8_t ping[ESB_PING_LEN])
{
	memset(ping, 0, ESB_PING_LEN);
	ping[0] = ESB_PING_TYPE;
	ping[1] = 0;
	ping[7] = esb_get_ping_ack_flag();
	esb_get_ping_request_data(&ping[8]);
}
static void ping_stats_attempt(uint32_t now) { (void)now; }
struct {
	atomic_t due, attempts, queue_ok, queue_fail, retry_deferred;
	atomic_t attempts_in_window, attempts_rate_max, window_started_ms;
} ping_sched_stats;
static atomic_t next_ping_deadline_ms;
static atomic_t ping_server_phase_aligned;
static uint32_t ping_aligned_interval_ms;
static atomic_t ping_resync_requested;
static void connection_signal_wake(void) {}
static void connection_request_ping_resync(void)
{
	resync_requests++;
	atomic_set(&ping_resync_requested, 1);
	atomic_set(&ping_server_phase_aligned, 0);
	ping_aligned_interval_ms = 0;
	atomic_set(&next_ping_deadline_ms, (atomic_val_t)(uint32_t)fixture_now);
}
static void connection_note_external_ping_sent(uint32_t interval_ms);
static uint32_t ping_next_periodic_deadline(uint32_t previous_deadline, uint32_t now,
					    uint32_t interval_ms)
{
	uint32_t next = previous_deadline + interval_ms;
	if ((int32_t)(next - now) <= 0) {
		next = now + interval_ms;
	}
	return next;
}
'''

TEMPLATE = r'''
/* Fixture tests appended after production extraction. */
void fixture_push_new_announce(void);
static int count_log(const char *needle)
{
	int count = 0;
	size_t nlen = strlen(needle);
	const char *p = log_text;
	while ((p = strstr(p, needle)) != NULL) {
		count++;
		p += nlen;
	}
	return count;
}

static void reset_fixture(void)
{
	fixture_now = 1000;
	log_len = 0;
	log_text[0] = 0;
	order_len = 0;
	order_log[0] = 0;
	radio_lock_depth = 0;
	irq_depth = 0;
	esb_initialized = true;
	radio_user_disabled = false;
	esb_conn_state = ESB_ST_PAIRED;
	pair_provisional = false;
	pairing_search_active = false;
	radio_channel = 84;
	fixture_rf_channel = 84;
	channel_search = false;
	channel_wait_normal = false;
	atomic_set(&channel_found, 0);
	atomic_set(&channel_heard, 0);
	atomic_set(&channel_redirect_pending, 0);
	channel_redirect = 0;
	channel_confirmed = true;
	channel_legacy_peer = false;
	channel_confirm_capable = false;
	ping_channel_confirm_sent = false;
	received_remote_command = ESB_PONG_FLAG_NORMAL;
	acked_remote_command = ESB_PONG_FLAG_NORMAL;
	received_channel_value = 0;
	executing_channel_value = 0;
	remote_command_receive_time = 0;
	remote_command_rejected = false;
	remote_command_generation = 0;
	ping_pending = false;
	ping_send_time = 0;
	ping_ctr_sent = 0;
	ping_counter = 0;
	ping_success_streak = 0;
	ping_failures = 0;
	fixture_link_heard_age = 0;
	fixture_link_relayed_age = 0;
	own_pong_time = fixture_now;
	connection_error_start_time = 0;
	shutdown_requested = false;
	layout_stale = false;
	ping_follow_probe = false;
	next_ping_is_follow_probe = false;
	nini_follow_next_ping_ms = 0;
	nini_fast_probe_logged = false;
	nini_last_retune_done_ms = 0;
	nini_retune_old_pong_ms = 0;
	nini_link_ready_log_pending = false;
	nini_persist_inflight = false;
	nini_follow_led_open = false;
	nini_manual_running = false;
	atomic_set(&nini_manual_slot_state, 0);
	memset(&nini_manual_box, 0, sizeof(nini_manual_box));
	memset(ping_history, 0, sizeof(ping_history));
	ping_history_idx = 0;
	memset(&wom_command, 0, sizeof(wom_command));
	nini_announce_seq = 0;
	atomic_set(&channel_found, 0);
	led_begin_calls = 0;
	led_result_calls = 0;
	led_success_calls = 0;
	led_failed_calls = 0;
	led_partial_calls = 0;
	led_applied_not_saved_calls = 0;
	retained_storage.rf_channel = 0xFF;
	sys_write_calls = 0;
	sys_write_fail_remaining = 0;
	last_saved_stored = 0;
	rf_set_calls = 0;
	fixture_idle = true;
	quiesce_hook = NULL;
	presence_reset_calls = 0;
	clear_sync_calls = 0;
	flush_calls = 0;
	resync_requests = 0;
	write_ping_calls = 0;
	write_ping_depth = 0;
	write_ping_fail = false;
	memset(&fixture_last_payload, 0, sizeof(fixture_last_payload));
	memset(last_ping_data, 0, sizeof(last_ping_data));
	memset(&ping_sched_stats, 0, sizeof(ping_sched_stats));
	atomic_set(&next_ping_deadline_ms, 0);
	atomic_set(&ping_server_phase_aligned, 0);
	ping_aligned_interval_ms = 0;
	atomic_set(&ping_resync_requested, 0);
	nini_follow_queue_init_locked(&nini_follow_queue);
	nini_follow_init(&nini_follow, nini_follow_queue.epoch);
}

static void push_event(uint8_t kind, uint8_t target, uint8_t stored, uint8_t channel,
		       int64_t at)
{
	nini_follow_event_push_at(kind, target, stored, channel, at);
}

static void sim_pong(uint8_t channel, uint8_t kind, uint8_t target, uint8_t stored,
		     int64_t at, bool normal_tuple)
{
	ping_pending = false;
	ping_follow_probe = false;
	if (kind == NINI_FOLLOW_EV_PONG) {
		channel_confirmed = true; /* CHANNEL_CONFIRM PONG */
	}
	if (normal_tuple) {
		atomic_set(&channel_found, 1);
	}
	push_event(kind, target, stored, channel, at);
}

static void hook_miss_during_quiesce(void)
{
	push_event(NINI_FOLLOW_EV_PING_MISS, 0, 0, radio_channel, fixture_now);
}

static void test_auto_cross_channel_closed_loop(void)
{
	reset_fixture();
	fixture_now = 1000;
	push_event(NINI_FOLLOW_EV_SET, 52, 52, 84, 1000);
	push_event(NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2500);
	push_event(NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2600);
	quiesce_hook = hook_miss_during_quiesce; /* 普通 MISS 不拦 retune */
	fixture_now = 2600;
	bool hold = esb_channel_search_poll(false);
	assert(hold);
	assert(nini_follow.state == NINI_FOLLOW_PROBING);
	assert(radio_channel == 52 && fixture_rf_channel == 52);
	assert(channel_wait_normal);
	assert(rf_set_calls == 1);
	assert(presence_reset_calls >= 1);
	assert(ping_pending && ping_follow_probe);
	assert(write_ping_calls == 1);
	assert(write_ping_depth == 0);
	assert(last_ping_data[7] == ESB_PING_FLAG_CHANNEL_CONFIRM);
	assert(nini_follow_next_ping_ms == 2600 + NINI_FOLLOW_PROOF_INTERVAL_MS);
	assert(count_log("nini: retune done") == 1);
	quiesce_hook = NULL;

	/* 在途 PING 未完成前绝不重发、不覆盖计数器 */
	for (int i = 1; i <= 5; i++) {
		fixture_now = 2600 + i * 5;
		(void)esb_channel_search_poll(false);
	}
	assert(write_ping_calls == 1);
	assert(ping_pending);

	/* 模拟 CHANNEL_CONFIRM PONG → CONFIRMED；仍 hold 等 NORMAL tuple 恢复数据 */
	fixture_now = 2650;
	sim_pong(52, NINI_FOLLOW_EV_PONG, 0, 0, 2650, false);
	hold = esb_channel_search_poll(false);
	assert(hold);
	assert(nini_follow.state == NINI_FOLLOW_CONFIRMED);
	assert(channel_wait_normal);
	assert(write_ping_calls == 2); /* proof PING 继续到 link_ready */
	assert(last_ping_data[7] == ESB_PONG_FLAG_NORMAL); /* confirmed 后 NORMAL 请求 tuple */

	/* 模拟 NORMAL PONG（合法 TDMA tuple 置 channel_found）→ found 块先清数据闸 */
	fixture_now = 2660;
	sim_pong(52, NINI_FOLLOW_EV_NORMAL, 0, 0, 2660, true);
	hold = esb_channel_search_poll(false);
	assert(!hold);
	assert(!channel_wait_normal);
	assert(atomic_get(&channel_found) == 0);
	assert(nini_follow.state == NINI_FOLLOW_CONFIRMED);
	assert(sys_write_calls == 0);
	assert(count_log("nini: link ready") == 1);

	/* 下一拍 link_ready：锁外 NVS 写（radio lock 深度 0）→ 一次 LED_SUCCESS */
	fixture_now = 2665;
	hold = esb_channel_search_poll(false);
	assert(!hold);
	assert(nini_follow.state == NINI_FOLLOW_IDLE);
	assert(sys_write_calls == 1 && last_saved_stored == 52);
	assert(retained_storage.rf_channel == 52);
	assert(led_begin_calls == 1 && led_result_calls == 1 && led_success_calls == 1);
	assert(led_partial_calls == 0 && led_failed_calls == 0);
	assert(strcmp(order_log, "PPWL") == 0); /* 写在前、灯在后 */
	assert(count_log("nini: follow saved") == 1);
	/* 再次 poll 不再重复写/闪灯 */
	fixture_now = 2700;
	(void)esb_channel_search_poll(false);
	assert(sys_write_calls == 1 && led_success_calls == 1);
}

static void test_probe_short_timeout_and_legacy_timeout(void)
{
	reset_fixture();
	ping_pending = true;
	ping_follow_probe = true;
	ping_send_time = 1000;
	fixture_now = 1110;
	esb_ping_timeout(1110);
	assert(ping_pending); /* 110ms 未严格超过不超时 */
	uint32_t failures_before = ping_failures;
	int state_before = esb_conn_state;
	int resync_before = resync_requests;
	fixture_now = 1111;
	esb_ping_timeout(1111);
	assert(!ping_pending && !ping_follow_probe);
	assert(ping_failures == failures_before && esb_conn_state == state_before);
	assert(resync_requests == resync_before + 1);
	struct nini_follow_event event;
	assert(nini_follow_queue_pop_locked(&nini_follow_queue, &event));
	assert(event.kind == NINI_FOLLOW_EV_PING_MISS && event.channel == radio_channel);

	/* 普通 PING 仍按 get_ping_interval_ms()-100 超时并累加 ping_failures */
	reset_fixture();
	fixture_link_heard_age = LINK_PRESENCE_TIMEOUT_MS + 1000;
	fixture_link_relayed_age = LINK_RELAYED_TIMEOUT_MS + 1000;
	ping_pending = true;
	ping_follow_probe = false;
	ping_send_time = 1000;
	fixture_now = 1897;
	esb_ping_timeout(1897);
	assert(ping_pending);
	resync_before = resync_requests;
	fixture_now = 1898;
	esb_ping_timeout(1898);
	assert(!ping_pending);
	assert(ping_failures == 1);
	assert(esb_conn_state == ESB_ST_PAIRED);
	assert(resync_requests == resync_before);
	assert(nini_follow_queue_pop_locked(&nini_follow_queue, &event));
	assert(event.kind == NINI_FOLLOW_EV_PING_MISS);
}

static void test_connection_ping_yield_and_note_external(void)
{
	reset_fixture();
	ping_pending = true;
	atomic_set(&ping_resync_requested, 1);
	atomic_set(&next_ping_deadline_ms, 1000);
	assert(connection_service_ping(2000) == 25);
	assert(atomic_get(&next_ping_deadline_ms) == 2025);
	assert(atomic_get(&ping_resync_requested) == 1);
	assert(write_ping_calls == 0);

	ping_pending = false;
	atomic_set(&next_ping_deadline_ms, 1000);
	assert(connection_service_ping(2000) == 0);
	assert(write_ping_calls == 1 && write_ping_depth == 0);
	assert(atomic_get(&ping_resync_requested) == 0);

	/* 外部探测 PING 推进调度截止但保留 ISR 期间的 resync 请求 */
	fixture_now = 5000;
	atomic_set(&next_ping_deadline_ms, 0);
	atomic_set(&ping_resync_requested, 1);
	atomic_set(&ping_server_phase_aligned, 1);
	ping_aligned_interval_ms = 997;
	connection_note_external_ping_sent(35);
	assert(atomic_get(&next_ping_deadline_ms) == 5035);
	assert(atomic_get(&ping_resync_requested) == 1);
	assert(atomic_get(&ping_server_phase_aligned) == 0);
	assert(ping_aligned_interval_ms == 0);
}

static void test_retune_final_check_announce_seq(void)
{
	reset_fixture();
	push_event(NINI_FOLLOW_EV_SET, 52, 52, 84, 1000);
	push_event(NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2500);
	push_event(NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2600);
	fixture_now = 2600;
	/* 直接在 quiesce 前预置新通告：poll 的 drain 会先读到它 → 不会发起 retune */
	push_event(NINI_FOLLOW_EV_SET, 60, 60, 84, 2600);
	bool hold = esb_channel_search_poll(false);
	assert(!hold);
	assert(rf_set_calls == 0 && fixture_rf_channel == 84 && radio_channel == 84);
	assert(nini_follow.state == NINI_FOLLOW_ARMED);
	assert(nini_follow.target == 60);
	assert(nini_follow.armed_ms == 2600);
	assert(nini_follow.missed_pings == 0);
	assert(write_ping_calls == 0);

	/* 再测 quiesce 窗口内到达的新通告：announce_seq 变化 → -EAGAIN 不切台 */
	reset_fixture();
	push_event(NINI_FOLLOW_EV_SET, 52, 52, 84, 1000);
	push_event(NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2500);
	push_event(NINI_FOLLOW_EV_PING_MISS, 0, 0, 84, 2600);
	fixture_now = 2600;
	quiesce_hook = fixture_push_new_announce;
	hold = esb_channel_search_poll(false);
	assert(!hold);
	assert(rf_set_calls == 0 && fixture_rf_channel == 84 && radio_channel == 84);
	assert(nini_follow.state == NINI_FOLLOW_ARMED);
	assert(count_log("nini: retune deferred") == 1);
	assert(nini_follow.retune_retry_ms == 2600 + NINI_FOLLOW_RETUNE_EAGAIN_MS);
	quiesce_hook = NULL;
}

void fixture_push_new_announce(void)
{
	push_event(NINI_FOLLOW_EV_SET, 60, 60, radio_channel, fixture_now);
}

static void test_manual_mailbox_same_channel_and_timeout(void)
{
	/* 同信道手动：不 retune、不拆 wait_normal、写正确 stored、一次 LED_SUCCESS */
	reset_fixture();
	nini_manual_box.target = 84;
	nini_manual_box.stored = 84;
	nini_manual_box.persist_nvs = true;
	nini_manual_box.first_ms = fixture_now;
	atomic_set(&nini_manual_slot_state, 1);
	(void)esb_channel_search_poll(false);
	assert(rf_set_calls == 0 && fixture_rf_channel == 84);
	assert(!channel_wait_normal);
	assert(nini_follow.state == NINI_FOLLOW_PROBING);
	assert(nini_manual_running && atomic_get(&nini_manual_slot_state) == 2);
	assert(led_begin_calls == 1);
	assert(write_ping_calls == 1);
	fixture_now = 1050;
	sim_pong(84, NINI_FOLLOW_EV_PONG, 0, 0, 1050, false);
	(void)esb_channel_search_poll(false);
	assert(nini_follow.state == NINI_FOLLOW_IDLE);
	assert(atomic_get(&nini_manual_slot_state) == 3);
	assert(nini_manual_box.result_err == 0 && nini_manual_box.result_saved);
	assert(sys_write_calls == 1 && last_saved_stored == 84);
	assert(led_success_calls == 1 && led_partial_calls == 0);

	/* 跨信道不可达目标：2s PROBING 超时回旧信道、不写 NVS、无 LED_SUCCESS */
	reset_fixture();
	fixture_now = 2000;
	nini_manual_box.target = 60;
	nini_manual_box.stored = 60;
	nini_manual_box.persist_nvs = true;
	nini_manual_box.first_ms = fixture_now;
	atomic_set(&nini_manual_slot_state, 1);
	(void)esb_channel_search_poll(false);
	assert(rf_set_calls == 1 && radio_channel == 60 && fixture_rf_channel == 60);
	assert(nini_follow.state == NINI_FOLLOW_PROBING);
	for (int i = 1; i <= NINI_FOLLOW_MANUAL_PROBE_MS / 100 + 2; i++) {
		fixture_now = 2000 + i * 100;
		ping_pending = false;
		(void)esb_channel_search_poll(false);
		if (nini_follow.state == NINI_FOLLOW_IDLE) {
			break;
		}
	}
	assert(nini_follow.state == NINI_FOLLOW_IDLE);
	assert(radio_channel == 84 && fixture_rf_channel == 84);
	assert(rf_set_calls == 2);
	assert(sys_write_calls == 0 && retained_storage.rf_channel == 0xFF);
	assert(led_success_calls == 0);
	assert(atomic_get(&nini_manual_slot_state) == 3);
	assert(nini_manual_box.result_err == -ETIMEDOUT && !nini_manual_box.result_saved);
}

static void test_persist_retry_without_partial_led(void)
{
	reset_fixture();
	sys_write_fail_remaining = 1;
	nini_manual_box.target = 84;
	nini_manual_box.stored = 84;
	nini_manual_box.persist_nvs = true;
	nini_manual_box.first_ms = fixture_now;
	atomic_set(&nini_manual_slot_state, 1);
	(void)esb_channel_search_poll(false);
	fixture_now = 1050;
	sim_pong(84, NINI_FOLLOW_EV_PONG, 0, 0, 1050, false);
	(void)esb_channel_search_poll(false);
	assert(nini_follow.state == NINI_FOLLOW_CONFIRMED);
	assert(nini_follow.persist_attempts == 1);
	assert(sys_write_calls == 1);
	assert(led_success_calls == 0 && led_partial_calls == 0 && led_failed_calls == 0);
	assert(count_log("nini: NVS error") == 1);
	/* 250ms 退避：不足不重试 */
	fixture_now = 1050 + NINI_FOLLOW_RETRY_1_MS - 1;
	(void)esb_channel_search_poll(false);
	assert(sys_write_calls == 1);
	fixture_now = 1050 + NINI_FOLLOW_RETRY_1_MS;
	(void)esb_channel_search_poll(false);
	assert(sys_write_calls == 2);
	assert(nini_follow.state == NINI_FOLLOW_IDLE);
	assert(led_success_calls == 1 && led_partial_calls == 0);
	assert(atomic_get(&nini_manual_slot_state) == 3);
	assert(nini_manual_box.result_err == 0 && nini_manual_box.result_saved);
}

int main(void)
{
	test_auto_cross_channel_closed_loop();
	test_probe_short_timeout_and_legacy_timeout();
	test_connection_ping_yield_and_note_external();
	test_retune_final_check_announce_seq();
	test_manual_mailbox_same_channel_and_timeout();
	test_persist_retry_without_partial_led();
	printf("nini_follow_integration: all tests passed\n");
	return 0;
}
'''


def main():
    esb_source = (ROOT / "src/connection/esb.c").read_text()
    conn_source = (ROOT / "src/connection/connection.c").read_text()
    parts = [PRELUDE]
    parts.append(
        "static int nini_follow_radio_retune_locked(uint8_t target, bool follow_final,\n"
        "\t\t\t\t\t   uint32_t expected_announce_seq);\n"
        "static int nini_follow_persist(uint8_t target, uint8_t stored);\n"
    )
    parts.append("\n".join(function(esb_source, name) for name in ESB_FUNCTIONS))
    parts.append("\n".join(function(conn_source, name) for name in CONNECTION_FUNCTIONS))
    parts.append(TEMPLATE)
    with tempfile.TemporaryDirectory(prefix="tracker-nini-follow-") as directory:
        generated = Path(directory) / "test.c"
        generated.write_text("\n".join(parts))
        binary = Path(directory) / "test"
        compiler = shlex.split(os.environ.get("CC", "cc"))
        flags = [
            "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-parameter",
            "-I", str(ROOT / "src/connection"),
            str(generated),
            str(ROOT / "src/connection/nini_follow.c"),
            "-o", str(binary),
        ]
        subprocess.run(compiler + flags, check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
