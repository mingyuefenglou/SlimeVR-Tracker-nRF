/*
 * nini 诊断（dev 专用）：restdump 实现。接口与约束见 restdump.h。
 */
#include "restdump.h"

#include "connection/connection.h"
#include "sensor.h"
#include "system/esb_ota.h"
#include "system/power.h"
#include "system/status.h"
#include "system/test_mode.h"

#include <math.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>

#if CONFIG_SENSOR_USE_VQF
#include "fusion/vqf/vqf.h"
/* 注意：不要 include fusion/fusions.h——它把 sensor_fusions/fusion_names 表【定义】在头里，
 * 再包含一份会链接重定义。本板融合后端固定为 VQF，这里直接读 VQF 调试状态。 */
#endif

#ifdef CONFIG_NINI_DIAG
#define RD_PRINT_PERIOD_MS 100

static struct k_spinlock st_lock;

static struct {
	atomic_t enabled;
	int64_t end_ms;
	int64_t next_print_ms;
	int64_t start_ms;
	/* 两次打印之间的累计量（避免 10Hz 抽样漏掉 100Hz 毛刺） */
	float prev_yaw9, prev_yaw6, prev_raw[3], prev_cal[3];
	bool prev_valid, prev_mag_valid;
	float max_dyaw9, max_dyaw6, max_draw, max_dcal;
	unsigned mag_reads, mag_fused;
	unsigned rebase_seq;
	float last_raw[3], last_cal[3];
} st;

static float yaw_deg(const float *q)
{
	if (q == NULL) {
		return NAN;
	}
	/* q = [w, x, y, z] */
	return atan2f(2.0f * (q[0] * q[3] + q[1] * q[2]),
		      1.0f - 2.0f * (q[2] * q[2] + q[3] * q[3]))
	       * 57.29577951308232f;
}

static float yaw_step(float a, float b)
{
	float d = fabsf(a - b);
	return d > 180.0f ? 360.0f - d : d;
}

static float vec_step(const float a[3], const float b[3])
{
	float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
	return sqrtf(dx * dx + dy * dy + dz * dz);
}

static void reset_accumulators(void)
{
	st.prev_valid = st.prev_mag_valid = false;
	st.max_dyaw9 = st.max_dyaw6 = st.max_draw = st.max_dcal = 0.0f;
	st.mag_reads = st.mag_fused = 0;
}

void restdump_start(uint32_t seconds)
{
	if (seconds == 0 || seconds > 120) {
		seconds = 20;
	}
	k_spinlock_key_t key = k_spin_lock(&st_lock);
	st.start_ms = k_uptime_get();
	st.end_ms = st.start_ms + (int64_t)seconds * 1000;
	st.next_print_ms = st.start_ms;
	st.rebase_seq = 0;
	reset_accumulators();
	atomic_set(&st.enabled, 1);
	k_spin_unlock(&st_lock, key);
	printk("restdump: %u s @ %d ms，静止/运动各采一段，把输出整段贴回\n", seconds, RD_PRINT_PERIOD_MS);
}

void restdump_stop(void)
{
	atomic_set(&st.enabled, 0);
	printk("restdump: stopped\n");
}

bool restdump_is_active(void)
{
	return atomic_get(&st.enabled) != 0;
}

void restdump_on_mag(const float raw[3], const float calibrated[3], bool fused)
{
	if (atomic_get(&st.enabled) == 0) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&st_lock);
	st.mag_reads++;
	if (fused) {
		st.mag_fused++;
	}
	if (st.prev_mag_valid) {
		float dr = vec_step(raw, st.prev_raw);
		float dc = vec_step(calibrated, st.prev_cal);
		if (dr > st.max_draw) st.max_draw = dr;
		if (dc > st.max_dcal) st.max_dcal = dc;
	}
	memcpy(st.prev_raw, raw, sizeof(st.prev_raw));
	memcpy(st.prev_cal, calibrated, sizeof(st.prev_cal));
	memcpy(st.last_raw, raw, sizeof(st.last_raw));
	memcpy(st.last_cal, calibrated, sizeof(st.last_cal));
	st.prev_mag_valid = true;
	k_spin_unlock(&st_lock, key);
}

void restdump_on_rebase(void)
{
	st.rebase_seq++;
}

/* ---- resttrace：只在状态翻转时打印（传感器线程） ---- */
static struct {
	atomic_t enabled;
	bool has_prev, prev_rest, prev_act;
	int64_t prev_idle;
	int32_t prev_quiet;
} tr;

void restdump_trace_start(void)
{
	tr.has_prev = false;
	atomic_set(&tr.enabled, 1);
	printk("resttrace: on（REST 进/出、ACT 上升沿、IDLE 清零、QUIET 断裂时各打印一行；resttrace off 关闭）\n");
}

void restdump_trace_stop(void)
{
	atomic_set(&tr.enabled, 0);
	printk("resttrace: off\n");
}

bool restdump_trace_is_active(void)
{
	return atomic_get(&tr.enabled) != 0;
}

static void trace_frame(const restdump_frame_t *f, int64_t now)
{
	if (atomic_get(&tr.enabled) == 0) {
		return;
	}
	if (!tr.has_prev) {
		tr.has_prev = true;
		tr.prev_rest = f->resting;
		tr.prev_act = f->active;
		tr.prev_idle = f->idle_ms;
		tr.prev_quiet = f->quiet_ms;
		printk("RT up=%.1f START rest=%d act=%d idle=%lld\n", (double)now / 1000.0, f->resting,
		       f->active, f->idle_ms);
		return;
	}
	if (f->resting != tr.prev_rest) {
		printk("RT up=%.1f REST->%d lin=%.3f ang=%.2fdeg dev=%.3f idle=%lld q=%d m=%d\n",
		       (double)now / 1000.0, f->resting, (double)f->lin_accel,
		       (double)(f->angle_rad * 57.29577951308232f), (double)f->accel_dev, f->idle_ms,
		       f->quiet_ms, f->motion_ms);
		tr.prev_rest = f->resting;
	}
	if (f->active && !tr.prev_act) {
		/* 单帧 active 即刷新 LED 暗化时间戳——这一行出现的频度 = LED 减半被清零的频度 */
		printk("RT up=%.1f ACT+ lin=%.3f ang=%.2fdeg dev=%.3f rest=%d idle=%lld\n", (double)now / 1000.0,
		       (double)f->lin_accel, (double)(f->angle_rad * 57.29577951308232f), (double)f->accel_dev,
		       f->resting, f->idle_ms);
	}
	tr.prev_act = f->active;
	if (f->idle_ms < tr.prev_idle - 500) {
		printk("RT up=%.1f IDLE-RESET %lld->%lld rest=%d act=%d\n", (double)now / 1000.0, tr.prev_idle,
		       f->idle_ms, f->resting, f->active);
	}
	tr.prev_idle = f->idle_ms;
	if (!f->resting && f->quiet_ms == 0 && tr.prev_quiet > 100) {
		/* 静息「进入」所需的连续 quiet 被打断：本行即打断时刻的三个判据值 */
		printk("RT up=%.1f QUIET-RESET q=%d->0 lin=%.3f ang=%.2fdeg dev=%.3f v=%d\n", (double)now / 1000.0,
		       tr.prev_quiet, (double)f->lin_accel, (double)(f->angle_rad * 57.29577951308232f),
		       (double)f->accel_dev, f->accel_valid);
	}
	tr.prev_quiet = f->quiet_ms;
}

void restdump_on_frame(const restdump_frame_t *f)
{
	int64_t now = k_uptime_get();
	trace_frame(f, now);
	if (atomic_get(&st.enabled) == 0) {
		return;
	}
	if (now >= st.end_ms) {
		atomic_set(&st.enabled, 0);
		printk("restdump: finished\n");
		return;
	}

	float y9 = yaw_deg(f->q9);
	float y6 = yaw_deg(f->q6);
	if (st.prev_valid) {
		float d9 = yaw_step(y9, st.prev_yaw9);
		float d6 = yaw_step(y6, st.prev_yaw6);
		if (d9 > st.max_dyaw9) st.max_dyaw9 = d9;
		if (d6 > st.max_dyaw6) st.max_dyaw6 = d6;
	}
	st.prev_yaw9 = y9;
	st.prev_yaw6 = y6;
	st.prev_valid = true;

	if (now < st.next_print_ms) {
		return;
	}
	st.next_print_ms = now + RD_PRINT_PERIOD_MS;

	printk("RD t=%lld MOT rest=%d obs=%d act=%d fc=%d q=%d m=%d lin=%.3f ang=%.2fdeg dev=%.3f v=%d "
	       "idle=%lld\n",
	       now - st.start_ms, f->resting, f->observed, f->active, f->frame_current, f->quiet_ms,
	       f->motion_ms, (double)f->lin_accel, (double)(f->angle_rad * 57.29577951308232f),
	       (double)f->accel_dev, f->accel_valid, f->idle_ms);
#if CONFIG_SENSOR_USE_VQF
	{
		/* nini：上游 tip 已删 sensor_fusion_get_rest_detected()——rest 状态与 VQF 调试量一并从
		 * vqf_get_debug_info() 取；上游 tip 的 vqf_debug_info_t 无 mag_candidate_t（现只跟踪
		 * 候选 norm/dip），该项不再打印。 */
		vqf_debug_info_t v;
		vqf_get_debug_info(&v);
		printk("   FUS yaw9=%.2f yaw6=%.2f dy9=%.2f dy6=%.2f rest=%d", (double)y9, (double)y6,
		       (double)st.max_dyaw9, (double)st.max_dyaw6, v.rest_detected);
		printk(" delta=%.2f ent=%u ex=%u rdG=%.2f rdA=%.2f bz=%.2f up=%.1f dist=%d dis=%.2f "
		       "corr=%.2f rejT=%.2f\n",
		       (double)v.delta, v.rest_enter_count, v.rest_exit_count, (double)v.rest_deviations[0],
		       (double)v.rest_deviations[1], (double)v.bias[2], (double)v.uptime_s, v.mag_dist_detected,
		       (double)v.mag_dis_angle, (double)v.mag_corr_rate, (double)v.mag_reject_t);
	}
#else
	{
		printk(" dist=%d\n", sensor_fusion_get_mag_dist_detected());
	}
#endif
	printk("   MAG rd=%u fu=%u feed=%.1f raw=[%.3f %.3f %.3f] cal=[%.3f %.3f %.3f] dR=%.3f dC=%.3f rb=%u\n",
	       st.mag_reads, st.mag_fused, (double)sensor_get_mag_feed_hz(), (double)st.last_raw[0],
	       (double)st.last_raw[1], (double)st.last_raw[2], (double)st.last_cal[0], (double)st.last_cal[1],
	       (double)st.last_cal[2], (double)st.max_draw, (double)st.max_dcal, st.rebase_seq);
	printk("   PWR usb=%d ota=%d sup=%d test=%d cal=%d susp=%d plan=%d ann=%d\n", sys_diag_usb_serial_active(),
	       esb_ota_is_active(), connection_get_ota_suppressed(), test_mode_get(),
	       get_status(SYS_STATUS_CALIBRATION_RUNNING), main_imu_is_suspended(), sys_diag_wom_planned(),
	       sys_diag_wom_announced());

	st.max_dyaw9 = st.max_dyaw6 = st.max_draw = st.max_dcal = 0.0f;
	st.mag_reads = st.mag_fused = 0;
}

#endif /* CONFIG_NINI_DIAG */
