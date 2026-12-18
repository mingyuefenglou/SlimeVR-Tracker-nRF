/* P2d SW0 阶梯（NINI）——直接驱动 sys_button_shutdown 的「按住时长分区 → 松手派发」。
 * 编译：run.py fixtures：test_button_ladder.c + -DCONFIG_NINI_LED_DAILY=1 -DUSER_SHUTDOWN_ENABLED=1。
 * 阶梯：[1.2s,2s) 宽限取消；[2s,6s) 关机；[6s,10s) 渐灭后 DFU；[10s,12s) 取消；
 * 按满 12s = 渐灭+重启（test mode 拒绝）。 */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "../led_feedback_stub.h"

#define LOG_INF(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define BUTTON_EXISTS 1
#define DFU_EXISTS 1
#define USER_SHUTDOWN_ENABLED 1

static int64_t host_now_ms;
int64_t k_uptime_get(void) { return host_now_ms; }

static bool physical_pressed;
static int64_t press_time;
static uint32_t press_generation;
static bool test_busy;
static bool release_pending;
static uint32_t release_at_ms;
static unsigned release_consume_calls, reboot_counter_calls;
static unsigned watchdog_feeds;
static struct {
	unsigned manual_exit;
	bool reboot;
	uint32_t hold_generation;
} calls;
static unsigned enter_dfu_calls;

static bool button_read(void) { return physical_pressed; }
static inline unsigned int irq_lock(void) { return 0; }
static inline void irq_unlock(unsigned int key) { (void)key; }
static bool test_mode_get(void) { return test_busy; }
static void reboot_counter_write(int value) { (void)value; ++reboot_counter_calls; }
#define WDT_CHANNEL_BUTTON 4
static void watchdog_feed(int channel) { (void)channel; ++watchdog_feeds; }
static void button_release_consume(int64_t original_press_time)
{
	(void)original_press_time;
	++release_consume_calls;
}
static int sys_enter_dfu(bool ota)
{
	(void)ota;
	++enter_dfu_calls;
	return 0;
}
static int sys_manual_exit_request(bool reboot, uint32_t request, uint32_t hold_generation)
{
	(void)request;
	++calls.manual_exit;
	calls.reboot = reboot;
	calls.hold_generation = hold_generation;
	return 0;
}
/* 时间推进：k_msleep 步进 host_now_ms；跨过 release_at_ms 时模拟 ISR 松手。 */
static void k_msleep(int milliseconds)
{
	host_now_ms += milliseconds;
	if (release_pending && host_now_ms >= release_at_ms) {
		release_pending = false;
		physical_pressed = false;
		press_generation = 0;
		press_time = 0;
	}
}

#include "ladder_production.inc"

static void reset_case(void)
{
	host_now_ms = 0;
	physical_pressed = false;
	press_time = 0;
	press_generation = 0;
	test_busy = false;
	release_pending = false;
	release_at_ms = 0;
	release_consume_calls = 0;
	reboot_counter_calls = 0;
	watchdog_feeds = 0;
	memset(&calls, 0, sizeof(calls));
	enter_dfu_calls = 0;
	memset(led_test_events, 0, sizeof(led_test_events));
}
static void press_at(uint32_t at)
{
	host_now_ms = at;
	physical_pressed = true;
	press_time = at;
	press_generation = 7;
}
static int hold_then_release(uint32_t duration_ms)
{
	reset_case();
	press_at(1000);
	release_pending = true;
	release_at_ms = 1000 + duration_ms;
	return sys_button_shutdown(1000, 7);
}

int main(void)
{
	/* [1.2s,2s) 宽限窗松手 = 取消 */
	int err = hold_then_release(1500);
	assert(err == 1 && calls.manual_exit == 0 && enter_dfu_calls == 0);
	assert(led_test_events[LED_CANCELLED] == 1 && led_test_events[LED_REJECTED] == 0);
	assert(release_consume_calls == 1);
	assert(!physical_pressed && press_generation == 0);
	assert(watchdog_feeds > 0); /* 按住循环每轮喂 button 通道 WDT（A1 修） */

	/* [2s,6s) 松手 = 关机（渐灭后 off；generation 0 让渐灭从松手起算） */
	err = hold_then_release(2500);
	assert(err == 0 && calls.manual_exit == 1 && !calls.reboot && calls.hold_generation == 0);
	assert(enter_dfu_calls == 0 && led_test_events[LED_CANCELLED] == 0);
	assert(reboot_counter_calls == 1);
	assert(watchdog_feeds > 0);

	/* [6s,10s) 松手 = 渐灭（LED_MANUAL_EXIT_MS）后 DFU */
	err = hold_then_release(6500);
	assert(err == 0 && calls.manual_exit == 0 && enter_dfu_calls == 1);
	assert(host_now_ms >= 7500 + 1800); /* 6.5s 松手 + 1800ms 渐灭 */
	assert(watchdog_feeds > 0);

	/* [10s,12s) 松手 = 取消（重启须按满 12s） */
	err = hold_then_release(10500);
	assert(err == 1 && calls.manual_exit == 0 && enter_dfu_calls == 0);
	assert(led_test_events[LED_CANCELLED] == 1);
	assert(watchdog_feeds >= 400); /* 跨过 10s WDT 超时仍持续喂狗 */

	/* 按满 12s（不松手）= 重启 */
	reset_case();
	press_at(1000);
	err = sys_button_shutdown(1000, 7);
	assert(err == 0 && calls.manual_exit == 1 && calls.reboot && calls.hold_generation == 0);
	assert(host_now_ms >= 13000 && host_now_ms < 13300);
	assert(physical_pressed); /* 仍在按住时触发 */
	assert(watchdog_feeds == 600); /* 600 轮 × 20ms 全程喂狗（修前 0 次 → WDT 打断） */

	/* test mode 拒绝 12s 重启 */
	reset_case();
	press_at(1000);
	test_busy = true;
	err = sys_button_shutdown(1000, 7);
	assert(err == 1 && calls.manual_exit == 0 && led_test_events[LED_REJECTED] == 1);

	puts("nini SW0 ladder: grace/shutdown/DFU/cancel/12s-reboot/test-mode passed");
	return 0;
}
