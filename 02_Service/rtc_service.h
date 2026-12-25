/**
 **************************************************************************************************
 *@file               :   rtc_service.h
 *@brief              :   Set and read the board calendar on demand.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion ---------------------------------------------------------*/
#ifndef RTC_SERVICE_H
#define RTC_SERVICE_H

/* includes --------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_rtc.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ----------------------------------------------------------------------------------------*/
#define RTC_ALARM_SLOT_COUNT (4U)

/* typedef --------------------------------------------------------------------------------------*/
typedef plat_rtc_time_t rtc_time_t;

typedef enum RTC_SERVICE_RESULT_T {
    RTC_SERVICE_OK = 0U,
    RTC_SERVICE_INVALID_TIME,
    RTC_SERVICE_UNAVAILABLE,
} rtc_service_result_t;

typedef enum RTC_ALARM_ACTION_T {
    RTC_ALARM_ACTION_MP3 = 0U,
    RTC_ALARM_ACTION_TTS,
} rtc_alarm_action_t;

typedef struct RTC_ALARM_T {
    uint32_t           id;
    uint32_t           time_s;
    rtc_alarm_action_t action;
    bool               enabled;
} rtc_alarm_t;

typedef struct RTC_ALARM_EVENT_T {
    rtc_alarm_t alarm;
    uint32_t    time_s;
    uint8_t     slot; /* 1-based; zero means no configured alarm is due. */
    bool        probe;
} rtc_alarm_event_t;

/* variables -------------------------------------------------------------------------------------*/

/* function --------------------------------------------------------------------------------------*/
/* Accepts a date in 2000-2099 and a 24-hour time. No time-zone conversion is applied.
 * Invoke in task context, with access serialized by the caller. */
rtc_service_result_t rtc_service_set(const rtc_time_t *p_time);
/* On failure, p_time is left unchanged. */
rtc_service_result_t rtc_service_read(rtc_time_t *p_time);

/* Caller serializes RTC access. Only alarm_pending may be called without ownership. */
platform_err_t rtc_service_alarm_start(uint32_t probe_period_s);
/* An id of zero changes only enabled on an existing slot. */
platform_err_t rtc_service_alarm_set(uint8_t slot, const rtc_alarm_t *p_alarm);
platform_err_t rtc_service_alarm_read(rtc_alarm_t *p_alarms, size_t capacity);
bool           rtc_service_alarm_pending(void);
/* Returns the captured event even if rearming fails. */
platform_err_t rtc_service_alarm_poll(rtc_alarm_event_t *p_event);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* RTC_SERVICE_H */
/* end of file -----------------------------------------------------------------------------------*/
