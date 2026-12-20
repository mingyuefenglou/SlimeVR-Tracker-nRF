/*
 * nini_follow（tracker 换信道跟随 / armed-follow）纯逻辑 host 测试。
 * 直接编译状态机头文件，不抽取 esb.c 文本；射频动作由 esb.c 端口负责，不在此覆盖。
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "nini_follow.h"

#define CHECK(cond)                                                   \
	do {                                                          \
		if (!(cond)) {                                        \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, \
				__LINE__, #cond);                        \
			return 1;                                     \
		}                                                     \
	} while (0)

static int test_announce_bounds_and_refresh(void)
{
	struct nini_follow f;
	nini_follow_init(&f);
	CHECK(f.state == NINI_FOLLOW_IDLE);
	CHECK(!nini_follow_intercept(&f, 0));
	CHECK(!nini_follow_wants_switch(&f, 99, 0, false));

	/* 非法目标不 arm，状态不变 */
	CHECK(!nini_follow_announce(&f, 101, 1000));
	CHECK(!nini_follow_announce(&f, 255, 1000));
	CHECK(!nini_follow_announce(&f, 0xFFFFFFFFu, 1000));
	CHECK(f.state == NINI_FOLLOW_IDLE);

	/* 合法目标：0 / 84 / 100 */
	CHECK(nini_follow_announce(&f, 0, 1000));
	CHECK(f.state == NINI_FOLLOW_ARMED && f.target == 0);
	CHECK(f.armed_ms == 1000 && f.last_announce_ms == 1000);
	CHECK(nini_follow_announce(&f, 100, 1100));
	CHECK(f.target == 100 && f.armed_ms == 1100 && f.last_announce_ms == 1100);

	/* 同目标重复通告：只刷新 last_announce，armed_ms 不变 */
	CHECK(nini_follow_announce(&f, 100, 2100));
	CHECK(f.armed_ms == 1100 && f.last_announce_ms == 2100);
	CHECK(nini_follow_announce(&f, 100, 3100));
	CHECK(f.armed_ms == 1100 && f.last_announce_ms == 3100);

	/* 目标变了：重新起算 armed 窗口 */
	CHECK(nini_follow_announce(&f, 84, 4000));
	CHECK(f.target == 84 && f.armed_ms == 4000 && f.last_announce_ms == 4000);
	return 0;
}

static int test_intercept_window(void)
{
	struct nini_follow f;
	nini_follow_init(&f);
	CHECK(nini_follow_announce(&f, 52, 5000));
	CHECK(nini_follow_intercept(&f, 5000));
	CHECK(nini_follow_intercept(&f, 5100));
	CHECK(nini_follow_intercept(&f, 5000 + NINI_FOLLOW_ARMED_MS));
	CHECK(!nini_follow_intercept(&f, 5000 + NINI_FOLLOW_ARMED_MS + 1));

	nini_follow_consume(&f);
	CHECK(!nini_follow_intercept(&f, 5100));

	/* PROBING 不再拦截（切换已发生） */
	CHECK(nini_follow_announce(&f, 52, 20000));
	CHECK(nini_follow_mark_switched(&f, 20001));
	CHECK(!nini_follow_intercept(&f, 20002));
	return 0;
}

static int test_wants_switch_thresholds(void)
{
	struct nini_follow f;
	nini_follow_init(&f);
	CHECK(nini_follow_announce(&f, 52, 10000));
	/* 最后通告 10000；静默门槛 11500 */
	CHECK(!nini_follow_wants_switch(&f, 1, 12000, false));
	CHECK(!nini_follow_wants_switch(&f, 2, 11499, false));
	CHECK(nini_follow_wants_switch(&f, 2, 11500, false));
	CHECK(nini_follow_wants_switch(&f, 7, 12000, false));
	/* OTA / blocked */
	CHECK(!nini_follow_wants_switch(&f, 2, 12000, true));
	/* 重复通告把静默门槛推后 */
	CHECK(nini_follow_announce(&f, 52, 11600));
	CHECK(!nini_follow_wants_switch(&f, 2, 13099, false));
	CHECK(nini_follow_wants_switch(&f, 2, 13100, false));
	/* armed 窗口边界：10000 + 10000 */
	CHECK(nini_follow_wants_switch(&f, 2, 20000, false));
	CHECK(!nini_follow_wants_switch(&f, 2, 20001, false));
	CHECK(nini_follow_expired(&f, 20001));
	CHECK(!nini_follow_expired(&f, 20000));

	/* 非 ARMED 不申请 */
	nini_follow_consume(&f);
	CHECK(!nini_follow_wants_switch(&f, 9, 30000, false));
	return 0;
}

static int test_switch_confirm_timeout(void)
{
	struct nini_follow f;
	nini_follow_init(&f);

	/* 只有 ARMED 能进入 PROBING */
	CHECK(!nini_follow_mark_switched(&f, 1000));
	CHECK(nini_follow_announce(&f, 36, 1000));
	CHECK(nini_follow_mark_switched(&f, 2500));
	CHECK(f.state == NINI_FOLLOW_PROBING && f.switched_ms == 2500);

	/* 切换后不再申请、也不再拦截 */
	CHECK(!nini_follow_wants_switch(&f, 5, 4000, false));
	CHECK(!nini_follow_intercept(&f, 2600));

	/* 探测超时边界：2500 + 3000 */
	CHECK(!nini_follow_timed_out(&f, 5500));
	CHECK(nini_follow_timed_out(&f, 5501));

	/* 合法 PONG 确认（中断侧）：PROBING → CONFIRMED，只改状态，不动目标、不消费 */
	CHECK(nini_follow_confirm(&f));
	CHECK(f.state == NINI_FOLLOW_CONFIRMED && f.target == 36);
	CHECK(!nini_follow_confirm(&f));
	/* CONFIRMED：不再拦截、不再申请、不受探测超时约束 */
	CHECK(!nini_follow_intercept(&f, 2600));
	CHECK(!nini_follow_wants_switch(&f, 5, 4000, false));
	CHECK(!nini_follow_timed_out(&f, 9000));

	/* 线程收尾：取出目标并清状态，只生效一次 */
	uint8_t target = 0;
	CHECK(nini_follow_finish(&f, &target));
	CHECK(target == 36);
	CHECK(f.state == NINI_FOLLOW_IDLE && f.target == 0);
	CHECK(!nini_follow_finish(&f, &target));
	CHECK(!nini_follow_confirm(&f));
	CHECK(!nini_follow_timed_out(&f, 9000));

	/* 非 PROBING / 非 CONFIRMED 时 confirm 与 finish 不生效 */
	CHECK(nini_follow_announce(&f, 84, 20000));
	CHECK(!nini_follow_confirm(&f));
	CHECK(f.state == NINI_FOLLOW_ARMED);
	CHECK(!nini_follow_finish(&f, &target));

	/* PROBING 期间也受 armed 窗口约束（20000 + 10000） */
	CHECK(nini_follow_mark_switched(&f, 29500));
	CHECK(!nini_follow_expired(&f, 30000));
	CHECK(nini_follow_expired(&f, 30001));

	/* CONFIRMED 也受 armed 窗口约束兜底 */
	CHECK(nini_follow_confirm(&f));
	CHECK(f.state == NINI_FOLLOW_CONFIRMED);
	CHECK(nini_follow_expired(&f, 30001));

	/* finish 允许不取目标 */
	CHECK(nini_follow_announce(&f, 9, 40000));
	CHECK(nini_follow_mark_switched(&f, 41500));
	CHECK(nini_follow_confirm(&f));
	CHECK(nini_follow_finish(&f, NULL));
	CHECK(f.state == NINI_FOLLOW_IDLE);
	return 0;
}

static int test_full_timeline(void)
{
	struct nini_follow f;
	nini_follow_init(&f);
	const int64_t t0 = 100000;

	/* receiver 开始通告（3 秒窗口，每秒一条），tracker 照常工作 */
	CHECK(nini_follow_announce(&f, 52, t0));
	CHECK(nini_follow_intercept(&f, t0 + 100)); /* 命令执行点：拦截并回显 */
	CHECK(!nini_follow_wants_switch(&f, 0, t0 + 1000, false));
	CHECK(nini_follow_announce(&f, 52, t0 + 1000));
	CHECK(nini_follow_announce(&f, 52, t0 + 2000));
	/* receiver 在 t0+3000 切走；tracker 连丢 2 个 PING 且距最后通告 ≥1500ms */
	CHECK(!nini_follow_wants_switch(&f, 2, t0 + 3499, false));
	CHECK(nini_follow_wants_switch(&f, 2, t0 + 3500, false));
	CHECK(nini_follow_target(&f) == 52);
	CHECK(nini_follow_mark_switched(&f, t0 + 3500));

	/* 切换后立刻 PING → PONG 确认（中断侧只改状态）→ 连接线程收尾 */
	CHECK(nini_follow_confirm(&f));
	CHECK(f.state == NINI_FOLLOW_CONFIRMED && f.target == 52);
	uint8_t target = 0;
	CHECK(nini_follow_finish(&f, &target));
	CHECK(target == 52 && f.state == NINI_FOLLOW_IDLE);

	/* CLEAR_CHANNEL 通告：目标 = 默认信道，流程相同 */
	CHECK(nini_follow_announce(&f, 84, t0 + 60000));
	CHECK(nini_follow_target(&f) == 84);
	CHECK(nini_follow_mark_switched(&f, t0 + 63500));
	CHECK(nini_follow_confirm(&f));
	CHECK(nini_follow_finish(&f, &target));
	CHECK(target == 84);
	return 0;
}

static int test_timeout_fallback(void)
{
	struct nini_follow f;
	nini_follow_init(&f);
	CHECK(nini_follow_announce(&f, 10, 0));
	CHECK(nini_follow_mark_switched(&f, 3500));
	/* 3 秒内没有合法 PONG → 超时，调用方 consume 后交给失锁搜索 */
	CHECK(!nini_follow_timed_out(&f, 6500));
	CHECK(nini_follow_timed_out(&f, 6501));
	nini_follow_consume(&f);
	CHECK(f.state == NINI_FOLLOW_IDLE);
	CHECK(!nini_follow_expired(&f, 999999));
	return 0;
}

int main(void)
{
	if (test_announce_bounds_and_refresh() || test_intercept_window() ||
	    test_wants_switch_thresholds() || test_switch_confirm_timeout() ||
	    test_full_timeline() || test_timeout_fallback()) {
		return 1;
	}
	printf("nini_channel_follow: all tests passed\n");
	return 0;
}
