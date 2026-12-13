/*
 * Copyright (c) 2021 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef RETAINED_H_
#define RETAINED_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if CONFIG_SENSOR_USE_TCAL
_Static_assert(CONFIG_SENSOR_POLY_TEMP_MAX > CONFIG_SENSOR_POLY_TEMP_MIN,
	       "Temperature calibration maximum must exceed minimum");

// A single point in temperature calibration data
struct TempCalPoint {
	float temp;    // The temperature for this point
	float bias[3]; // The gyro bias (x, y, z)
};
#endif

/* The main block and watchdog tail each carry the build timestamp. The
 * watchdog can survive a dirty main CRC; NVS restores the main block. */
struct retained_data {
	/* The build version of the firmware that last updated the
	 * retained data.
	 */
	uint32_t build_timestamp;

	/* The uptime from the current session the last time the
	 * retained data was updated.
	 */
	uint64_t uptime_latest;

	/* Cumulative uptime from all previous sessions up through
	 * uptime_latest of this session.
	 */
	uint64_t uptime_sum;

	/* Battery statistics.  Tracking for discharge curve only begins
	 * after ~3% discharged.  If battery_pptt has changed significantly
	 * compared to min_battery_pptt since the last update,
	 * the statistics are cleared and may be saved to NVS.
	 */
	int16_t max_battery_pptt;
	int16_t min_battery_pptt;

	/* Battery uptime from last retained update */
	uint64_t battery_uptime_latest;

	/* Cumulative runtime */
	uint64_t battery_runtime_sum;

	/* Interval start; UINT64_MAX runtime means the crossing was missed. */
	int16_t battery_pptt_saved;
	uint64_t battery_runtime_saved;
	/* Completed 5% runtime awaiting an NVS retry. */
	uint64_t battery_interval_pending_runtime;

	/* Calibrated discharge curve */
	int16_t battery_pptt_curve[18];

	uint8_t reboot_counter;
	uint8_t paired_addr[8];

	float gyroBias[3];
	float magBAinv[4][3];
	float accBAinv[4][3];
	float gyroSensScale[3]; // Gyro sensitivity


	uint8_t fusion_id; // fusion_data_stored
#if CONFIG_SENSOR_USE_VQF
	uint8_t fusion_data[904];
#else
	uint8_t fusion_data[840]; // Other fusion implementations
#endif

	uint16_t imu_addr;
	uint16_t mag_addr;

	uint8_t imu_reg;
	uint8_t mag_reg;

	uint8_t rf_channel; // RF channel (0-100), 0xFF means use default
	uint8_t wom_idle_wake_streak;
	bool wom_sleep_pending;

	bool mag_enabled;
	uint8_t mag_online_calibration_mode;

	// Online magnetometer calibration runtime state.
	// Persists across WoM resumes so online mag cal does not re-enter
	// early bootstrap after every wake, but is cleared on full reboot/shutdown.
	struct {
		float last_buf_avg_norm;
		uint8_t update_count;
		uint8_t reserved[3];
	} onlineMagState;

#if CONFIG_SENSOR_USE_TCAL
	bool tcal_enabled; // Temperature calibration compensation enabled
	float gyroTemp;

	#define TCAL_BUFFER_SIZE                                                                                               \
		(int)((CONFIG_SENSOR_POLY_TEMP_MAX - CONFIG_SENSOR_POLY_TEMP_MIN) * CONFIG_SENSOR_POLY_STEPS_PER_DEGREE)
		struct TempCalPoint tempCalPoints[TCAL_BUFFER_SIZE];

	/* NVS key 35 still carries these legacy polynomial fields. */
	struct {
		uint16_t count;
		bool valid;
		uint8_t degree;
	} tempCalState;

	// Boot calibration state (runtime only, persists in WoM but resets on full reboot)
	struct {
		bool enabled;              // Feature enabled
		bool completed;            // Completed for this boot
		uint8_t attempt_count;     // Number of attempts
		float doffset[3];          // Calculated D_offset (runtime only)
		bool doffset_valid;        // D_offset is valid
	} bootCalState;
#endif

	/* CRC used to validate the retained data.  This must be
	 * stored little-endian, and covers everything up to but not
	 * including this field.
	 */
	uint32_t crc;

	/* ==== FIELDS BELOW ARE NOT INCLUDED IN CRC CALCULATION ==== */
	/* These fields are intentionally placed after the CRC so they can
	 * be modified without invalidating the CRC. This is important for
	 * watchdog state which must persist across unexpected resets.
	 */

	// Watchdog state (persists across WDT resets, outside CRC validation)
	struct {
		uint8_t reset_count;           // WDT consecutive reset count
		uint8_t last_failed_channel;   // Last channel that failed to feed
		uint8_t fault_pending;         // Unreported timeout callback
		uint32_t last_reset_uptime;    // System uptime at last WDT reset (ms)
		uint32_t total_wdt_resets;     // Cumulative WDT reset count (for debugging)
		uint32_t build_timestamp;      // Independent of the main CRC
	} watchdog_state;

	// nini：错误自愈重启状态（跨 error 重启保留，CRC 外）——error_monitor.c 的 boot-loop 守卫
	struct {
		uint32_t magic;   // 校验魔数 ERROR_REBOOT_STATE_MAGIC
		uint8_t count;    // 连续错误触发重启次数（≥ERRMON_MAX_REBOOTS 停自愈）
	} error_reboot;

	// nini：LED 显示偏好（CRC 外：改动不失效校准数据）
	uint8_t led_mode;    // 分配表：0=日常（呼吸族） 1=调试（闪烁族）
	uint8_t led_bright;  // 全局亮度百分比（0-100）
	uint8_t led_bind[3]; // 物理位 LED1/2/3 各是什么色（0=R 1=G 2=B，须为排列）
};

#define WATCHDOG_CHANNEL_UNKNOWN UINT8_MAX

/* nini：error_reboot 状态校验魔数（"ERSH" = Error Self-Heal） */
#define ERROR_REBOOT_STATE_MAGIC 0x45525348

/* Up to 4 KB of retained data allowed right now.
 */
#define RETAINED_SIZE (sizeof(struct retained_data))

/* For simplicity in the sample just allow anybody to see and
 * manipulate the retained state.
 */
extern struct retained_data *const retained;

/* Check whether the retained data is valid, and if not reset it.
 *
 * @return true if and only if the data was valid and reflects state
 * from previous sessions.
 */
bool retained_validate(void);

/* Reset retained data to the same defaults used for invalid retained state.
 * The current uptime becomes the start of the new accounting interval.
 */
void retained_reset(void);

/* Update any generic retained state and recalculate its checksum so
 * subsequent boots can verify the retained state.
 */
void retained_update(void);

#endif /* RETAINED_H_ */
