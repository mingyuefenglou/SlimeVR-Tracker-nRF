/* nini SW0 阶梯长按手势回归。
 *
 * 取代上游 test_button.c：上游断言的是「短按重启 / 长按重置配对」的旧语义，我方自第四轮起
 * 改为阶梯手势，两者不兼容。本测试驱动 extract_lifecycle.py 从 system.c 抽取出来的【真实】
 * sys_user_shutdown 与 button_thread；BTN_* 阈值同样从 system.c 抽取，测试与固件共用同一份真值。
 *
 * 手势语义（与 README「按键手势」表一致）：
 *   快按快松 <1.2s        = 单击/连击（无电源动作）；2 连击=IMU 校准，3 连击=配对
 *   松手 [1.2s,2s)       = 取消（宽限窗）
 *   松手 [2s,6s)         = 关机（经 sys_user_shutdown：渐灭 1.5s → 仍按住可取消 → sys_request_system_off）
 *   松手 [6s,10s)        = 进 DFU
 *   松手 [10s,12s)       = 取消（重启必须按到底）
 *   按满 12s             = 重启（test 模式下屏蔽）
 *   OTA 中               = 全部电源手势与连击动作屏蔽，单击组仍上报
 * 按住期间的档位预告灯：1.2s 绿快闪 / 6s 蓝快闪 / 10s 红快闪——各自只写一次（hold_zone 锁存）。 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "../../../src/connection/tracker_event_protocol.h"
#define USER_SHUTDOWN_ENABLED 1
#define WDT_CHANNEL_BUTTON 0
#define SYS_STATUS_BUTTON_PRESSED 0
#define SYS_LED_PATTERN_ON 0
#define SYS_LED_PATTERN_OFF 1
#define SYS_LED_PATTERN_OFF_FORCE 2
#define SYS_LED_PATTERN_LONG 3
#define SYS_LED_PATTERN_ONESHOT_PROGRESS 4
#define SYS_LED_PATTERN_ONESHOT_POWEROFF 5
#define SYS_LED_PATTERN_ONESHOT_X2 6
#define SYS_LED_PATTERN_ONESHOT_X3 7
#define SYS_LED_PATTERN_FAST_GREEN 8
#define SYS_LED_PATTERN_FAST_BLUE 9
#define SYS_LED_PATTERN_FAST_RED 10
#define SYS_LED_PATTERN_COUNT 11
#define SYS_LED_PRIORITY_HIGHEST 0
#define LOG_INF(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define LOG_ERR(...) ((void)0)

struct step {
	int64_t time;      /* 本拍的时刻 */
	int64_t duration;  /* 非 0 = 本拍 GPIO ISR 上报了松手沿及按压时长 */
	bool held;         /* 本拍的引脚电平（按下=true） */
};

static int64_t now, press_time, last_press_duration;
static int button_thread_id;
static bool button_status;
static unsigned feeds, notices, offs, reboots, dfus, aborts, led_counts[SYS_LED_PATTERN_COUNT];
static unsigned reset_modes[4];
static int off_result;
static uint8_t counts[4];
static jmp_buf iteration_done;
static bool scripted, scripted_held, ota_busy, test_busy;
static struct step script[1500];
static unsigned script_count, script_index;

static void tracker_event_notice(uint8_t kind, uint8_t phase, uint8_t detail)
{
	assert(kind == TRACKER_EVENT_KIND_BUTTON && phase == BUTTON_CLICK_GROUP);
	assert(notices < 4 && detail);
	counts[notices++] = detail;
}
static void tracker_events_notify(void) {}
static int64_t k_uptime_get(void) { return now; }
static bool button_read(void) { return scripted && scripted_held; }
static void set_status(int id, bool value) { (void)id; button_status = value; }
static bool get_status(int id) { (void)id; return button_status; }
static void set_led(int pattern, int priority)
{
	assert(priority == SYS_LED_PRIORITY_HIGHEST);
	assert(pattern >= 0 && pattern < SYS_LED_PATTERN_COUNT);
	led_counts[pattern]++;
}
/* merged system.c（3637549f）在 sys_user_shutdown 调 led_shutdown——测试替身（我方 led.c 的关机屏障） */
static void led_shutdown(void) {}
static void watchdog_register_thread(int channel, int timeout) { (void)channel; (void)timeout; }
static void watchdog_feed(int channel) { (void)channel; feeds++; }
static void reboot_counter_write(int value) { (void)value; }
static bool esb_ota_is_active(void) { return ota_busy; }
static bool connection_get_ota_suppressed(void) { return false; }
static bool test_mode_get(void) { return test_busy; }
static void sys_enter_dfu(bool ota) { assert(!ota); dfus++; }
static int sys_request_system_off(void) { offs++; return off_result; }
static int sys_request_system_reboot(void) { reboots++; return 0; }
#if CONFIG_USER_EXTRA_ACTIONS
static void sys_reset_mode(int mode) { assert(mode == 1 || mode == 2); reset_modes[mode]++; }
#endif

/* k_msleep(20) = button_thread 的一次循环：切到脚本里的下一拍，并模拟 GPIO ISR——
 * 松手沿（duration 非 0）：上报按压时长并清 press_time；按下沿（电平由松到紧）：置 press_time。
 * 脚本用尽即本次运行结束。 */
static void k_msleep(int ms)
{
	now += ms;
	if (ms != 20)
		return;
	if (script_index + 1 >= script_count)
		longjmp(iteration_done, 1); // one complete real button iteration
	bool was_held = scripted_held;
	script_index++;
	now = script[script_index].time;
	if (script[script_index].duration) {
		last_press_duration = script[script_index].duration;
		press_time = 0;
	} else {
		last_press_duration = 0;
	}
	scripted_held = script[script_index].held;
	if (scripted_held && !was_held)
		press_time = now;
}

static void k_thread_abort(int thread)
{
	(void)thread;
	aborts++;
	longjmp(iteration_done, 1);
}

#include "button.inc"

static void add(int64_t time, int64_t duration, bool held)
{
	assert(script_count < (unsigned)(sizeof(script) / sizeof(script[0])));
	script[script_count++] = (struct step){time, duration, held};
}

/* 一次按压：at 时刻按下，持续 dur_ms 后松手（ISR 上报时长）。 */
static void add_press(int64_t at, int64_t dur_ms)
{
	int64_t t = at;
	add(t, 0, true);
	for (t += 20; t <= at + dur_ms; t += 20)
		add(t, 0, true);
	add(t, dur_ms, false);
}

/* 空转到 at（一拍跳过去，让连击组的 1000ms 结算窗走完）。 */
static void add_idle(int64_t at) { add(at, 0, false); }

/* 驱动真实的 button_thread 跑完整个脚本。场景标志（ota_busy/test_busy/off_result）
 * 由调用方在 run() 之前设置，只对本次运行有效。 */
static void run(int64_t press_at)
{
	now = press_at;
	press_time = press_at;
	last_press_duration = 0;
	button_status = scripted_held = false;
	feeds = notices = offs = reboots = dfus = aborts = 0;
	memset(led_counts, 0, sizeof(led_counts));
	memset(reset_modes, 0, sizeof(reset_modes));
	scripted = true;
	script_index = 0;
	now = script[0].time;
	scripted_held = script[0].held;
	if (setjmp(iteration_done) == 0)
		button_thread();
	scripted = false;
	ota_busy = test_busy = false;
	assert(feeds > 0);
}

static void scenario_hold(int64_t hold_ms, bool held_after_release)
{
	script_count = 0;
	off_result = 0;
	add_press(100000, hold_ms);
	/* 松手后仍保持按住（模拟松手又在渐灭期间重新按住）→ sys_user_shutdown 的取消路径 */
	if (held_after_release)
		script[script_count - 1].held = true;
	add_idle(100000 + hold_ms + 20 + 1100);
}

static void assert_no_power_action(void)
{
	assert(offs == 0 && reboots == 0 && dfus == 0 && aborts == 0);
	assert(reset_modes[1] == 0 && reset_modes[2] == 0);
}

static void clicks(void)
{
	/* 单击：只上报、无任何动作 */
	script_count = 0;
	add_press(100000, 100);
	add_idle(101220);
	run(100000);
	assert(notices == 1 && counts[0] == 1);
	assert_no_power_action();

	/* 2 连击 = IMU 校准；3 连击 = 配对（CONFIG_USER_EXTRA_ACTIONS=0 时只上报不动作） */
	for (unsigned n = 2; n <= 3; n++) {
		script_count = 0;
		int64_t at = 100000;
		for (unsigned i = 0; i < n; i++) {
			add_press(at, 100);
			at += 300;
		}
		add_idle(at + 1200);
		run(100000);
		assert(notices == 1 && counts[0] == n);
		assert(offs == 0 && reboots == 0 && dfus == 0 && aborts == 0);
#if CONFIG_USER_EXTRA_ACTIONS
		assert(reset_modes[1] == (n == 2) && reset_modes[2] == (n == 3));
		/* 连击确认灯：2=绿双闪（校准）/ 3=蓝三闪（配对），各播一次 */
		assert(led_counts[SYS_LED_PATTERN_ONESHOT_X2] == (n == 2));
		assert(led_counts[SYS_LED_PATTERN_ONESHOT_X3] == (n == 3));
#else
		assert(reset_modes[1] == 0 && reset_modes[2] == 0);
		assert(led_counts[SYS_LED_PATTERN_ONESHOT_X2] == 0 && led_counts[SYS_LED_PATTERN_ONESHOT_X3] == 0);
#endif
	}

	/* 去抖：≤50ms 的释放事件不算单击 */
	script_count = 0;
	add_press(100000, 40);
	add_idle(101200);
	run(100000);
	assert(notices == 0);
	assert_no_power_action();

	/* 相邻两次单击间隔 >1000ms = 两个单击组，而不是连击 */
	script_count = 0;
	add_press(100000, 100);
	add_press(101200, 100);
	add_idle(102520);
	run(100000);
	assert(notices == 2 && counts[0] == 1 && counts[1] == 1);
	assert_no_power_action();
}

static void holds(void)
{
	/* [1.2s,2s) 宽限窗松手 = 取消 */
	scenario_hold(1500, 0);
	run(100000);
	assert_no_power_action();
	assert(notices == 0);
	assert(led_counts[SYS_LED_PATTERN_FAST_GREEN] == 1);

	/* [2s,6s) 松手 = 关机：sys_user_shutdown → PM 接受 → 线程退出 */
	scenario_hold(3000, 0);
	run(100000);
	assert(offs == 1 && reboots == 0 && dfus == 0 && aborts == 1);
	assert(notices == 0);
	assert(led_counts[SYS_LED_PATTERN_FAST_GREEN] == 1); /* 预告灯锁存：整段只写一次 */
	assert(led_counts[SYS_LED_PATTERN_FAST_BLUE] == 0 && led_counts[SYS_LED_PATTERN_FAST_RED] == 0);
	assert(led_counts[SYS_LED_PATTERN_ONESHOT_POWEROFF] == 1); /* 渐灭告别动画 */

	/* PM 拒绝（-EBUSY）：动作未执行、线程不中止、继续运行 */
	scenario_hold(3000, 0);
	off_result = -EBUSY;
	run(100000);
	assert(offs == 1 && aborts == 0);

	/* [6s,10s) 松手 = 进 DFU */
	scenario_hold(8000, 0);
	run(100000);
	assert(dfus == 1 && offs == 0 && reboots == 0 && aborts == 0);
	assert(notices == 0);
	assert(led_counts[SYS_LED_PATTERN_FAST_GREEN] == 1 && led_counts[SYS_LED_PATTERN_FAST_BLUE] == 1);
	assert(led_counts[SYS_LED_PATTERN_FAST_RED] == 0);

	/* [10s,12s) 松手 = 取消：重启必须按到底 */
	scenario_hold(11000, 0);
	run(100000);
	assert_no_power_action();
	assert(led_counts[SYS_LED_PATTERN_FAST_RED] == 1);

	/* 按满 12s = 重启 */
	scenario_hold(12000, 1);
	run(100000);
	assert(reboots == 1 && offs == 0 && dfus == 0 && aborts == 0);

	/* test 模式：12s 重启被屏蔽 */
	scenario_hold(12000, 1);
	test_busy = true;
	run(100000);
	assert(reboots == 0 && offs == 0 && dfus == 0 && aborts == 0);
}

static void blocked(void)
{
	/* OTA 中：关机 / DFU / 重启全部屏蔽；连击只上报不动作 */
	scenario_hold(3000, 0);
	ota_busy = true;
	run(100000);
	assert_no_power_action();
	scenario_hold(8000, 0);
	ota_busy = true;
	run(100000);
	assert_no_power_action();
	scenario_hold(12000, 1);
	ota_busy = true;
	run(100000);
	assert_no_power_action();
	assert(led_counts[SYS_LED_PATTERN_ONESHOT_PROGRESS] >= 1); /* 屏蔽反馈灯 */

	script_count = 0;
	add_press(100000, 100);
	add_press(100300, 100);
	add_idle(101520);
	ota_busy = true;
	run(100000);
	assert(notices == 1 && counts[0] == 2);
	assert_no_power_action();
}

static void shutdown_cancelled_by_repress(void)
{
	/* 关机渐灭的 1.5s 内仍（重新）按住 → sys_user_shutdown 等待超过 4s 后取消（返回 1），不关机 */
	scenario_hold(3000, 1);
	run(100000);
	assert(offs == 0 && aborts == 0);
	assert(led_counts[SYS_LED_PATTERN_LONG] == 1); /* 等待期间的「按住取消」提示灯 */
	assert(led_counts[SYS_LED_PATTERN_OFF] >= 1);
}

int main(void)
{
	clicks();
	holds();
	blocked();
	shutdown_cancelled_by_repress();
	puts("nini SW0 ladder gestures passed");
	return 0;
}
