/* P2d SW0 阶梯（NINI）—— button_thread 层：连击派发（1 击无动作 / 2 击校准 / 3 击清配对）
 * 与 OTA 长按屏蔽（LED_NINI_PROGRESS 提示）。含真 LED 引擎（test_runtime.h）。
 * 编译：run.py fixtures：test_button_nini.c + -DCONFIG_NINI_LED_DAILY=1 -DUSER_SHUTDOWN_ENABLED=1。 */
#include <errno.h>
#include <setjmp.h>
#include "../led_sync/test_runtime.h"
#include "../../../src/connection/tracker_event_protocol.h"

#define LOG_INF(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define SYS_REBOOT_COLD 0
static void sys_reboot(int mode) { (void)mode; assert(!"unexpected watchdog reboot"); }
#define WDT_CHANNEL_BUTTON 0
#define SYS_STATUS_BUTTON_PRESSED (1 << 0)
#define SYS_STATUS_CONNECTION_ERROR (1 << 1)
#define BUTTON_EXISTS 1
#define HEATED_BUTTON_EXISTS 0
static int atomic_get(const int *state) { return *state; }
static int esb_user_pair(void) { return 0; }
struct device { int unused; };
struct gpio_callback { int unused; };
static int64_t press_time, last_press_duration, last_press_started_at;
static uint32_t press_generation, last_press_generation;
static bool button_held_from_init, button_wait_release, physical_pressed, test_busy;
static struct k_sem button_wake_sem;
static int status_state;
static unsigned shutdown_requests, reboot_requests, calibration_requests, clear_pair_requests, notices;
static uint8_t group_count;
static int button_thread_id;
static jmp_buf script_finished;

/* D 去抖夹具：k_timer 模型（单一确认定时器；时间循环里到期触发 = 系统定时器 ISR 上下文）。
 * 与 system.c 同步：NINI_BUTTON_DEBOUNCE_MS=30，每个边沿重启定时器。 */
struct k_timer { bool armed; uint32_t deadline; };
static struct k_timer nini_button_debounce_timer;
static bool nini_button_raw_level, nini_button_applied_level;
static int64_t nini_button_edge_ms;
static int64_t trace_press_time, trace_duration, trace_started;
#define NINI_BUTTON_DEBOUNCE_MS 30
#define K_NO_WAIT ((k_timeout_t)0)
#ifndef ARG_UNUSED
#define ARG_UNUSED(x) (void)(x)
#endif
static void k_timer_start(struct k_timer *t, int64_t duration, int64_t period)
{
	(void)period;
	t->armed = true;
	t->deadline = host_now_ms + (uint32_t)duration;
}
static void k_timer_stop(struct k_timer *t) { t->armed = false; }
static void host_timers_tick(void);
static bool button_read(void) { return physical_pressed; }
static int button0;
static int gpio_pin_get_dt(const int *pin) { (void)pin; return physical_pressed; }
static void set_status(int status, bool value)
{
	assert(status == SYS_STATUS_BUTTON_PRESSED);
	if (value) status_state |= status;
	else status_state &= ~status;
}
static bool get_status(int status) { return (status_state & status) != 0; }
static int watchdog_register_thread(int channel, int timeout) { (void)channel; (void)timeout; return 0; }
static void watchdog_feed(int channel) { (void)channel; }
static void watchdog_pause(int channel) { (void)channel; }
static void watchdog_resume(int channel) { (void)channel; }
static inline unsigned int irq_lock(void) { return 0; }
static inline void irq_unlock(unsigned int key) { (void)key; }
static bool connection_get_ota_suppressed(void) { return false; }
static bool test_mode_get(void) { return test_busy; }
static int sys_button_shutdown(int64_t original_press_time, uint32_t generation)
{
	(void)original_press_time;
	(void)generation;
	++shutdown_requests;
	return 1;
}
static int sys_button_reboot(uint32_t generation) { (void)generation; ++reboot_requests; return 0; }
static void sys_enter_dfu(bool ota) { (void)ota; }
static void sensor_request_calibration(void) { ++calibration_requests; }
static int esb_clear_pair(void) { ++clear_pair_requests; return 0; }
static void tracker_event_notice(uint8_t kind, uint8_t phase, uint8_t detail)
{
	assert(kind == TRACKER_EVENT_KIND_BUTTON && phase == BUTTON_CLICK_GROUP);
	++notices;
	group_count = detail;
}
static void tracker_events_notify(void) {}
static int button_sem_take(struct k_sem *sem, k_timeout_t timeout);
static void k_thread_abort(int thread) { (void)thread; assert(false); }
#define k_sem_take button_sem_take
#include "button_production.inc"
#undef k_sem_take

static void host_timers_tick(void)
{
	if (nini_button_debounce_timer.armed && host_now_ms >= nini_button_debounce_timer.deadline) {
		nini_button_debounce_timer.armed = false;
		button_debounce_expire(&nini_button_debounce_timer);
	}
	if (press_generation && press_time && trace_press_time == 0) {
		trace_press_time = press_time;
	}
	if (last_press_duration > 0 && trace_duration == 0) {
		trace_duration = last_press_duration;
	}
	if (last_press_started_at > 0 && trace_started == 0) {
		trace_started = last_press_started_at;
	}
}

struct action { uint32_t at_ms; bool pressed; };
static struct action actions[16];
static unsigned action_count, action_index;
static uint32_t end_ms;
static bool saw_progress;

static void apply_actions(void)
{
	while (action_index < action_count && actions[action_index].at_ms == host_now_ms) {
		physical_pressed = actions[action_index++].pressed;
		button_interrupt_handler(NULL, NULL, 1);
	}
}
static int button_sem_take(struct k_sem *sem, k_timeout_t timeout)
{
	assert(sem == &button_wake_sem);
	uint32_t until_ms = timeout == K_FOREVER ? end_ms : host_now_ms + (uint32_t)timeout;
	while (!sem->count && host_now_ms < until_ms) {
		++host_now_ms;
		apply_actions();
		host_timers_tick(); /* 伪 IRQ：GPIO 边沿与确认定时器到期 */
		host_step(host_now_ms); /* 真 LED 引擎跟随（hold/count 灯语） */
		if (engine.winner.semantic == LED_NINI_PROGRESS) {
			saw_progress = true;
		}
		if (host_now_ms >= end_ms) longjmp(script_finished, 1);
	}
	if (!sem->count) return -EAGAIN;
	sem->count = 0;
	return 0;
}
static void reset_case(void)
{
	host_reset(LED_CAP_TRI_DISCRETE);
	press_time = last_press_duration = last_press_started_at = 0;
	press_generation = last_press_generation = 0;
	button_held_from_init = button_wait_release = physical_pressed = test_busy = false;
	host_ota_active = false;
	button_wake_sem.count = 0;
	status_state = 0;
	shutdown_requests = reboot_requests = calibration_requests = clear_pair_requests = notices = 0;
	group_count = 0;
	action_count = action_index = 0;
	saw_progress = false;
	nini_button_raw_level = nini_button_applied_level = false;
	nini_button_edge_ms = 0;
	nini_button_debounce_timer = (struct k_timer){0};
	trace_press_time = trace_duration = trace_started = 0;
}
static void add_edge(uint32_t at, bool pressed)
{
	actions[action_count++] = (struct action){at, pressed};
}
static void add_click(uint32_t press_ms, uint32_t release_ms)
{
	add_edge(press_ms, true);
	add_edge(release_ms, false);
}
static void run_button(uint32_t finish)
{
	end_ms = finish;
	host_step(host_now_ms);
	if (setjmp(script_finished) == 0) {
		button_thread();
	}
}

int main(void)
{
	/* 单击 = 无动作（不重启、不校准、不配对） */
	reset_case();
	add_click(100, 180);
	run_button(3000);
	assert(notices == 1 && group_count == 1);
	assert(calibration_requests == 0 && clear_pair_requests == 0);
	assert(shutdown_requests == 0 && reboot_requests == 0);

	/* 2 击 = IMU 零偏校准 */
	reset_case();
	add_click(100, 180);
	add_click(600, 680);
	run_button(3000);
	assert(notices == 1 && group_count == 2);
	assert(calibration_requests == 1 && clear_pair_requests == 0);
	assert(shutdown_requests == 0 && reboot_requests == 0);

	/* 3 击 = 持久清除配对 */
	reset_case();
	add_click(100, 180);
	add_click(600, 680);
	add_click(1100, 1180);
	run_button(3500);
	assert(notices == 1 && group_count == 3);
	assert(clear_pair_requests == 1 && calibration_requests == 0);
	assert(shutdown_requests == 0 && reboot_requests == 0);

	/* OTA 中按住 ≥1.2s：取消手势 + 绿三角提示（LED_NINI_PROGRESS），不调 shutdown */
	reset_case();
	host_ota_active = true;
	add_edge(100, true);
	add_edge(2000, false);
	run_button(4000);
	assert(saw_progress);
	assert(shutdown_requests == 0 && reboot_requests == 0);
	assert(notices == 0);
	assert(press_generation == 0); /* button_press_cancel 生效 */

	/* D 去抖 ① make-bounce：100 按下 / 105 释放 / 110 按下 / 250 释放 → 恰好一次按压
	 * （press_time=110 边沿时刻、duration=140）、一次单击、确认灯不被抖动吞掉。 */
	reset_case();
	add_edge(100, true);
	add_edge(105, false);
	add_edge(110, true);
	add_edge(250, false);
	run_button(3000);
	assert(notices == 1 && group_count == 1);
	assert(trace_press_time == 110 && trace_started == 110 && trace_duration == 140);
	assert(calibration_requests == 0 && clear_pair_requests == 0);
	assert(shutdown_requests == 0 && reboot_requests == 0);

	/* D 去抖 ② 毛刺 100-110（<30ms）→ 零按压、零灯语、零事件。 */
	reset_case();
	add_edge(100, true);
	add_edge(110, false);
	run_button(3000);
	assert(notices == 0 && group_count == 0);
	assert(trace_press_time == 0 && trace_duration == 0 && trace_started == 0);
	assert(calibration_requests == 0 && clear_pair_requests == 0);
	assert(shutdown_requests == 0 && reboot_requests == 0);

	/* D 去抖 ③ break-bounce（100-180 + 185-190）→ 一次按压（100 起、190 止，duration=90），
	 * 无额外 generation；随后第二击 600-680 → 2 击=校准（确认灯正常）。 */
	reset_case();
	add_edge(100, true);
	add_edge(180, false);
	add_edge(185, true);
	add_edge(190, false);
	add_click(600, 680);
	run_button(3500);
	assert(notices == 1 && group_count == 2);
	assert(calibration_requests == 1 && clear_pair_requests == 0);
	assert(trace_press_time == 100 && trace_started == 100 && trace_duration == 90);
	assert(shutdown_requests == 0 && reboot_requests == 0);

	puts("nini SW0 button thread: 1x no-op / 2x calibration / 3x clear-pair / OTA progress / debounce passed");
	return 0;
}
