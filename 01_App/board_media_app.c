/**
 **************************************************************************************************
 *@file               :   board_media_app.c
 *@brief              :   Media task, selection menu and feedback for import and upgrades.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "board_media_app.h"
#include "audio_playback_app.h"
#include "led_indicator_app.h"
#include "plat_log.h"
#include "plat_sys.h"
/* define   -------------------------------------------------------------------------------------*/
#define BOARD_MEDIA_MENU_TIMEOUT_MS   (10000U)
#define BOARD_MEDIA_FEEDBACK_WAIT_MS  (8000U)
#define BOARD_MEDIA_FEEDBACK_RETRY_MS (100U)
#define BOARD_MEDIA_REBOOT_VOICE_WAIT_MS (20000U)
#define BOARD_MEDIA_STACK_WORDS          (1536U)
#define BOARD_MEDIA_IDLE_MS              (10U)
#define BOARD_MEDIA_ACTIVE_MS            (1U)
#define BOARD_MEDIA_DELETE_LOCK_TIMEOUT_MS (1000U)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum BOARD_MEDIA_REQUEST_T {
    BOARD_MEDIA_REQUEST_NONE = 0U,
    BOARD_MEDIA_REQUEST_TF,
    BOARD_MEDIA_REQUEST_USB,
    BOARD_MEDIA_REQUEST_AUDIO_IMPORT_TF,
    BOARD_MEDIA_REQUEST_AUDIO_IMPORT_USB,
} board_media_request_t;

typedef enum BOARD_MEDIA_MENU_STATE_T {
    BOARD_MEDIA_MENU_IDLE = 0U,
    BOARD_MEDIA_MENU_WAIT_RELEASE,
    BOARD_MEDIA_MENU_SELECT,
} board_media_menu_state_t;

typedef enum BOARD_MEDIA_FEEDBACK_T {
    BOARD_MEDIA_FEEDBACK_NONE = 0U,
    BOARD_MEDIA_FEEDBACK_STARTED,
    BOARD_MEDIA_FEEDBACK_FAILED,
    BOARD_MEDIA_FEEDBACK_IMPORT_STARTED,
    BOARD_MEDIA_FEEDBACK_IMPORT_DONE,
    BOARD_MEDIA_FEEDBACK_IMPORT_FAILED,
    BOARD_MEDIA_FEEDBACK_CANCELED,
} board_media_feedback_t;

typedef enum BOARD_MEDIA_REBOOT_T {
    BOARD_MEDIA_REBOOT_IDLE = 0U,
    BOARD_MEDIA_REBOOT_WAIT_VOICE,
    BOARD_MEDIA_REBOOT_READY,
    BOARD_MEDIA_REBOOT_VOICE_FAILED,
    BOARD_MEDIA_REBOOT_TIMED_OUT,
} board_media_reboot_t;

typedef struct BOARD_MEDIA_MENU_T {
    board_media_menu_state_t state;
    uint32_t                 since_ms;
    uint8_t                  pressed_mask;
    uint8_t                  request_pending;
    uint8_t                  active;
    uint8_t                  select_import;
    uint8_t                  audio_reserved;
    uint8_t                  prompt_pending;
    board_media_request_t    choice;
    board_media_feedback_t   feedback;
    uint32_t                 feedback_events;
    uint32_t                 feedback_since_ms;
    uint32_t                 feedback_attempt_ms;
    uint32_t                 reboot_wait_ms;
} board_media_menu_t;

/* variables ------------------------------------------------------------------------------------*/
static board_media_menu_t s_menu;
/* The key task and player completion callback share this flag. */
static board_media_reboot_t s_reboot;
/* One task owns USB Host, firmware upgrades and media import until reset.
 * Keep the existing worker stack budget. */
static StackType_t                s_task_stack[BOARD_MEDIA_STACK_WORDS];
static StaticTask_t               s_task_tcb;
static TaskHandle_t               p_media_task;
static board_media_io_t           s_io;
static qspi_access_t              s_import_lock;
static audio_import_save_config_t pf_save_config;
/* The caller reserves the media; only the worker advances or releases this request. */
static uint8_t  s_delete_active;
static uint32_t s_delete_id;
static uint32_t s_delete_last_progress_ms;

/* private  functions  --------------------------------------------------------------------------*/
static board_media_reboot_t board_media_reboot_get(void);

static uint8_t board_media_upgrade_active(void) {
    return (0U != s_io.usb_upgrade.pf_is_active() || 0U != s_io.tf_upgrade.pf_is_active());
}

static uint32_t board_media_import_result_events(void) {
    const audio_import_batch_result_t batch  = audio_import_app_result();
    uint32_t                          result = BOARD_MEDIA_EVENT_IMPORT_DONE;
    if (AUDIO_IMPORT_RESULT_OK == batch.deletion &&
        AUDIO_IMPORT_RESULT_NOT_FOUND == batch.config &&
        AUDIO_IMPORT_RESULT_NOT_FOUND == batch.mp3) {
        return result | BOARD_MEDIA_EVENT_DELETE_OK;
    }
    if (AUDIO_IMPORT_RESULT_FAILED == batch.deletion) {
        return result | BOARD_MEDIA_EVENT_DELETE_FAILED;
    }
    if (AUDIO_IMPORT_RESULT_OK == batch.config) {
        result |= BOARD_MEDIA_EVENT_CONFIG_OK;
    } else if (AUDIO_IMPORT_RESULT_FAILED == batch.config) {
        result |= BOARD_MEDIA_EVENT_CONFIG_FAILED;
    }
    if (AUDIO_IMPORT_RESULT_OK == batch.mp3) {
        result |= BOARD_MEDIA_EVENT_MP3_OK;
    } else if (AUDIO_IMPORT_RESULT_FAILED == batch.mp3) {
        result |= BOARD_MEDIA_EVENT_MP3_FAILED;
    }
    if (0U != batch.mp3_no_space) {
        result |= BOARD_MEDIA_EVENT_MP3_NO_SPACE;
    }
    return result;
}

static uint32_t board_media_dispatch(uint32_t request) {
    if (0U != remote_file_app_is_active() || 0U != board_media_app_mp3_delete_active()) {
        return (BOARD_MEDIA_REQUEST_AUDIO_IMPORT_TF == request ||
                BOARD_MEDIA_REQUEST_AUDIO_IMPORT_USB == request)
                   ? BOARD_MEDIA_EVENT_IMPORT_FAILED
                   : BOARD_MEDIA_EVENT_START_FAILED;
    }
    switch (request) {
        case BOARD_MEDIA_REQUEST_AUDIO_IMPORT_TF:
        case BOARD_MEDIA_REQUEST_AUDIO_IMPORT_USB: {
            const audio_import_app_media_t *p_media = (BOARD_MEDIA_REQUEST_AUDIO_IMPORT_USB ==
                                                       request)
                                                          ? &s_io.usb_import
                                                          : NULL;
            if (NULL == pf_save_config) {
                plat_log_w("AUDIO_IMPORT QSPI not ready");
                return BOARD_MEDIA_EVENT_IMPORT_FAILED;
            }
            return (0U != audio_import_app_request(&s_import_lock, p_media, pf_save_config))
                       ? BOARD_MEDIA_EVENT_IMPORT_STARTED
                       : BOARD_MEDIA_EVENT_IMPORT_FAILED;
        }
        case BOARD_MEDIA_REQUEST_TF:
            s_io.tf_upgrade.pf_request();
            break;
        case BOARD_MEDIA_REQUEST_USB:
            s_io.usb_upgrade.pf_request();
            break;
        default:
            return BOARD_MEDIA_EVENT_START_FAILED;
    }
    return (0U != board_media_upgrade_active()) ? BOARD_MEDIA_EVENT_STARTED
                                                : BOARD_MEDIA_EVENT_START_FAILED;
}

static void board_media_import_led_poll(uint8_t import_active) {
    const platform_err_t ret = led_indicator_app_import_poll(import_active, plat_tick_get_ms());
    if (PLATFORM_ERR_OK != ret) {
        plat_log_w("AUDIO_IMPORT LED update failed: ret=%d", (int)ret);
    }
}

static void board_media_mp3_delete_finish(storage_filesystem_service_ret_t ret) {
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        plat_log_i("AUDIO_DELETE complete id=%lu stack_free_words=%lu", (unsigned long)s_delete_id,
                   (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    } else {
        plat_log_w("AUDIO_DELETE failed id=%lu ret=%u", (unsigned long)s_delete_id,
                   (unsigned int)ret);
    }
    taskENTER_CRITICAL();
    s_delete_active = 0U;
    taskEXIT_CRITICAL();
    audio_playback_app_remote_media_end();
}

static void board_media_mp3_delete_poll(void) {
    if (0U == board_media_app_mp3_delete_active()) {
        return;
    }
    if (0U == s_import_lock.pf_lock(0U)) {
        if (plat_tick_get_ms() - s_delete_last_progress_ms >= BOARD_MEDIA_DELETE_LOCK_TIMEOUT_MS) {
            board_media_mp3_delete_finish(STORAGE_FILESYSTEM_SERVICE_RET_BUSY);
        }
        return;
    }
    uint8_t                                more = 0U;
    const storage_filesystem_service_ret_t ret  = audio_import_app_delete_stored_step(s_delete_id,
                                                                                      &more);
    s_import_lock.pf_unlock();
    if (0U != more && STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        s_delete_last_progress_ms = plat_tick_get_ms();
    } else {
        board_media_mp3_delete_finish(ret);
    }
}

static void board_media_task(void *p_context) {
    (void)p_context;
    for (;;) {
        s_io.pf_usb_host_poll();
        const uint8_t was_active = board_media_upgrade_active();
        s_io.usb_upgrade.pf_poll();
        s_io.tf_upgrade.pf_poll();
        const uint8_t active = board_media_upgrade_active();

        const uint8_t import_was_active = audio_import_app_is_active();
        if (0U != import_was_active) {
            board_media_import_led_poll(import_was_active);
        }
        audio_import_app_poll();
        const uint8_t import_active = audio_import_app_is_active();
        if (0U != import_was_active && 0U == import_active) {
            board_media_import_led_poll(0U);
            s_io.pf_post_events(board_media_import_result_events());
        }
        /* Successful upgrade resets the MCU. Returning idle means failure. */
        if (0U != was_active && 0U == active) {
            s_io.pf_post_events(BOARD_MEDIA_EVENT_RUN_FAILED);
        }
        board_media_mp3_delete_poll();
        const uint8_t delete_active = board_media_app_mp3_delete_active();
        remote_file_app_poll(0U != active || 0U != import_active || 0U != delete_active ||
                                 BOARD_MEDIA_REBOOT_IDLE != board_media_reboot_get(),
                             NULL != pf_save_config);

        uint32_t         request    = 0U;
        const TickType_t wait_ticks = pdMS_TO_TICKS((0U != active || 0U != import_active ||
                                                     0U != delete_active ||
                                                     0U != remote_file_app_is_active())
                                                        ? BOARD_MEDIA_ACTIVE_MS
                                                        : BOARD_MEDIA_IDLE_MS);
        if (pdTRUE == xTaskNotifyWait(0U, UINT32_MAX, &request, wait_ticks)) {
            s_io.pf_post_events(board_media_dispatch(request));
        }
    }
}

static uint8_t board_media_submit(board_media_request_t request) {
    /* The menu lets only one request through until the worker reports its result. */
    return NULL != p_media_task &&
           pdPASS == xTaskNotify(p_media_task, (uint32_t)request, eSetValueWithoutOverwrite);
}

static uint8_t board_media_port_valid(const board_media_upgrade_port_t *p_port) {
    return NULL != p_port->pf_request && NULL != p_port->pf_poll && NULL != p_port->pf_is_active;
}

static void board_media_reboot_set(board_media_reboot_t state) {
    taskENTER_CRITICAL();
    s_reboot = state;
    taskEXIT_CRITICAL();
}

static board_media_reboot_t board_media_reboot_get(void) {
    taskENTER_CRITICAL();
    const board_media_reboot_t state = s_reboot;
    taskEXIT_CRITICAL();
    return state;
}

static void board_media_reboot_voice_complete(platform_err_t result) {
    taskENTER_CRITICAL();
    if (BOARD_MEDIA_REBOOT_WAIT_VOICE == s_reboot) {
        s_reboot = (PLATFORM_ERR_OK == result) ? BOARD_MEDIA_REBOOT_READY
                                               : BOARD_MEDIA_REBOOT_VOICE_FAILED;
    } else if (BOARD_MEDIA_REBOOT_TIMED_OUT == s_reboot) {
        s_reboot = BOARD_MEDIA_REBOOT_IDLE;
    }
    taskEXIT_CRITICAL();
}

static void board_media_reboot_poll(uint32_t now_ms) {
    taskENTER_CRITICAL();
    if (BOARD_MEDIA_REBOOT_WAIT_VOICE == s_reboot &&
        (uint32_t)(now_ms - s_menu.reboot_wait_ms) >= BOARD_MEDIA_REBOOT_VOICE_WAIT_MS) {
        /* Don't arm another reboot until the timed-out request releases its callback. */
        s_reboot = BOARD_MEDIA_REBOOT_TIMED_OUT;
        taskEXIT_CRITICAL();
        plat_log_w("CONFIG_IMPORT speech timed out; restart manually to apply");
        return;
    }
    const board_media_reboot_t state = s_reboot;
    if (BOARD_MEDIA_REBOOT_READY == state || BOARD_MEDIA_REBOOT_VOICE_FAILED == state) {
        s_reboot = BOARD_MEDIA_REBOOT_IDLE;
    }
    taskEXIT_CRITICAL();
    if (BOARD_MEDIA_REBOOT_READY == state) {
        plat_log_i("CONFIG_IMPORT restarting after result speech");
        plat_system_reset();
    } else if (BOARD_MEDIA_REBOOT_VOICE_FAILED == state) {
        plat_log_w("CONFIG_IMPORT speech not confirmed; restart manually to apply");
    }
}

static void board_media_feedback_set(board_media_menu_t    *p_menu,
                                     board_media_feedback_t feedback,
                                     uint32_t               now_ms) {
    p_menu->feedback            = feedback;
    p_menu->feedback_since_ms   = now_ms;
    p_menu->feedback_attempt_ms = now_ms - BOARD_MEDIA_FEEDBACK_RETRY_MS;
}

static void board_media_feedback_poll(board_media_menu_t *p_menu, uint32_t now_ms) {
    static const uint8_t s_started_gbk[] = {
        0xC9U, 0xFDU, 0xBCU, 0xB6U, 0xBFU, 0xAAU, 0xCAU, 0xBCU, 0xA1U, 0xA3U,
    };
    static const uint8_t s_failed_gbk[] = {
        0xC9U, 0xFDU, 0xBCU, 0xB6U, 0xCAU, 0xA7U, 0xB0U, 0xDCU, 0xA1U, 0xA3U,
    };
    /* 已退出选择。 */
    static const uint8_t s_canceled_gbk[] = {
        0xD2U, 0xD1U, 0xCDU, 0xCBU, 0xB3U, 0xF6U, 0xD1U, 0xA1U, 0xD4U, 0xF1U, 0xA1U, 0xA3U,
    };
    /* 开始导入资料，请勿拔出。 */
    static const uint8_t s_import_started_gbk[] = {0xBFU, 0xAAU, 0xCAU, 0xBCU, 0xB5U, 0xBCU,
                                                   0xC8U, 0xEBU, 0xD7U, 0xCAU, 0xC1U, 0xCFU,
                                                   0xA3U, 0xACU, 0xC7U, 0xEBU, 0xCEU, 0xF0U,
                                                   0xB0U, 0xCEU, 0xB3U, 0xF6U, 0xA1U, 0xA3U};
    /* 资料导入未完成。 */
    static const uint8_t s_import_failed_gbk[] = {0xD7U, 0xCAU, 0xC1U, 0xCFU, 0xB5U, 0xBCU,
                                                  0xC8U, 0xEBU, 0xCEU, 0xB4U, 0xCDU, 0xEAU,
                                                  0xB3U, 0xC9U, 0xA1U, 0xA3U};
    /* 未找到可导入的文件。 */
    static const uint8_t s_empty[] = {0xCEU, 0xB4U, 0xD5U, 0xD2U, 0xB5U, 0xBDU, 0xBFU,
                                      0xC9U, 0xB5U, 0xBCU, 0xC8U, 0xEBU, 0xB5U, 0xC4U,
                                      0xCEU, 0xC4U, 0xBCU, 0xFEU, 0xA1U, 0xA3U};
    /* 配置导入成功，重启后生效。 */
    static const uint8_t s_config_ok[] = {0xC5U, 0xE4U, 0xD6U, 0xC3U, 0xB5U, 0xBCU, 0xC8U,
                                          0xEBU, 0xB3U, 0xC9U, 0xB9U, 0xA6U, 0xA3U, 0xACU,
                                          0xD6U, 0xD8U, 0xC6U, 0xF4U, 0xBAU, 0xF3U, 0xC9U,
                                          0xFAU, 0xD0U, 0xA7U, 0xA1U, 0xA3U};
    /* 配置导入失败。 */
    static const uint8_t s_config_failed[] = {0xC5U, 0xE4U, 0xD6U, 0xC3U, 0xB5U, 0xBCU, 0xC8U,
                                              0xEBU, 0xCAU, 0xA7U, 0xB0U, 0xDCU, 0xA1U, 0xA3U};
    /* MP3导入成功。 */
    static const uint8_t s_mp3_ok[] = {0x4DU, 0x50U, 0x33U, 0xB5U, 0xBCU, 0xC8U, 0xEBU,
                                       0xB3U, 0xC9U, 0xB9U, 0xA6U, 0xA1U, 0xA3U};
    /* MP3导入未完成。 */
    static const uint8_t s_mp3_failed[] = {0x4DU, 0x50U, 0x33U, 0xB5U, 0xBCU, 0xC8U, 0xEBU, 0xCEU,
                                           0xB4U, 0xCDU, 0xEAU, 0xB3U, 0xC9U, 0xA1U, 0xA3U};
    /* 配置和MP3导入成功，重启后配置生效。 */
    static const uint8_t s_both_ok[] = {0xC5U, 0xE4U, 0xD6U, 0xC3U, 0xBAU, 0xCDU, 0x4DU,
                                        0x50U, 0x33U, 0xB5U, 0xBCU, 0xC8U, 0xEBU, 0xB3U,
                                        0xC9U, 0xB9U, 0xA6U, 0xA3U, 0xACU, 0xD6U, 0xD8U,
                                        0xC6U, 0xF4U, 0xBAU, 0xF3U, 0xC5U, 0xE4U, 0xD6U,
                                        0xC3U, 0xC9U, 0xFAU, 0xD0U, 0xA7U, 0xA1U, 0xA3U};
    /* 配置导入失败，MP3导入未完成。 */
    static const uint8_t s_both_failed[] = {0xC5U, 0xE4U, 0xD6U, 0xC3U, 0xB5U, 0xBCU, 0xC8U, 0xEBU,
                                            0xCAU, 0xA7U, 0xB0U, 0xDCU, 0xA3U, 0xACU, 0x4DU, 0x50U,
                                            0x33U, 0xB5U, 0xBCU, 0xC8U, 0xEBU, 0xCEU, 0xB4U, 0xCDU,
                                            0xEAU, 0xB3U, 0xC9U, 0xA1U, 0xA3U};
    /* 配置导入成功，重启后生效。MP3导入未完成。 */
    static const uint8_t s_config_ok_mp3_failed[] = {0xC5U, 0xE4U, 0xD6U, 0xC3U, 0xB5U, 0xBCU,
                                                     0xC8U, 0xEBU, 0xB3U, 0xC9U, 0xB9U, 0xA6U,
                                                     0xA3U, 0xACU, 0xD6U, 0xD8U, 0xC6U, 0xF4U,
                                                     0xBAU, 0xF3U, 0xC9U, 0xFAU, 0xD0U, 0xA7U,
                                                     0xA1U, 0xA3U, 0x4DU, 0x50U, 0x33U, 0xB5U,
                                                     0xBCU, 0xC8U, 0xEBU, 0xCEU, 0xB4U, 0xCDU,
                                                     0xEAU, 0xB3U, 0xC9U, 0xA1U, 0xA3U};
    /* 配置导入失败，MP3导入成功。 */
    static const uint8_t s_config_failed_mp3_ok[] = {0xC5U, 0xE4U, 0xD6U, 0xC3U, 0xB5U, 0xBCU,
                                                     0xC8U, 0xEBU, 0xCAU, 0xA7U, 0xB0U, 0xDCU,
                                                     0xA3U, 0xACU, 0x4DU, 0x50U, 0x33U, 0xB5U,
                                                     0xBCU, 0xC8U, 0xEBU, 0xB3U, 0xC9U, 0xB9U,
                                                     0xA6U, 0xA1U, 0xA3U};

    /* 存储空间不足，部分音频未导入。 */
    static const uint8_t s_mp3_no_space[] = {0xB4U, 0xE6U, 0xB4U, 0xA2U, 0xBFU, 0xD5U, 0xBCU, 0xE4U,
                                             0xB2U, 0xBBU, 0xD7U, 0xE3U, 0xA3U, 0xACU, 0xB2U, 0xBFU,
                                             0xB7U, 0xD6U, 0xD2U, 0xF4U, 0xC6U, 0xB5U, 0xCEU, 0xB4U,
                                             0xB5U, 0xBCU, 0xC8U, 0xEBU, 0xA1U, 0xA3U};
    /* 配置导入成功，重启后生效。存储空间不足，部分音频未导入。 */
    static const uint8_t s_config_ok_mp3_no_space[] =
        {0xC5U, 0xE4U, 0xD6U, 0xC3U, 0xB5U, 0xBCU, 0xC8U, 0xEBU, 0xB3U, 0xC9U, 0xB9U, 0xA6U,
         0xA3U, 0xACU, 0xD6U, 0xD8U, 0xC6U, 0xF4U, 0xBAU, 0xF3U, 0xC9U, 0xFAU, 0xD0U, 0xA7U,
         0xA1U, 0xA3U, 0xB4U, 0xE6U, 0xB4U, 0xA2U, 0xBFU, 0xD5U, 0xBCU, 0xE4U, 0xB2U, 0xBBU,
         0xD7U, 0xE3U, 0xA3U, 0xACU, 0xB2U, 0xBFU, 0xB7U, 0xD6U, 0xD2U, 0xF4U, 0xC6U, 0xB5U,
         0xCEU, 0xB4U, 0xB5U, 0xBCU, 0xC8U, 0xEBU, 0xA1U, 0xA3U};
    /* 配置导入失败。存储空间不足，部分音频未导入。 */
    static const uint8_t s_config_failed_mp3_no_space[] = {0xC5U, 0xE4U, 0xD6U, 0xC3U, 0xB5U, 0xBCU,
                                                           0xC8U, 0xEBU, 0xCAU, 0xA7U, 0xB0U, 0xDCU,
                                                           0xA1U, 0xA3U, 0xB4U, 0xE6U, 0xB4U, 0xA2U,
                                                           0xBFU, 0xD5U, 0xBCU, 0xE4U, 0xB2U, 0xBBU,
                                                           0xD7U, 0xE3U, 0xA3U, 0xACU, 0xB2U, 0xBFU,
                                                           0xB7U, 0xD6U, 0xD2U, 0xF4U, 0xC6U, 0xB5U,
                                                           0xCEU, 0xB4U, 0xB5U, 0xBCU, 0xC8U, 0xEBU,
                                                           0xA1U, 0xA3U};
    /* 删除操作完成。 / 删除操作未完成。 */
    static const uint8_t s_delete_ok[]     = {0xC9U, 0xBEU, 0xB3U, 0xFDU, 0xB2U, 0xD9U, 0xD7U,
                                              0xF7U, 0xCDU, 0xEAU, 0xB3U, 0xC9U, 0xA1U, 0xA3U};
    static const uint8_t s_delete_failed[] = {0xC9U, 0xBEU, 0xB3U, 0xFDU, 0xB2U, 0xD9U,
                                              0xD7U, 0xF7U, 0xCEU, 0xB4U, 0xCDU, 0xEAU,
                                              0xB3U, 0xC9U, 0xA1U, 0xA3U};

    /* Rows are config, columns are MP3: absent, saved, failed, insufficient space. */
    static const struct {
        const uint8_t *p_text;
        uint16_t       size;
    } s_results[3U][4U] = {
        {{s_empty, sizeof(s_empty)},
         {s_mp3_ok, sizeof(s_mp3_ok)},
         {s_mp3_failed, sizeof(s_mp3_failed)},
         {s_mp3_no_space, sizeof(s_mp3_no_space)}},
        {{s_config_ok, sizeof(s_config_ok)},
         {s_both_ok, sizeof(s_both_ok)},
         {s_config_ok_mp3_failed, sizeof(s_config_ok_mp3_failed)},
         {s_config_ok_mp3_no_space, sizeof(s_config_ok_mp3_no_space)}},
        {{s_config_failed, sizeof(s_config_failed)},
         {s_config_failed_mp3_ok, sizeof(s_config_failed_mp3_ok)},
         {s_both_failed, sizeof(s_both_failed)},
         {s_config_failed_mp3_no_space, sizeof(s_config_failed_mp3_no_space)}},
    };

    const uint8_t restart_after_voice = BOARD_MEDIA_FEEDBACK_IMPORT_DONE == p_menu->feedback &&
                                        0U !=
                                            (p_menu->feedback_events & BOARD_MEDIA_EVENT_CONFIG_OK);
    if (BOARD_MEDIA_FEEDBACK_NONE == p_menu->feedback) {
        return;
    }
    if ((uint32_t)(now_ms - p_menu->feedback_since_ms) >= BOARD_MEDIA_FEEDBACK_WAIT_MS) {
        p_menu->feedback = BOARD_MEDIA_FEEDBACK_NONE;
        if (0U != restart_after_voice) {
            plat_log_w("CONFIG_IMPORT result speech busy; restart manually to apply");
        } else {
            plat_log_w("Media feedback skipped: player busy");
        }
        return;
    }
    if ((uint32_t)(now_ms - p_menu->feedback_attempt_ms) < BOARD_MEDIA_FEEDBACK_RETRY_MS) {
        return;
    }
    if (0U != restart_after_voice && BOARD_MEDIA_REBOOT_TIMED_OUT == board_media_reboot_get()) {
        return;
    }
    p_menu->feedback_attempt_ms = now_ms;

    const uint8_t *p_text = s_started_gbk;
    uint16_t       size   = sizeof(s_started_gbk);
    switch (p_menu->feedback) {
        case BOARD_MEDIA_FEEDBACK_FAILED:
            p_text = s_failed_gbk;
            size   = sizeof(s_failed_gbk);
            break;
        case BOARD_MEDIA_FEEDBACK_IMPORT_STARTED:
            p_text = s_import_started_gbk;
            size   = sizeof(s_import_started_gbk);
            break;
        case BOARD_MEDIA_FEEDBACK_IMPORT_DONE: {
            const uint32_t events = p_menu->feedback_events;
            if (0U != (events & BOARD_MEDIA_EVENT_DELETE_OK)) {
                p_text = s_delete_ok;
                size   = sizeof(s_delete_ok);
                break;
            }
            if (0U != (events & BOARD_MEDIA_EVENT_DELETE_FAILED)) {
                p_text = s_delete_failed;
                size   = sizeof(s_delete_failed);
                break;
            }
            const uint8_t config = (0U != (events & BOARD_MEDIA_EVENT_CONFIG_FAILED)) ? 2U
                                   : (0U != (events & BOARD_MEDIA_EVENT_CONFIG_OK))   ? 1U
                                                                                      : 0U;
            const uint8_t mp3    = (0U != (events & BOARD_MEDIA_EVENT_MP3_NO_SPACE)) ? 3U
                                   : (0U != (events & BOARD_MEDIA_EVENT_MP3_FAILED)) ? 2U
                                   : (0U != (events & BOARD_MEDIA_EVENT_MP3_OK))     ? 1U
                                                                                     : 0U;
            p_text               = s_results[config][mp3].p_text;
            size                 = s_results[config][mp3].size;
            break;
        }
        case BOARD_MEDIA_FEEDBACK_IMPORT_FAILED:
            p_text = s_import_failed_gbk;
            size   = sizeof(s_import_failed_gbk);
            break;
        case BOARD_MEDIA_FEEDBACK_CANCELED:
            p_text = s_canceled_gbk;
            size   = sizeof(s_canceled_gbk);
            break;
        default:
            break;
    }
    const audio_playback_voice_request_t request = {
        .encoding     = BSP_VOICE_SYNTHESIS_ENCODING_GBK,
        .p_text       = p_text,
        .text_size    = size,
        .repeat_count = 1U,
        .pf_complete  = (0U != restart_after_voice) ? board_media_reboot_voice_complete : NULL,
        .origin       = AUDIO_PLAYBACK_ORIGIN_MEDIA,
    };
    if (0U != restart_after_voice) {
        p_menu->reboot_wait_ms = now_ms;
        board_media_reboot_set(BOARD_MEDIA_REBOOT_WAIT_VOICE);
    }
    const platform_err_t ret = audio_playback_app_voice_request(&request);
    if (0U != restart_after_voice && PLATFORM_ERR_OK != ret) {
        board_media_reboot_set(BOARD_MEDIA_REBOOT_IDLE);
        if (PLATFORM_ERR_BUSY != ret) {
            plat_log_w("CONFIG_IMPORT result speech unavailable; restart manually to apply");
        }
    }
    if (PLATFORM_ERR_BUSY != ret) {
        p_menu->feedback = BOARD_MEDIA_FEEDBACK_NONE;
        if (PLATFORM_ERR_OK != ret) {
            plat_log_w("Media feedback not queued: ret=%d", (int)ret);
        }
    }
}

static void board_media_menu_start_failed(board_media_menu_t *p_menu, uint32_t now_ms) {
    p_menu->since_ms = now_ms;
    board_media_feedback_set(p_menu, BOARD_MEDIA_FEEDBACK_FAILED, now_ms);
    plat_log_i("OTA select again: click SW3=TF, click SW4=USB");
}

static platform_err_t board_media_menu_prompt(uint8_t select_import) {
    /* GBK: 短按三号键选择存储卡，短按四号键选择优盘。 */
    static const uint8_t s_voice_gbk[] = {
        0xB6U, 0xCCU, 0xB0U, 0xB4U, 0xC8U, 0xFDU, 0xBAU, 0xC5U, 0xBCU, 0xFCU, 0xD1U,
        0xA1U, 0xD4U, 0xF1U, 0xB4U, 0xE6U, 0xB4U, 0xA2U, 0xBFU, 0xA8U, 0xA3U, 0xACU,
        0xB6U, 0xCCU, 0xB0U, 0xB4U, 0xCBU, 0xC4U, 0xBAU, 0xC5U, 0xBCU, 0xFCU, 0xD1U,
        0xA1U, 0xD4U, 0xF1U, 0xD3U, 0xC5U, 0xC5U, 0xCCU, 0xA1U, 0xA3U,
    };
    static const uint8_t s_caption[] = "SW3: TF / SW4: USB";
    /* 固件升级， */
    static const uint8_t s_upgrade_prefix[] = {0xB9U, 0xCCU, 0xBCU, 0xFEU, 0xC9U,
                                               0xFDU, 0xBCU, 0xB6U, 0xA3U, 0xACU};
    /* 资料导入， */
    static const uint8_t s_import_prefix[]  = {0xD7U, 0xCAU, 0xC1U, 0xCFU, 0xB5U,
                                               0xBCU, 0xC8U, 0xEBU, 0xA3U, 0xACU};
    static const uint8_t s_import_caption[] = "Import: SW3 TF / SW4 USB";
    _Static_assert(sizeof(s_upgrade_prefix) == sizeof(s_import_prefix), "Media prompt prefix size");
    const uint8_t *p_prefix = (0U != select_import) ? s_import_prefix : s_upgrade_prefix;
    uint8_t        voice[sizeof(s_import_prefix) + sizeof(s_voice_gbk)] = {0U};
    memcpy(voice, p_prefix, sizeof(s_import_prefix));
    memcpy(voice + sizeof(s_import_prefix), s_voice_gbk, sizeof(s_voice_gbk));
    const audio_playback_voice_request_t request = {
        .encoding      = BSP_VOICE_SYNTHESIS_ENCODING_GBK,
        .p_text        = voice,
        .text_size     = sizeof(voice),
        .repeat_count  = 1U,
        .p_caption_gbk = (0U != select_import) ? s_import_caption : s_caption,
        .caption_size = ((0U != select_import) ? sizeof(s_import_caption) : sizeof(s_caption)) - 1U,
        .caption_cycles = 1U,
        .origin         = AUDIO_PLAYBACK_ORIGIN_MEDIA,
    };
    return audio_playback_app_voice_request(&request);
}

static const char *board_media_operation_name(uint8_t select_import) {
    return (0U != select_import) ? "AUDIO_IMPORT" : "OTA";
}

static void board_media_selection_poll(board_media_menu_t *p_menu, uint32_t now_ms) {
    if (BOARD_MEDIA_MENU_SELECT != p_menu->state || 0U == audio_playback_app_media_ready()) {
        return;
    }
    if (BOARD_MEDIA_REQUEST_NONE != p_menu->choice) {
        const board_media_request_t request = p_menu->choice;
        p_menu->choice                      = BOARD_MEDIA_REQUEST_NONE;
        p_menu->prompt_pending              = 0U;
        if (0U != board_media_submit(request)) {
            const uint8_t usb       = (BOARD_MEDIA_REQUEST_USB == request ||
                                       BOARD_MEDIA_REQUEST_AUDIO_IMPORT_USB == request);
            p_menu->request_pending = 1U;
            plat_log_i("%s %s queued after playback cleanup",
                       board_media_operation_name(p_menu->select_import),
                       (0U != usb) ? "USB" : "TF");
        } else if (0U != p_menu->select_import) {
            p_menu->since_ms = now_ms;
            board_media_feedback_set(p_menu, BOARD_MEDIA_FEEDBACK_IMPORT_FAILED, now_ms);
            plat_log_w("AUDIO_IMPORT request not queued");
        } else {
            board_media_menu_start_failed(p_menu, now_ms);
        }
    } else if (0U != p_menu->prompt_pending) {
        const platform_err_t ret = board_media_menu_prompt(p_menu->select_import);
        if (PLATFORM_ERR_BUSY != ret) {
            p_menu->prompt_pending = 0U;
            if (PLATFORM_ERR_OK != ret) {
                plat_log_w("Media selection prompt not queued: ret=%d", (int)ret);
            }
        }
    }
}

static void board_media_menu_timeout(board_media_menu_t *p_menu, uint32_t now_ms) {
    if (0U == p_menu->request_pending && BOARD_MEDIA_MENU_IDLE != p_menu->state &&
        (uint32_t)(now_ms - p_menu->since_ms) >= BOARD_MEDIA_MENU_TIMEOUT_MS) {
        p_menu->state = BOARD_MEDIA_MENU_IDLE;
        if (0U == audio_playback_app_media_ready()) {
            plat_log_w("%s playback cleanup timed out",
                       board_media_operation_name(p_menu->select_import));
        }
        plat_log_i("%s selection timed out", board_media_operation_name(p_menu->select_import));
    }
}

static void board_media_audio_release_if_idle(board_media_menu_t *p_menu) {
    if (0U == p_menu->audio_reserved || BOARD_MEDIA_MENU_IDLE != p_menu->state ||
        0U != p_menu->active || 0U != p_menu->request_pending ||
        BOARD_MEDIA_FEEDBACK_NONE != p_menu->feedback) {
        return;
    }
    const board_media_reboot_t reboot = board_media_reboot_get();
    if (BOARD_MEDIA_REBOOT_IDLE == reboot || BOARD_MEDIA_REBOOT_TIMED_OUT == reboot) {
        p_menu->audio_reserved = 0U;
        audio_playback_app_media_end();
    }
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t board_media_app_mp3_delete_active(void) {
    taskENTER_CRITICAL();
    const uint8_t active = s_delete_active;
    taskEXIT_CRITICAL();
    return active;
}

platform_err_t board_media_app_mp3_delete_request(uint32_t id) {
    if (NULL == p_media_task || NULL == s_import_lock.pf_lock) {
        return PLATFORM_ERR_HW;
    }
    if (BOARD_MEDIA_REBOOT_IDLE != board_media_reboot_get() ||
        0U == audio_playback_app_qspi_edit_try_begin()) {
        return PLATFORM_ERR_BUSY;
    }
    const platform_err_t ret = (0U == id) ? PLATFORM_ERR_OK : audio_import_app_catalog_check(id);
    if (PLATFORM_ERR_OK != ret) {
        audio_playback_app_remote_media_end();
        return ret;
    }

    const uint32_t now_ms = plat_tick_get_ms();
    taskENTER_CRITICAL();
    s_delete_id               = id;
    s_delete_last_progress_ms = now_ms;
    s_delete_active           = 1U;
    taskEXIT_CRITICAL();
    return PLATFORM_ERR_OK;
}

uint8_t board_media_app_start(const board_media_io_t    *p_io,
                              const qspi_access_t       *p_import_lock,
                              audio_import_save_config_t pf_config_save) {
    if (NULL == p_io || NULL != p_media_task || NULL == p_io->pf_usb_host_poll ||
        NULL == p_io->pf_post_events || 0U == board_media_port_valid(&p_io->tf_upgrade) ||
        0U == board_media_port_valid(&p_io->usb_upgrade)) {
        return 0U;
    }
    if (NULL != p_import_lock &&
        (NULL == p_import_lock->pf_lock || NULL == p_import_lock->pf_unlock ||
         NULL == pf_config_save || NULL == p_io->usb_import.p_name ||
         NULL == p_io->usb_import.pf_acquire || NULL == p_io->usb_import.pf_present ||
         NULL == p_io->usb_import.pf_release)) {
        return 0U;
    }
    s_io = *p_io;
    if (NULL != p_import_lock) {
        s_import_lock = *p_import_lock;
    }
    if ((NULL != s_io.pf_remote_send || NULL != s_io.pf_wifi_file_send) &&
        0U == remote_file_app_init(s_io.pf_remote_send, s_io.pf_wifi_file_send, p_import_lock)) {
        plat_log_e("REMOTE_FILE queue unavailable");
    }
    pf_save_config = (NULL != p_import_lock) ? pf_config_save : NULL;
    p_media_task = xTaskCreateStatic(board_media_task, "firmware_upgrade", BOARD_MEDIA_STACK_WORDS,
                                     NULL, tskIDLE_PRIORITY, s_task_stack, &s_task_tcb);
    return NULL != p_media_task;
}

void board_media_app_poll(uint32_t events, uint32_t now_ms) {
    board_media_menu_t *const p_menu = &s_menu;
    if (0U != events) {
        p_menu->request_pending = 0U;

        if (0U != (events & BOARD_MEDIA_EVENT_STARTED)) {
            p_menu->active = 1U;
            p_menu->state  = BOARD_MEDIA_MENU_IDLE;
            board_media_feedback_set(p_menu, BOARD_MEDIA_FEEDBACK_STARTED, now_ms);
        }
        if (0U != (events & BOARD_MEDIA_EVENT_IMPORT_STARTED)) {
            p_menu->active = 1U;
            p_menu->state  = BOARD_MEDIA_MENU_IDLE;
            board_media_feedback_set(p_menu, BOARD_MEDIA_FEEDBACK_IMPORT_STARTED, now_ms);
        }
        if (0U != (events & (BOARD_MEDIA_EVENT_IMPORT_DONE | BOARD_MEDIA_EVENT_IMPORT_FAILED))) {
            p_menu->feedback_events               = events;
            p_menu->active                        = 0U;
            p_menu->state                         = BOARD_MEDIA_MENU_IDLE;
            const board_media_feedback_t feedback = (0U != (events & BOARD_MEDIA_EVENT_IMPORT_DONE))
                                                        ? BOARD_MEDIA_FEEDBACK_IMPORT_DONE
                                                        : BOARD_MEDIA_FEEDBACK_IMPORT_FAILED;
            board_media_feedback_set(p_menu, feedback, now_ms);
        }
        if (0U != (events & BOARD_MEDIA_EVENT_RUN_FAILED)) {
            p_menu->active = 0U;
            board_media_feedback_set(p_menu, BOARD_MEDIA_FEEDBACK_FAILED, now_ms);
        } else if (0U != (events & BOARD_MEDIA_EVENT_START_FAILED)) {
            board_media_menu_start_failed(p_menu, now_ms);
        }
    }

    board_media_feedback_poll(p_menu, now_ms);
    board_media_reboot_poll(now_ms);
    board_media_menu_timeout(p_menu, now_ms);
    board_media_selection_poll(p_menu, now_ms);
    board_media_audio_release_if_idle(p_menu);
}

/* Return nonzero when the media menu owns the key event. */
uint8_t board_media_app_handle_key(uint8_t button_index, button_event_t event, uint32_t now_ms) {
    if (BOARD_MEDIA_SW3_INDEX != button_index && BOARD_MEDIA_SW4_INDEX != button_index) {
        return 0U;
    }
    board_media_menu_t *const  p_menu = &s_menu;
    const board_media_reboot_t reboot = board_media_reboot_get();
    if (0U != p_menu->request_pending || 0U != p_menu->active ||
        (BOARD_MEDIA_MENU_IDLE == p_menu->state && BOARD_MEDIA_FEEDBACK_NONE != p_menu->feedback) ||
        (BOARD_MEDIA_REBOOT_IDLE != reboot && BOARD_MEDIA_REBOOT_TIMED_OUT != reboot)) {
        return 1U;
    }

    const uint8_t sw4 = (BOARD_MEDIA_SW4_INDEX == button_index);
    if (BOARD_MEDIA_MENU_IDLE == p_menu->state) {
        if (BUTTON_EVENT_LONG_PRESS != event) {
            return 0U;
        }
        if (0U == audio_playback_app_media_begin()) {
            plat_log_i("Local media selection busy: remote transfer active");
            return 1U;
        }
        p_menu->state         = BOARD_MEDIA_MENU_WAIT_RELEASE;
        p_menu->select_import = (0U == sw4);
        p_menu->since_ms      = now_ms;
        p_menu->pressed_mask  = 0U;
        p_menu->feedback      = BOARD_MEDIA_FEEDBACK_NONE;
        p_menu->prompt_pending = 0U;
        p_menu->choice         = BOARD_MEDIA_REQUEST_NONE;
        p_menu->audio_reserved = 1U;
        plat_log_i("%s %s: requesting playback stop",
                   board_media_operation_name(p_menu->select_import), (0U != sw4) ? "SW4" : "SW3");
        return 1U;
    }

    if (BOARD_MEDIA_MENU_WAIT_RELEASE == p_menu->state) {
        const uint8_t entry_button = (0U != p_menu->select_import) ? BOARD_MEDIA_SW3_INDEX
                                                                   : BOARD_MEDIA_SW4_INDEX;
        if (BUTTON_EVENT_RELEASE == event && entry_button == button_index) {
            p_menu->state          = BOARD_MEDIA_MENU_SELECT;
            p_menu->since_ms       = now_ms;
            p_menu->prompt_pending = 1U;
            plat_log_i("%s select: click SW3=TF, click SW4=USB, hold SW4=cancel",
                       board_media_operation_name(p_menu->select_import));
        }
        return 1U;
    }

    const uint8_t button_mask = (uint8_t)(1U << button_index);
    if (BUTTON_EVENT_PRESS == event) {
        p_menu->pressed_mask |= button_mask;
    } else if (BUTTON_EVENT_LONG_PRESS == event) {
        p_menu->pressed_mask &= (uint8_t)~button_mask;
        if (0U != sw4) {
            p_menu->state = BOARD_MEDIA_MENU_IDLE;
            board_media_feedback_set(p_menu, BOARD_MEDIA_FEEDBACK_CANCELED, now_ms);
            plat_log_i("%s selection canceled", board_media_operation_name(p_menu->select_import));
        }
    } else if (BUTTON_EVENT_DOUBLE_CLICK == event) {
        p_menu->pressed_mask &= (uint8_t)~button_mask;
    } else if (BUTTON_EVENT_CLICK == event && 0U != (p_menu->pressed_mask & button_mask)) {
        p_menu->pressed_mask = 0U;
        if (BOARD_MEDIA_REQUEST_NONE == p_menu->choice) {
            if (0U != p_menu->select_import) {
                p_menu->choice = (0U != sw4) ? BOARD_MEDIA_REQUEST_AUDIO_IMPORT_USB
                                             : BOARD_MEDIA_REQUEST_AUDIO_IMPORT_TF;
            } else {
                p_menu->choice = (0U != sw4) ? BOARD_MEDIA_REQUEST_USB : BOARD_MEDIA_REQUEST_TF;
            }
        }
    }
    return 1U;
}

/* end of file ----------------------------------------------------------------------------------*/
