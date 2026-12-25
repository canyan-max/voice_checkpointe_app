/**
 **************************************************************************************************
 *@file               :   bsp_rtc.c
 *@brief              :   Bind the board real-time clock to its platform interface.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes --------------------------------------------------------------------------------------*/
#include "bsp_rtc.h"

/* define ----------------------------------------------------------------------------------------*/

/* typedef ---------------------------------------------------------------------------------------*/

/* variables -------------------------------------------------------------------------------------*/

/* private functions -----------------------------------------------------------------------------*/

/* exported functions ----------------------------------------------------------------------------*/
platform_err_t bsp_rtc_set(const plat_rtc_time_t *p_time) {
    return plat_rtc_set(p_time);
}

platform_err_t bsp_rtc_read(plat_rtc_time_t *p_time) {
    return plat_rtc_read(p_time);
}

platform_err_t bsp_rtc_alarm_set(uint32_t time_s, bool enabled) {
    return plat_rtc_alarm_set(time_s, enabled);
}

bool bsp_rtc_alarm_pending(void) {
    return plat_rtc_alarm_pending();
}

bool bsp_rtc_alarm_take(void) {
    return plat_rtc_alarm_take();
}

/* end of file -----------------------------------------------------------------------------------*/
