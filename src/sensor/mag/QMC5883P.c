#include <math.h>
#include <string.h>

#include <zephyr/logging/log.h>

#include "QMC5883P.h"
#include "sensor/sensor_none.h"

// QMC5883P Rev E（QST-PD-B002-22）。接口骨架与 QMC6309.c 同源，差异见 QMC5883P.h 头注。

#define QMC5883P_CHIPID_REG 0x00 // = 0x80

#define QMC5883P_OUTX_L_REG 0x01

// Status register {DRDY:1;OVFL:1;...}（与 6309 同风格）
#define QMC5883P_STAT_REG 0x09

#define STAT_DATA_RDY_MASK 0b01
#define STAT_OVERFLOW_MASK 0b10

// Control register 1 {OSR2:2;OSR1:2;ODR:2;MODE:2} —— P 特有布局：ODR 在这里
#define QMC5883P_CTRL_REG_1 0x0A

#define MODE_SUSPEND 0b00
#define MODE_NORMAL 0b01
#define MODE_SINGLE 0b10
#define MODE_CONTINUOUS 0b11
#define MODE_MASK 0b11

// OSR1 过采样（位 [5:4]）：8x=00（噪声换带宽：磁融合 tau 秒级，取最高过采样）
#define OSR1_8X 0b00
// OSR2 降采样抗混叠（位 [7:6]）：÷8=11（datasheet 示例 0xCD 同款）
#define OSR2_DIV8 0b11
#define OSR_MASK (OSR2_DIV8 << 6 | OSR1_8X << 4)

// ODR（位 [3:2]，2 位档）：10/50/100/200Hz。我方工作点 100Hz（对齐
// CONFIG_SENSOR_MAG_ODR=100；200Hz 徒增功耗——Normal 模式电流随 ODR 上涨）
#define ODR_10Hz 0b00
#define ODR_50Hz 0b01
#define ODR_100Hz 0b10
#define ODR_200Hz 0b11
#define ODR_MASK(odr) ((odr) << 2)

// Control register 2 {SOFT_RST:1;SELF_TEST:1;-:1;-:1;INT_ENB:1;RNG:2;SET_RST:2}
#define QMC5883P_CTRL_REG_2 0x0B

#define SET_RESET_ON 0b00 // 测量中周期性 SET/RESET 消桥路零漂/温漂——勿为省电关闭
#define RNG_8G 0b10       // 8G 档（地磁 0.25-0.65G + 身体佩戴硬磁偏移，余量与灵敏度平衡）
#define RNG_MASK(rng) ((rng) << 2)
// CTRL2 常规值 = RNG_8G<<2 | SET_RESET_ON = 0x08（golden value，勿写 L 的 0x41/0x01）
#define CTRL2_VALUE (RNG_MASK(RNG_8G) | SET_RESET_ON)

#define SOFT_RESET_MASK 0x80
#define SOFT_RESET_CLEAR 0x00
#define SELF_TEST_MASK 0x40 // 自测位：置 1 等 5ms 读普通数据寄存器（不在 init 使用）

// 符号寄存器（官方上电序列 0x29=0x06；且每次进 Normal/Continuous 前重写一次，
// 借鉴社区实现 darkk-knightt 的低成本保险，防模式切换后极性回翻）
#define QMC5883P_SIGN_REG 0x29
#define SIGN_VALUE 0x06

// 8G 档 3750 LSB/G（P 与 6309 的 4000 不同！）
static const float sensitivity = 1 / 3750.0f;

// OVFL 软件判据：|raw| >= 30000 判饱和（与 STATUS OVFL 位双保险；报错丢弃、
// 绝不自动扩量程——VR 校准的 LS 拟合与 VQF 磁场基准不能中途换灵敏度）
#define MAG_SATURATION_LSB 30000

/* 配置未确认态：易失败的 I/O 之前先置此值，只有全部写成功 / 拿到新 DRDY 才恢复成已知配置。
 * UNKNOWN 状态下拒绝读（防止把输出寄存器里滞留的旧数据当新样本发布）。
 * 上游 89311eb6 引入；取代原先的字面量 0xff 与 oneshot_pending/failed 标志。 */
#define CONFIG_UNKNOWN 0xff

static uint8_t last_state = CONFIG_UNKNOWN;
static bool last_overflow = false;
static int64_t oneshot_trigger_ms = 0;
/* 重复样本抑制【仅 EXT 外部接口使用】：EXT 路径读不到 STATUS，只能靠「字节全同 + 周期窗口」判新旧。
 * 直连 I2C 走 DRDY，不使用这套启发式——手册依据见 mag_read 末段注释。 */
static uint8_t last_raw_sample[6];
static bool last_raw_sample_valid = false;
static int64_t last_mag_time_ms;
static int32_t mag_period_ms = 10; // default 100Hz

LOG_MODULE_REGISTER(QMC5883P, LOG_LEVEL_INF);

int qmc5883p_init(float period_s, float *actual_period_s)
{
	last_state = CONFIG_UNKNOWN;
	last_overflow = false;
	oneshot_trigger_ms = 0;
	last_raw_sample_valid = false;
	last_mag_time_ms = 0;
	// 官方上电序列（手册 Rev.C §7.1）：0x29=0x06 → 0x0B=0x08 → 0x0A 配置（后两步在 update_odr 内完成）。
	// 这一步刻意保留：符号寄存器在手册序列里【最先】写；update_odr 在未知态会先写一次 Suspend 中转，
	// 顺序与其相反，故不按上游做法删除（多一次 init 期 I2C 写，无害）。
	int err = ssi_reg_write_byte(SENSOR_INTERFACE_DEV_MAG, QMC5883P_SIGN_REG, SIGN_VALUE);
	if (err) {
		LOG_ERR("Communication error");
		return err;
	}
	err = qmc5883p_update_odr(period_s, actual_period_s);
	return (err < 0 ? err : 0);
}

void qmc5883p_shutdown(void)
{
	last_state = CONFIG_UNKNOWN;
	oneshot_trigger_ms = 0;
	last_raw_sample_valid = false;
	// 软复位（0x80）后保守补写 0x00 —— 复位位自清但官方序列建议显式回写
	int err = ssi_reg_write_byte(SENSOR_INTERFACE_DEV_MAG, QMC5883P_CTRL_REG_2, SOFT_RESET_MASK);
	err |= ssi_reg_write_byte(SENSOR_INTERFACE_DEV_MAG, QMC5883P_CTRL_REG_2, SOFT_RESET_CLEAR);
	if (err) {
		LOG_ERR("Communication error");
	}
}

int qmc5883p_update_odr(float period_s, float *actual_period_s)
{
	int requested_odr_hz; // Truncate fractional Hz before selecting a supported rate.
	uint8_t odr_code;
	uint8_t mode_code;

	if (period_s <= 0 || period_s == INFINITY) // suspend / oneshot mode
	{
		mode_code = MODE_SUSPEND; // oneshot will set SINGLE after
		requested_odr_hz = 0;
	} else {
		mode_code = MODE_NORMAL;
		requested_odr_hz = 1 / period_s;
	}

	if (mode_code == MODE_SUSPEND) {
		odr_code = ODR_200Hz; // for oneshot
		period_s = INFINITY;  // signal oneshot mode available
	} else if (requested_odr_hz > 100) {
		odr_code = ODR_200Hz;
		period_s = 1.f / 200;
	} else if (requested_odr_hz > 50) {
		odr_code = ODR_100Hz;
		period_s = 1.f / 100;
	} else if (requested_odr_hz > 10) {
		odr_code = ODR_50Hz;
		period_s = 1.f / 50;
	} else {
		odr_code = ODR_10Hz;
		period_s = 1.f / 10;
	}

	uint8_t config_code = ODR_MASK(odr_code) | mode_code;
	if (last_state == config_code) {
		*actual_period_s = period_s;
		return 0; /* already configured — success for err|= callers */
	}

	/* 易失败的重配【之前】先把状态置为未知：任何一步出错都不会留下「看似已配置」的假象
	 * （旧实现是出错后才置 0xff，但中途失败时芯片模式可能已被改掉）。上游 89311eb6。 */
	uint8_t previous_state = last_state;
	last_state = CONFIG_UNKNOWN;
	last_raw_sample_valid = false;

	// 活动模式互切先经 Suspend 中转（防御性写法：手册 Rev.C 未见明文要求，保留）。
	// 未知态（0xff & MODE_MASK = 11 ≠ Suspend）同样会走中转——上一次操作即便报错也可能已改模式。
	// 中转写入使用【目标】OSR/ODR（oneshot 走 200Hz 档）。
	int err = 0;
	if (mode_code != MODE_SUSPEND && (previous_state & MODE_MASK) != MODE_SUSPEND) {
		err = ssi_reg_write_byte(
			SENSOR_INTERFACE_DEV_MAG,
			QMC5883P_CTRL_REG_1,
			OSR_MASK | ODR_MASK(odr_code) | MODE_SUSPEND);
	}

	if (!err) {
		// 每次（重）进 Normal 前重写符号寄存器（0x29=0x06）——社区实测的防回翻保险
		err = ssi_reg_write_byte(SENSOR_INTERFACE_DEV_MAG, QMC5883P_SIGN_REG, SIGN_VALUE);
	}
	if (!err) {
		err = ssi_reg_write_byte(
			SENSOR_INTERFACE_DEV_MAG,
			QMC5883P_CTRL_REG_2,
			CTRL2_VALUE);
	}
	if (!err) {
		// 我方 100Hz 工作点：OSR_MASK|ODR_100Hz<<2|MODE_NORMAL = 1100 1001b = 0xC9
		// （golden value；datasheet 示例 0xCD 为 200Hz 档，单测两者都断言）
		err = ssi_reg_write_byte(
			SENSOR_INTERFACE_DEV_MAG,
			QMC5883P_CTRL_REG_1,
			OSR_MASK | config_code);
	}
	if (err) {
		LOG_ERR("Communication error");
		return err; /* last_state 保持 CONFIG_UNKNOWN：读被拒绝，下次配置仍走完整序列 */
	}

	last_state = config_code;
	oneshot_trigger_ms = 0;
	last_raw_sample_valid = false;

	if (mode_code != MODE_SUSPEND) {
		mag_period_ms = (int32_t)(period_s * 1000);
	}

	*actual_period_s = period_s;
	return 0;
}

void qmc5883p_mag_oneshot(void)
{
	// 未配置 / 状态不确定的器件必须先显式配置，不盲目触发
	if (last_state == CONFIG_UNKNOWN)
		return;

	// oneshot 由 Suspend 态发起：手册 §6.2.2 Single 测一次后自动回 Suspend。
	// 显式进 Suspend 也顺带保证与上一次 Normal 之间有明确边界。
	float actual_period_s;
	if (qmc5883p_update_odr(INFINITY, &actual_period_s)) {
		return;
	}

	/* 读一次 STATUS 排掉上一次转换遗留的标志：手册 §9.2.2——DRDY/OVFL「读 STATUS 即清零」。
	 * 不先排掉的话，下面等到的可能是旧 DRDY，会把上一发的旧数据当本发结果读走。 */
	uint8_t stale_status;
	if (ssi_reg_read_byte(SENSOR_INTERFACE_DEV_MAG, QMC5883P_STAT_REG, &stale_status)) {
		LOG_ERR("Communication error");
		return;
	}

	// 写 SINGLE 前先置未知：写失败/结果不明时不留下「有一发待读」的假象
	uint8_t config = ODR_MASK(ODR_200Hz) | MODE_SINGLE;
	last_state = CONFIG_UNKNOWN;
	if (ssi_reg_write_byte(
		SENSOR_INTERFACE_DEV_MAG, QMC5883P_CTRL_REG_1, OSR_MASK | config)) {
		LOG_ERR("Communication error");
		return;
	}

	oneshot_trigger_ms = k_uptime_get();
	last_state = config;
}

bool qmc5883p_mag_read(float m[3])
{
	uint8_t mode = last_state & MODE_MASK;
	bool was_oneshot = mode == MODE_SINGLE;
	/* 只有【已确认】的 SINGLE / NORMAL 才允许读；UNKNOWN / SUSPEND 下一律拒绝——
	 * 防止把输出寄存器里滞留的旧数据当新样本发布，也保证一发 oneshot 只能被消费一次
	 * （旧实现靠 oneshot_pending 标志，超时/失败路径可能让同一发被重复读走）。 */
	if (!was_oneshot && mode != MODE_NORMAL)
		return false;

	bool ext = !was_oneshot &&
		   sensor_interface_get_spec(SENSOR_INTERFACE_DEV_MAG) == SENSOR_INTERFACE_SPEC_EXT;
	if (was_oneshot) {
		/* 易失败的 I/O 之前先撤销本发所有权：只有拿到【新的】DRDY 才证明芯片完成了转换并回到
		 * Suspend；中途出错/超时就保持 UNKNOWN，不留下可读的假象。 */
		uint8_t suspend_config = last_state & ~MODE_MASK;
		last_state = CONFIG_UNKNOWN;
		uint8_t status;
		int64_t deadline_ms = oneshot_trigger_ms + 10; // 10ms timeout
		for (;;) {
			if (ssi_reg_read_byte(SENSOR_INTERFACE_DEV_MAG, QMC5883P_STAT_REG, &status)) {
				LOG_ERR("Communication error");
				return false;
			}
			if (status & STAT_DATA_RDY_MASK) {
				break;
			}
			if (k_uptime_get() >= deadline_ms) {
				LOG_WRN("Data ready status timeout!");
				return false;
			}
		}
		last_state = suspend_config; // Single 测完已回 Suspend（手册 §6.2.2）
		if (status & STAT_OVERFLOW_MASK) {
			if (!last_overflow) {
				LOG_INF("Magnetometer overflow");
			}
			last_overflow = true;
			return false;
		}
		last_overflow = false;
	} else if (!ext) {
		// 直连：读 STATUS 即清 DRDY/OVFL（手册 §9.2.2）——DRDY=0 说明自上次读取后没有新转换
		uint8_t status = 0;
		int err = ssi_reg_read_byte(SENSOR_INTERFACE_DEV_MAG, QMC5883P_STAT_REG, &status);
		if (err) {
			LOG_ERR("Communication error");
			return false;
		}
		if (!(status & STAT_DATA_RDY_MASK) || (status & STAT_OVERFLOW_MASK)) {
			return false;
		}
	}
	uint8_t rawData[6];
	int err = ssi_burst_read(SENSOR_INTERFACE_DEV_MAG, QMC5883P_OUTX_L_REG, rawData, 6);
	if (err) {
		LOG_ERR("Communication error");
		return false;
	}
	// 软件饱和判据（与 STATUS OVFL 位双保险）：任一轴 |raw|>=30000 拒收。
	// 报错丢弃、不自动扩量程——扩档会中途改灵敏度，令已完成的硬/软磁校准
	// （LS 拟合）与 VQF 磁场基准瞬间失效。
	for (int i = 0; i < 3; i++) {
		uint16_t raw = ((uint16_t)rawData[i * 2 + 1] << 8) | rawData[i * 2];
		if ((int16_t)raw >= MAG_SATURATION_LSB || (int16_t)raw <= -MAG_SATURATION_LSB) {
			if (!last_overflow) {
				LOG_INF("Magnetometer saturation (|raw| >= %d)", MAG_SATURATION_LSB);
			}
			last_overflow = true;
			return false;
		}
	}
	last_overflow = false;

	/* 重复样本抑制【仅 EXT 外部接口】。
	 *
	 * 手册依据（QMC5883P Datasheet Rev.C）：
	 *   §9.2.2  DRDY「is set when all three-axis data is ready… It is reset to "0" by
	 *           reading the status register through I2C commands」——读 STATUS 即清 DRDY；
	 *   §9.2.1  输出数据「stays the same, regardless of reading status through I2C, until new
	 *           data replaces them」——读数据不消耗数据；
	 *   §7.5    厂商推荐流程就是「查 09H[0]，为 1 则读 01H~06H」，不含任何字节比较。
	 * 所以直连 I2C 路径上【一次 DRDY 必然对应一份新样本】。此处若再做「6 字节全同 → 丢弃」，
	 * 会把静止时（磁场真不变、相邻样本字节相同）的真实新样本白白丢掉，而 DRDY 已被读 STATUS
	 * 消耗，只能等下一次转换——表现为静止时磁更新被吞、采样节奏被打乱、期间空转轮询 I2C。
	 * 该启发式抄自 QMC6309（那边没有可靠 DRDY 才需要），【禁止】在直连路径恢复。 */
	if (ext) {
		int64_t now = k_uptime_get();
		if (last_raw_sample_valid && memcmp(rawData, last_raw_sample, 6) == 0) {
			/* 裕量向上取整：200Hz 时 mag_period_ms=5，原 5/10=0 使裕量退化为 0（上游 9f1138d2） */
			if ((now - last_mag_time_ms) < (mag_period_ms + (mag_period_ms + 9) / 10)) {
				return false;
			}
			// Advance one cached period; resynchronize to now only when far behind.
			last_mag_time_ms += mag_period_ms;
			if (now - last_mag_time_ms > mag_period_ms * 2) {
				last_mag_time_ms = now;
			}
		} else {
			last_mag_time_ms = now;
		}
		memcpy(last_raw_sample, rawData, 6);
		last_raw_sample_valid = true;
	}
	qmc5883p_mag_process(rawData, m);
	return true;
}

void qmc5883p_mag_process(uint8_t *raw_m, float m[3])
{
	// 数据 0x01-0x06 小端 XYZ（显式组装，防端序坑）
	for (int i = 0; i < 3; i++) // x, y, z
	{
		uint16_t raw = ((uint16_t)raw_m[i * 2 + 1] << 8) | raw_m[i * 2];
		m[i] = (int16_t)raw;
		m[i] *= sensitivity; // Gauss（8G 档 3750 LSB/G）
	}
}

const sensor_mag_t sensor_mag_qmc5883p
	= {qmc5883p_init,
	   qmc5883p_shutdown,

	   qmc5883p_update_odr,

	   qmc5883p_mag_oneshot,
	   qmc5883p_mag_read,
	   mag_none_temp_read, // P 无温度寄存器（不参与上游 tcal 磁温补；芯片内置自动温补）

	   qmc5883p_mag_process,
	   6,
	   6};
