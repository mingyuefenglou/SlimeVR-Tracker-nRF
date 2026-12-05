/*
 * nini 诊断（dev 专用，不随 main 发布）：restdump
 *
 * 在【传感器线程】里按 10Hz 打印一行组，用来定位「静息检测不成立 → 不入睡」与「航向抖动」：
 *   MOT  上层静息判据三要素 + 驻留计数 + 空闲时长
 *   FUS  9D（含磁修正）/ 6D（仅 IMU）航向、VQF 自身 rest/零偏/磁修正状态
 *   MAG  原始与校准后磁向量、读/融合计数、rebase 次数
 *   PWR  入睡计划与各 veto 位
 *
 * 约束：只读；绝不调用会消耗 DRDY 的 mag_read，也不调用 take_rest_observation()
 *（那会吃掉遥测用的观测）。所有 restdump_on_*() 仅由传感器线程调用。
 */
#ifndef NINI_RESTDUMP_H
#define NINI_RESTDUMP_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	float lin_accel; /* 线加速度模 m/s²（quiet<0.5 / active>1.2） */
	float angle_rad; /* 相对参考四元数的转角（quiet<0.6° / active>1.2°） */
	float accel_dev; /* 加速度残差 m/s²（quiet<0.10 / active>0.25） */
	bool accel_valid;
	bool active, resting, observed, frame_current;
	int32_t quiet_ms, motion_ms;
	int64_t idle_ms; /* 距 last_data_time（空闲锚）的毫秒数 */
	const float *q9; /* 调用期间有效的 9D 四元数（可为 NULL） */
	const float *q6; /* 调用期间有效的 6D 四元数（可为 NULL） */
} restdump_frame_t;

/* console 线程：启动/停止定时会话（0 或越界 → 默认 20s，上限 120s）。 */
void restdump_start(uint32_t seconds);
void restdump_stop(void);
bool restdump_is_active(void);

/* resttrace：长时开着的「翻转才打印」轨迹——只在静息进/出、active 上升沿、idle 被清零、
 * quiet 连续计时被打断时各打印一行，用来回答「静息多久进、何时退、空闲计时何时被清」。
 * 不受 20s 会话限制，可开 10~15 分钟。 */
void restdump_trace_start(void);
void restdump_trace_stop(void);
bool restdump_trace_is_active(void);

/* 传感器线程专用 */
void restdump_on_frame(const restdump_frame_t *frame);
void restdump_on_mag(const float raw[3], const float calibrated[3], bool fused);
void restdump_on_rebase(void);

#endif /* NINI_RESTDUMP_H */
