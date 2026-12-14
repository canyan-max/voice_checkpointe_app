/**
 **************************************************************************************************
 *@file               :   board_poll_app.c
 *@brief              :   Run the periodic board input and media feedback checks.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include "FreeRTOS.h"
#include "task.h"
#include "board_poll_app.h"
#include "alarm_output_service.h"
#include "analog_input_service.h"
#include "audio_playback_app.h"
#include "audio_volume_app.h"
#include "board_media_app.h"
#include "camera_power_service.h"
#include "key_input_service.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "sd_card_presence_app.h"

/* define   -------------------------------------------------------------------------------------*/
#define BOARD_POLL_PERIOD_MS            (10U)
#define BOARD_POLL_ADC_ERROR_LOG_MS     (1000U)
#define BOARD_POLL_STACK_WORDS          (1536U)
#define BOARD_POLL_FIRST_SW             (3U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
_Static_assert(KEY_INPUT_SW3 == BOARD_MEDIA_SW3_INDEX && KEY_INPUT_SW4 == BOARD_MEDIA_SW4_INDEX,
               "Key indexes must match the media menu");

static StaticTask_t           s_task_tcb;
static StackType_t            s_task_stack[BOARD_POLL_STACK_WORDS];
static TaskHandle_t           p_poll_task;
static uint8_t                s_key_error_logged[KEY_INPUT_NUM];

/* private  functions  --------------------------------------------------------------------------*/
static void board_poll_dispatch_key(uint8_t index, button_event_t event, uint32_t now_ms) {
    if (BUTTON_EVENT_NONE == event || 0U != board_media_app_handle_key(index, event, now_ms)) {
        return;
    }
    if (BUTTON_EVENT_DOUBLE_CLICK == event) {
        const uint32_t       track_id = (BOARD_MEDIA_SW3_INDEX == index) ? 1U : 2U;
        const platform_err_t ret      = audio_playback_app_play_stored(track_id);
        if (PLATFORM_ERR_OK == ret) {
            plat_log_i("Audio QSPI playback queued: id=%lu", (unsigned long)track_id);
        } else {
            plat_log_w("Audio QSPI playback not queued: id=%lu ret=%d", (unsigned long)track_id,
                       (int)ret);
        }
    } else if (BUTTON_EVENT_CLICK == event) {
        const int8_t         step = (BOARD_MEDIA_SW3_INDEX == index) ? -1 : 1;
        const platform_err_t ret  = audio_volume_app_request_step(step);
        if (PLATFORM_ERR_OK != ret) {
            plat_log_w("Audio volume step not queued: step=%d ret=%d", (int)step, (int)ret);
        }
    }
}

static void board_poll_keys_init(uint32_t now_ms) {
    for (key_input_id_t id = KEY_INPUT_SW3; id < KEY_INPUT_NUM; ++id) {
        const platform_err_t ret = key_input_service_init(id, now_ms);
        if (PLATFORM_ERR_OK != ret) {
            plat_log_e("SW%u init failed, ret=%d", (unsigned int)(id + BOARD_POLL_FIRST_SW),
                       (int)ret);
        }
    }
}

static void board_poll_keys(uint32_t now_ms) {
    for (key_input_id_t id = KEY_INPUT_SW3; id < KEY_INPUT_NUM; ++id) {
        button_event_t       event = BUTTON_EVENT_NONE;
        const platform_err_t ret   = key_input_service_poll(id, now_ms, &event);
        if (PLATFORM_ERR_OK != ret) {
            if (0U == s_key_error_logged[id]) {
                plat_log_e("SW%u poll failed, ret=%d", (unsigned int)(id + BOARD_POLL_FIRST_SW),
                           (int)ret);
                s_key_error_logged[id] = 1U;
            }
            continue;
        }
        s_key_error_logged[id] = 0U;
        board_poll_dispatch_key((uint8_t)id, event, now_ms);
    }
}

static void (*pf_poll_pir)(uint32_t now_ms);

static void board_poll_alarm(void) {
    static bool          s_error_logged;
    const platform_err_t ret = alarm_output_service_poll(plat_tick_get_ms());
    if ((PLATFORM_ERR_OK != ret) && !s_error_logged) {
        plat_log_w("Alarm output update failed: ret=%d", (int)ret);
    }
    s_error_logged = (PLATFORM_ERR_OK != ret);
}

static void board_poll_camera_power(uint32_t now_ms, const analog_input_sample_t *p_sample) {
    static bool           s_error_logged;
    camera_power_change_t change = {0};
    const platform_err_t  ret    = camera_power_service_poll(now_ms, p_sample, &change);
    if ((PLATFORM_ERR_OK != ret) && !s_error_logged) {
        plat_log_w("PE15 12V update failed: ret=%d", (int)ret);
    }
    s_error_logged = (PLATFORM_ERR_OK != ret);

    switch (change.event) {
        case CAMERA_POWER_EVENT_ENABLED:
            plat_log_i("PE15 12V enabled: input=%lu mV", (unsigned long)change.filtered_input_mv);
            break;
        case CAMERA_POWER_EVENT_UNDERVOLTAGE:
            plat_log_i("PE15 12V disabled: low input=%lu mV",
                       (unsigned long)change.filtered_input_mv);
            break;
        case CAMERA_POWER_EVENT_ADC_STALE:
            plat_log_w("PE15 12V disabled: ADC stale");
            break;
        case CAMERA_POWER_EVENT_NONE:
        default:
            break;
    }
}

static void board_poll_analog(uint32_t now_ms, bool camera_ready) {
    static uint32_t s_last_error_log_ms;

    platform_err_t ret = analog_input_service_poll(now_ms);
    if (camera_ready) {
        analog_input_sample_t sample       = {0};
        const platform_err_t  snapshot_ret = analog_input_service_get_latest(&sample);
        board_poll_camera_power(now_ms, &sample);
        if (PLATFORM_ERR_OK == ret) {
            ret = snapshot_ret;
        }
    }
    if (PLATFORM_ERR_OK != ret && (now_ms - s_last_error_log_ms) >= BOARD_POLL_ADC_ERROR_LOG_MS) {
        s_last_error_log_ms = now_ms;
        plat_log_w("ADC sampling failed: ret=%d", (int)ret);
    }
}

static void board_poll_task(void *p_context) {
    (void)p_context;
    const platform_err_t alarm_init_ret = alarm_output_service_init();
    if (PLATFORM_ERR_OK != alarm_init_ret) {
        plat_log_e("Alarm output init failed: ret=%d", (int)alarm_init_ret);
    }
    const platform_err_t camera_init_ret = camera_power_service_init();
    if (PLATFORM_ERR_OK != camera_init_ret) {
        plat_log_e("PE15 12V init failed: ret=%d", (int)camera_init_ret);
    }
    const platform_err_t analog_init_ret = analog_input_service_init();
    if (PLATFORM_ERR_OK != analog_init_ret) {
        plat_log_e("ADC sampling init failed: ret=%d", (int)analog_init_ret);
    }
    board_poll_keys_init(plat_tick_get_ms());

    for (;;) {
        if (PLATFORM_ERR_OK == alarm_init_ret) {
            board_poll_alarm();
        }
        if (PLATFORM_ERR_OK == analog_init_ret) {
            board_poll_analog(plat_tick_get_ms(), PLATFORM_ERR_OK == camera_init_ret);
        }
        /* Keep board sampling short. Slower checks can gate on elapsed time;
         * long operations belong in their own worker. */
        sd_card_presence_app_poll();

        const uint32_t now_ms       = plat_tick_get_ms();
        uint32_t       media_events = 0U;
        if (pdTRUE != xTaskNotifyWait(0U, UINT32_MAX, &media_events, 0U)) {
            media_events = 0U;
        }
        board_media_app_poll(media_events, now_ms);
        board_poll_keys(now_ms);
        if (NULL != pf_poll_pir) {
            pf_poll_pir(now_ms);
        }

        vTaskDelay(pdMS_TO_TICKS(BOARD_POLL_PERIOD_MS));
    }
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t board_poll_app_start(void (*pf_pir_poll)(uint32_t now_ms)) {
    if (NULL == p_poll_task) {
        plat_log_i("Board keys: SW3/SW4 click=volume, "
                   "hold SW3=import, hold SW4=OTA (both stop playback)");
        plat_log_i("Board keys: double-click SW3=QSPI MP3 id 1, SW4=id 2");
        pf_poll_pir = pf_pir_poll;
        p_poll_task = xTaskCreateStatic(board_poll_task, "board_poll", BOARD_POLL_STACK_WORDS, NULL,
                                        tskIDLE_PRIORITY, s_task_stack, &s_task_tcb);
    }
    return NULL != p_poll_task;
}

void board_poll_app_post_media_events(uint32_t events) {
    if (NULL != p_poll_task) {
        /* eSetBits merges pending results; it does not wait for the poll task. */
        (void)xTaskNotify(p_poll_task, events, eSetBits);
    }
}

/* end of file ----------------------------------------------------------------------------------*/
