/**
 **************************************************************************************************
 *@file               :   led_indicator_service.h
 *@brief              :   Apply board LED indicator states.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef LED_INDICATOR_SERVICE_H
#define LED_INDICATOR_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

typedef enum LED_INDICATOR_VOICE_STATE_T {
    LED_INDICATOR_VOICE_OFF = 0U,
    LED_INDICATOR_VOICE_RED,
    LED_INDICATOR_VOICE_BLUE
} led_indicator_voice_state_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

platform_err_t led_indicator_service_init(void);
platform_err_t led_indicator_service_voice_set(led_indicator_voice_state_t state);
platform_err_t led_indicator_service_upgrade_set(bool on);
platform_err_t led_indicator_service_import_set(bool on);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* LED_INDICATOR_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
