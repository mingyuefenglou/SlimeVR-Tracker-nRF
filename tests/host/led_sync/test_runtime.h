#ifndef LED_TEST_RUNTIME_H
#define LED_TEST_RUNTIME_H
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "globals.h"
#include "../../../src/system/led.c"
static uint32_t host_now_ms;
static struct led_hardware_info host_hardware;
static bool host_write_failure, host_network_available;
#if CONFIG_NINI_LED_DAILY
static bool host_dual;
#endif
static uint32_t host_network_raw, host_writes, host_offs;
static enum led_role host_role;
static uint16_t host_level, host_value;
static int host_color;
static void (*host_info_hook)(void);
int64_t k_uptime_get(void) { return host_now_ms; }
int64_t k_uptime_ticks(void) { return (uint64_t)host_now_ms*CONFIG_SYS_CLOCK_TICKS_PER_SEC/1000; }
int k_sem_take(struct k_sem *sem,k_timeout_t timeout)
{
	if (sem->count) { sem->count=0; return 0; }
	if (timeout!=K_FOREVER) { host_now_ms+=(uint32_t)timeout; }
	return -1;
}
#if CONFIG_LED_NETWORK_SYNC
bool esb_get_status_clock(uint32_t *local,uint32_t *network)
{
	*local=led_sync_kernel_ticks(k_uptime_ticks(),CONFIG_SYS_CLOCK_TICKS_PER_SEC);
	*network=host_network_raw;
	return host_network_available;
}
#endif
void led_hw_init(void) { host_hardware.powered=false; }
void led_hw_off(void) { ++host_offs; host_hardware.powered=false; host_value=0; }
bool led_hw_write(
	enum led_role role,uint16_t level,uint16_t value,int color,const struct led_fade_sample *fade
)
{
	++host_writes;
#if CONFIG_NINI_LED_DAILY
	host_dual=false;
#endif
	(void)fade;
	host_role=role; host_level=level; host_color=color;
	if (host_write_failure) { host_hardware.last_error=-5; return false; }
	host_value=value;
	host_hardware.powered=value!=0;
	host_hardware.last_error=0;
	return true;
}
void led_hw_info(struct led_hardware_info *out)
{
	*out=host_hardware;
	if (host_info_hook) {
		void (*hook)(void)=host_info_hook;
		host_info_hook=NULL;
		hook();
	}
}
bool led_hw_color_supported(enum led_physical_color color)
{
	return color>=LED_PHYSICAL_RED && color<=LED_PHYSICAL_WHITE && host_hardware.capability==LED_CAP_RGB_PWM;
}
#if CONFIG_NINI_LED_DAILY
/* nini 运行期因子桩：记录 worker/API 设置的值供断言 */
static struct retained_data host_retained_storage = {.led_bright = 25, .led_bind = {0, 1, 2}};
struct retained_data *const retained = &host_retained_storage;
void retained_update(void) {}
static int64_t host_rest_duration_ms;
static bool host_ota_active;
int64_t sensor_rest_duration_ms(void) { return host_rest_duration_ms; }
bool esb_ota_is_active(void) { return host_ota_active; }
static uint16_t host_nini_dim = 10000, host_nini_global = 10000;
static uint8_t host_nini_map[3] = {1, 2, 3};
void led_hw_nini_set_global_limit(uint16_t pptt) { host_nini_global = pptt > 10000 ? 10000 : pptt; }
void led_hw_nini_set_dim(uint16_t pptt) { host_nini_dim = pptt > 10000 ? 10000 : pptt; }
bool led_hw_nini_set_map(const uint8_t colors[3])
{
	bool seen[4] = {false};
	for (int i = 0; i < 3; i++) {
		if (colors[i] < 1 || colors[i] > 3 || seen[colors[i]]) {
			return false;
		}
		seen[colors[i]] = true;
	}
	memcpy(host_nini_map, colors, 3);
	return true;
}
void led_hw_nini_get_map(uint8_t colors[3]) { memcpy(colors, host_nini_map, 3); }
/* nini 双轨写桩（P2c）：记录两轨参数，host_dual 标记最近一次写是否为双写 */
static enum led_role host_role_a = LED_ROLE_NEUTRAL, host_role_b = LED_ROLE_NEUTRAL;
static uint16_t host_level_a, host_level_b, host_value_a, host_value_b;
bool led_hw_write_dual(
	enum led_role role_a, uint16_t level_a, uint16_t value_a,
	enum led_role role_b, uint16_t level_b, uint16_t value_b)
{
	++host_writes;
	host_dual = true;
	host_role_a = role_a; host_level_a = level_a; host_value_a = value_a;
	host_role_b = role_b; host_level_b = level_b; host_value_b = value_b;
	if (host_write_failure) { host_hardware.last_error = -5; return false; }
	host_hardware.powered = (value_a || value_b) != 0;
	host_hardware.last_error = 0;
	return true;
}
#endif
static inline void host_reset(enum led_capability capability)
{
	memset(&engine,0,sizeof(engine)); initialized=false; hardware_quiesced=false;
	request_counter=event_counter=0; host_now_ms=0; host_writes=host_offs=0;
	led_changed.count=led_quiesced.count=0; host_write_failure=false; host_network_available=false;
	host_network_raw=0;
	host_info_hook=NULL;
	host_hardware=(struct led_hardware_info){.capability=capability,.global_limit_pptt=10000,
		.board_limit_pptt=10000,.visible_min_pptt=1000,.gpio=capability==LED_CAP_MONO_GPIO};
	host_role=LED_ROLE_NEUTRAL; host_value=host_level=0; host_color=-1;
#if CONFIG_NINI_LED_DAILY
	host_rest_duration_ms=0; host_ota_active=false;
	host_nini_dim=10000; host_nini_global=10000;
	host_nini_map[0]=1; host_nini_map[1]=2; host_nini_map[2]=3;
	host_retained_storage=(struct retained_data){.led_bright=25, .led_bind={0, 1, 2}};
	host_dual=false; host_role_a=host_role_b=LED_ROLE_NEUTRAL;
	host_level_a=host_level_b=host_value_a=host_value_b=0;
#endif
}
static inline uint32_t host_step(uint32_t now_ms) { host_now_ms=now_ms; return led_worker_step(); }
static inline struct led_token host_begin(enum led_owner owner,enum led_semantic state)
{
	struct led_token token=led_begin(owner,led_request_id());
	assert(token.session!=0);
	assert(led_state(token,1,state)==LED_ADMITTED);
	return token;
}
#endif
