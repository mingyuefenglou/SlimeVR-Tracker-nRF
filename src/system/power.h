#ifndef SLIMENRF_SYSTEM_POWER
#define SLIMENRF_SYSTEM_POWER

#include <stdbool.h>
#include <stdint.h>

void sys_interface_suspend(void);
void sys_interface_resume(void);

/* Sensor-owned reversible WOM plan. Refresh while continuously eligible and
 * cancel on interruption. Deadline is the original absolute idle deadline;
 * physical sleep never precedes an announced plan by less than five seconds.
 * Ordinary OFF/REBOOT and OTA supersede reversible WOM. Returns 0 when accepted
 * or idempotent before the physical gate, -EBUSY for another owner or an
 * irreversible transition, and -ENOTSUP without an IMU wake interrupt. */
int sys_plan_WOM(bool force, int64_t deadline);
void sys_cancel_WOM(void);

/* Queue an ordinary transition; never shuts hardware down inline. Returns 0
 * for acceptance/idempotence before the physical gate, or -EBUSY for another
 * owner or an in-flight irreversible physical transition. */
int sys_request_system_off(void);
int sys_request_system_reboot(void);

/* OTA-only two-phase reboot handoff. Reserve BEFORE preparing bootloader state;
 * -EBUSY means another reservation or irreversible physical shutdown has begun.
 * A successful reservation blocks physical transitions without blocking the
 * caller. The caller whose reservation succeeds must resolve it: true commits
 * the reboot, false cancels and preserves ordinary OFF/REBOOT requests.
 *
 * Narrow first-winner exception: committed OTA activation/recovery supersedes
 * deferred OFF/WOM work, including a claimed request still in reversible checks.
 * It never preempts physical shutdown. A reservation cancels reversible WOM.
 */
int sys_ota_reboot_reserve(void);
void sys_ota_reboot_resolve(bool prepared);

bool vin_read(void);
bool vbus_read(void);

#ifdef CONFIG_NINI_DIAG
/* nini 诊断（dev 专用，CONFIG_NINI_DIAG）：只读导出 USB 串口会话状态与 WOM 计划状态。
 * 注意 SYS_STATUS_SERIAL_ACTIVE 是 DTR 电平——串口程序开着即恒真，与有无数据往来无关。 */
bool sys_diag_usb_serial_active(void);
bool sys_diag_wom_planned(void);
bool sys_diag_wom_announced(void);
/* dev 诊断：临时让 WOM 忽略 USB 串口 veto（默认关，重启即失）。set 返回旧值。 */
bool sys_diag_wom_usb_bypass_set(bool enable);
bool sys_diag_wom_usb_bypass_get(void);
#endif

#if CONFIG_SENSOR_TCAL_HEATED
/* Physical inputs only; never inferred from battery voltage/debounced status. */
bool heater_external_power_present(void);
/* Lock-free admission check: false once a physical power transition starts. */
bool heater_power_ready(void);
#endif

#endif
