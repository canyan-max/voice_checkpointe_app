/**
 ******************************************************************************
 *@file               :   led_indicator_app.c
 *@brief              :   Implement non-blocking product LED patterns.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!  2026
 ******************************************************************************
 */

/* Includes -----------------------------------------------------------------*/
#include <stdbool.h>
#include <stddef.h>
#include "FreeRTOS.h"
#include "task.h"
#include "timers.h"
#include "led_indicator_app.h"
#include "led_indicator_service.h"

/* define -------------------------------------------------------------------*/
#define LED_INDICATOR_TIMER_PERIOD_MS     (10U)
#define LED_INDICATOR_VOICE_SLOW_SLOT_MS  (2000U)
#define LED_INDICATOR_VOICE_FAST_SLOT_MS  (1500U)
#define LED_INDICATOR_VOICE_FAST_ON_MS    (30U)
#define LED_INDICATOR_VOICE_FAST_OFF_MS   (40U)
#define LED_INDICATOR_UPGRADE_TOGGLE_MS    (500U)
#define LED_INDICATOR_IMPORT_TOGGLE_MS     (500U)

/* variables ----------------------------------------------------------------*/
static StaticTimer_t               led_indicator_timer_control;
static TimerHandle_t               led_indicator_timer;
static TickType_t                  s_voice_started_at;
static led_indicator_voice_state_t s_voice_output;
static bool                        s_voice_active;
static uint8_t                     s_voice_fast;
static uint8_t                     led_indicator_is_started;
static uint32_t                    s_upgrade_changed_ms;
static bool                        s_upgrade_is_on;
/* Owned by the media worker; separate from the voice timer and upgrade lamp. */
static uint32_t s_import_changed_ms;
static bool     s_import_active;
static bool     s_import_is_on;

/* private functions --------------------------------------------------------*/
static led_indicator_voice_state_t led_indicator_voice_pattern(TickType_t elapsed_ticks) {
    const TickType_t slot_ticks = pdMS_TO_TICKS(
        (0U != s_voice_fast) ? LED_INDICATOR_VOICE_FAST_SLOT_MS : LED_INDICATOR_VOICE_SLOW_SLOT_MS);
    if (0U != s_voice_fast) {
        const TickType_t pulse_ticks  = pdMS_TO_TICKS(LED_INDICATOR_VOICE_FAST_ON_MS +
                                                      LED_INDICATOR_VOICE_FAST_OFF_MS);
        const TickType_t slot_elapsed = elapsed_ticks % slot_ticks;

        /* Restart the pulse at each color change, even if the old pulse was unfinished. */
        if ((slot_elapsed % pulse_ticks) >= pdMS_TO_TICKS(LED_INDICATOR_VOICE_FAST_ON_MS)) {
            return LED_INDICATOR_VOICE_OFF;
        }
    }
    return (0U == ((elapsed_ticks / slot_ticks) % 2U)) ? LED_INDICATOR_VOICE_RED
                                                       : LED_INDICATOR_VOICE_BLUE;
}

static void led_indicator_timer_callback(TimerHandle_t timer) {
    (void)timer;
    /* Serialize the GPIO writes with start/stop so a stale timer event cannot relight a lamp. */
    taskENTER_CRITICAL();
    if (s_voice_active) {
        const led_indicator_voice_state_t output = led_indicator_voice_pattern(xTaskGetTickCount() -
                                                                               s_voice_started_at);
        if ((output != s_voice_output) &&
            (PLATFORM_ERR_OK == led_indicator_service_voice_set(output))) {
            s_voice_output = output;
        }
    }
    taskEXIT_CRITICAL();
}

/* exported functions -------------------------------------------------------*/
platform_err_t led_indicator_app_init(void) {
    platform_err_t ret;

    if (0U != led_indicator_is_started) {
        return PLATFORM_ERR_OK;
    }

    ret = led_indicator_service_init();
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    if (NULL == led_indicator_timer) {
        led_indicator_timer = xTimerCreateStatic("led_indicator",
                                                 pdMS_TO_TICKS(LED_INDICATOR_TIMER_PERIOD_MS),
                                                 pdTRUE, NULL, led_indicator_timer_callback,
                                                 &led_indicator_timer_control);
    }
    if (NULL == led_indicator_timer) {
        return PLATFORM_ERR_HW;
    }
    if (pdPASS != xTimerStart(led_indicator_timer, 0U)) {
        return PLATFORM_ERR_BUSY;
    }
    led_indicator_is_started = 1U;
    return PLATFORM_ERR_OK;
}

platform_err_t led_indicator_app_voice_start(uint8_t fast) {
    platform_err_t ret;

    if (0U == led_indicator_is_started) {
        return PLATFORM_ERR_HW;
    }

    taskENTER_CRITICAL();
    ret            = led_indicator_service_voice_set(LED_INDICATOR_VOICE_RED);
    s_voice_active = (PLATFORM_ERR_OK == ret);
    if (s_voice_active) {
        s_voice_fast       = fast;
        s_voice_started_at = xTaskGetTickCount();
        s_voice_output     = LED_INDICATOR_VOICE_RED;
    } else {
        (void)led_indicator_service_voice_set(LED_INDICATOR_VOICE_OFF);
    }
    taskEXIT_CRITICAL();
    return ret;
}

platform_err_t led_indicator_app_voice_stop(void) {
    platform_err_t ret;

    if (0U == led_indicator_is_started) {
        return PLATFORM_ERR_HW;
    }

    taskENTER_CRITICAL();
    s_voice_active = false;
    ret            = led_indicator_service_voice_set(LED_INDICATOR_VOICE_OFF);
    taskEXIT_CRITICAL();
    return ret;
}

platform_err_t led_indicator_app_upgrade_start(uint32_t now_ms) {
    s_upgrade_changed_ms = now_ms;
    s_upgrade_is_on      = true;
    return led_indicator_service_upgrade_set(s_upgrade_is_on);
}

platform_err_t led_indicator_app_upgrade_poll(uint32_t now_ms) {
    if ((uint32_t)(now_ms - s_upgrade_changed_ms) < LED_INDICATOR_UPGRADE_TOGGLE_MS) {
        return PLATFORM_ERR_OK;
    }
    s_upgrade_changed_ms = now_ms;
    s_upgrade_is_on      = !s_upgrade_is_on;
    return led_indicator_service_upgrade_set(s_upgrade_is_on);
}

platform_err_t led_indicator_app_upgrade_stop(void) {
    s_upgrade_is_on = false;
    return led_indicator_service_upgrade_set(s_upgrade_is_on);
}

platform_err_t led_indicator_app_import_poll(uint8_t import_active, uint32_t now_ms) {
    const bool active = (0U != import_active);
    if (active != s_import_active) {
        s_import_active = active;
        s_import_is_on  = active;
    } else if (active && (now_ms - s_import_changed_ms >= LED_INDICATOR_IMPORT_TOGGLE_MS)) {
        s_import_is_on = !s_import_is_on;
    } else {
        return PLATFORM_ERR_OK;
    }
    s_import_changed_ms = now_ms;
    return led_indicator_service_import_set(s_import_is_on);
}

/* end of file --------------------------------------------------------------*/
