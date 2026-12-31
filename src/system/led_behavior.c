#include "led_internal.h"

/* Presentation descriptors carry no semantic identity. Truly identical facts
 * share readonly storage; the byte map retains their distinct business names. */
enum behavior_id {
	BEHAVIOR_ACK,
	BEHAVIOR_CANCELLED,
	BEHAVIOR_SUCCESS,
	BEHAVIOR_NEGATIVE,
	BEHAVIOR_PARTIAL,
	BEHAVIOR_PAIRING,
	BEHAVIOR_LINK,
	BEHAVIOR_READY,
	BEHAVIOR_STILL,
	BEHAVIOR_MOVE,
	BEHAVIOR_PROCESSING,
	BEHAVIOR_OTA,
	BEHAVIOR_HEATED,
	BEHAVIOR_MAINTENANCE,
	BEHAVIOR_TEST,
	BEHAVIOR_INITIALIZING,
	BEHAVIOR_CHARGING,
	BEHAVIOR_CHARGED,
	BEHAVIOR_LOW,
	BEHAVIOR_FAULT,
	BEHAVIOR_SAFETY,
	BEHAVIOR_IDENTIFY,
	BEHAVIOR_EXIT,
	BEHAVIOR_BUTTON_HOLD,
	BEHAVIOR_MANUAL_EXIT,
	BEHAVIOR_STARTUP,
#if CONFIG_NINI_LED_DAILY
	BEHAVIOR_NINI_WORK,
	BEHAVIOR_NINI_CHARGING,
	BEHAVIOR_NINI_CHARGED,
	BEHAVIOR_NINI_LOW,
	BEHAVIOR_NINI_FAULT,
	BEHAVIOR_NINI_SAFETY,
	BEHAVIOR_NINI_OTA,
	BEHAVIOR_NINI_SUCCESS,
	BEHAVIOR_NINI_STARTUP,
	BEHAVIOR_NINI_PROGRESS,
	BEHAVIOR_NINI_LINK_LIVE,
	BEHAVIOR_NINI_LINK_WAIT,
	BEHAVIOR_NINI_CAL_PROGRESS,
	BEHAVIOR_NINI_EXIT,
	BEHAVIOR_NINI_MANUAL_EXIT,
#endif
	BEHAVIOR_HOP_SUCCESS,
	BEHAVIOR_COUNT
};
/* 换台成功仅 NINI 日常构建使用全彩角色；非 NINI 构建保留占位描述符。 */
#if CONFIG_NINI_LED_DAILY
#define BEHAVIOR_HOP_SUCCESS_ROLE LED_ROLE_FULL
#else
#define BEHAVIOR_HOP_SUCCESS_ROLE LED_ROLE_NEUTRAL
#endif
static const struct led_behavior behaviors[] = {
	[BEHAVIOR_ACK] = {
		.style = LED_STYLE_SHORT, .role = LED_ROLE_INTERACTION, .level = LED_LEVEL_TASK,
		.extent = LED_FINITE, .duration_ms = 800, .ttl_ms = 2000, .priority = LED_PRIORITY_EVENT, .result_rank = 2
	},
	[BEHAVIOR_CANCELLED] = {
		.style = LED_STYLE_SHORT, .role = LED_ROLE_NEUTRAL, .level = LED_LEVEL_TASK,
		.extent = LED_FINITE, .duration_ms = 800, .ttl_ms = 3000, .priority = LED_PRIORITY_EVENT, .result_rank = 2
	},
	[BEHAVIOR_SUCCESS] = {
		.style = LED_STYLE_SUCCESS, .role = LED_ROLE_POSITIVE, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = 2000, .ttl_ms = 4000, .priority = LED_PRIORITY_EVENT, .result_rank = 1
	},
	[BEHAVIOR_NEGATIVE] = {
		.style = LED_STYLE_DOUBLE, .role = LED_ROLE_NEGATIVE, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = 1200, .ttl_ms = 6000, .priority = LED_PRIORITY_EVENT
	},
	[BEHAVIOR_PARTIAL] = {
		.style = LED_STYLE_DOUBLE, .role = LED_ROLE_POWER, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = 1200, .ttl_ms = 6000, .priority = LED_PRIORITY_EVENT
	},
	[BEHAVIOR_PAIRING] = {
		.style = LED_STYLE_LINK, .role = LED_ROLE_LINK, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 2000, .priority = LED_PRIORITY_PAIRING
	},
	[BEHAVIOR_LINK] = {
		.style = LED_STYLE_LINK, .role = LED_ROLE_LINK, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 2000, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_READY] = {
		.style = LED_STYLE_READY, .role = LED_ROLE_POSITIVE, .level = LED_LEVEL_BACKGROUND,
		.extent = LED_LOOP, .duration_ms = 10000, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_STILL] = {
		.style = LED_STYLE_SOLID, .role = LED_ROLE_INTERACTION, .level = LED_LEVEL_TASK,
		.extent = LED_HOLD, .priority = LED_PRIORITY_TASK, .task_rank = 2
	},
	[BEHAVIOR_MOVE] = {
		.style = LED_STYLE_MOVE, .role = LED_ROLE_ACTIVITY, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 2000, .priority = LED_PRIORITY_TASK, .task_rank = 2
	},
	[BEHAVIOR_PROCESSING] = {
		.style = LED_STYLE_BREATHE, .role = LED_ROLE_ACTIVITY, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_TASK, .task_rank = 2
	},
	[BEHAVIOR_OTA] = {
		.style = LED_STYLE_BREATHE, .role = LED_ROLE_ACTIVITY, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_TASK, .task_rank = 1
	},
	[BEHAVIOR_HEATED] = {
		.style = LED_STYLE_BREATHE, .role = LED_ROLE_POWER, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_TASK, .task_rank = 3
	},
	[BEHAVIOR_MAINTENANCE] = {
		.style = LED_STYLE_BREATHE, .role = LED_ROLE_ACTIVITY, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_TASK, .task_rank = 4
	},
	[BEHAVIOR_TEST] = {
		.style = LED_STYLE_BREATHE, .role = LED_ROLE_ACTIVITY, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_TASK, .task_rank = 5
	},
	[BEHAVIOR_INITIALIZING] = {
		.style = LED_STYLE_BREATHE, .role = LED_ROLE_INTERACTION, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_TASK, .task_rank = 6
	},
	[BEHAVIOR_CHARGING] = {
		.style = LED_STYLE_BREATHE, .role = LED_ROLE_POWER, .level = LED_LEVEL_TASK,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_CHARGED] = {
		.style = LED_STYLE_SOLID, .role = LED_ROLE_POSITIVE, .level = LED_LEVEL_BACKGROUND,
		.extent = LED_HOLD, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_LOW] = {
		.style = LED_STYLE_LOW, .role = LED_ROLE_POWER, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = 2000, .priority = LED_PRIORITY_LOW
	},
	[BEHAVIOR_FAULT] = {
		.style = LED_STYLE_WARNING, .role = LED_ROLE_NEGATIVE, .level = LED_LEVEL_NOTICE,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_FAULT
	},
	[BEHAVIOR_SAFETY] = {
		.style = LED_STYLE_WARNING, .role = LED_ROLE_NEGATIVE, .level = LED_LEVEL_NOTICE,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_SAFETY
	},
	[BEHAVIOR_IDENTIFY] = {
		.style = LED_STYLE_MOVE, .role = LED_ROLE_INTERACTION, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = 6000, .ttl_ms = 6000, .priority = LED_PRIORITY_IDENTIFY
	},
	[BEHAVIOR_EXIT] = {
		.style = LED_STYLE_EXIT, .role = LED_ROLE_NEUTRAL, .level = LED_LEVEL_TASK,
		.extent = LED_FINITE, .duration_ms = 800, .priority = LED_PRIORITY_TASK
	},
	[BEHAVIOR_BUTTON_HOLD] = {
		.style = LED_STYLE_BUTTON_HOLD, .role = LED_ROLE_INTERACTION, .level = LED_LEVEL_NOTICE,
		.extent = LED_HOLD, .priority = LED_PRIORITY_TASK
	},
	[BEHAVIOR_MANUAL_EXIT] = {
		.style = LED_STYLE_MANUAL_EXIT, .role = LED_ROLE_INTERACTION, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = LED_MANUAL_EXIT_VISUAL_MS, .priority = LED_PRIORITY_TASK
	},
	[BEHAVIOR_STARTUP] = {
		.style = LED_STYLE_STARTUP, .role = LED_ROLE_NEUTRAL, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = LED_STARTUP_VISUAL_MS, .priority = LED_PRIORITY_TASK
	},
#if CONFIG_NINI_LED_DAILY
	/* nini 日常族（形状参数逐值复刻旧分支 nini-5883；峰值由 level 承载） */
	[BEHAVIOR_NINI_WORK] = { /* 工作绿起伏：20s 栅格 @0s 三角 1200+1200 峰 5000（与蓝心跳等权交替；v35 退回原计划） */
		.style = LED_STYLE_NINI_WORK, .role = LED_ROLE_POSITIVE, .level = 5000,
		.extent = LED_LOOP, .duration_ms = 20000, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_NINI_CHARGING] = { /* 充电红 5s 循环（1.8 升/2.4 降/0.8 灭），峰 60% 刻度（默认下 15% 占空） */
		.style = LED_STYLE_NINI_CHARGE_CYCLE, .role = LED_ROLE_NEGATIVE, .level = 6000,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_NINI_CHARGED] = { /* 充满绿 同款 5s 循环，峰 100% 刻度（默认下 25% 占空） */
		.style = LED_STYLE_NINI_CHARGE_CYCLE, .role = LED_ROLE_POSITIVE, .level = LED_LEVEL_NOTICE,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_NINI_LOW] = { /* 低电红弱呼吸：6s 峰 800，移到背景层（最低优先槽） */
		.style = LED_STYLE_NINI_LOW, .role = LED_ROLE_NEGATIVE, .level = 800,
		.extent = LED_LOOP, .duration_ms = 6000, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_NINI_FAULT] = { /* 故障红深呼吸独占：5s 峰 4000（只亮红灯） */
		.style = LED_STYLE_NINI_FAULT, .role = LED_ROLE_NEGATIVE, .level = 4000,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_FAULT
	},
	[BEHAVIOR_NINI_SAFETY] = {
		.style = LED_STYLE_NINI_FAULT, .role = LED_ROLE_NEGATIVE, .level = 4000,
		.extent = LED_LOOP, .duration_ms = 5000, .priority = LED_PRIORITY_SAFETY
	},
	[BEHAVIOR_NINI_OTA] = { /* OTA 蓝快呼吸：1.2s 周期峰 7000 */
		.style = LED_STYLE_NINI_OTA, .role = LED_ROLE_LINK, .level = 7000,
		.extent = LED_LOOP, .duration_ms = 1200, .priority = LED_PRIORITY_TASK, .task_rank = 1
	},
	[BEHAVIOR_NINI_SUCCESS] = { /* 完成全彩闪：150ms 亮/灭 ×4，三通道同写 */
		.style = LED_STYLE_NINI_SUCCESS, .role = LED_ROLE_FULL, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = 1200, .ttl_ms = 4000, .priority = LED_PRIORITY_EVENT, .result_rank = 1
	},
	[BEHAVIOR_NINI_STARTUP] = { /* 开机绿常亮 1.2s（顶格） */
		.style = LED_STYLE_SOLID, .role = LED_ROLE_POSITIVE, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = LED_STARTUP_VISUAL_MS, .priority = LED_PRIORITY_TASK
	},
	[BEHAVIOR_NINI_PROGRESS] = { /* OTA 屏蔽提示：绿 600+600ms 三角一次 峰 7000 */
		.style = LED_STYLE_NINI_PROGRESS, .role = LED_ROLE_POSITIVE, .level = 7000,
		.extent = LED_FINITE, .duration_ms = 1200, .ttl_ms = 3000, .priority = LED_PRIORITY_EVENT
	},
	[BEHAVIOR_NINI_LINK_LIVE] = { /* 链路已连：蓝单拍 @10s（20s 栅格，峰 5000） */
		.style = LED_STYLE_NINI_LINK_LIVE, .role = LED_ROLE_LINK, .level = 5000,
		.extent = LED_LOOP, .duration_ms = 20000, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_NINI_LINK_WAIT] = { /* 未配对/断链：蓝双拍 @10s+@13s（峰 5000） */
		.style = LED_STYLE_NINI_LINK_WAIT, .role = LED_ROLE_LINK, .level = 5000,
		.extent = LED_LOOP, .duration_ms = 20000, .priority = LED_PRIORITY_BACKGROUND
	},
	[BEHAVIOR_NINI_CAL_PROGRESS] = { /* P2e 校准渐变：红→绿随进度（worker 特判双写），HOLD task_rank 2 */
		.style = LED_STYLE_SOLID, .role = LED_ROLE_NEGATIVE, .level = LED_LEVEL_NOTICE,
		.extent = LED_HOLD, .priority = LED_PRIORITY_TASK, .task_rank = 2
	},
	[BEHAVIOR_NINI_EXIT] = { /* 2026-12-19：退出灯语全彩渐灭（远程/命令关机）。
	 * 上游 EXIT/NEUTRAL 在三色离散板回退成红通道（HW_PRIMARY），用户要求全彩。 */
		.style = LED_STYLE_MANUAL_EXIT, .role = LED_ROLE_FULL, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = LED_MANUAL_EXIT_VISUAL_MS, .priority = LED_PRIORITY_TASK
	},
	[BEHAVIOR_NINI_MANUAL_EXIT] = { /* 按键关机/重启/DFU 渐灭：全彩 1.5s */
		.style = LED_STYLE_MANUAL_EXIT, .role = LED_ROLE_FULL, .level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = LED_MANUAL_EXIT_VISUAL_MS, .priority = LED_PRIORITY_TASK
	},
#endif
	[BEHAVIOR_HOP_SUCCESS] = { /* 换台成功：全彩单脉冲 300ms 亮 + 50ms 灭 */
		.style = LED_STYLE_HOP_SUCCESS, .role = BEHAVIOR_HOP_SUCCESS_ROLE,
		.level = LED_LEVEL_NOTICE,
		.extent = LED_FINITE, .duration_ms = LED_HOP_SUCCESS_DURATION_MS,
		.ttl_ms = 3000, .priority = LED_PRIORITY_EVENT, .result_rank = 1
	},
};
/* Dense semantic order makes adding any enum without a map entry a build error. */
#if CONFIG_NINI_LED_DAILY
/* nini 日常族换形：同一语义换到 nini 描述符（非 NINI 构建下行逐位不变）。 */
#define D_SUCCESS BEHAVIOR_NINI_SUCCESS
#define D_OTA BEHAVIOR_NINI_OTA
#define D_CHARGING BEHAVIOR_NINI_CHARGING
#define D_CHARGED BEHAVIOR_NINI_CHARGED
#define D_LOW BEHAVIOR_NINI_LOW
#define D_FAULT BEHAVIOR_NINI_FAULT
#define D_SAFETY BEHAVIOR_NINI_SAFETY
#define D_STARTUP BEHAVIOR_NINI_STARTUP
#define D_EXIT BEHAVIOR_NINI_EXIT
#define D_MANUAL_EXIT BEHAVIOR_NINI_MANUAL_EXIT
#else
#define D_SUCCESS BEHAVIOR_SUCCESS
#define D_OTA BEHAVIOR_OTA
#define D_CHARGING BEHAVIOR_CHARGING
#define D_CHARGED BEHAVIOR_CHARGED
#define D_LOW BEHAVIOR_LOW
#define D_FAULT BEHAVIOR_FAULT
#define D_SAFETY BEHAVIOR_SAFETY
#define D_STARTUP BEHAVIOR_STARTUP
#define D_EXIT BEHAVIOR_EXIT
#define D_MANUAL_EXIT BEHAVIOR_MANUAL_EXIT
#endif
static const uint8_t semantic_behaviors[] = {
	BEHAVIOR_ACK, /* LED_NONE is rejected before lookup */
	BEHAVIOR_ACK, /* LED_INPUT_ACK */
	BEHAVIOR_ACK, /* LED_ACCEPTED */
	BEHAVIOR_ACK, /* LED_STAGE_ACK */
	BEHAVIOR_CANCELLED,
	D_SUCCESS,
	BEHAVIOR_NEGATIVE, /* LED_REJECTED */
	BEHAVIOR_NEGATIVE, /* LED_FAILED */
	BEHAVIOR_PARTIAL,
	BEHAVIOR_PARTIAL, /* LED_APPLIED_NOT_SAVED */
	BEHAVIOR_PAIRING,
	BEHAVIOR_LINK, /* LED_RECONNECTING */
	BEHAVIOR_LINK, /* LED_UNPAIRED_IDLE */
	BEHAVIOR_READY,
	BEHAVIOR_STILL, /* LED_WAIT_STILL */
	BEHAVIOR_STILL, /* LED_COLLECT_STILL */
	BEHAVIOR_MOVE, /* LED_WAIT_MOVE */
	BEHAVIOR_MOVE, /* LED_COLLECT_MOVE */
	BEHAVIOR_PROCESSING,
	D_OTA,
	BEHAVIOR_HEATED,
	BEHAVIOR_MAINTENANCE,
	BEHAVIOR_TEST,
	BEHAVIOR_INITIALIZING,
	D_CHARGING,
	D_CHARGED,
	D_CHARGING, /* LED_EXTERNAL_POWER_UNKNOWN shares appearance, not charging truth */
	D_LOW,
	D_FAULT, /* LED_SENSOR_MISSING */
	D_FAULT, /* LED_SENSOR_FAULT */
	D_FAULT, /* LED_BLOCKING_FAULT */
	D_SAFETY,
	BEHAVIOR_IDENTIFY,
	D_EXIT,
	BEHAVIOR_BUTTON_HOLD,
	D_MANUAL_EXIT,
	D_STARTUP,
#if CONFIG_NINI_LED_DAILY
	BEHAVIOR_NINI_WORK,     /* LED_NINI_WORK */
	BEHAVIOR_NINI_PROGRESS, /* LED_NINI_PROGRESS */
	BEHAVIOR_NINI_LINK_LIVE, /* LED_NINI_LINK_LIVE */
	BEHAVIOR_NINI_LINK_WAIT, /* LED_NINI_LINK_WAIT */
	BEHAVIOR_NINI_CAL_PROGRESS, /* LED_NINI_CAL_PROGRESS */
#endif
	BEHAVIOR_HOP_SUCCESS, /* LED_HOP_SUCCESS */
};
_Static_assert(sizeof(behaviors) / sizeof(behaviors[0]) == BEHAVIOR_COUNT, "LED behavior missing descriptor");
_Static_assert(sizeof(semantic_behaviors) == LED_SEMANTIC_COUNT, "LED semantic missing behavior mapping");

const struct led_behavior *led_behavior_get(enum led_semantic semantic)
{
	if (semantic <= LED_NONE || semantic >= LED_SEMANTIC_COUNT) {
		return NULL;
	}
	return &behaviors[semantic_behaviors[semantic]];
}

#ifdef CONFIG_LED_DEBUG
const char *led_behavior_name(enum led_semantic semantic)
{
	static const char *const names[] = {
		"none", "input_ack", "accepted", "stage_ack", "cancelled", "success", "rejected", "failed",
		"partial", "applied_not_saved", "pairing", "reconnecting", "unpaired_idle", "ready", "wait_still",
		"collect_still", "wait_move", "collect_move", "processing", "ota_active", "heated_active", "maintenance",
		"test_active", "initializing", "charging", "charged", "external_power_unknown", "low_battery",
		"sensor_missing", "sensor_fault", "blocking_fault", "safety_fault", "identify", "exit_pending",
		"button_hold", "manual_exit", "startup"
#if CONFIG_NINI_LED_DAILY
		, "nini_work", "nini_progress", "nini_link_live", "nini_link_wait", "nini_cal_progress"
#endif
		, "hop_success"
	};
	_Static_assert(sizeof(names) / sizeof(names[0]) == LED_SEMANTIC_COUNT, "LED semantic missing debug name");
	return semantic > LED_NONE && semantic < LED_SEMANTIC_COUNT ? names[semantic] : "none";
}
const char *led_style_name(enum led_style style)
{
	static const char *const names[] = {
		"short", "success", "double", "link", "ready", "solid", "move", "breathe", "low", "warning", "exit",
		"manual_exit", "button_hold", "startup"
#if CONFIG_NINI_LED_DAILY
		, "nini_work", "nini_charge_cycle", "nini_low", "nini_fault", "nini_ota", "nini_success", "nini_progress",
		"nini_link_live", "nini_link_wait"
#endif
		, "hop_success"
	};
	_Static_assert(sizeof(names) / sizeof(names[0]) == LED_STYLE_COUNT, "LED style missing debug name");
	return style >= LED_STYLE_SHORT && style < LED_STYLE_COUNT ? names[style] : "invalid";
}
const char *led_role_name(enum led_role role)
{
	static const char *const names[LED_ROLE_COUNT] = {
		"link", "positive", "negative", "power", "neutral", "interaction", "activity"
#if CONFIG_NINI_LED_DAILY
		, "full"
#endif
	};
	return role >= LED_ROLE_LINK && role < LED_ROLE_COUNT ? names[role] : "invalid";
}
const char *led_extent_name(enum led_extent extent)
{
	static const char *const names[] = {"finite", "loop", "hold"};
	return extent >= LED_FINITE && extent <= LED_HOLD ? names[extent] : "invalid";
}
const char *led_level_name(enum led_level level)
{
	switch (level) {
	case LED_LEVEL_BACKGROUND:
		return "background";
	case LED_LEVEL_TASK:
		return "task";
	case LED_LEVEL_NOTICE:
		return "notice";
	default:
		return "invalid";
	}
}
#endif
