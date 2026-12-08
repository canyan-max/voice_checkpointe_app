/**
 ******************************************************************************
 *@file               :   led_indicator_app.h
 *@brief              :   Drive product LED indication patterns.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!  2026
 ******************************************************************************
 */
#ifndef LED_INDICATOR_APP_H
#define LED_INDICATOR_APP_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes -----------------------------------------------------------------*/
#include <stdint.h>
#include "plat_error.h"

/* functions ----------------------------------------------------------------*/
platform_err_t led_indicator_app_init(void);

platform_err_t led_indicator_app_voice_start(uint8_t fast);

platform_err_t led_indicator_app_voice_stop(void);

/* The upgrade task polls between start and stop. */
platform_err_t led_indicator_app_upgrade_start(uint32_t now_ms);
platform_err_t led_indicator_app_upgrade_poll(uint32_t now_ms);
platform_err_t led_indicator_app_upgrade_stop(void);

/* Media worker only. Pass zero when the import has returned to idle. */
platform_err_t led_indicator_app_import_poll(uint8_t import_active, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* LED_INDICATOR_APP_H */
