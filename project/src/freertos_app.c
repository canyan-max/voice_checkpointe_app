/* add user code begin Header */
/**
  ******************************************************************************
  * File Name          : freertos_app.c
  * Description        : Code for freertos applications
  */
/* add user code end Header */

/* Includes ------------------------------------------------------------------*/
#include "freertos_app.h"
#include "usb_app.h"

/* private includes ----------------------------------------------------------*/
/* add user code begin private includes */
#include <string.h>
#include "plat_log.h"
#include "plat_gpio.h"
#include "plat_sys.h"
#include "board_resources.h"
#include "audio_import_app.h"
#include "audio_playback_app.h"
#include "audio_volume_service.h"
#include "button.h"
#include "voice_presentation_app.h"
#include "remote_modem_app.h"
#include "sd_card_presence_app.h"
#include "bsp_rs485.h"
#include "comm_app.h"
#include "checkpoint_config.h"
#include "checkpoint_config_storage.h"
#include "proto_checkpoint.h"
#include "semphr.h"
#include "firmware_upgrade_app.h"
#include "usb_upgrade_port.h"
#include "tf_upgrade_port.h"
/* add user code end private includes */

/* private typedef -----------------------------------------------------------*/
/* add user code begin private typedef */
typedef enum BOARD_UPGRADE_MENU_STATE_T {
    BOARD_UPGRADE_MENU_IDLE = 0U,
    BOARD_UPGRADE_MENU_WAIT_RELEASE,
    BOARD_UPGRADE_MENU_SELECT,
} board_upgrade_menu_state_t;

typedef enum BOARD_UPGRADE_FEEDBACK_T {
    BOARD_UPGRADE_FEEDBACK_NONE = 0U,
    BOARD_UPGRADE_FEEDBACK_STARTED,
    BOARD_UPGRADE_FEEDBACK_FAILED,
    BOARD_UPGRADE_FEEDBACK_IMPORT_STARTED,
    BOARD_UPGRADE_FEEDBACK_IMPORT_DONE,
    BOARD_UPGRADE_FEEDBACK_IMPORT_FAILED,
} board_upgrade_feedback_t;

typedef enum BOARD_UPGRADE_REQUEST_T {
    BOARD_UPGRADE_REQUEST_TF = 1U,
    BOARD_UPGRADE_REQUEST_USB,
    BOARD_UPGRADE_REQUEST_AUDIO_IMPORT_TF,
    BOARD_UPGRADE_REQUEST_AUDIO_IMPORT_USB,
} board_upgrade_request_t;

typedef struct BOARD_UPGRADE_MENU_T {
    board_upgrade_menu_state_t state;
    uint32_t                   since_ms;
    uint8_t                    pressed_mask;
    uint8_t                    request_pending;
    uint8_t                    active;
    uint8_t                    select_import;
    board_upgrade_feedback_t   feedback;
    uint32_t                   feedback_since_ms;
    uint32_t                   feedback_attempt_ms;
} board_upgrade_menu_t;

/* add user code end private typedef */

/* private define ------------------------------------------------------------*/
/* add user code begin private define */
#define START_TEST_KEY_POLL_MS             10U
#define START_TEST_KEY_DEBOUNCE_MS         30U
#define START_TEST_KEY_LONG_PRESS_MS     1000U
#define START_TEST_KEY_DOUBLE_CLICK_MS    300U
#define START_TEST_BUTTON_COUNT             (2U)
#define START_TEST_SW3_INDEX                (0U)
#define START_TEST_SW4_INDEX                (1U)
#define START_TEST_FIRST_SW                 (3U)
#define START_TEST_FIRST_KEY                (2U)
#define START_TEST_VOLUME_STEP              5U
#define START_TEST_I2C_TIMEOUT_MS          100U
#define START_TEST_4G_ENABLED               (0U)
#define START_TEST_UPGRADE_MENU_TIMEOUT_MS   (10000U)
#define START_TEST_UPGRADE_FEEDBACK_WAIT_MS  (8000U)
#define START_TEST_UPGRADE_FEEDBACK_RETRY_MS (100U)

#define BOARD_UPGRADE_TASK_STACK_WORDS (1536U)
#define BOARD_UPGRADE_TASK_IDLE_MS (10U)
#define BOARD_UPGRADE_TASK_ACTIVE_MS (1U)
#define BOARD_UPGRADE_EVENT_STARTED (1UL << 0U)
#define BOARD_UPGRADE_EVENT_START_FAILED (1UL << 1U)
#define BOARD_UPGRADE_EVENT_RUN_FAILED (1UL << 2U)
#define BOARD_UPGRADE_EVENT_IMPORT_STARTED (1UL << 3U)
#define BOARD_UPGRADE_EVENT_IMPORT_DONE (1UL << 4U)
#define BOARD_UPGRADE_EVENT_IMPORT_FAILED (1UL << 5U)

#define CHECKPOINT_FLASH_TIMEOUT_MS         (100U)
#define CHECKPOINT_SAVE_QUIET_MS            (250U)
#define CHECKPOINT_SAVE_RETRY_MS           (1000U)
#define CHECKPOINT_PIR_MIN_INTERVAL_MS       (2000U)

/* add user code end private define */

/* private macro -------------------------------------------------------------*/
/* add user code begin private macro */

/* add user code end private macro */

/* private variables ---------------------------------------------------------*/
/* add user code begin private variables */

/* Bound to the COMM task at startup; callbacks are its only runtime callers. */
static checkpoint_config_t s_checkpoint_config;
static uint8_t s_checkpoint_storage_ready;
static StaticSemaphore_t s_qspi_lock_storage;
static SemaphoreHandle_t p_qspi_lock;
static uint8_t s_checkpoint_save_pending;
static uint32_t s_checkpoint_save_since_ms;
static uint32_t s_checkpoint_save_wait_ms;

static StackType_t s_upgrade_task_stack[BOARD_UPGRADE_TASK_STACK_WORDS];
static StaticTask_t s_upgrade_task_tcb;
static TaskHandle_t s_upgrade_task;

/* add user code end private variables */

/* private function prototypes --------------------------------------------*/
/* add user code begin function prototypes */

/* add user code end function prototypes */

/* private user code ---------------------------------------------------------*/
/* add user code begin 0 */

static uint8_t board_upgrade_is_active(void) {
    return (0U != usb_upgrade_port_is_active() || 0U != tf_upgrade_port_is_active());
}

static uint8_t checkpoint_qspi_try_lock(void);
static void checkpoint_qspi_unlock(void);

/* One worker owns USB Host polling, both upgrade ports and the audio import. */
static void board_upgrade_task(void *p_context) {
    const TaskHandle_t key_task = p_context;
    const audio_import_app_lock_t import_lock = {
        .pf_try_lock = checkpoint_qspi_try_lock,
        .pf_unlock   = checkpoint_qspi_unlock,
    };
    static const audio_import_app_media_t s_usb_media = {
        .p_name     = "USB",
        .volume     = 1U,
        .pf_acquire = usb_upgrade_port_media_acquire,
        .pf_present = usb_upgrade_port_media_present,
        .pf_release = usb_upgrade_port_media_release,
    };

    for (;;) {
        wk_usb_app_task();
        const uint8_t was_active = board_upgrade_is_active();
        usb_upgrade_port_poll();
        tf_upgrade_port_poll();
        const uint8_t active = board_upgrade_is_active();
        const uint8_t import_was_active = audio_import_app_is_active();
        audio_import_app_poll();
        const uint8_t import_active = audio_import_app_is_active();
        if (0U != import_was_active && 0U == import_active) {
            const uint32_t result = (0U != audio_import_app_succeeded()) ?
                                        BOARD_UPGRADE_EVENT_IMPORT_DONE :
                                        BOARD_UPGRADE_EVENT_IMPORT_FAILED;
            (void)xTaskNotify(key_task, result, eSetBits);
        }

        /* Success resets the MCU from the port. Returning idle means failure. */
        if (0U != was_active && 0U == active) {
            (void)xTaskNotify(key_task, BOARD_UPGRADE_EVENT_RUN_FAILED, eSetBits);
        }

        uint32_t request = 0U;
        const TickType_t wait_ticks = pdMS_TO_TICKS(
            (0U != active || 0U != import_active) ? BOARD_UPGRADE_TASK_ACTIVE_MS :
                                                   BOARD_UPGRADE_TASK_IDLE_MS);
        if (pdTRUE != xTaskNotifyWait(0U, UINT32_MAX, &request, wait_ticks)) {
            continue;
        }

        if (BOARD_UPGRADE_REQUEST_AUDIO_IMPORT_TF == request ||
            BOARD_UPGRADE_REQUEST_AUDIO_IMPORT_USB == request) {
            const audio_import_app_media_t *p_media =
                (BOARD_UPGRADE_REQUEST_AUDIO_IMPORT_USB == request) ? &s_usb_media : NULL;
            uint32_t result = BOARD_UPGRADE_EVENT_IMPORT_FAILED;
            if (0U == s_checkpoint_storage_ready || NULL == p_qspi_lock) {
                plat_log_w("AUDIO_IMPORT QSPI not ready");
            } else if (0U != audio_import_app_request(&import_lock, p_media)) {
                result = BOARD_UPGRADE_EVENT_IMPORT_STARTED;
            }
            (void)xTaskNotify(key_task, result, eSetBits);
            continue;
        }
        if (BOARD_UPGRADE_REQUEST_TF == request) {
            tf_upgrade_port_request();
        } else if (BOARD_UPGRADE_REQUEST_USB == request) {
            usb_upgrade_port_request();
        }
        const uint32_t result = (0U != board_upgrade_is_active()) ?
                                    BOARD_UPGRADE_EVENT_STARTED : BOARD_UPGRADE_EVENT_START_FAILED;
        (void)xTaskNotify(key_task, result, eSetBits);
    }
}

static void board_upgrade_feedback_set(board_upgrade_menu_t *p_menu,
                                       board_upgrade_feedback_t feedback,
                                       uint32_t now_ms) {
    p_menu->feedback            = feedback;
    p_menu->feedback_since_ms   = now_ms;
    p_menu->feedback_attempt_ms = now_ms - START_TEST_UPGRADE_FEEDBACK_RETRY_MS;
}

static void board_upgrade_feedback_poll(board_upgrade_menu_t *p_menu, uint32_t now_ms) {
    static const uint8_t s_started_gbk[] = {
        0xC9U, 0xFDU, 0xBCU, 0xB6U, 0xBFU, 0xAAU, 0xCAU, 0xBCU, 0xA1U, 0xA3U,
    };
    static const uint8_t s_failed_gbk[] = {
        0xC9U, 0xFDU, 0xBCU, 0xB6U, 0xCAU, 0xA7U, 0xB0U, 0xDCU, 0xA1U, 0xA3U,
    };
    /* GBK: 开始导入音频，请勿拔出。 */
    static const uint8_t s_import_started_gbk[] = {
        0xBFU, 0xAAU, 0xCAU, 0xBCU, 0xB5U, 0xBCU, 0xC8U, 0xEBU,
        0xD2U, 0xF4U, 0xC6U, 0xB5U, 0xA3U, 0xACU, 0xC7U, 0xEBU,
        0xCEU, 0xF0U, 0xB0U, 0xCEU, 0xB3U, 0xF6U, 0xA1U, 0xA3U,
    };
    /* GBK: 音频导入成功。 / 音频导入未完成。 */
    static const uint8_t s_import_done_gbk[] = {
        0xD2U, 0xF4U, 0xC6U, 0xB5U, 0xB5U, 0xBCU, 0xC8U, 0xEBU, 0xB3U, 0xC9U,
        0xB9U, 0xA6U, 0xA1U, 0xA3U,
    };
    static const uint8_t s_import_failed_gbk[] = {
        0xD2U, 0xF4U, 0xC6U, 0xB5U, 0xB5U, 0xBCU, 0xC8U, 0xEBU, 0xCEU, 0xB4U,
        0xCDU, 0xEAU, 0xB3U, 0xC9U, 0xA1U, 0xA3U,
    };

    if (BOARD_UPGRADE_FEEDBACK_NONE == p_menu->feedback) {
        return;
    }
    if ((uint32_t)(now_ms - p_menu->feedback_since_ms) >= START_TEST_UPGRADE_FEEDBACK_WAIT_MS) {
        p_menu->feedback = BOARD_UPGRADE_FEEDBACK_NONE;
        plat_log_w("Media feedback skipped: player busy");
        return;
    }
    if ((uint32_t)(now_ms - p_menu->feedback_attempt_ms) < START_TEST_UPGRADE_FEEDBACK_RETRY_MS) {
        return;
    }
    p_menu->feedback_attempt_ms = now_ms;

    const uint8_t *p_text = s_started_gbk;
    uint16_t size         = sizeof(s_started_gbk);
    switch (p_menu->feedback) {
        case BOARD_UPGRADE_FEEDBACK_FAILED:
            p_text = s_failed_gbk;
            size   = sizeof(s_failed_gbk);
            break;
        case BOARD_UPGRADE_FEEDBACK_IMPORT_STARTED:
            p_text = s_import_started_gbk;
            size   = sizeof(s_import_started_gbk);
            break;
        case BOARD_UPGRADE_FEEDBACK_IMPORT_DONE:
            p_text = s_import_done_gbk;
            size   = sizeof(s_import_done_gbk);
            break;
        case BOARD_UPGRADE_FEEDBACK_IMPORT_FAILED:
            p_text = s_import_failed_gbk;
            size   = sizeof(s_import_failed_gbk);
            break;
        default:
            break;
    }
    const platform_err_t ret =
        audio_playback_app_voice_speak(BSP_VOICE_SYNTHESIS_ENCODING_GBK, p_text, size);
    if (PLATFORM_ERR_BUSY != ret) {
        p_menu->feedback = BOARD_UPGRADE_FEEDBACK_NONE;
        if (PLATFORM_ERR_OK != ret) {
            plat_log_w("Media feedback not queued: ret=%d", (int)ret);
        }
    }
}

static void board_upgrade_menu_start_failed(board_upgrade_menu_t *p_menu, uint32_t now_ms) {
    p_menu->since_ms = now_ms;
    board_upgrade_feedback_set(p_menu, BOARD_UPGRADE_FEEDBACK_FAILED, now_ms);
    plat_log_i("OTA select again: click SW3=TF, click SW4=USB");
}

static void board_upgrade_menu_update(board_upgrade_menu_t *p_menu, uint32_t now_ms) {
    uint32_t events = 0U;
    if (pdTRUE == xTaskNotifyWait(0U, UINT32_MAX, &events, 0U)) {
        p_menu->request_pending = 0U;

        if (0U != (events & BOARD_UPGRADE_EVENT_STARTED)) {
            p_menu->active = 1U;
            p_menu->state  = BOARD_UPGRADE_MENU_IDLE;
            board_upgrade_feedback_set(p_menu, BOARD_UPGRADE_FEEDBACK_STARTED, now_ms);
        }
        if (0U != (events & BOARD_UPGRADE_EVENT_IMPORT_STARTED)) {
            p_menu->active = 1U;
            p_menu->state  = BOARD_UPGRADE_MENU_IDLE;
            board_upgrade_feedback_set(p_menu, BOARD_UPGRADE_FEEDBACK_IMPORT_STARTED, now_ms);
        }
        if (0U != (events & (BOARD_UPGRADE_EVENT_IMPORT_DONE | BOARD_UPGRADE_EVENT_IMPORT_FAILED))) {
            p_menu->active = 0U;
            p_menu->state  = BOARD_UPGRADE_MENU_IDLE;
            const board_upgrade_feedback_t feedback = (0U != (events & BOARD_UPGRADE_EVENT_IMPORT_DONE)) ?
                BOARD_UPGRADE_FEEDBACK_IMPORT_DONE : BOARD_UPGRADE_FEEDBACK_IMPORT_FAILED;
            board_upgrade_feedback_set(p_menu, feedback, now_ms);
        }
        if (0U != (events & BOARD_UPGRADE_EVENT_RUN_FAILED)) {
            p_menu->active = 0U;
            board_upgrade_feedback_set(p_menu, BOARD_UPGRADE_FEEDBACK_FAILED, now_ms);
        } else if (0U != (events & BOARD_UPGRADE_EVENT_START_FAILED)) {
            board_upgrade_menu_start_failed(p_menu, now_ms);
        }
    }

    board_upgrade_feedback_poll(p_menu, now_ms);
}

static void board_upgrade_menu_prompt(uint8_t select_import) {
    /* GBK: 短按三号键选择存储卡，短按四号键选择优盘。 */
    static const uint8_t s_voice_gbk[] = {
        0xB6U, 0xCCU, 0xB0U, 0xB4U, 0xC8U, 0xFDU, 0xBAU, 0xC5U, 0xBCU, 0xFCU, 0xD1U,
        0xA1U, 0xD4U, 0xF1U, 0xB4U, 0xE6U, 0xB4U, 0xA2U, 0xBFU, 0xA8U, 0xA3U, 0xACU,
        0xB6U, 0xCCU, 0xB0U, 0xB4U, 0xCBU, 0xC4U, 0xBAU, 0xC5U, 0xBCU, 0xFCU, 0xD1U,
        0xA1U, 0xD4U, 0xF1U, 0xD3U, 0xC5U, 0xC5U, 0xCCU, 0xA1U, 0xA3U,
    };
    static const uint8_t s_caption[] = "SW3: TF / SW4: USB";
    /* GBK prefix: 音频导入， */
    static const uint8_t s_import_prefix[] = {0xD2U, 0xF4U, 0xC6U, 0xB5U, 0xB5U,
                                              0xBCU, 0xC8U, 0xEBU, 0xA3U, 0xACU};
    static const uint8_t s_import_caption[] = "MP3: SW3 TF / SW4 USB";
    uint8_t voice[sizeof(s_import_prefix) + sizeof(s_voice_gbk)] = {0U};
    if (0U != select_import) {
        memcpy(voice, s_import_prefix, sizeof(s_import_prefix));
        memcpy(voice + sizeof(s_import_prefix), s_voice_gbk, sizeof(s_voice_gbk));
    }
    const audio_playback_voice_request_t request = {
        .encoding      = BSP_VOICE_SYNTHESIS_ENCODING_GBK,
        .p_text        = (0U != select_import) ? voice : s_voice_gbk,
        .text_size     = (0U != select_import) ? sizeof(voice) : sizeof(s_voice_gbk),
        .repeat_count  = 1U,
        .p_caption_gbk = (0U != select_import) ? s_import_caption : s_caption,
        .caption_size  = ((0U != select_import) ? sizeof(s_import_caption) : sizeof(s_caption)) - 1U,
        .caption_cycles = 1U,
    };
    const platform_err_t ret = audio_playback_app_voice_request(&request);
    if (PLATFORM_ERR_OK != ret) {
        plat_log_w("Media selection prompt not queued: ret=%d", (int)ret);
    }
}

static void board_upgrade_menu_poll(board_upgrade_menu_t *p_menu, uint32_t now_ms) {
    if (0U == p_menu->request_pending && BOARD_UPGRADE_MENU_IDLE != p_menu->state &&
        (uint32_t)(now_ms - p_menu->since_ms) >= START_TEST_UPGRADE_MENU_TIMEOUT_MS) {
        p_menu->state = BOARD_UPGRADE_MENU_IDLE;
        plat_log_i("%s selection timed out", (0U != p_menu->select_import) ? "AUDIO_IMPORT" : "OTA");
    }
}

/* Return nonzero when the upgrade menu owns the key event. */
static uint8_t board_upgrade_menu_handle(board_upgrade_menu_t *p_menu,
                                         uint8_t button_index,
                                         button_event_t event,
                                         uint32_t now_ms) {
    if (0U != p_menu->request_pending || 0U != p_menu->active) {
        return 1U;
    }

    const uint8_t sw4 = (START_TEST_SW4_INDEX == button_index);
    if (BOARD_UPGRADE_MENU_IDLE == p_menu->state) {
        if (BUTTON_EVENT_LONG_PRESS != event) {
            return 0U;
        }
        p_menu->state        = BOARD_UPGRADE_MENU_WAIT_RELEASE;
        p_menu->select_import = (0U == sw4);
        p_menu->since_ms     = now_ms;
        p_menu->pressed_mask = 0U;
        p_menu->feedback     = BOARD_UPGRADE_FEEDBACK_NONE;
        return 1U;
    }

    if (BOARD_UPGRADE_MENU_WAIT_RELEASE == p_menu->state) {
        const uint8_t entry_button = (0U != p_menu->select_import) ? START_TEST_SW3_INDEX :
                                                                   START_TEST_SW4_INDEX;
        if (BUTTON_EVENT_RELEASE == event && entry_button == button_index) {
            p_menu->state    = BOARD_UPGRADE_MENU_SELECT;
            p_menu->since_ms = now_ms;
            plat_log_i("%s select: click SW3=TF, click SW4=USB, hold SW4=cancel",
                       (0U != p_menu->select_import) ? "AUDIO_IMPORT" : "OTA");
            board_upgrade_menu_prompt(p_menu->select_import);
        }
        return 1U;
    }

    const uint8_t button_mask = (uint8_t)(1U << button_index);
    if (BUTTON_EVENT_PRESS == event) {
        p_menu->pressed_mask |= button_mask;
    } else if (BUTTON_EVENT_LONG_PRESS == event) {
        p_menu->pressed_mask &= (uint8_t)~button_mask;
        if (0U != sw4) {
            p_menu->state = BOARD_UPGRADE_MENU_IDLE;
            plat_log_i("%s selection canceled", (0U != p_menu->select_import) ? "AUDIO_IMPORT" : "OTA");
        }
    } else if (BUTTON_EVENT_DOUBLE_CLICK == event) {
        p_menu->pressed_mask &= (uint8_t)~button_mask;
    } else if (BUTTON_EVENT_CLICK == event && 0U != (p_menu->pressed_mask & button_mask)) {
        p_menu->pressed_mask = 0U;
        const board_upgrade_request_t request = (0U != p_menu->select_import) ?
            ((0U != sw4) ? BOARD_UPGRADE_REQUEST_AUDIO_IMPORT_USB :
                          BOARD_UPGRADE_REQUEST_AUDIO_IMPORT_TF) :
            ((0U != sw4) ? BOARD_UPGRADE_REQUEST_USB : BOARD_UPGRADE_REQUEST_TF);
        if (NULL != s_upgrade_task &&
            pdPASS == xTaskNotify(s_upgrade_task, (uint32_t)request, eSetValueWithoutOverwrite)) {
            p_menu->request_pending = 1U;
        } else if (0U != p_menu->select_import) {
            p_menu->since_ms = now_ms;
            board_upgrade_feedback_set(p_menu, BOARD_UPGRADE_FEEDBACK_IMPORT_FAILED, now_ms);
            plat_log_w("AUDIO_IMPORT request not queued");
        } else {
            board_upgrade_menu_start_failed(p_menu, now_ms);
        }
    }
    return 1U;
}

static void checkpoint_storage_init(void)
{
  s_checkpoint_config.device_id = PROTO_CHECKPOINT_DEFAULT_ID;
  s_checkpoint_config.voice_repeat = CHECKPOINT_CONFIG_VOICE_REPEAT_DEFAULT;
  s_checkpoint_config.display_repeat = CHECKPOINT_CONFIG_DISPLAY_REPEAT_DEFAULT;
  s_checkpoint_config.pir_enabled = CHECKPOINT_CONFIG_PIR_ENABLED_DEFAULT;
  s_checkpoint_config.pir_item_number = CHECKPOINT_CONFIG_PIR_ITEM_DEFAULT;
  uint8_t formatted = 0U;
  storage_filesystem_service_ret_t ret =
      storage_filesystem_service_init(CHECKPOINT_FLASH_TIMEOUT_MS, &formatted);
  if(STORAGE_FILESYSTEM_SERVICE_RET_OK != ret)
  {
    plat_log_w("Checkpoint QSPI mount failed: ret=%d, defaults active", (int)ret);
    return;
  }
  s_checkpoint_storage_ready = 1U;
  ret = checkpoint_config_storage_load(&s_checkpoint_config);
  if(STORAGE_FILESYSTEM_SERVICE_RET_OK == ret)
  {
    plat_log_i("Checkpoint QSPI loaded: id=%02X stack_free=%lu words",
               (unsigned int)s_checkpoint_config.device_id,
               (unsigned long)uxTaskGetStackHighWaterMark(NULL));
  }
  else if(STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND == ret)
  {
    plat_log_i("Checkpoint QSPI no config: defaults active, formatted=%u stack_free=%lu words",
               (unsigned int)formatted, (unsigned long)uxTaskGetStackHighWaterMark(NULL));
  }
  else
  {
    plat_log_w("Checkpoint QSPI load failed: ret=%d, defaults active", (int)ret);
  }
}

static platform_err_t checkpoint_config_mark_changed(platform_err_t ret)
{
  if((PLATFORM_ERR_OK == ret) && (0U != s_checkpoint_storage_ready))
  {
    s_checkpoint_save_pending = 1U;
    s_checkpoint_save_since_ms = plat_tick_get_ms();
    s_checkpoint_save_wait_ms = CHECKPOINT_SAVE_QUIET_MS;
  }
  return ret;
}

static void checkpoint_comm_device_id_changed(void *p_context, uint8_t device_id)
{
  checkpoint_config_t *p_config = p_context;
  if(NULL != p_config)
  {
    p_config->device_id = device_id;
    (void)checkpoint_config_mark_changed(PLATFORM_ERR_OK);
  }
}

static void checkpoint_comm_config_poll(void *p_context)
{
  const checkpoint_config_t *p_config = p_context;
  if((NULL == p_config) || (0U == s_checkpoint_save_pending))
  {
    return;
  }
  const uint32_t now_ms = plat_tick_get_ms();
  if((uint32_t)(now_ms - s_checkpoint_save_since_ms) < s_checkpoint_save_wait_ms)
  {
    return;
  }

  if (NULL == p_qspi_lock || pdTRUE != xSemaphoreTake(p_qspi_lock, 0U))
  {
    return;
  }
  const storage_filesystem_service_ret_t ret = checkpoint_config_storage_save(p_config);
  (void)xSemaphoreGive(p_qspi_lock);
  const uint32_t done_ms = plat_tick_get_ms();
  if(STORAGE_FILESYSTEM_SERVICE_RET_OK == ret)
  {
    s_checkpoint_save_pending = 0U;
    plat_log_i("Checkpoint QSPI saved: id=%02X took=%lu ms stack_free=%lu words",
               (unsigned int)p_config->device_id, (unsigned long)(done_ms - now_ms),
               (unsigned long)uxTaskGetStackHighWaterMark(NULL));
  }
  else
  {
    s_checkpoint_save_since_ms = done_ms;
    s_checkpoint_save_wait_ms = CHECKPOINT_SAVE_RETRY_MS;
    plat_log_w("Checkpoint QSPI save failed: ret=%d, retry scheduled", (int)ret);
  }
}

static platform_err_t checkpoint_comm_voice_set(void *p_context,
                                                uint8_t item_number,
                                                const uint8_t *p_text,
                                                uint16_t text_size)
{
  return checkpoint_config_mark_changed(
      checkpoint_config_voice_set(p_context, item_number, p_text, text_size));
}

static platform_err_t checkpoint_comm_voice_repeat_set(void *p_context,
                                                       uint8_t repeat_count)
{
  return checkpoint_config_mark_changed(
      checkpoint_config_voice_repeat_set(p_context, repeat_count));
}

static platform_err_t checkpoint_comm_display_set(void *p_context,
                                                  uint8_t item_number,
                                                  const uint8_t *p_text,
                                                  uint16_t text_size)
{
  return checkpoint_config_mark_changed(
      checkpoint_config_display_set(p_context, item_number, p_text, text_size));
}

static platform_err_t checkpoint_comm_display_repeat_set(void *p_context,
                                                         uint8_t repeat_count)
{
  return checkpoint_config_mark_changed(
      checkpoint_config_display_repeat_set(p_context, repeat_count));
}

static platform_err_t checkpoint_comm_play(void *p_context, uint8_t item_number)
{
  const checkpoint_config_t *p_config = p_context;
  const checkpoint_item_config_t *p_item =
      checkpoint_config_item_get(p_config, item_number);

  if((NULL == p_item) || (0U == p_item->voice_text_size))
  {
    return PLATFORM_ERR_PARAM;
  }

  const audio_playback_voice_request_t request =
  {
    .encoding = BSP_VOICE_SYNTHESIS_ENCODING_GBK,
    .p_text = p_item->voice_text,
    .text_size = p_item->voice_text_size,
    .repeat_count = p_config->voice_repeat,
    .p_caption_gbk = p_item->display_text,
    .caption_size = p_item->display_text_size,
    .caption_cycles = (0U == p_config->display_repeat) ? 1U : p_config->display_repeat
  };
  return audio_playback_app_voice_request(&request);
}

static platform_err_t checkpoint_comm_stop(void *p_context)
{
  (void)p_context;
  return audio_playback_app_stop();
}

/* ISR owns the counters. COMM consumes PIR edges; the board test reports both inputs. */
static volatile uint32_t gpio_irq_test_count[2];
static uint32_t s_pir_edge_consumed;
static uint32_t s_pir_last_accepted_ms;
static uint8_t s_pir_edge_accepted;
static uint32_t gpio_irq_test_reported[2];
static const plat_gpio_id_t gpio_irq_test_ids[2] =
{
  BOARD_GPIO_ALARM_IN, BOARD_GPIO_PIR_IN
};
static const char *const gpio_irq_test_names[2] =
{
  "ALARM_IN PD7", "PIR_IN PC10"
};

static void gpio_irq_test_callback(plat_gpio_id_t id)
{
  if(id == BOARD_GPIO_ALARM_IN)
    gpio_irq_test_count[0]++;
  else if(id == BOARD_GPIO_PIR_IN)
    gpio_irq_test_count[1]++;
}

static platform_err_t checkpoint_comm_pir_enable_set(void *p_context, uint8_t enabled)
{
  checkpoint_config_t *p_config = p_context;
  if(NULL == p_config)
  {
    return PLATFORM_ERR_PARAM;
  }

  const uint8_t was_enabled = p_config->pir_enabled;
  const platform_err_t ret = checkpoint_config_pir_enable_set(p_config, enabled);
  if((PLATFORM_ERR_OK == ret) && (0U == was_enabled) && (0U != enabled))
  {
    /* Ignore edges from before PIR was enabled. Only the ISR updates the counter. */
    s_pir_edge_consumed = gpio_irq_test_count[1U];
    s_pir_edge_accepted = 0U;
  }
  return (was_enabled != enabled) ? checkpoint_config_mark_changed(ret) : ret;
}

static platform_err_t checkpoint_comm_pir_item_set(void *p_context, uint8_t item_number)
{
  return checkpoint_config_mark_changed(checkpoint_config_pir_item_set(p_context, item_number));
}

static void checkpoint_comm_pir_poll(void *p_context)
{
  const checkpoint_config_t *p_config = p_context;
  const uint32_t edge_count = gpio_irq_test_count[1U];
  if((NULL == p_config) || (edge_count == s_pir_edge_consumed))
  {
    return;
  }

  /* Coalesce edges between polls; do not retry a rejected request. */
  s_pir_edge_consumed = edge_count;
  if(0U != p_config->pir_enabled)
  {
    const uint32_t now_ms = plat_tick_get_ms();
    if((0U != s_pir_edge_accepted) &&
       ((uint32_t)(now_ms - s_pir_last_accepted_ms) < CHECKPOINT_PIR_MIN_INTERVAL_MS))
    {
      return;
    }

    /* Ignored edges do not extend the window, even if the player is busy. */
    s_pir_last_accepted_ms = now_ms;
    s_pir_edge_accepted = 1U;
    const uint8_t item_number = p_config->pir_item_number;
    const platform_err_t ret = checkpoint_comm_play(p_context, item_number);
    if(PLATFORM_ERR_OK == ret)
    {
      plat_log_i("PIR falling edge, voice enqueued: item=%u stack_free=%lu words",
                 (unsigned int)item_number,
                 (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    }
    else
    {
      plat_log_w("PIR falling edge, voice not enqueued: item=%u ret=%d",
                 (unsigned int)item_number, (int)ret);
    }
  }
}

static void gpio_irq_test_init(void)
{
  unsigned int index;
  platform_err_t result;

  for(index = 0U; index < 2U; index++)
  {
    result = plat_gpio_irq_disable(gpio_irq_test_ids[index]);
    if(result == PLATFORM_ERR_OK)
      result = plat_gpio_set_irq_callback(gpio_irq_test_ids[index],
                                           gpio_irq_test_callback);
    if(result == PLATFORM_ERR_OK)
      result = plat_gpio_irq_enable(gpio_irq_test_ids[index]);
    if(result == PLATFORM_ERR_OK)
      plat_log_i("EXTI_TEST ready: %s falling edge", gpio_irq_test_names[index]);
    else
      plat_log_e("EXTI_TEST init failed: %s ret=%d",
                 gpio_irq_test_names[index], (int)result);
  }
}

static void gpio_irq_test_poll(void)
{
  uint32_t snapshot[2];
  uint32_t delta;
  unsigned int index;

  /* Priority-5 EXINTs are masked only during this two-word snapshot. */
  taskENTER_CRITICAL();
  snapshot[0] = gpio_irq_test_count[0];
  snapshot[1] = gpio_irq_test_count[1];
  taskEXIT_CRITICAL();

  for(index = 0U; index < 2U; index++)
  {
    delta = snapshot[index] - gpio_irq_test_reported[index];
    if(delta != 0U)
    {
      gpio_irq_test_reported[index] = snapshot[index];
      plat_log_i("EXTI_TEST %s falling: delta=%lu total=%lu stack_free=%lu words",
                 gpio_irq_test_names[index], (unsigned long)delta,
                 (unsigned long)snapshot[index],
                 (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    }
  }
}

static uint8_t checkpoint_qspi_try_lock(void)
{
  return NULL != p_qspi_lock && pdTRUE == xSemaphoreTake(p_qspi_lock, 0U);
}

static void checkpoint_qspi_unlock(void)
{
  (void)xSemaphoreGive(p_qspi_lock);
}

/* add user code end 0 */

/* task handler */
TaskHandle_t start_test_tasks_handle;

/* Idle task control block and stack */
static StackType_t idle_task_stack[configMINIMAL_STACK_SIZE];
static StackType_t timer_task_stack[configTIMER_TASK_STACK_DEPTH];

static StaticTask_t idle_task_tcb;
static StaticTask_t timer_task_tcb;

/* External Idle and Timer task static memory allocation functions */
extern void vApplicationGetIdleTaskMemory( StaticTask_t ** ppxIdleTaskTCBBuffer, StackType_t ** ppxIdleTaskStackBuffer, uint32_t *pulIdleTaskStackSize );
extern void vApplicationGetTimerTaskMemory( StaticTask_t ** ppxTimerTaskTCBBuffer, StackType_t ** ppxTimerTaskStackBuffer, uint32_t * pulTimerTaskStackSize );

/*
  vApplicationGetIdleTaskMemory gets called when configSUPPORT_STATIC_ALLOCATION
  equals to 1 and is required for static memory allocation support.
*/
void vApplicationGetIdleTaskMemory( StaticTask_t ** ppxIdleTaskTCBBuffer, StackType_t ** ppxIdleTaskStackBuffer, uint32_t *pulIdleTaskStackSize )
{
  *ppxIdleTaskTCBBuffer = &idle_task_tcb;
  *ppxIdleTaskStackBuffer = &idle_task_stack[0];
  *pulIdleTaskStackSize = (uint32_t)configMINIMAL_STACK_SIZE;
}
/*
  vApplicationGetTimerTaskMemory gets called when configSUPPORT_STATIC_ALLOCATION
  equals to 1 and is required for static memory allocation support.
*/
void vApplicationGetTimerTaskMemory( StaticTask_t ** ppxTimerTaskTCBBuffer, StackType_t ** ppxTimerTaskStackBuffer, uint32_t * pulTimerTaskStackSize )
{
  *ppxTimerTaskTCBBuffer = &timer_task_tcb;
  *ppxTimerTaskStackBuffer = &timer_task_stack[0];
  *pulTimerTaskStackSize = (uint32_t)configTIMER_TASK_STACK_DEPTH;
}

void vApplicationIdleHook( void )
{
  /* vApplicationIdleHook() will only be called if configUSE_IDLE_HOOK is set
   to 1 in FreeRTOSConfig.h. It will be called on each iteration of the idle
   task. It is essential that code added to this hook function never attempts
   to block in any way (for example, call xQueueReceive() with a block time
   specified, or call vTaskDelay()). If the application makes use of the
   vTaskDelete() API function (as this demo application does) then it is also
   important that vApplicationIdleHook() is permitted to return to its calling
   function, because it is the responsibility of the idle task to clean up
   memory allocated by the kernel to any task that has since been deleted. */
   
/* add user code begin vApplicationIdleHook */

/* add user code end vApplicationIdleHook */
}

void vApplicationTickHook( void )
{
  /* This function will be called by each tick interrupt if
   configUSE_TICK_HOOK is set to 1 in FreeRTOSConfig.h. User code can be
   added here, but the tick hook is called from an interrupt context, so
   code must not attempt to block, and only the interrupt safe FreeRTOS API
   functions can be used (those that end in FromISR()). */

/* add user code begin vApplicationTickHook */

/* add user code end vApplicationTickHook */
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
  /* Run time stack overflow checking is performed if
   configCHECK_FOR_STACK_OVERFLOW is defined to 1 or 2. This hook function is
   called if a stack overflow is detected. */

/* add user code begin vApplicationStackOverflowHook */

/* add user code end vApplicationStackOverflowHook */
}

/* add user code begin 1 */

/* add user code end 1 */

/**
  * @brief  initializes all task.
  * @param  none
  * @retval none
  */
void freertos_task_create(void)
{
  /* create start_test_tasks task */
  xTaskCreate(start_or_test_f,
              "start_test_tasks",
              1536,
              NULL,
              0,
              &start_test_tasks_handle);
}

/**
  * @brief  freertos init and begin run.
  * @param  none
  * @retval none
  */
void wk_freertos_init(void)
{
  /* add user code begin freertos_init 0 */

  /* add user code end freertos_init 0 */

  /* enter critical */
  taskENTER_CRITICAL();

  freertos_task_create();
	
  /* add user code begin freertos_init 1 */

  /* add user code end freertos_init 1 */

  /* exit critical */
  taskEXIT_CRITICAL();

  /* start scheduler */
  vTaskStartScheduler();
}

/**
  * @brief start_test_tasks function.
  * @param  none
  * @retval none
  */
void start_or_test_f(void *pvParameters)
{
  /* add user code begin start_or_test_f 0 */
  platform_err_t log_ret;
  platform_err_t app_ret;
  platform_err_t gpio_ret;
  platform_err_t presentation_ret;
  platform_err_t volume_ret;
  button_status_t button_ret;
  button_event_t button_event;
  plat_gpio_state_t key_sample;
  uint32_t now_ms;
  uint8_t button_index;
  uint8_t volume_ready = 0U;
  uint8_t volume_level = AUDIO_VOLUME_SERVICE_LEVEL_DEFAULT;
  audio_volume_service_t volume_service;
  button_t buttons[START_TEST_BUTTON_COUNT];
  board_upgrade_menu_t upgrade_menu = {0};
  uint8_t button_ready[START_TEST_BUTTON_COUNT] = {0U};
  uint8_t gpio_error_logged[START_TEST_BUTTON_COUNT] = {0U};
  static const plat_gpio_id_t button_gpio[START_TEST_BUTTON_COUNT] =
  {
    BOARD_GPIO_KEY2,
    BOARD_GPIO_KEY3
  };
  static const button_timing_t button_timing =
  {
    START_TEST_KEY_DEBOUNCE_MS,
    START_TEST_KEY_LONG_PRESS_MS,
    START_TEST_KEY_DOUBLE_CLICK_MS
  };
  (void)pvParameters;

  /* add user code end start_or_test_f 0 */

  /* add user code begin start_or_test_f 2 */
  log_ret = plat_log_init();
  plat_log_e("NEWAPP");
//  plat_log_e("OLDAPP");
  gpio_irq_test_init();
  p_qspi_lock = xSemaphoreCreateMutexStatic(&s_qspi_lock_storage);
  if (NULL == p_qspi_lock)
  {
    plat_log_e("QSPI lock unavailable");
  }
  checkpoint_storage_init();
  if (0U != s_checkpoint_storage_ready)
  {
    audio_import_app_log_catalog();
  }
  if (0U != s_checkpoint_storage_ready && NULL != p_qspi_lock)
  {
    const firmware_upgrade_lock_t upgrade_lock =
    {
      .pf_try_lock = checkpoint_qspi_try_lock,
      .pf_unlock = checkpoint_qspi_unlock
    };
    firmware_upgrade_app_init(&upgrade_lock);
  }
  plat_log_i("TF_CD_TEST app init ret=%d, debounce=50 ms",
             (int)sd_card_presence_app_init());
  sd_card_presence_app_poll();
  plat_log_i("Board keys: SW3/SW4 click=volume, hold SW3=MP3 import selection, hold SW4=OTA selection");
  plat_log_i("Board keys: double-click SW3=QSPI MP3 id 1, SW4=id 2");
  plat_log_i("Audio MP3 application start, log_init=%d", (int32_t)log_ret);
  volume_ret = audio_volume_service_init(&volume_service,
                                         START_TEST_I2C_TIMEOUT_MS);
  if(PLATFORM_ERR_OK == volume_ret)
  {
    volume_ret = audio_volume_service_level_get(&volume_service,
                                                &volume_level);
  }
  if(PLATFORM_ERR_OK == volume_ret)
  {
    volume_ready = 1U;
  }
  plat_log_i("Audio volume service init ret=%d, volume=%u%%",
             (int32_t)volume_ret,
             (unsigned int)volume_level);
  presentation_ret = voice_presentation_app_init();
  plat_log_i("Voice presentation app init=%d, idle display/LEDs=off",
             (int32_t)presentation_ret);
  app_ret = audio_playback_app_init((0U != s_checkpoint_storage_ready) ? p_qspi_lock : NULL);
  {
    const comm_app_io_t comm_io =
    {
      .pf_init = bsp_rs485_init,
      .pf_receive = bsp_rs485_poll,
      .pf_send = bsp_rs485_send,
      .pf_get_rx_progress = bsp_rs485_get_rx_progress
    };
    const comm_app_actions_t comm_actions =
    {
      .p_context = &s_checkpoint_config,
      .pf_voice_set = checkpoint_comm_voice_set,
      .pf_voice_repeat_set = checkpoint_comm_voice_repeat_set,
      .pf_display_set = checkpoint_comm_display_set,
      .pf_display_repeat_set = checkpoint_comm_display_repeat_set,
      .pf_play = checkpoint_comm_play,
      .pf_stop = checkpoint_comm_stop,
      .pf_pir_enable_set = checkpoint_comm_pir_enable_set,
      .pf_pir_item_set = checkpoint_comm_pir_item_set,
      .pf_pir_poll = checkpoint_comm_pir_poll,
      .pf_device_id_changed = checkpoint_comm_device_id_changed,
      .pf_config_poll = checkpoint_comm_config_poll
    };
    s_pir_edge_consumed = gpio_irq_test_count[1U];
    const platform_err_t comm_ret = comm_app_init(&comm_io, &comm_actions,
                                                  s_checkpoint_config.device_id);
    if (PLATFORM_ERR_OK != comm_ret)
      plat_log_e("COMM startup failed: ret=%d", (int)comm_ret);
  }
#if START_TEST_4G_ENABLED
  {
    const remote_modem_app_io_t modem_io = {NULL, NULL, 1U};
    plat_log_i("4G application init=%d, test: newline echo enabled",
               (int32_t)remote_modem_app_init(&modem_io));
  }
#endif
//  plat_log_i("Audio app init=%d, SW3=volume-5, SW4=volume+5", (int32_t)app_ret);

  now_ms = plat_tick_get_ms();
  for(button_index = 0U;
      button_index < START_TEST_BUTTON_COUNT;
      button_index++)
  {
    gpio_ret = plat_gpio_read(button_gpio[button_index], &key_sample);
    if(PLATFORM_ERR_OK == gpio_ret)
    {
      button_ret = button_init(&buttons[button_index],
                               &button_timing,
                               (uint8_t)(PLAT_GPIO_RESET == key_sample),
                               now_ms);
      if(BUTTON_STATUS_OK == button_ret)
      {
        button_ready[button_index] = 1U;
      }
    }

    if(0U == button_ready[button_index])
    {
      plat_log_e("SW%d (KEY%d) init failed",
                 (int32_t)(button_index + START_TEST_FIRST_SW),
                 (int32_t)(button_index + START_TEST_FIRST_KEY));
    }
  }
  /* Start after the shared flash lock, card detection and audio are ready. */
  s_upgrade_task = xTaskCreateStatic(board_upgrade_task, "firmware_upgrade",
                                     BOARD_UPGRADE_TASK_STACK_WORDS, xTaskGetCurrentTaskHandle(),
                                     tskIDLE_PRIORITY, s_upgrade_task_stack, &s_upgrade_task_tcb);
  if (NULL == s_upgrade_task)
  {
    plat_log_e("OTA task unavailable");
  }

  /* add user code end start_or_test_f 2 */

  /* Infinite loop */
  while(1)
  {
  /* add user code begin start_or_test_f 1 */
    gpio_irq_test_poll();
    sd_card_presence_app_poll();
    now_ms = plat_tick_get_ms();
    board_upgrade_menu_update(&upgrade_menu, now_ms);
    board_upgrade_menu_poll(&upgrade_menu, now_ms);
    for(button_index = 0U;
        button_index < START_TEST_BUTTON_COUNT;
        button_index++)
    {
      if(0U == button_ready[button_index])
      {
        continue;
      }

      gpio_ret = plat_gpio_read(button_gpio[button_index], &key_sample);
      if(PLATFORM_ERR_OK != gpio_ret)
      {
        if(0U == gpio_error_logged[button_index])
        {
          plat_log_e("SW%d (KEY%d) read failed, ret=%d",
                     (int32_t)(button_index + START_TEST_FIRST_SW),
                     (int32_t)(button_index + START_TEST_FIRST_KEY),
                     (int32_t)gpio_ret);
          gpio_error_logged[button_index] = 1U;
        }
        continue;
      }
      gpio_error_logged[button_index] = 0U;

      button_ret = button_update(&buttons[button_index],
                                 (uint8_t)(PLAT_GPIO_RESET == key_sample),
                                 now_ms,
                                 &button_event);
      if(BUTTON_STATUS_OK != button_ret)
      {
        plat_log_e("SW%d (KEY%d) update failed, ret=%d",
                   (int32_t)(button_index + START_TEST_FIRST_SW),
                   (int32_t)(button_index + START_TEST_FIRST_KEY),
                   (int32_t)button_ret);
        button_ready[button_index] = 0U;
        continue;
      }

      if (BUTTON_EVENT_NONE == button_event ||
          0U != board_upgrade_menu_handle(&upgrade_menu, button_index, button_event, now_ms))
      {
        continue;
      }

      if (BUTTON_EVENT_DOUBLE_CLICK == button_event)
      {
        const uint32_t track_id = (START_TEST_SW3_INDEX == button_index) ? 1U : 2U;
        const platform_err_t play_ret = audio_playback_app_play_stored(track_id);
        if (PLATFORM_ERR_OK == play_ret)
        {
          plat_log_i("Audio QSPI playback queued: id=%lu", (unsigned long)track_id);
        }
        else
        {
          plat_log_w("Audio QSPI playback not queued: id=%lu ret=%d",
                     (unsigned long)track_id, (int32_t)play_ret);
        }
        continue;
      }

      if (BUTTON_EVENT_CLICK == button_event)
      {
        int8_t volume_step;

        if(0U == volume_ready)
        {
          volume_ret = audio_volume_service_init(
              &volume_service,
              START_TEST_I2C_TIMEOUT_MS);
          if(PLATFORM_ERR_OK == volume_ret)
          {
            volume_ret = audio_volume_service_level_get(&volume_service,
                                                        &volume_level);
          }
          if(PLATFORM_ERR_OK == volume_ret)
          {
            volume_ready = 1U;
          }
          plat_log_i("SW%u audio volume retry init ret=%d, volume=%u%%",
                     (unsigned int)(button_index + START_TEST_FIRST_SW),
                     (int32_t)volume_ret,
                     (unsigned int)volume_level);
        }

        if(0U != volume_ready)
        {
          volume_step = (START_TEST_SW3_INDEX == button_index) ?
                        -(int8_t)START_TEST_VOLUME_STEP :
                        (int8_t)START_TEST_VOLUME_STEP;
          volume_ret = audio_volume_service_step(
              &volume_service,
              volume_step,
              START_TEST_I2C_TIMEOUT_MS,
              &volume_level);
          if(PLATFORM_ERR_OK != volume_ret)
          {
            volume_ready = 0U;
          }
          plat_log_i("SW%u audio volume step=%d ret=%d, volume=%u%%",
                     (unsigned int)(button_index + START_TEST_FIRST_SW),
                     (int32_t)volume_step,
                     (int32_t)volume_ret,
                     (unsigned int)volume_level);
        }
      }
    }

    vTaskDelay(pdMS_TO_TICKS(START_TEST_KEY_POLL_MS));

  /* add user code end start_or_test_f 1 */
  }
}


/* add user code begin 2 */

/* add user code end 2 */

