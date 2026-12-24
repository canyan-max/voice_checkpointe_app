/**
 **************************************************************************************************
 *@file               :   camera_audio_activity_service.c
 *@brief              :   Detect camera audio activity from fresh ADC samples.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include "camera_audio_activity_service.h"

/* define   -------------------------------------------------------------------------------------*/
#define CAMERA_AUDIO_ACTIVE_MV (1200U) /* Trial threshold for board measurements. */
#define CAMERA_AUDIO_QUIET_MV (1000U)
#define CAMERA_AUDIO_QUIET_HOLD_MS (2000U) /* Bridge short pauses in the audio. */
#define CAMERA_AUDIO_MAX_SAMPLE_GAP_MS (100U) /* PA0 normally updates every 20 ms. */

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static uint32_t s_last_sample_ms;
static uint32_t s_qualify_since_ms;
static bool     s_have_sample;
static bool     s_qualifying;
static bool     s_active;

/* private  functions  --------------------------------------------------------------------------*/
static camera_audio_activity_event_t camera_audio_detect_active(uint16_t sample_mv) {
    if (sample_mv < CAMERA_AUDIO_ACTIVE_MV) {
        return CAMERA_AUDIO_ACTIVITY_EVENT_NONE;
    }
    s_qualifying = false;
    s_active     = true;
    return CAMERA_AUDIO_ACTIVITY_EVENT_ACTIVE;
}

static camera_audio_activity_event_t camera_audio_detect_quiet(uint32_t sample_ms,
                                                               uint16_t sample_mv) {
    if (sample_mv >= CAMERA_AUDIO_QUIET_MV) {
        s_qualifying = false;
        return CAMERA_AUDIO_ACTIVITY_EVENT_NONE;
    }
    if (!s_qualifying) {
        s_qualify_since_ms = sample_ms;
        s_qualifying       = true;
    }
    if ((sample_ms - s_qualify_since_ms) < CAMERA_AUDIO_QUIET_HOLD_MS) {
        return CAMERA_AUDIO_ACTIVITY_EVENT_NONE;
    }
    s_qualifying = false;
    s_active     = false;
    return CAMERA_AUDIO_ACTIVITY_EVENT_QUIET;
}

/* exported functions ---------------------------------------------------------------------------*/
camera_audio_activity_event_t
camera_audio_activity_service_poll(uint32_t now_ms, const analog_input_sample_t *p_sample) {
    if (NULL == p_sample || !p_sample->audio_valid ||
        (now_ms - p_sample->audio_sample_ms) >= CAMERA_AUDIO_MAX_SAMPLE_GAP_MS) {
        s_have_sample = false;
        s_qualifying  = false;
        return CAMERA_AUDIO_ACTIVITY_EVENT_NONE;
    }

    const uint32_t sample_ms = p_sample->audio_sample_ms;
    if (s_have_sample) {
        const uint32_t gap_ms = sample_ms - s_last_sample_ms;
        if (0U == gap_ms) {
            return CAMERA_AUDIO_ACTIVITY_EVENT_NONE;
        }
        if (gap_ms >= CAMERA_AUDIO_MAX_SAMPLE_GAP_MS) {
            s_qualifying = false;
        }
    }
    s_last_sample_ms = sample_ms;
    s_have_sample    = true;

    if (s_active) {
        return camera_audio_detect_quiet(sample_ms, p_sample->audio_mv);
    }
    return camera_audio_detect_active(p_sample->audio_mv);
}

/* end of file ----------------------------------------------------------------------------------*/
