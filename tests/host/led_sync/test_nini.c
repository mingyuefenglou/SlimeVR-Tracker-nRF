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

	/* 充电 → 红 5s 循环（1.8 升/2.4 降/0.8 灭），峰 60% 刻度（level 6000 → 默认下 15% 占空） */
	led_power_publish(LED_POWER_CHARGING, false);
	host_step(5100);
	assert(engine.winner.semantic == LED_CHARGING);
	const struct led_behavior *behavior = led_behavior_get(LED_CHARGING);
	assert(behavior->style == LED_STYLE_NINI_CHARGE_CYCLE && behavior->role == LED_ROLE_NEGATIVE);
	assert(behavior->level == 6000);
	assert(host_value == 0 && host_role == LED_ROLE_NEGATIVE && host_level == 6000);
	host_step(6900); /* elapsed 1800：峰值 */
	assert(host_value == 10000 && host_level == 6000);

	/* 充满 → 绿 同款 5s 循环，峰 100% 刻度（level 10000） */
	led_power_publish(LED_POWER_CHARGED, false);
	host_step(7000);
	assert(engine.winner.semantic == LED_CHARGED);
	behavior = led_behavior_get(LED_CHARGED);
	assert(behavior->style == LED_STYLE_NINI_CHARGE_CYCLE && behavior->role == LED_ROLE_POSITIVE);
	assert(behavior->level == LED_LEVEL_NOTICE);
	assert(host_value == 0 && host_role == LED_ROLE_POSITIVE && host_level == LED_LEVEL_NOTICE);
	host_step(8800); /* elapsed 1800：峰值 */
	assert(host_value == 10000 && host_level == LED_LEVEL_NOTICE);

	/* 低电 → 背景层 LOW_BATTERY（红弱呼吸 6s 峰 800）；e->low 永不置位 */
	led_power_publish(LED_POWER_BATTERY, true);
	host_step(8900);
	assert(engine.winner.semantic == LED_LOW_BATTERY);
	assert(!engine.low && !engine.low_active && engine.nini_low);
	behavior = led_behavior_get(LED_LOW_BATTERY);
	assert(behavior->priority == LED_PRIORITY_BACKGROUND);
	assert(behavior->role == LED_ROLE_NEGATIVE && behavior->level == 800);

	/* 低电不压事件（上游 LOW 窗口已废）：SUCCESS 照常受理上屏 */
	assert(led_request_event(LED_OWNER_SYSTEM, 9, 9, LED_SUCCESS) == LED_ADMITTED);
	host_step(8950);
	assert(engine.winner.semantic == LED_SUCCESS);
	assert(engine.winner.priority == LED_PRIORITY_EVENT);
	host_step(9550); /* 600ms 黑间隔窗后：全彩闪第一拍 */
	assert(host_value == 10000 && host_role == LED_ROLE_FULL && host_level == LED_LEVEL_NOTICE);

	/* 事件完结回低电；低电恢复回工作起伏，栅格相位不重启（origin 恒 0） */
	host_step(10800);
	assert(engine.winner.semantic == LED_LOW_BATTERY);
	led_power_publish(LED_POWER_BATTERY, false);
	host_step(11000);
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
	/* 工作绿：1200 线性升 + 1200 线性降，灭至 20s 栅格（v35 退回原计划） */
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

	/* 充电/充满 5s 循环：1.8s 线性升 / 2.4s 线性降 / 0.8s 灭（2026-12-17 重做） */
	assert(led_timeline(LED_STYLE_NINI_CHARGE_CYCLE, 0, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_CHARGE_CYCLE, 900, false, false).value_pptt == 5000);
	assert(led_timeline(LED_STYLE_NINI_CHARGE_CYCLE, 1800, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_NINI_CHARGE_CYCLE, 3000, false, false).value_pptt == 5000);
	assert(led_timeline(LED_STYLE_NINI_CHARGE_CYCLE, 4200, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_CHARGE_CYCLE, 4999, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_CHARGE_CYCLE, 5000, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_CHARGE_CYCLE, 900, false, false).fading);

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

	/* 链路轨：单拍 @10s（蓝 1200+1200 三角，与 WORK 同 20s 栅格错峰） */
	assert(led_timeline(LED_STYLE_NINI_LINK_LIVE, 10000, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_LINK_LIVE, 10600, false, false).value_pptt == 5000);
	assert(led_timeline(LED_STYLE_NINI_LINK_LIVE, 11200, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_NINI_LINK_LIVE, 12400, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_LINK_LIVE, 20000 + 11200, false, false).value_pptt == 10000); /* 20s 栅格循环 */
	/* 双拍 @10s+@13s（中隔 600ms 暗） */
	assert(led_timeline(LED_STYLE_NINI_LINK_WAIT, 10600, false, false).value_pptt == 5000);
	assert(led_timeline(LED_STYLE_NINI_LINK_WAIT, 12400, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_NINI_LINK_WAIT, 13600, false, false).value_pptt == 5000);
	assert(led_timeline(LED_STYLE_NINI_LINK_WAIT, 15400, false, false).value_pptt == 0);

	/* 按住分区预告时间轴（P2d）：<1.2s 常亮 8000；≥1.2s 100/100 方波（role 由 worker 改） */
	assert(led_timeline(LED_STYLE_BUTTON_HOLD, 0, false, false).value_pptt == 8000);
	assert(led_timeline(LED_STYLE_BUTTON_HOLD, 1199, false, false).value_pptt == 8000);
	assert(led_timeline(LED_STYLE_BUTTON_HOLD, 1200, false, false).value_pptt == 10000);
	assert(led_timeline(LED_STYLE_BUTTON_HOLD, 1300, false, false).value_pptt == 0);
	assert(led_timeline(LED_STYLE_BUTTON_HOLD, 1400, false, false).value_pptt == 10000);
}

/* 链路轨（P2c）：双写/压制矩阵/栅格相位 */
static void publish_link_facts(bool paired, bool healthy, bool radio_required)
{
	struct led_connection_facts facts = {
		.healthy = healthy,
		.output_ready = true,
		.radio_required = radio_required,
		.paired = paired,
		.pairing = false,
	};
	led_connection_publish(&facts);
}

static void test_link_track(void)
{
	host_reset(LED_CAP_TRI_DISCRETE);
	host_step(5000);
	assert(engine.winner.semantic == LED_NINI_WORK);
	assert(engine.link_winner.semantic == LED_NONE && !host_dual); /* 无射频需求：单写 */

	/* 配对+健康+射频需求 → WORK（状态轨）+ LINK_LIVE（链路轨）双写 */
	publish_link_facts(true, true, true);
	host_step(11000); /* 墙钟相位 11000：WORK 灭段；LINK_LIVE 升段中（1000/1200） */
	assert(engine.winner.semantic == LED_NINI_WORK);
	assert(engine.link_winner.semantic == LED_NINI_LINK_LIVE);
	assert(host_dual);
	assert(host_role_a == LED_ROLE_POSITIVE && host_level_a == 5000 && host_value_a == 0);
	assert(host_role_b == LED_ROLE_LINK && host_level_b == 5000);
	assert(host_value_b == 10000 * 1000 / 1200);
	host_step(11200); /* 蓝拍峰 */
	assert(host_value_a == 0 && host_value_b == 10000);
	host_step(12400); /* 拍末回 0 */
	assert(host_value_b == 0);

	/* 未配对 → 双拍 WAIT */
	publish_link_facts(false, true, true);
	host_step(12500);
	assert(engine.link_winner.semantic == LED_NINI_LINK_WAIT);
	assert(host_dual && host_role_b == LED_ROLE_LINK && host_level_b == 5000);
	/* 已配对但不健康（断链）→ 也是双拍 WAIT */
	publish_link_facts(true, false, true);
	host_step(12600);
	assert(engine.link_winner.semantic == LED_NINI_LINK_WAIT);
	/* 无射频需求 → 无链路轨，单写 */
	publish_link_facts(true, true, false);
	host_step(12700);
	assert(engine.link_winner.semantic == LED_NONE && !host_dual);

	/* 事件（SUCCESS 全彩闪）压制链路轨 */
	host_reset(LED_CAP_TRI_DISCRETE);
	publish_link_facts(true, true, true);
	host_step(5000);
	assert(host_dual); /* 先用双写确认铺垫 */
	assert(led_request_event(LED_OWNER_SYSTEM, 1, 1, LED_SUCCESS) == LED_ADMITTED);
	host_step(5050);
	assert(engine.winner.semantic == LED_SUCCESS && !host_dual);
	host_step(5650);
	assert(host_value == 10000 && host_role == LED_ROLE_FULL && !host_dual);
	host_step(7000); /* 事件完结回双写 */
	assert(engine.winner.semantic == LED_NINI_WORK && host_dual);

	/* 故障压制链路轨 */
	led_fault_publish(LED_OWNER_SENSOR, LED_FAULT_SENSOR, 0);
	host_step(7100);
	assert(engine.winner.semantic == LED_SENSOR_FAULT && !host_dual);
	led_fault_publish(LED_OWNER_SENSOR, LED_FAULT_NONE, 0);
	host_step(7200);
	assert(engine.winner.semantic == LED_NINI_WORK && host_dual);

	/* OTA（TASK）压制链路轨 */
	led_operation_publish(LED_OWNER_SENSOR, true, false);
	host_step(7300);
	assert(engine.winner.semantic == LED_OTA_ACTIVE && !host_dual);
	led_operation_publish(LED_OWNER_SENSOR, false, false);
	host_step(7400);
	assert(engine.winner.semantic == LED_NINI_WORK && host_dual);

	/* STARTUP 压制链路轨，1.2s 后恢复双写 */
	host_reset(LED_CAP_TRI_DISCRETE);
	publish_link_facts(true, true, true);
	led_startup();
	host_step(50);
	assert(engine.winner.semantic == LED_STARTUP && !host_dual);
	host_step(1300);
	assert(engine.winner.semantic == LED_NINI_WORK && host_dual);

	/* 充电（BACKGROUND）与链路轨并发：红 5s 循环 + 蓝心跳 */
	host_reset(LED_CAP_TRI_DISCRETE);
	publish_link_facts(true, true, true);
	led_power_publish(LED_POWER_CHARGING, false);
	host_step(1000);
	assert(engine.winner.semantic == LED_CHARGING);
	assert(host_dual && host_role_a == LED_ROLE_NEGATIVE && host_level_a == 6000);
	assert(host_role_b == LED_ROLE_LINK && host_level_b == 5000);
}

/* P2d 按钮灯语：分区预告（蓝→绿→蓝→红）+ 连击确认（150/150×n，2 绿 3 蓝）+ 链路轨压制 */
static void test_button_feedback(void)
{
	host_reset(LED_CAP_TRI_DISCRETE);
	publish_link_facts(true, true, true);
	uint32_t gen = led_button_input();
	assert(led_button_hold(gen, true, 1000) == LED_ADMITTED);
	host_step(1100); /* age 100 <1200：蓝 80% 常亮；按住期间链路轨被压 */
	assert(engine.winner.semantic == LED_BUTTON_HOLD);
	assert(host_role == LED_ROLE_LINK && host_value == 8000 && host_level == LED_LEVEL_NOTICE);
	assert(!host_dual);
	host_step(2200); /* age 1200：绿闪窗口 */
	assert(engine.winner.semantic == LED_BUTTON_HOLD);
	assert(host_role == LED_ROLE_POSITIVE && host_value == 10000);
	host_step(7000); /* age 6000：蓝闪 */
	assert(host_role == LED_ROLE_LINK);
	host_step(11000); /* age 10000：红闪 */
	assert(host_role == LED_ROLE_NEGATIVE && host_value == 10000);
	assert(led_button_hold(gen, false, 0) == LED_ADMITTED);
	host_step(12000); /* 松手回双写（WORK+LINK） */
	assert(engine.winner.semantic == LED_NINI_WORK && host_dual);

	/* 连击确认：2 击 → 绿双闪 150/150（120ms 黑间隔后起播） */
	host_reset(LED_CAP_TRI_DISCRETE);
	gen = led_button_input();
	assert(led_button_group(gen, 2) == LED_ADMITTED);
	host_step(100);
	assert(engine.winner.button_count == 2 && host_value == 0); /* 黑间隔窗内 */
	host_step(230); /* origin 220，elapsed 10 → 亮 */
	assert(host_role == LED_ROLE_POSITIVE && host_value == 10000);
	host_step(380); /* elapsed 160 → 灭段 */
	assert(host_value == 0);
	host_step(530); /* elapsed 310：第二击亮段 */
	assert(host_value == 10000 && host_role == LED_ROLE_POSITIVE);
	host_step(820); /* elapsed 600 = 2×300：列车结束 */
	assert(host_value == 0);

	/* 3 击 → 蓝三闪 */
	host_reset(LED_CAP_TRI_DISCRETE);
	gen = led_button_input();
	assert(led_button_group(gen, 3) == LED_ADMITTED);
	host_step(100);
	host_step(230);
	assert(engine.winner.button_count == 3 && host_role == LED_ROLE_LINK && host_value == 10000);
}

/* P2e 校准渐变：prog 0/5000/10000 的红/绿值与 ±10% 摆动；压过 WAIT_MOVE；
 * 被 OTA(rank 1) 压；active=false 回落；链路轨被压（TASK）。 */
static void test_cal_gradient(void)
{
	host_reset(LED_CAP_TRI_DISCRETE);
	publish_link_facts(true, true, true);
	host_step(2000);
	assert(engine.winner.semantic == LED_NINI_WORK && host_dual);

	/* 起飞：prog=0 → 红基准 5000；t=2000 phase 0 → factor 9000 → red=4500, green=0 */
	led_nini_cal_progress(0, true);
	uint32_t wait = host_step(2000);
	assert(wait <= LED_FRAME_MS); /* 渐变动画走帧节拍 */
	assert(engine.winner.semantic == LED_NINI_CAL_PROGRESS);
	assert(engine.winner.priority == LED_PRIORITY_TASK);
	assert(engine.link_winner.semantic == LED_NONE); /* 链路轨被压 */
	assert(host_dual); /* 双轨写：NEGATIVE 红 / POSITIVE 绿，level=NOTICE */
	assert(host_role_a == LED_ROLE_NEGATIVE && host_level_a == LED_LEVEL_NOTICE);
	assert(host_role_b == LED_ROLE_POSITIVE && host_level_b == LED_LEVEL_NOTICE);
	assert(host_value_a == 4500 && host_value_b == 0);
	/* 摆动峰：phase 1000 → factor 11000 → red=5500 */
	host_step(3000);
	assert(host_value_a == 5500 && host_value_b == 0);

	/* prog=5000：红 2500 / 绿 5000 基准（×0.9 = 2250/4500；×1.1 = 2750/5500） */
	led_nini_cal_progress(5000, true);
	host_step(4000);
	assert(host_value_a == 2250 && host_value_b == 4500);
	host_step(5000);
	assert(host_value_a == 2750 && host_value_b == 5500);

	/* prog=10000：红 0、绿 10000 基准（×0.9 = 9000；×1.1 = 11000 钳 10000） */
	led_nini_cal_progress(10000, true);
	host_step(6000);
	assert(host_value_a == 0 && host_value_b == 9000);
	host_step(7000);
	assert(host_value_a == 0 && host_value_b == 10000);

	/* 压过 WAIT_MOVE owner 态（同为 task_rank 2 → 不满足 < best_rank） */
	struct led_token tok = led_begin(LED_OWNER_MAG, led_request_id());
	assert(led_state(tok, 1, LED_WAIT_MOVE) == LED_ADMITTED);
	host_step(7100);
	assert(engine.winner.semantic == LED_NINI_CAL_PROGRESS);
	assert(engine.winner.owner == LED_OWNER_ACC);

	/* OTA（rank 1）仍能压过渐变 */
	led_operation_publish(LED_OWNER_SENSOR, true, false);
	host_step(7200);
	assert(engine.winner.semantic == LED_OTA_ACTIVE && !host_dual);
	led_operation_publish(LED_OWNER_SENSOR, false, false);
	host_step(7300);
	assert(engine.winner.semantic == LED_NINI_CAL_PROGRESS);

	/* active=false 回落：先回 WAIT_MOVE owner 态，清 token 后台恢复 WORK+LINK 双写 */
	led_nini_cal_progress(0, false);
	host_step(7400);
	assert(engine.winner.semantic == LED_WAIT_MOVE);
	assert(led_state(tok, 2, LED_NONE) == LED_ADMITTED);
	host_step(7500);
	assert(engine.winner.semantic == LED_NINI_WORK && host_dual);
}

/* 2026-12-19：退出灯语全彩渐灭——上游 EXIT(NEUTRAL)/MANUAL_EXIT(INTERACTION) 在三色离散板
 * 回退成红通道；NINI 下两语义换 FULL 角色 + MANUAL_EXIT 渐灭样式，按键关机/重启/DFU 与
 * 远程/命令关机统一全彩 1.5s。 */
static void test_exit_full_colour(void)
{
	const struct led_behavior *exit = led_behavior_get(LED_EXIT_PENDING);
	assert(exit->role == LED_ROLE_FULL && exit->style == LED_STYLE_MANUAL_EXIT);
	assert(exit->level == LED_LEVEL_NOTICE && exit->duration_ms == LED_MANUAL_EXIT_VISUAL_MS);
	const struct led_behavior *manual = led_behavior_get(LED_MANUAL_EXIT);
	assert(manual->role == LED_ROLE_FULL && manual->style == LED_STYLE_MANUAL_EXIT);
	assert(manual->level == LED_LEVEL_NOTICE && manual->duration_ms == LED_MANUAL_EXIT_VISUAL_MS);

	host_reset(LED_CAP_TRI_DISCRETE);
	publish_link_facts(true, true, true);
	host_step(5000);
	assert(host_dual); /* 铺垫：WORK+LINK 双写 */
	struct led_token tok = host_begin(LED_OWNER_SYSTEM, LED_MANUAL_EXIT);
	host_step(5000); /* 250ms 灭段内：全暗（但 FULL 轨在位） */
	assert(engine.winner.semantic == LED_MANUAL_EXIT && host_role == LED_ROLE_FULL && host_value == 0);
	host_step(5300); /* 渐灭中：FULL 角色、三通道同写、值递减 */
	assert(host_role == LED_ROLE_FULL && !host_dual);
	assert(host_value > 0 && host_value < 10000);
	host_step(5500);
	assert(host_role == LED_ROLE_FULL && host_value > 0 && host_value < 10000);
	(void)tok;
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

	/* 等待上限：任意状态 worker 返回 ≤500ms（降亮进出及时） */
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

/* 换台成功灯语（v40）：LED_HOP_SUCCESS 全彩单脉冲 300ms 亮 + 50ms 灭；
 * 描述符/时间轴/静止降亮豁免；LED_SUCCESS 4 脉冲保持不变。 */
static void test_hop_success_pulse(void)
{
	const struct led_behavior *hop = led_behavior_get(LED_HOP_SUCCESS);
	assert(hop != NULL);
	assert(hop->style == LED_STYLE_HOP_SUCCESS);
	assert(hop->role == LED_ROLE_FULL);
	assert(hop->level == LED_LEVEL_NOTICE);
	assert(hop->extent == LED_FINITE);
	assert(hop->duration_ms == LED_HOP_SUCCESS_DURATION_MS);
	assert(hop->ttl_ms == 3000);
	assert(hop->priority == LED_PRIORITY_EVENT);
	assert(hop->result_rank == 1);
	assert(LED_HOP_SUCCESS_DURATION_MS == 350U);
	/* LED_SUCCESS 仍映射旧 4 脉冲行为 */
	const struct led_behavior *succ = led_behavior_get(LED_SUCCESS);
	assert(succ->style == LED_STYLE_NINI_SUCCESS && succ->role == LED_ROLE_FULL);
	assert(succ->duration_ms == 1200);

	/* 纯时间轴：0..345ms 采样，仅一个上升沿、亮 300ms、349ms 为 0、350ms 完结 */
	int rises = 0, lit_ms = 0;
	bool prev_lit = false;
	for (uint32_t t = 0; t < 350; t += 5) {
		struct led_envelope env = led_timeline(LED_STYLE_HOP_SUCCESS, t, false, false);
		assert(env.value_pptt == 0 || env.value_pptt == 10000);
		bool lit = env.value_pptt == 10000;
		if (lit && !prev_lit) {
			rises++;
		}
		if (lit) {
			lit_ms += 5;
		}
		prev_lit = lit;
	}
	assert(rises == 1 && lit_ms == 300);
	assert(led_timeline(LED_STYLE_HOP_SUCCESS, 349, false, false).value_pptt == 0);
	assert(!led_timeline_behavior(hop, 349, false, true).complete);
	assert(led_timeline_behavior(hop, 350, false, true).complete);

	/* 引擎：静止 >180s 时背景降 800；换台成功单脉冲期间满量程，结束回 800 */
	host_reset(LED_CAP_TRI_DISCRETE);
	host_rest_duration_ms = 181000;
	host_step(5000);
	assert(host_nini_dim == 800);
	struct led_token tok = led_begin(LED_OWNER_RADIO, led_request_id());
	assert(tok.session != 0);
	assert(led_result(tok, led_event_id(), LED_HOP_SUCCESS) == LED_ADMITTED);
	host_step(5050);
	assert(engine.winner.semantic == LED_HOP_SUCCESS);
	assert(host_nini_dim == 10000); /* 静止降亮豁免 */
	assert(host_value == 0);        /* 600ms 起始黑间隔内 */
	host_step(5600); /* origin 5600，elapsed 0：亮段起点 */
	assert(host_value == 10000 && host_role == LED_ROLE_FULL);
	assert(host_level == LED_LEVEL_NOTICE && host_nini_dim == 10000);
	rises = 1;
	lit_ms = 5;
	prev_lit = true;
	for (uint32_t t = 5605; t <= 5945; t += 5) {
		host_step(t);
		assert(engine.winner.semantic == LED_HOP_SUCCESS);
		assert(host_nini_dim == 10000);
		assert(host_role == LED_ROLE_FULL);
		assert(host_value == 0 || host_value == 10000);
		bool lit = host_value == 10000;
		if (lit && !prev_lit) {
			rises++;
		}
		if (lit) {
			lit_ms += 5;
		}
		prev_lit = lit;
	}
	assert(rises == 1 && lit_ms == 300);
	host_step(6000);
	assert(engine.winner.semantic == LED_NINI_WORK);
	assert(host_nini_dim == 800); /* 动画结束回静止降亮 */

	/* LED_SUCCESS 仍为 4 脉冲（配对/校准用） */
	host_reset(LED_CAP_TRI_DISCRETE);
	host_step(5000);
	assert(led_request_event(LED_OWNER_SYSTEM, 1, 1, LED_SUCCESS) == LED_ADMITTED);
	host_step(5050); /* 起始黑间隔中 */
	assert(engine.winner.semantic == LED_SUCCESS && host_value == 0);
	int pulses = 0;
	prev_lit = false;
	for (uint32_t t = 5600; t < 6800; t += 10) {
		host_step(t);
		assert(engine.winner.semantic == LED_SUCCESS);
		bool lit = host_value == 10000;
		if (lit && !prev_lit) {
			pulses++;
		}
		prev_lit = lit;
	}
	assert(pulses == 4);
}

#if CONFIG_LED_NETWORK_SYNC
/* A（P2c 补）：LED 网络同步——WORK/LINK/CHARGING 相位跟接收器网络时间（多机同闪），
 * 无网络回落本地墙钟。led_clock_raw 的 offset 是 led.c 静态量：本函数独占其初态
 * （其余用例全程 network 不可用、不建立 offset），且排在最后运行。 */
static void test_network_phase(void)
{
	host_reset(LED_CAP_TRI_DISCRETE);
	host_network_available = true;
	/* 16384 ticks = 500ms 相位的网络时间：本地 5000ms 相位本是 WORK 灭段，网络相位 500ms */
	host_network_raw = 16384;
	host_step(5000);
	assert(engine.winner.semantic == LED_NINI_WORK);
	assert(host_value == 500 * 10000 / 1200);

	/* 链路轨同网络相位：10600ms → LINK_LIVE 升段 600/1200 → 5000；WORK 同相位灭段 */
	publish_link_facts(true, true, true);
	host_network_raw = 347350; /* floor(347350*1000/32768)=10600ms 相位 */
	host_step(5010);
	assert(host_dual);
	assert(host_value_a == 0 && host_value_b == 5000);

	/* 充电 5s 循环同网络相位：1000ms → 升段 1000/1800 → 5555 */
	host_network_raw = 32768; /* 1000ms */
	led_power_publish(LED_POWER_CHARGING, false);
	host_step(5020);
	assert(engine.winner.semantic == LED_CHARGING);
	assert(host_value_a == 1000 * 10000 / 1800);
	assert(host_value_b == 0); /* 链路轨同相位 1000ms → 灭段 */

	/* 断网回落本地：先把 offset 归零（raw=本地 ticks 同步一次），再关闭网络 */
	host_network_raw = led_sync_kernel_ticks(k_uptime_ticks(), CONFIG_SYS_CLOCK_TICKS_PER_SEC);
	host_step(host_now_ms);
	host_network_available = false;
	led_power_publish(LED_POWER_BATTERY, false);
	publish_link_facts(false, false, false);
	host_step(600);
	uint32_t lp = led_sync_phase_ms(
		led_sync_kernel_ticks(k_uptime_ticks(), CONFIG_SYS_CLOCK_TICKS_PER_SEC), 20000);
	assert(lp < 1200);
	assert(engine.winner.semantic == LED_NINI_WORK);
	assert(host_value == lp * 10000 / 1200);
}
#endif

int main(void)
{
#if CONFIG_LED_NETWORK_SYNC
	/* SYNC 构建只跑网络相位夹具（其它用例的本地相位断言在 tick 截断下会偏 1ms）。 */
	(void)test_background_mapping;
	(void)test_reshaped_semantics;
	(void)test_nini_events;
	(void)test_link_track;
	(void)test_button_feedback;
	(void)test_timeline_anchors;
	(void)test_cal_gradient;
	(void)test_exit_full_colour;
	(void)test_runtime_factors;
	(void)test_hop_success_pulse;
	test_network_phase();
	puts("nini daily LED: network phase sync (WORK/LINK/CHARGING + local fallback) passed");
#else
	test_background_mapping();
	test_reshaped_semantics();
	test_nini_events();
	test_link_track();
	test_button_feedback();
	test_timeline_anchors();
	test_cal_gradient();
	test_exit_full_colour();
	test_runtime_factors();
	test_hop_success_pulse();
	puts("nini daily LED: background mapping/wall grid/reshaped semantics/timeline/runtime factors passed");
#endif
	return 0;
}
