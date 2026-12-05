#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sensor/interface.h"
#include "sensor/mag/QMC5883P.h"

/* QMC5883P Datasheet Rev.C register model. It models exactly the semantics the
 * driver relies on and nothing electrical:
 *   §9.2.2  reading STATUS (09H) returns {OVFL, DRDY} and clears both bits
 *   §9.2.1  output registers 01H..06H keep their value until a conversion replaces them
 *   §6.2.1  NORMAL converts once every ODR period
 *   §6.2.2  SINGLE converts once, then returns to SUSPEND
 * Virtual time advances only through tick() and host_k_uptime_get(). */
enum { CHIPID = 0x00, OUT = 0x01, STATUS = 0x09, CTRL1 = 0x0A, CTRL2 = 0x0B, SIGN = 0x29 };
enum { M_SUSPEND = 0, M_NORMAL = 1, M_SINGLE = 2, M_CONTINUOUS = 3 };
enum { SINGLE_DONE_MS = 2 }; /* 单次转换耗时：触发后要经过两次 1ms 轮询才完成 */

static const sensor_mag_t *const mag = &sensor_mag_qmc5883p;

static struct {
	uint8_t regs[256];
	uint8_t mode;
	int period_ms;
	int next_due_ms;
	int single_due_ms;
	int16_t field[3];
	bool ovfl_next, ovfl, drdy;
	int now_ms;
	bool ext;
	int fail_write; /* 1-based ordinal of the write that fails; 0 = none */
	int writes, bursts, status_reads, sign_writes;
	uint8_t log_reg[64], log_val[64];
	int log_n;
} hw;

static void put16(uint8_t *p, int16_t v)
{
	p[0] = (uint16_t)v & 0xff;
	p[1] = (uint16_t)v >> 8;
}

static void convert(void)
{
	for (int i = 0; i < 3; i++)
		put16(hw.regs + OUT + 2 * i, hw.field[i]);
	hw.drdy = true;
	hw.ovfl = hw.ovfl_next;
	hw.ovfl_next = false;
}

static void tick(int ms)
{
	hw.now_ms += ms;
	if (hw.mode == M_NORMAL || hw.mode == M_CONTINUOUS) {
		while (hw.now_ms >= hw.next_due_ms) {
			convert();
			hw.next_due_ms += hw.period_ms;
		}
	}
	if (hw.single_due_ms && hw.now_ms >= hw.single_due_ms) {
		convert();
		hw.mode = M_SUSPEND;
		hw.single_due_ms = 0;
	}
}

static void reset(void)
{
	memset(&hw, 0, sizeof(hw));
	hw.regs[CHIPID] = 0x80;
	hw.mode = M_SUSPEND;
}

static bool near(float a, float b)
{
	return fabsf(a - b) < 1e-4f;
}

int64_t host_k_uptime_get(void)
{
	return hw.now_ms; /* 取时间戳不推进虚拟时钟：sensor.c 是按采样周期准时调用 mag_read 的 */
}

int ssi_reg_write_byte(enum sensor_interface_dev dev, uint8_t reg, uint8_t value)
{
	(void)dev;
	hw.writes++;
	if (hw.log_n < (int)sizeof(hw.log_reg)) {
		hw.log_reg[hw.log_n] = reg;
		hw.log_val[hw.log_n] = value;
		hw.log_n++;
	}
	if (hw.fail_write == hw.writes)
		return -EIO;
	hw.regs[reg] = value;
	if (reg == SIGN)
		hw.sign_writes++;
	if (reg == CTRL1) {
		int odr = (value >> 2) & 3;
		int period = odr == 0 ? 100 : odr == 1 ? 20 : odr == 2 ? 10 : 5;
		switch (value & 3) {
		case M_SUSPEND:
			hw.mode = M_SUSPEND;
			hw.single_due_ms = 0;
			break;
		case M_NORMAL:
			hw.mode = M_NORMAL;
			hw.period_ms = period;
			hw.next_due_ms = hw.now_ms + period;
			break;
		case M_SINGLE:
			hw.mode = M_SINGLE;
			hw.single_due_ms = hw.now_ms + SINGLE_DONE_MS;
			break;
		default:
			hw.mode = M_CONTINUOUS;
			hw.period_ms = 1;
			hw.next_due_ms = hw.now_ms + 1;
			break;
		}
	}
	return 0;
}

int ssi_reg_read_byte(enum sensor_interface_dev dev, uint8_t reg, uint8_t *value)
{
	(void)dev;
	if (reg == STATUS) {
		/* oneshot 轮询时每次 STATUS 事务计 1ms 总线时间——保证驱动的超时循环有界；
		 * Normal 模式的读取不推进时间（由测试用 tick() 显式控制采样时刻）。 */
		if (hw.mode == M_SINGLE)
			tick(1);
		hw.status_reads++;
		*value = (uint8_t)((hw.drdy ? 1 : 0) | (hw.ovfl ? 2 : 0));
		hw.drdy = false; /* §9.2.2: reading the status register clears DRDY and OVFL */
		hw.ovfl = false;
		return 0;
	}
	*value = hw.regs[reg];
	return 0;
}

int ssi_burst_read(enum sensor_interface_dev dev, uint8_t start, uint8_t *buf, uint32_t n)
{
	(void)dev;
	hw.bursts++;
	memcpy(buf, hw.regs + start, n);
	return 0;
}

enum sensor_interface_spec sensor_interface_get_spec(enum sensor_interface_dev dev)
{
	(void)dev;
	return hw.ext ? SENSOR_INTERFACE_SPEC_EXT : SENSOR_INTERFACE_SPEC_I2C;
}

float mag_none_temp_read(float bias[3])
{
	(void)bias;
	return NAN;
}

/* 手册 §7.1 上电序列 29H=0x06 → 0BH=0x08 → 0AH；100Hz 工作点 0xC9，200Hz 档 0xCD。 */
static void test_init_sequence_and_odr_ladder(void)
{
	reset();
	float period;
	assert(mag->init(0.01f, &period) == 0);
	assert(near(period, 0.01f));
	assert(hw.log_n >= 5);
	assert(hw.log_reg[0] == SIGN && hw.log_val[0] == 0x06); /* 符号寄存器最先写 */
	assert(hw.log_reg[hw.log_n - 1] == CTRL1 && hw.log_val[hw.log_n - 1] == 0xC9);
	assert(hw.regs[CTRL2] == 0x08);
	assert(hw.sign_writes == 2); /* init 一次 + update_odr 进 Normal 前一次（我方刻意保留） */
	assert(hw.mode == M_NORMAL && hw.period_ms == 10);

	float p200;
	assert(mag->update_odr(0.005f, &p200) == 0);
	assert(near(p200, 0.005f));
	assert(hw.regs[CTRL1] == 0xCD && hw.period_ms == 5);

	int writes = hw.writes;
	float same;
	assert(mag->update_odr(1.f / 200, &same) == 0); /* 已配置：直接成功、不重写 */
	assert(hw.writes == writes);
}

/* ★ 我方专属回归：直连 I2C 下「XYZ 完全相同 + DRDY 置位」的每一次转换都必须被接受。
 * 修复前第二次会被抄自 QMC6309 的字节全同抑制误判为重复而丢弃。 */
static void test_stationary_identical_samples_are_kept(void)
{
	reset();
	float p;
	assert(mag->init(0.01f, &p) == 0);
	hw.field[0] = 1000;
	hw.field[1] = -2000;
	hw.field[2] = 3000;
	float m[3] = {0};
	assert(!mag->mag_read(m)); /* 尚无转换：DRDY=0 */
	tick(10);
	assert(mag->mag_read(m)); /* #1 取走样本；读 STATUS 已把 DRDY 清零 */
	assert(near(m[0], 1000 / 3750.f) && near(m[1], -2000 / 3750.f) && near(m[2], 3000 / 3750.f));
	assert(!mag->mag_read(m)); /* 没有新转换：不得重复发布同一样本 */
	tick(10);                   /* 新转换，磁场没变 → 6 字节与上次【完全相同】 */
	assert(mag->mag_read(m));   /* ★ 必须接受 */
	assert(near(m[0], 1000 / 3750.f));
	assert(!mag->mag_read(m));

	unsigned got = 0; /* 每 10ms 一个样本：连续 20 个周期恰好产出 20 个 */
	for (int i = 0; i < 20; i++) {
		tick(10);
		if (mag->mag_read(m))
			got++;
		assert(!mag->mag_read(m));
	}
	assert(got == 20);
}

static void test_overflow_and_saturation_are_dropped(void)
{
	reset();
	float p;
	assert(mag->init(0.01f, &p) == 0);
	float m[3];
	hw.field[0] = 1;
	hw.ovfl_next = true; /* STATUS OVFL：任一轴超出 ±30000 LSB */
	tick(10);
	assert(!mag->mag_read(m));
	hw.field[0] = 30000; /* 软件饱和判据，OVFL 未置 */
	tick(10);
	assert(!mag->mag_read(m));
	hw.field[0] = -30000;
	tick(10);
	assert(!mag->mag_read(m));
	hw.field[0] = 29999;
	tick(10);
	assert(mag->mag_read(m));
	assert(near(m[0], 29999 / 3750.f));
}

/* oneshot：触发前排掉滞留 DRDY、一发只消费一次、测完回 Suspend、超时后拒绝读、重配可恢复。 */
static void test_oneshot_is_consumed_once_and_stale_drdy_is_drained(void)
{
	reset();
	float p;
	assert(mag->init(0.01f, &p) == 0);
	float m[3];

	tick(10); /* Normal 模式跑出一次没人读的转换，留下 DRDY=1 */
	assert(hw.drdy);
	hw.field[0] = 3750;
	hw.field[1] = -7500;
	hw.field[2] = 11250;             /* 本发 oneshot 才会载入的数据 */
	memset(hw.regs + OUT, 0x5A, 6);  /* 输出寄存器投毒：读到旧数据会立刻暴露 */
	mag->mag_oneshot();
	assert(!hw.drdy);                /* 滞留的 DRDY 已被排掉，且本发尚未完成 */
	assert(mag->mag_read(m));        /* 轮询到【本发】的 DRDY */
	assert(near(m[0], 1) && near(m[1], -2) && near(m[2], 3)); /* 3750 LSB/G，非投毒值 */
	assert(hw.mode == M_SUSPEND); /* §6.2.2 */
	assert(!mag->mag_read(m));    /* ★ 同一发只能消费一次 */
	assert(!mag->mag_read(m));

	mag->mag_oneshot();
	hw.single_due_ms = 0; /* 模拟芯片不完成转换 */
	int before = hw.now_ms;
	assert(!mag->mag_read(m)); /* 10ms 超时 */
	assert(hw.now_ms - before >= 10);
	assert(!mag->mag_read(m)); /* 状态未知：继续拒绝读 */

	int writes = hw.writes;
	mag->mag_oneshot(); /* 状态未知时不盲目触发 */
	assert(hw.writes == writes);
	assert(mag->update_odr(0.01f, &p) == 0); /* 显式重配后恢复 */
	mag->mag_oneshot();
	assert(mag->mag_read(m));
}

static void test_failed_configuration_leaves_state_unknown(void)
{
	reset();
	hw.fail_write = 4; /* init 写序列的第 4 次写 = update_odr 里的 CTRL2 */
	float p;
	assert(mag->init(0.01f, &p) != 0);
	float m[3];
	assert(!mag->mag_read(m)); /* 配置未确认 → 拒绝读，不发布任何样本 */
	hw.fail_write = 0;
	assert(mag->update_odr(0.01f, &p) == 0);
	tick(10);
	assert(mag->mag_read(m));
}

/* 字节全同抑制只服务于 EXT（读不到 STATUS）；裕量在 200Hz（5ms 周期）下必须非零。 */
static void test_ext_duplicate_filter_keeps_margin_at_200hz(void)
{
	reset();
	hw.ext = true;
	float p;
	assert(mag->init(1.f / 200, &p) == 0);
	assert(hw.period_ms == 5);
	float m[3];
	hw.field[0] = 500;
	convert(); /* EXT 路径不读 STATUS，直接看输出寄存器 */
	assert(mag->mag_read(m));
	assert(!mag->mag_read(m)); /* 字节全同且在裕量（5+1ms）内 → 抑制 */
	tick(6);
	assert(mag->mag_read(m)); /* 裕量过后放行 */
	assert(near(m[0], 500 / 3750.f));
}

static void test_suspend_rejects_reads(void)
{
	reset();
	float p;
	assert(mag->init(0.01f, &p) == 0);
	tick(10);
	assert(mag->update_odr(INFINITY, &p) == 0);
	assert(isinf(p));
	float m[3];
	assert(!mag->mag_read(m));
	assert(mag->update_odr(0.01f, &p) == 0);
	tick(10);
	assert(mag->mag_read(m));
}

int main(void)
{
	test_init_sequence_and_odr_ladder();
	test_stationary_identical_samples_are_kept();
	test_overflow_and_saturation_are_dropped();
	test_oneshot_is_consumed_once_and_stale_drdy_is_drained();
	test_failed_configuration_leaves_state_unknown();
	test_ext_duplicate_filter_keeps_margin_at_200hz();
	test_suspend_rejects_reads();
	puts("test_qmc5883p: OK");
	return 0;
}
