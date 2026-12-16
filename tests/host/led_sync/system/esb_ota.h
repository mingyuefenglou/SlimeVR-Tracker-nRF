#ifndef LED_SYNC_HOST_STUB_ESB_OTA_H
#define LED_SYNC_HOST_STUB_ESB_OTA_H
/* nini 夹具桩头：只在 CONFIG_NINI_LED_DAILY=1 时被 led.c include。 */
#include <stdbool.h>
bool esb_ota_is_active(void);
#endif
