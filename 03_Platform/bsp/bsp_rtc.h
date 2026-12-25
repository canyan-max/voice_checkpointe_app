/**
 **************************************************************************************************
 *@file               :   bsp_rtc.h
 *@brief              :   Expose the board real-time clock.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion ---------------------------------------------------------*/
#ifndef BSP_RTC_H
#define BSP_RTC_H

/* includes --------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_rtc.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ----------------------------------------------------------------------------------------*/

/* typedef ---------------------------------------------------------------------------------------*/

/* variables -------------------------------------------------------------------------------------*/

/* function --------------------------------------------------------------------------------------*/
platform_err_t bsp_rtc_set(const plat_rtc_time_t *p_time);
platform_err_t bsp_rtc_read(plat_rtc_time_t *p_time);
platform_err_t bsp_rtc_alarm_set(uint32_t time_s, bool enabled);
bool           bsp_rtc_alarm_pending(void);
bool           bsp_rtc_alarm_take(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BSP_RTC_H */
/* end of file -----------------------------------------------------------------------------------*/
