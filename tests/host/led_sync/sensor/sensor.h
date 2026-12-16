#ifndef LED_SYNC_HOST_STUB_SENSOR_H
#define LED_SYNC_HOST_STUB_SENSOR_H
/* nini 夹具桩头：只在 CONFIG_NINI_LED_DAILY=1 时被 led.c include。 */
#include <stdint.h>
int64_t sensor_rest_duration_ms(void);
#endif
