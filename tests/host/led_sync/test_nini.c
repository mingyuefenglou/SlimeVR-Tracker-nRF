/* nini 日常族（Phase 2 P2b）状态轨夹具：背景映射/墙钟栅格/换形语义/时间轴/运行期因子。
 * 直接用 test_runtime.h 的真 led.c+policy+behavior+timeline（桩 hw/retained/sensor/ota）。
 * 编译：-DCONFIG_NINI_LED_DAILY=1（见 Makefile test_nini 目标）。 */
#include "test_runtime.h"

#if !CONFIG_NINI_LED_DAILY
#error "test_nini requires -DCONFIG_NINI_LED_DAILY=1"
#endif

/* 背景映射 + 充满静默 + 低电背景层（e->low 永不置位，事件不被压） */
static void test_background_mapping(void)
{
	host_reset(LED_CAP_TRI_DISCRETE);
	/* 电池常态 → 工作绿起伏；墙钟栅格 origin=0 */
	host_step(5000);
	assert(engine.winner.semantic == LED_NINI_WORK);
	assert(engine.winner.priority == LED_PRIORITY_BACKGROUND);
	assert(engine.winner.origin_ms == 0);

	/* 充电 → 红呼吸（NEGATIVE，基线顺时针 600..3200） */
	led_power_publish(LED_POWER_CHARGING, false);
	host_step(5100);
	assert(engine.winner.semantic == LED_CHARGING);
	const struct led_behavior *behavior = led_behavior_get(LED_CHARGING);
	assert(behavior->style == LED_STYLE_NINI_CHARGING && behavior->role == LED_ROLE_NEGATIVE);
	assert(host_value == 600 && host_role == LED_ROLE_NEGATIVE);

	/* 充满 → 绿 40% 常亮（SOLID + POSITIVE + level 4000） */
	led_power_publish(LED_POWER_CHARGED, false);
	host_step(5200);
	assert(engine.winner.semantic == LED_CHARGED);
	assert(host_role == LED_ROLE_POSITIVE && host_level == 4000 && host_value == 10000);

	/* 充满 + 静默 → 状态轨熄灭（全黑） */
	led_nini_power_quiet(true);
	host_step(5300);
	assert(engine.winner.semantic == LED_NONE && host_value == 0);

	/* 静默只压 CHARGED：静默中回到充电 → 红呼吸照常 */
	led_power_publish(LED_POWER_CHARGING, false);
	host_step(5400);
	assert(engine.winner.semantic == LED_CHARGING && host_value == 600);
	led_nini_power_quiet(false);

	/* 低电 → 背景层 LOW_BATTERY（红弱呼吸 6s 峰 800）；e->low 永不置位 */
	led_power_publish(LED_POWER_BATTERY, true);
	host_step(5500);
	assert(engine.winner.semantic == LED_LOW_BATTERY);
	assert(!engine.low && !engine.low_active && engine.nini_low);
	behavior = led_behavior_get(LED_LOW_BATTERY);
	assert(behavior->priority == LED_PRIORITY_BACKGROUND);
	assert(behavior->role == LED_ROLE_NEGATIVE && behavior->level == 800);

	/* 低电不压事件（上游 LOW 窗口已废）：SUCCESS 照常受理上屏 */
	assert(led_request_event(LED_OWNER_SYSTEM, 9, 9, LED_SUCCESS) == LED_ADMITTED);
	host_step(5600);
	assert(engine.winner.semantic == LED_SUCCESS);
	assert(engine.winner.priority == LED_PRIORITY_EVENT);
	host_step(6150); /* 600ms 黑间隔窗后：全彩闪第一拍 */
	assert(host_value == 10000 && host_role == LED_ROLE_FULL && host_level == LED_LEVEL_NOTICE);

	/* 事件完结回低电；低电恢复回工作起伏，栅格相位不重启（origin 恒 0） */
	host_step(7400);
	assert(engine.winner.semantic == LED_LOW_BATTERY);
	led_power_publish(LED_POWER_BATTERY, false);
	host_step(8000);
	assert(engine.winner.semantic == LED_NINI_WORK && engine.winner.origin_ms == 0);
}

/* 换形语义：开机绿/故障深呼吸/SAFETY/OTA 蓝 */
static void test_reshaped_semantics(void)
{
	host_reset(LED_CAP_TRI_DISCRETE);
	/* 开机绿常亮 1.2s（顶格 POSITIVE + SOLID），之后落工作起伏 */
	led_startup();
	host_step(50);
	assert(engine.winner.semantic == LED_STARTUP);
	const struct led_behavior *behavior = led_behavior_get(LED_STARTUP);
	assert(behavior->role == LED_ROLE_POSITIVE && behavior->style == LED_STYLE_SOLID);
	assert(host_value == 10000 && host_level == LED_LEVEL_NOTICE);
	host_step(1300);
	assert(engine.winner.semantic == LED_NINI_WORK);

	/* 故障红深呼吸（只亮红灯：role NEGATIVE，5s 峰 4000） */
	led_fault_publish(LED_OWNER_SENSOR, LED_FAULT_SENSOR, 0);
	host_step(1400);
	assert(engine.winner.semantic == LED_SENSOR_FAULT);
	assert(engine.winner.priority == LED_PRIORITY_FAULT);
	behavior = led_behavior_get(LED_SENSOR_FAULT);
	assert(behavior->style == LED_STYLE_NINI_FAULT && behavior->role == LED_ROLE_NEGATIVE && behavior->level == 4000);
	led_fault_publish(LED_OWNER_SENSOR, LED_FAULT_SAFETY, 0);
	host_step(1500);
	assert(engine.winner.semantic == LED_SAFETY_FAULT);
	assert(led_behavior_get(LED_SAFETY_FAULT)->priority == LED_PRIORITY_SAFETY);
	led_fault_publish(LED_OWNER_SENSOR, LED_FAULT_NONE, 0);
	host_step(1600);
	assert(engine.winner.semantic == LED_NINI_WORK);

	/* OTA 蓝快呼吸（TASK 优先级压背景；role LINK 峰 7000，1.2s 周期） */
	led_operation_publish(LED_OWNER_SENSOR, true, false);
	host_step(1700);
	assert(engine.winner.semantic == LED_OTA_ACTIVE);
	behavior = led_behavior_get(LED_OTA_ACTIVE);
	assert(behavior->style == LED_STYLE_NINI_OTA && behavior->role == LED_ROLE_LINK && behavior->level == 7000);
	led_operation_publish(LED_OWNER_SENSOR, false, false);
	host_step(1800);
	assert(engine.winner.semantic == LED_NINI_WORK);
}

/* 事件：SUCCESS 全彩闪 + PROGRESS 绿三角（P2d 接线，本轮验证语义/行为/受理） */
static void test_nini_events(void)
{
	host_reset(LED_CAP_TRI_DISCRETE);
	host_step(5000);
	assert(engine.winner.semantic == LED_NINI_WORK && host_value == 0);
	assert(led_request_event(LED_OWNER_SYSTEM, 1, 1, LED_SUCCESS) == LED_ADMITTED);
	host_step(5050);
	assert(engine.winner.semantic == LED_SUCCESS && host_value == 0); /* 黑间隔窗内 */
	host_step(5650);
	assert(host_value == 10000 && host_role == LED_ROLE_FULL);
	host_step(7000);
	assert(engine.winner.semantic == LED_NINI_WORK && engine.winner.origin_ms == 0);

	assert(led_request_event(LED_OWNER_SYSTEM, 2, 2, LED_NINI_PROGRESS) == LED_ADMITTED);
	host_step(7050);
	assert(engine.winner.semantic == LED_NINI_PROGRESS);
	const struct led_behavior *behavior = led_behavior_get(LED_NINI_PROGRESS);
	assert(behavior->role == LED_ROLE_POSITIVE && behavior->level == 7000);
	assert(behavior->style == LED_STYLE_NINI_PROGRESS && behavior->priority == LED_PRIORITY_EVENT);
	host_step(8900);
	assert(engine.winner.semantic == LED_NINI_WORK);
}

/* 时间轴锚点（形状逐值复刻旧分支线性三角/微呼吸/方波） */
static void test_timeline_anchors(void)
{
	/* 工作绿：1200 线性升 + 1200 线性降，灭至 20s 栅格 */
	assert(led_timeline(LED_STYLE_NINI_WORK, 0, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_WORK, 600, false, false).value_pptt == 5000);
	assert(led_timeline(LED_STYLE_NINI_WORK, 1200, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_NINI_WORK, 1800, false, false).value_pptt == 5000);
	assert(led_timeline(LED_STYLE_NINI_WORK, 2400, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_WORK, 5000, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_WORK, 20000 + 1200, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_NINI_WORK, 600, false, false).fading);
	struct led_envelope envelope = led_timeline(LED_STYLE_NINI_WORK, 5000, false, false);
	assert(!envelope.fading && envelope.next_ms == 15000);

	/* 充电红呼吸：基线 600，三角摆动 +2600（2s 周期，2026-12-16 调强） */
	assert(led_timeline(LED_STYLE_NINI_CHARGING, 0, false, false).value_pptt == 600);
	assert(led_timeline(LED_STYLE_NINI_CHARGING, 500, false, false).value_pptt == 1900);
	assert(led_timeline(LED_STYLE_NINI_CHARGING, 1000, false, false).value_pptt == 3200);
	assert(led_timeline(LED_STYLE_NINI_CHARGING, 1500, false, false).value_pptt == 1900);
	assert(led_timeline(LED_STYLE_NINI_CHARGING, 1999, false, false).value_pptt == 602);
	assert(led_timeline(LED_STYLE_NINI_CHARGING, 2000, false, false).value_pptt == 600);
	assert(led_timeline(LED_STYLE_NINI_CHARGING, 500, false, false).fading);

	/* 故障红深呼吸：600 升 600 降，灭至 5s */
	assert(led_timeline(LED_STYLE_NINI_FAULT, 300, false, false).value_pptt == 5000);
	assert(led_timeline(LED_STYLE_NINI_FAULT, 600, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_NINI_FAULT, 1200, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_FAULT, 3000, false, false).value_pptt == 0);

	/* 低电红：750 升 750 降，灭至 6s */
	assert(led_timeline(LED_STYLE_NINI_LOW, 750, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_NINI_LOW, 1500, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_LOW, 5000, false, false).value_pptt == 0);

	/* OTA 蓝：连续 600 升 600 降 */
	assert(led_timeline(LED_STYLE_NINI_OTA, 0, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_OTA, 600, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_NINI_OTA, 1200, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_OTA, 1800, false, false).value_pptt == 10000);

	/* 全彩闪：150 亮/150 灭 ×4 */
	assert(led_timeline(LED_STYLE_NINI_SUCCESS, 149, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_NINI_SUCCESS, 150, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_SUCCESS, 1049, false, false).value_pptt == 10000); /* 第 4 拍末 */
	assert(led_timeline(LED_STYLE_NINI_SUCCESS, 1050, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_SUCCESS, 1200, false, false).value_pptt == 10000); /* 循环段表 */
	assert(led_timeline_behavior(led_behavior_get(LED_SUCCESS), 1200, false, true).complete);

	/* 屏蔽提示：绿三角一次 600+600 */
	assert(led_timeline(LED_STYLE_NINI_PROGRESS, 600, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_NINI_PROGRESS, 1200, false, false).value_pptt == 0);
}

/* 运行期因子：静止降亮（OTA 豁免）/等待上限/亮度与映射 API */
static void test_runtime_factors(void)
{
	host_reset(LED_CAP_TRI_DISCRETE);
	host_rest_duration_ms = 181000;
	host_step(1000);
	assert(host_nini_dim == 800); /* 静止降亮：峰 1% 占空（正常 12.5% × 8%） */
	host_ota_active = true; /* OTA 豁免 */
	host_step(1100);
	assert(host_nini_dim == 10000);
	host_ota_active = false;
	host_step(1200);
	assert(host_nini_dim == 800);
	host_rest_duration_ms = 0;
	host_step(1300);
	assert(host_nini_dim == 10000);

	/* 静帧（充满常亮）也把 worker 等待压到 ≤500ms，保证降亮进出及时 */
	led_power_publish(LED_POWER_CHARGED, false);
	uint32_t wait = host_step(2000);
	assert(wait <= 500);
	led_power_publish(LED_POWER_BATTERY, false);

	/* 亮度 API：写运行期上限 + retained，钳 100 */
	led_nini_set_brightness(25);
	assert(host_nini_global == 2500 && retained->led_bright == 25);
	led_nini_set_brightness(200);
	assert(host_nini_global == 10000 && retained->led_bright == 100);
	assert(led_nini_get_brightness() == 100);
	led_nini_set_brightness(25);

	/* 映射 API：retained 域 0..2 → DT 域 1..3；非法排列拒绝且不改现状 */
	uint8_t bind[3] = {2, 1, 0};
	assert(led_nini_set_map(bind));
	assert(host_nini_map[0] == 3 && host_nini_map[1] == 2 && host_nini_map[2] == 1);
	assert(retained->led_bind[0] == 2 && retained->led_bind[1] == 1 && retained->led_bind[2] == 0);
	uint8_t back[3];
	led_nini_get_map(back);
	assert(back[0] == 2 && back[1] == 1 && back[2] == 0);
	uint8_t bad[3] = {0, 0, 1};
	assert(!led_nini_set_map(bad));
	assert(host_nini_map[0] == 3);
	assert(led_nini_set_map((uint8_t[]){0, 1, 2}));
}

int main(void)
{
	test_background_mapping();
	test_reshaped_semantics();
	test_nini_events();
	test_timeline_anchors();
	test_runtime_factors();
	puts("nini daily LED: background mapping/wall grid/reshaped semantics/timeline/runtime factors passed");
	return 0;
}
