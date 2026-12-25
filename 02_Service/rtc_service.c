/**
 **************************************************************************************************
 *@file               :   rtc_service.c
 *@brief              :   Validate calendar values and report RTC availability.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes --------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include <string.h>
#include "rtc_service.h"
#include "bsp_rtc.h"

/* define ----------------------------------------------------------------------------------------*/
#define RTC_DAY_S (86400U)

/* typedef ---------------------------------------------------------------------------------------*/

/* variables -------------------------------------------------------------------------------------*/
static rtc_alarm_t       s_alarms[RTC_ALARM_SLOT_COUNT];
static rtc_alarm_event_t s_next_alarm;
static uint32_t          s_probe_period_s;

/* private functions -----------------------------------------------------------------------------*/
static bool rtc_service_time_valid(const rtc_time_t *p_time) {
    static const uint8_t s_days_per_month[] = {31U, 28U, 31U, 30U, 31U, 30U,
                                               31U, 31U, 30U, 31U, 30U, 31U};
    if ((NULL == p_time) || (p_time->year < 2000U) || (p_time->year > 2099U) ||
        (0U == p_time->month) || (p_time->month > sizeof(s_days_per_month)) ||
        (0U == p_time->day) || (p_time->hour > 23U) || (p_time->minute > 59U) ||
        (p_time->second > 59U)) {
        return false;
    }

    uint8_t days_in_month = s_days_per_month[p_time->month - 1U];
    /* Within 2000-2099, every year divisible by four is a leap year. */
    if ((2U == p_time->month) && (0U == p_time->year % 4U)) {
        days_in_month++;
    }
    return p_time->day <= days_in_month;
}

static platform_err_t rtc_service_alarm_rearm(uint32_t fired_s) {
    bool enabled = 0U != s_probe_period_s;
    for (size_t i = 0U; i < RTC_ALARM_SLOT_COUNT; ++i) {
        enabled = enabled || s_alarms[i].enabled;
    }
    s_next_alarm = (rtc_alarm_event_t){0};
    if (!enabled) {
        return bsp_rtc_alarm_set(0U, false);
    }
    rtc_time_t now = {0};
    if (RTC_SERVICE_OK != rtc_service_read(&now)) {
        const platform_err_t stop = bsp_rtc_alarm_set(0U, false);
        return (PLATFORM_ERR_OK == stop) ? PLATFORM_ERR_HW : stop;
    }
    uint32_t now_s = (uint32_t)now.hour * 3600U + (uint32_t)now.minute * 60U + now.second;
    /* Alarm A can interrupt before the calendar shadow shows the new second. */
    if (fired_s == (now_s + 1U) % RTC_DAY_S) {
        now_s = fired_s;
    }
    uint32_t          next_delta_s = RTC_DAY_S + 1U;
    rtc_alarm_event_t next         = {0};
    if (0U != s_probe_period_s) {
        next_delta_s = s_probe_period_s - now_s % s_probe_period_s;
        next.probe   = true;
    }
    for (size_t i = 0U; i < RTC_ALARM_SLOT_COUNT; ++i) {
        const rtc_alarm_t *p_alarm = &s_alarms[i];
        if (!p_alarm->enabled) {
            continue;
        }
        const uint32_t delta_s = (p_alarm->time_s > now_s) ? p_alarm->time_s - now_s
                                                           : RTC_DAY_S - now_s + p_alarm->time_s;
        if (delta_s <= next_delta_s) {
            next.probe   = next.probe && (delta_s == next_delta_s);
            next_delta_s = delta_s;
            next.slot    = (uint8_t)(i + 1U);
            next.alarm   = *p_alarm;
        }
    }
    next.time_s              = (now_s + next_delta_s) % RTC_DAY_S;
    const platform_err_t ret = bsp_rtc_alarm_set(next.time_s, true);
    if (PLATFORM_ERR_OK == ret) {
        s_next_alarm = next;
    }
    return ret;
}

/* exported functions ----------------------------------------------------------------------------*/
rtc_service_result_t rtc_service_set(const rtc_time_t *p_time) {
    if (!rtc_service_time_valid(p_time)) {
        return RTC_SERVICE_INVALID_TIME;
    }
    if (PLATFORM_ERR_OK != bsp_rtc_set(p_time)) {
        return RTC_SERVICE_UNAVAILABLE;
    }
    return (PLATFORM_ERR_OK == rtc_service_alarm_rearm(RTC_DAY_S)) ? RTC_SERVICE_OK
                                                                   : RTC_SERVICE_UNAVAILABLE;
}

rtc_service_result_t rtc_service_read(rtc_time_t *p_time) {
    if (NULL == p_time) {
        return RTC_SERVICE_INVALID_TIME;
    }

    rtc_time_t time = {0};
    if ((PLATFORM_ERR_OK != bsp_rtc_read(&time)) || !rtc_service_time_valid(&time)) {
        return RTC_SERVICE_UNAVAILABLE;
    }
    *p_time = time;
    return RTC_SERVICE_OK;
}

platform_err_t rtc_service_alarm_start(uint32_t probe_period_s) {
    if (0U != probe_period_s && 0U != RTC_DAY_S % probe_period_s) {
        return PLATFORM_ERR_PARAM;
    }
    s_probe_period_s = probe_period_s;
    return rtc_service_alarm_rearm(RTC_DAY_S);
}

platform_err_t rtc_service_alarm_set(uint8_t slot, const rtc_alarm_t *p_alarm) {
    if (NULL == p_alarm || 0U == slot || slot > RTC_ALARM_SLOT_COUNT) {
        return PLATFORM_ERR_PARAM;
    }
    const size_t      index    = slot - 1U;
    const rtc_alarm_t previous = s_alarms[index];
    if (0U == p_alarm->id && 0U == previous.id) {
        return PLATFORM_ERR_PARAM;
    }
    rtc_alarm_t alarm = (0U == p_alarm->id) ? previous : *p_alarm;
    alarm.enabled     = p_alarm->enabled;
    if (alarm.time_s >= RTC_DAY_S ||
        (RTC_ALARM_ACTION_MP3 != alarm.action && RTC_ALARM_ACTION_TTS != alarm.action)) {
        return PLATFORM_ERR_PARAM;
    }
    for (size_t i = 0U; alarm.enabled && i < RTC_ALARM_SLOT_COUNT; ++i) {
        if (i != index && s_alarms[i].enabled && s_alarms[i].time_s == alarm.time_s) {
            return PLATFORM_ERR_PARAM;
        }
    }
    s_alarms[index]          = alarm;
    const platform_err_t ret = rtc_service_alarm_rearm(RTC_DAY_S);
    if (PLATFORM_ERR_OK != ret) {
        s_alarms[index]               = previous;
        const platform_err_t restored = rtc_service_alarm_rearm(RTC_DAY_S);
        return (PLATFORM_ERR_OK == restored) ? ret : restored;
    }
    return PLATFORM_ERR_OK;
}

platform_err_t rtc_service_alarm_read(rtc_alarm_t *p_alarms, size_t capacity) {
    if (NULL == p_alarms || capacity < RTC_ALARM_SLOT_COUNT) {
        return PLATFORM_ERR_PARAM;
    }
    memcpy(p_alarms, s_alarms, sizeof(s_alarms));
    return PLATFORM_ERR_OK;
}

bool rtc_service_alarm_pending(void) {
    return bsp_rtc_alarm_pending();
}

platform_err_t rtc_service_alarm_poll(rtc_alarm_event_t *p_event) {
    if (NULL == p_event) {
        return PLATFORM_ERR_PARAM;
    }
    *p_event = (rtc_alarm_event_t){0};
    if (!bsp_rtc_alarm_take()) {
        return PLATFORM_ERR_OK;
    }
    *p_event = s_next_alarm;
    return rtc_service_alarm_rearm(p_event->time_s);
}

/* end of file -----------------------------------------------------------------------------------*/
