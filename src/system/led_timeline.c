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
 * 工作绿起伏 @0s（1200 升+1200 降，灭至 20s）/ 低电红（750+750，灭至 6s）/
 * 故障红深呼吸（600+600，灭至 5s）/ OTA 蓝快呼吸（600+600 连续）/
 * 完成全彩闪（150/150×4）/ OTA 屏蔽提示绿三角（600+600 一次）。 */
static const struct segment nini_work[] = {{1200, SEGMENT_LINEAR_UP}, {1200, SEGMENT_LINEAR_DOWN}, {17600, SEGMENT_OFF}};
static const struct segment nini_low[] = {{750, SEGMENT_LINEAR_UP}, {750, SEGMENT_LINEAR_DOWN}, {4500, SEGMENT_OFF}};
static const struct segment nini_fault[] = {{600, SEGMENT_LINEAR_UP}, {600, SEGMENT_LINEAR_DOWN}, {3800, SEGMENT_OFF}};
static const struct segment nini_ota[] = {{600, SEGMENT_LINEAR_UP}, {600, SEGMENT_LINEAR_DOWN}};
static const struct segment nini_success[] = {
	{150, SEGMENT_ON}, {150, SEGMENT_OFF}, {150, SEGMENT_ON}, {150, SEGMENT_OFF},
	{150, SEGMENT_ON}, {150, SEGMENT_OFF}, {150, SEGMENT_ON}, {150, SEGMENT_OFF}
};
static const struct segment nini_progress[] = {{600, SEGMENT_LINEAR_UP}, {600, SEGMENT_LINEAR_DOWN}};
#endif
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
	/* NINI_CHARGING 走特判（非零基线微呼吸），无段表 */
	[LED_STYLE_NINI_LOW] = {nini_low, 6000, 3, false},
	[LED_STYLE_NINI_FAULT] = {nini_fault, 5000, 3, false},
	[LED_STYLE_NINI_OTA] = {nini_ota, 1200, 2, false},
	[LED_STYLE_NINI_SUCCESS] = {nini_success, 1200, 8, false},
	[LED_STYLE_NINI_PROGRESS] = {nini_progress, 1200, 2, false},
#endif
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
	}
#if CONFIG_NINI_LED_DAILY
	if (style == LED_STYLE_NINI_CHARGING) {
		/* 充电红呼吸（2026-12-16 上板反馈调强：原 1200±250/3s 太弱看不出）：
		 * 基线 600、三角摆动 0..2600（1000 升 1000 降）、周期 2000ms → 600..3200
		 * （ledbright 25% 下占空 1.5%..8%，明显但克制）。段表表达不了基线偏移 → 特判。 */
		uint32_t phase = elapsed_ms % 2000U;
		uint32_t wob = phase < 1000U ? phase * 2600U / 1000U : (2000U - phase) * 2600U / 1000U;
		out.value_pptt = 600 + wob;
		out.next_ms = LED_FRAME_MS;
		out.fading = true;
		return out;
	}
#endif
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
	/* Exact N-count confirmations stay at 2Hz, independent of finite ACK glyphs. */
	uint32_t phase_ms = elapsed_ms % LED_BUTTON_CYCLE_MS;
	return (struct led_envelope){
		.value_pptt = phase_ms < 80 ? 10000 : 0,
		.next_ms = phase_ms < 80 ? 80 - phase_ms : LED_BUTTON_CYCLE_MS - phase_ms
	};
}
