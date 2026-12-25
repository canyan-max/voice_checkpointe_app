/**
 **************************************************************************************************
 *@file               :   plat_rtc.h
 *@brief              :   Define the MCU-independent real-time clock interface.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion ---------------------------------------------------------*/
#ifndef PLAT_RTC_H
#define PLAT_RTC_H

/* includes --------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ----------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef struct PLAT_RTC_TIME_T {
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  second;
} plat_rtc_time_t;

/* variables -------------------------------------------------------------------------------------*/

/* function --------------------------------------------------------------------------------------*/
/* Call once at startup after the millisecond timebase is running. */
void plat_rtc_init(void);

/* Task context only. The caller serializes access to this single calendar. */
platform_err_t plat_rtc_set(const plat_rtc_time_t *p_time);
/* p_time is updated only when the call succeeds. */
platform_err_t plat_rtc_read(plat_rtc_time_t *p_time);
/* Program one time-of-day match, in seconds since midnight. */
platform_err_t plat_rtc_alarm_set(uint32_t time_s, bool enabled);
bool           plat_rtc_alarm_pending(void);
bool           plat_rtc_alarm_take(void);
/* Board vector calls this only after detecting an Alarm A interrupt. */
void plat_rtc_alarm_irq(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* PLAT_RTC_H */
/* end of file -----------------------------------------------------------------------------------*/
