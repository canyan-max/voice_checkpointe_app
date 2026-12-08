/**
 **************************************************************************************************
 *@file               :   camera_power_service.c
 *@brief              :   Apply camera power thresholds, timing and ADC freshness checks.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include "camera_power_service.h"
#include "bsp_camera_power.h"

/* define   -------------------------------------------------------------------------------------*/
#define CAMERA_POWER_ON_MV (12400U)
#define CAMERA_POWER_OFF_MV (11600U)
#define CAMERA_POWER_HOLD_MS (5000U)
#define CAMERA_POWER_AVERAGE_COUNT (8U)
#define CAMERA_POWER_MAX_SAMPLE_GAP_MS (100U)
#define CAMERA_POWER_ADC_STALE_MS (500U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static uint32_t s_window_mv[CAMERA_POWER_AVERAGE_COUNT];
static uint32_t s_window_sum_mv;
static uint32_t s_last_sample_ms;
static uint32_t s_qualify_since_ms;
static uint8_t  s_window_used;
static uint8_t  s_window_next;
static bool     s_have_sample;
static bool     s_qualifying;
static bool     s_enabled;

/* private functions -----------------------------------------------------------------------------*/
static void camera_power_reset_window(void) {
    s_window_sum_mv = 0U;
    s_window_used   = 0U;
    s_window_next   = 0U;
    s_qualifying    = false;
}

static void camera_power_add_sample(uint32_t input_mv) {
    if (CAMERA_POWER_AVERAGE_COUNT == s_window_used) {
        s_window_sum_mv -= s_window_mv[s_window_next];
    } else {
        s_window_used++;
    }
    s_window_mv[s_window_next] = input_mv;
    s_window_sum_mv += input_mv;
    s_window_next = (s_window_next + 1U) % CAMERA_POWER_AVERAGE_COUNT;
}

static platform_err_t camera_power_apply(camera_power_event_t   event,
                                         uint32_t               filtered_mv,
                                         camera_power_change_t *p_change) {
    const bool           enabled = (CAMERA_POWER_EVENT_ENABLED == event);
    const platform_err_t ret     = bsp_camera_power_set_enabled(enabled);
    if (PLATFORM_ERR_OK == ret) {
        s_enabled                   = enabled;
        s_qualifying                = false;
        p_change->event             = event;
        p_change->filtered_input_mv = filtered_mv;
    }
    return ret;
}

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t camera_power_service_init(void) {
    const platform_err_t ret = bsp_camera_power_set_enabled(false);
    if (PLATFORM_ERR_OK == ret) {
        s_enabled     = false;
        s_have_sample = false;
        camera_power_reset_window();
    }
    return ret;
}

platform_err_t camera_power_service_poll(uint32_t                     now_ms,
                                         const analog_input_sample_t *p_sample,
                                         camera_power_change_t       *p_change) {
    if ((NULL == p_sample) || (NULL == p_change)) {
        return PLATFORM_ERR_PARAM;
    }
    p_change->event             = CAMERA_POWER_EVENT_NONE;
    p_change->filtered_input_mv = 0U;

    if (!p_sample->input_valid ||
        ((now_ms - p_sample->input_sample_ms) >= CAMERA_POWER_ADC_STALE_MS)) {
        camera_power_reset_window();
        if (s_enabled &&
            (!s_have_sample || ((now_ms - s_last_sample_ms) >= CAMERA_POWER_ADC_STALE_MS))) {
            return camera_power_apply(CAMERA_POWER_EVENT_ADC_STALE, 0U, p_change);
        }
        return PLATFORM_ERR_OK;
    }

    const uint32_t sample_ms = p_sample->input_sample_ms;
    if (s_have_sample) {
        const uint32_t gap_ms = sample_ms - s_last_sample_ms;
        if (0U == gap_ms) {
            return PLATFORM_ERR_OK; /* Count each voltage conversion only once. */
        }
        if (gap_ms > CAMERA_POWER_MAX_SAMPLE_GAP_MS) {
            camera_power_reset_window();
            if (s_enabled && (gap_ms >= CAMERA_POWER_ADC_STALE_MS)) {
                return camera_power_apply(CAMERA_POWER_EVENT_ADC_STALE, 0U, p_change);
            }
        }
    }
    s_have_sample    = true;
    s_last_sample_ms = sample_ms;
    camera_power_add_sample(p_sample->input_mv);
    if (s_window_used < CAMERA_POWER_AVERAGE_COUNT) {
        return PLATFORM_ERR_OK;
    }

    /* Compare the full sum to preserve the strict boundaries before rounding. */
    const bool threshold_met = s_enabled ? (s_window_sum_mv <
                                            CAMERA_POWER_OFF_MV * CAMERA_POWER_AVERAGE_COUNT)
                                         : (s_window_sum_mv >
                                            CAMERA_POWER_ON_MV * CAMERA_POWER_AVERAGE_COUNT);
    if (!threshold_met) {
        s_qualifying = false;
        return PLATFORM_ERR_OK;
    }
    if (!s_qualifying) {
        s_qualifying       = true;
        s_qualify_since_ms = sample_ms;
        return PLATFORM_ERR_OK;
    }
    if ((sample_ms - s_qualify_since_ms) < CAMERA_POWER_HOLD_MS) {
        return PLATFORM_ERR_OK;
    }

    const camera_power_event_t event = s_enabled ? CAMERA_POWER_EVENT_UNDERVOLTAGE
                                                 : CAMERA_POWER_EVENT_ENABLED;
    return camera_power_apply(event, s_window_sum_mv / CAMERA_POWER_AVERAGE_COUNT, p_change);
}

/* end of file ----------------------------------------------------------------------------------*/
