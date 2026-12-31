#include "led_internal.h"
#include <limits.h>

/* Explicit immutable envelopes, left-closed/right-open. Driver duration is not
 * appended to segments; worker evaluates current wall clock after every write. */
enum segment_kind { SEGMENT_ON, SEGMENT_OFF, SEGMENT_UP, SEGMENT_DOWN, SEGMENT_LINEAR_DOWN, SEGMENT_LINEAR_UP };
struct segment {
	uint16_t duration_ms;
	uint8_t kind;
};
struct timeline {
	const struct segment *segments;
	uint16_t period_ms;
	uint8_t count;
	bool hold;
};
static const struct segment short_ack[] = {{200, SEGMENT_ON}, {600, SEGMENT_OFF}};
static const struct segment success[] = {
	{200, SEGMENT_ON}, {200, SEGMENT_OFF}, {200, SEGMENT_ON}, {200, SEGMENT_OFF},
	{200, SEGMENT_ON}, {200, SEGMENT_OFF}, {200, SEGMENT_ON}, {600, SEGMENT_OFF}
};
static const struct segment double_ack[] = {{200, SEGMENT_ON}, {200, SEGMENT_OFF}, {200, SEGMENT_ON}, {600, SEGMENT_OFF}};
static const struct segment link[] = {{200, SEGMENT_ON}, {1800, SEGMENT_OFF}};
static const struct segment ready[] = {{200, SEGMENT_ON}, {9800, SEGMENT_OFF}};
static const struct segment move[] = {{200, SEGMENT_ON}, {200, SEGMENT_OFF}, {200, SEGMENT_ON}, {1400, SEGMENT_OFF}};
static const struct segment breathe[] = {{2000, SEGMENT_UP}, {2000, SEGMENT_DOWN}, {1000, SEGMENT_OFF}};
static const struct segment breathe_gpio[] = {{4000, SEGMENT_ON}, {1000, SEGMENT_OFF}};
static const struct segment low[] = {{100, SEGMENT_ON}, {150, SEGMENT_OFF}, {100, SEGMENT_ON}, {1650, SEGMENT_OFF}};
static const struct segment warning[] = {{800, SEGMENT_ON}, {200, SEGMENT_OFF}, {800, SEGMENT_ON}, {3200, SEGMENT_OFF}};
static const struct segment exit_ramp[] = {{600, SEGMENT_DOWN}, {200, SEGMENT_OFF}};
static const struct segment exit_gpio[] = {{600, SEGMENT_ON}, {200, SEGMENT_OFF}};
static const struct segment manual_exit_ramp[] = {{250, SEGMENT_OFF}, {1000, SEGMENT_LINEAR_DOWN}, {250, SEGMENT_OFF}};
static const struct segment manual_exit_gpio[] = {{250, SEGMENT_OFF}, {1000, SEGMENT_ON}, {250, SEGMENT_OFF}};
static const struct segment startup[] = {
	{200, SEGMENT_ON}, {200, SEGMENT_OFF}, {200, SEGMENT_ON},
	{200, SEGMENT_OFF}, {200, SEGMENT_ON}, {200, SEGMENT_OFF}
};
#if CONFIG_NINI_LED_DAILY
/* nini 日常族形状（逐值复刻旧分支 breath_shape=线性三角；峰值由行为 level 承载）：
 * 工作绿起伏 @0s（1200 升+1200 降，灭至 20s）/ 充电与充满共用 5s 循环（1.8s 升+
 * 2.4s 降+0.8s 灭，2026-12-17 用户定）/ 低电红（750+750，灭至 6s）/
 * 故障红深呼吸（600+600，灭至 5s）/ OTA 蓝快呼吸（600+600 连续）/
 * 完成全彩闪（150/150×4）/ OTA 屏蔽提示绿三角（600+600 一次）。 */
/* 工作绿起伏 @0s（1200 升+1200 降，灭至 20s；峰与链路心跳同为 50%，两灯等权交替）。
 * 2026-12-19 v35：v34 曾改成 3s/300ms 硬闪，上板「快闪闪烁」观感差 → 退回原计划。 */
static const struct segment nini_work[] = {{1200, SEGMENT_LINEAR_UP}, {1200, SEGMENT_LINEAR_DOWN}, {17600, SEGMENT_OFF}};
static const struct segment nini_charge_cycle[] = {{1800, SEGMENT_LINEAR_UP}, {2400, SEGMENT_LINEAR_DOWN}, {800, SEGMENT_OFF}};
static const struct segment nini_low[] = {{750, SEGMENT_LINEAR_UP}, {750, SEGMENT_LINEAR_DOWN}, {4500, SEGMENT_OFF}};
static const struct segment nini_fault[] = {{600, SEGMENT_LINEAR_UP}, {600, SEGMENT_LINEAR_DOWN}, {3800, SEGMENT_OFF}};
static const struct segment nini_ota[] = {{600, SEGMENT_LINEAR_UP}, {600, SEGMENT_LINEAR_DOWN}};
static const struct segment nini_success[] = {
	{150, SEGMENT_ON}, {150, SEGMENT_OFF}, {150, SEGMENT_ON}, {150, SEGMENT_OFF},
	{150, SEGMENT_ON}, {150, SEGMENT_OFF}, {150, SEGMENT_ON}, {150, SEGMENT_OFF}
};
static const struct segment nini_progress[] = {{600, SEGMENT_LINEAR_UP}, {600, SEGMENT_LINEAR_DOWN}};
/* 链路轨（P2c）：蓝心跳与 WORK 同 20s 栅格但错峰——单拍 @10s；未配对/断链双拍 @10s+@13s
 * （两拍间 0.6s 暗 =「定-定」双击感，逐值复刻旧分支）。 */
static const struct segment nini_link_live[] = {
	{10000, SEGMENT_OFF}, {1200, SEGMENT_LINEAR_UP}, {1200, SEGMENT_LINEAR_DOWN}, {7600, SEGMENT_OFF}
};
static const struct segment nini_link_wait[] = {
	{10000, SEGMENT_OFF}, {1200, SEGMENT_LINEAR_UP}, {1200, SEGMENT_LINEAR_DOWN}, {600, SEGMENT_OFF},
	{1200, SEGMENT_LINEAR_UP}, {1200, SEGMENT_LINEAR_DOWN}, {4600, SEGMENT_OFF}
};
#endif
static const struct segment hop_success[] = {{300, SEGMENT_ON}, {50, SEGMENT_OFF}};
static const struct timeline timelines[] = {
	[LED_STYLE_SHORT] = {short_ack, 800, 2, false},
	[LED_STYLE_SUCCESS] = {success, 2000, 8, false},
	[LED_STYLE_DOUBLE] = {double_ack, 1200, 4, false},
	[LED_STYLE_LINK] = {link, 2000, 2, false},
	[LED_STYLE_READY] = {ready, 10000, 2, false},
	[LED_STYLE_SOLID] = {.hold = true},
	[LED_STYLE_MOVE] = {move, 2000, 4, false},
	[LED_STYLE_BREATHE] = {breathe, 5000, 3, false},
	[LED_STYLE_LOW] = {low, 2000, 4, false},
	[LED_STYLE_WARNING] = {warning, 5000, 4, false},
	[LED_STYLE_EXIT] = {exit_ramp, 800, 2, false},
	[LED_STYLE_MANUAL_EXIT] = {manual_exit_ramp, LED_MANUAL_EXIT_VISUAL_MS, 3, false},
	[LED_STYLE_BUTTON_HOLD] = {.hold = true},
	[LED_STYLE_STARTUP] = {startup, LED_STARTUP_VISUAL_MS, 6, false},
#if CONFIG_NINI_LED_DAILY
	[LED_STYLE_NINI_WORK] = {nini_work, 20000, 3, false},
	[LED_STYLE_NINI_CHARGE_CYCLE] = {nini_charge_cycle, 5000, 3, false},
	[LED_STYLE_NINI_LOW] = {nini_low, 6000, 3, false},
	[LED_STYLE_NINI_FAULT] = {nini_fault, 5000, 3, false},
	[LED_STYLE_NINI_OTA] = {nini_ota, 1200, 2, false},
	[LED_STYLE_NINI_SUCCESS] = {nini_success, 1200, 8, false},
	[LED_STYLE_NINI_PROGRESS] = {nini_progress, 1200, 2, false},
	[LED_STYLE_NINI_LINK_LIVE] = {nini_link_live, 20000, 4, false},
	[LED_STYLE_NINI_LINK_WAIT] = {nini_link_wait, 20000, 7, false},
#endif
	[LED_STYLE_HOP_SUCCESS] = {hop_success, LED_HOP_SUCCESS_DURATION_MS, 2, false},
};
_Static_assert(sizeof(timelines) / sizeof(timelines[0]) == LED_STYLE_COUNT, "LED style missing timeline");

/* Ordinary EXIT keeps its smoothstep easing; BREATHE uses the historical
 * piecewise electrical shape below. Neither is an optical gamma claim. */
static uint16_t ramp_value(uint32_t elapsed_ms, uint32_t duration_ms)
{
	uint64_t numerator = (uint64_t)elapsed_ms * elapsed_ms * (3U * duration_ms - 2U * elapsed_ms) * 10000U;
	uint64_t denominator = (uint64_t)duration_ms * duration_ms * duration_ms;
	return numerator / denominator;
}

/* Historical breathing anchors (normalized x,y): (0,0), (.4,.6),
 * (.6,.8), (.8,.95), (1,1). Rescale to the existing 2s half-ramp;
 * DOWN evaluates this same function at remaining time, never 1-f(elapsed). */
static uint16_t breathe_value(uint32_t elapsed_ms, uint32_t duration_ms)
{
	uint32_t value = elapsed_ms * 10000U / duration_ms;
	if (value < 4000) {
		return value * 3U / 2U;
	}
	if (value < 6000) {
		return value + 2000U;
	}
	if (value < 8000) {
		return (value - 6000U) * 3U / 4U + 8000U;
	}
	return (value - 8000U) / 4U + 9500U;
}

struct led_envelope led_timeline(enum led_style style, uint32_t elapsed_ms, bool gpio, bool finite)
{
	struct led_envelope out = {.next_ms = UINT32_MAX};
	if ((unsigned)style >= LED_STYLE_COUNT) {
		out.complete = true;
		return out;
	}
	if (style == LED_STYLE_BUTTON_HOLD) {
#if CONFIG_NINI_LED_DAILY
		/* nini 分区预告（P2d）：按住 <1.2s 常亮 value 8000（蓝 80%）；≥1.2s 100/100ms 方波。
		 * 分区颜色（role）由 worker 按按住时长改写：蓝→绿→蓝→红。 */
		if (elapsed_ms < LED_BUTTON_HOLD_MS) {
			out.value_pptt = 8000;
			out.next_ms = LED_BUTTON_HOLD_MS - elapsed_ms;
			return out;
		}
		uint32_t phase = elapsed_ms % 200U;
		out.value_pptt = phase < 100 ? 10000 : 0;
		out.next_ms = phase < 100 ? 100 - phase : 200 - phase;
		return out;
#else
		if (elapsed_ms < LED_BUTTON_HOLD_MS) {
			out.value_pptt = 10000;
			out.next_ms = LED_BUTTON_HOLD_MS - elapsed_ms;
			return out;
		}
		uint32_t exit_age = elapsed_ms - LED_BUTTON_HOLD_MS;
		if (exit_age < LED_MANUAL_EXIT_VISUAL_MS) {
			return led_timeline(LED_STYLE_MANUAL_EXIT, exit_age, gpio, true);
		}
		uint32_t phase = (exit_age - LED_MANUAL_EXIT_VISUAL_MS) % 1000U;
		out.value_pptt = phase < 500 ? 10000 : 0;
		out.next_ms = phase < 500 ? 500 - phase : 1000 - phase;
		return out;
#endif
	}
	const struct timeline *line = &timelines[style];
	if (line->hold) {
		out.value_pptt = 10000;
		return out;
	}
	if ((finite || style == LED_STYLE_MANUAL_EXIT) && elapsed_ms >= line->period_ms) {
		out.complete = true;
		return out;
	}
	uint32_t phase_ms = elapsed_ms % line->period_ms;
	const struct segment *segments = line->segments;
	uint8_t count = line->count;
	if (gpio) {
		if (style == LED_STYLE_BREATHE) {
			segments = breathe_gpio;
			count = 2;
		}
		if (style == LED_STYLE_EXIT) {
			segments = exit_gpio;
			count = 2;
		}
		if (style == LED_STYLE_MANUAL_EXIT) {
			segments = manual_exit_gpio;
			count = 3;
		}
	}
	for (uint8_t i = 0; i < count; ++i) {
		const struct segment *segment = &segments[i];
		if (phase_ms >= segment->duration_ms) {
			phase_ms -= segment->duration_ms;
			continue;
		}
		out.next_ms = segment->duration_ms - phase_ms;
		switch (segment->kind) {
		case SEGMENT_ON:
			out.value_pptt = 10000;
			break;
		case SEGMENT_OFF:
			break;
		case SEGMENT_UP:
			out.value_pptt = breathe_value(phase_ms, segment->duration_ms);
			out.fading = true;
			break;
		case SEGMENT_DOWN:
			out.value_pptt = style == LED_STYLE_BREATHE
				? breathe_value(segment->duration_ms - phase_ms, segment->duration_ms)
				: ramp_value(segment->duration_ms - phase_ms, segment->duration_ms);
			out.fading = true;
			break;
		case SEGMENT_LINEAR_DOWN:
			out.value_pptt = (segment->duration_ms - phase_ms) * 10000U / segment->duration_ms;
			out.fading = true;
			break;
		case SEGMENT_LINEAR_UP:
			out.value_pptt = phase_ms * 10000U / segment->duration_ms;
			out.fading = true;
			break;
		}
		if (out.fading && out.next_ms > LED_FRAME_MS) {
			out.next_ms = LED_FRAME_MS;
		}
		return out;
	}
	out.complete = true;
	return out;
}

struct led_envelope led_timeline_behavior(
	const struct led_behavior *behavior, uint32_t elapsed_ms, bool gpio, bool finite
)
{
	if (!behavior || (finite && elapsed_ms >= behavior->duration_ms)) {
		return (struct led_envelope){.next_ms = UINT32_MAX, .complete = true};
	}
	/* A semantic wall window may span several identical cycles (identify).
	 * Completion belongs to the descriptor, never to a special glyph. */
	return led_timeline(behavior->style, elapsed_ms, gpio, false);
}

struct led_envelope led_timeline_button_count(uint32_t count, uint32_t elapsed_ms)
{
	if (!count || count > LED_BUTTON_GROUP_MAX || elapsed_ms >= count * LED_BUTTON_CYCLE_MS) {
		return (struct led_envelope){.next_ms = UINT32_MAX, .complete = true};
	}
#if CONFIG_NINI_LED_DAILY
	/* nini 连击确认（P2d）：150ms 亮/150ms 灭 × n；role 由 worker 按 count 改写（2 绿 3 蓝）。 */
	if (elapsed_ms >= count * 300U) {
		return (struct led_envelope){.next_ms = UINT32_MAX, .complete = true};
	}
	uint32_t phase_ms = elapsed_ms % 300U;
	return (struct led_envelope){
		.value_pptt = phase_ms < 150 ? 10000 : 0,
		.next_ms = phase_ms < 150 ? 150 - phase_ms : 300 - phase_ms
	};
#else
	/* Exact N-count confirmations stay at 2Hz, independent of finite ACK glyphs. */
	uint32_t phase_ms = elapsed_ms % LED_BUTTON_CYCLE_MS;
	return (struct led_envelope){
		.value_pptt = phase_ms < 80 ? 10000 : 0,
		.next_ms = phase_ms < 80 ? 80 - phase_ms : LED_BUTTON_CYCLE_MS - phase_ms
	};
#endif
}
