/**
 **************************************************************************************************
 *@file               :   led_indicator_service.c
 *@brief              :   Apply board LED indicator states.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "led_indicator_service.h"
#include "bsp_led.h"
/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private  functions  --------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/

platform_err_t led_indicator_service_init(void) {
    return bsp_led_init();
}

platform_err_t led_indicator_service_voice_set(led_indicator_voice_state_t state) {
    platform_err_t ret = PLATFORM_ERR_PARAM;

    switch (state) {
        case LED_INDICATOR_VOICE_RED:
            ret = bsp_led_set(BSP_LED_OUTPUT_BLUE, BSP_LED_OFF);
            return (PLATFORM_ERR_OK == ret) ? bsp_led_set(BSP_LED_OUTPUT_RED, BSP_LED_ON) : ret;
        case LED_INDICATOR_VOICE_BLUE:
            ret = bsp_led_set(BSP_LED_OUTPUT_RED, BSP_LED_OFF);
            return (PLATFORM_ERR_OK == ret) ? bsp_led_set(BSP_LED_OUTPUT_BLUE, BSP_LED_ON) : ret;
        case LED_INDICATOR_VOICE_OFF: {
            ret                           = bsp_led_set(BSP_LED_OUTPUT_RED, BSP_LED_OFF);
            const platform_err_t blue_ret = bsp_led_set(BSP_LED_OUTPUT_BLUE, BSP_LED_OFF);
            return (PLATFORM_ERR_OK == ret) ? blue_ret : ret;
        }
        default:
            return PLATFORM_ERR_PARAM;
    }
}

platform_err_t led_indicator_service_upgrade_set(bool on) {
    return bsp_led_set(BSP_LED_UPDATE, on ? BSP_LED_ON : BSP_LED_OFF);
}

platform_err_t led_indicator_service_import_set(bool on) {
    return bsp_led_set(BSP_LED_BROADCAST, on ? BSP_LED_ON : BSP_LED_OFF);
}

/* end of file ----------------------------------------------------------------------------------*/
