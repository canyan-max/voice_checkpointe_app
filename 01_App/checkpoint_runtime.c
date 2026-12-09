/**
 **************************************************************************************************
 *@file               :   checkpoint_runtime.c
 *@brief              :   Bind checkpoint settings and actions to the existing tasks.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "checkpoint_runtime.h"
#include "audio_playback_app.h"
#include "board_poll_app.h"
#include "checkpoint_config_storage.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "proto_checkpoint.h"
#include "proto_config.h"
#include "remote_modem_app.h"

/* define   -------------------------------------------------------------------------------------*/
#define CHECKPOINT_FLASH_TIMEOUT_MS         (100U)
#define CHECKPOINT_SAVE_QUIET_MS            (250U)
#define CHECKPOINT_SAVE_RETRY_MS            (1000U)
#define CHECKPOINT_PIR_MIN_INTERVAL_MS      (2000U)

/* typedef --------------------------------------------------------------------------------------*/

typedef struct CHECKPOINT_PIR_SNAPSHOT_T {
    checkpoint_item_config_t item;
    uint32_t                 enable_epoch;
    uint32_t                 enable_edge;
    uint8_t                  enabled;
    uint8_t                  item_number;
    uint8_t                  voice_repeat;
    uint8_t                  display_cycles;
} checkpoint_pir_snapshot_t;

/* variables ------------------------------------------------------------------------------------*/
/* COMM owns live settings once started; media uses only the storage import API. */
static checkpoint_config_t  s_checkpoint_config;
static uint8_t              s_checkpoint_storage_ready;
static const qspi_access_t *p_config_access;
static uint8_t              s_checkpoint_save_pending;
static uint32_t             s_checkpoint_save_since_ms;
static uint32_t             s_checkpoint_save_wait_ms;
/* One slot can be published and one borrowed by board polling while COMM fills
 * the third. Only slot selection and publication need a critical section. */
static checkpoint_pir_snapshot_t        s_pir_slots[3U];
static const checkpoint_pir_snapshot_t *p_pir_published = &s_pir_slots[0U];
static const checkpoint_pir_snapshot_t *p_pir_borrowed;
static uint32_t                         s_pir_enable_epoch;
static uint32_t (*pf_pir_edge_count)(void);
static uint32_t s_pir_edge_consumed;
static uint32_t s_pir_last_accepted_ms;
static uint8_t  s_pir_edge_accepted;

/* private functions  --------------------------------------------------------------------------*/
_Static_assert(PROTO_CHECKPOINT_DISPLAY_TEXT_MAX_BYTES == CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES,
               "Protocol and configuration caption limits must match");
_Static_assert(AUDIO_PLAYBACK_APP_CAPTION_MAX_BYTES >= CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES,
               "Playback caption capacity is too small");
_Static_assert(PROTO_CHECKPOINT_VOLUME_MAX == CHECKPOINT_CONFIG_VOLUME_MAX,
               "Protocol and configuration volume limits must match");
_Static_assert(PROTO_CONFIG_PAYLOAD_BYTES == REMOTE_MODEM_ID_SIZE, "4G ID length mismatch");

static platform_err_t checkpoint_config_mark_changed(platform_err_t ret) {
    if ((PLATFORM_ERR_OK == ret) && (0U != s_checkpoint_storage_ready)) {
        s_checkpoint_save_pending  = 1U;
        s_checkpoint_save_since_ms = plat_tick_get_ms();
        s_checkpoint_save_wait_ms  = CHECKPOINT_SAVE_QUIET_MS;
    }
    return ret;
}

static void checkpoint_pir_publish(const checkpoint_config_t *p_config) {
    if (NULL == pf_pir_edge_count || NULL == p_config) {
        return;
    }
    checkpoint_pir_snapshot_t *p_next = NULL;
    taskENTER_CRITICAL();
    for (size_t i = 0U; i < sizeof(s_pir_slots) / sizeof(s_pir_slots[0U]); ++i) {
        if (&s_pir_slots[i] != p_pir_published && &s_pir_slots[i] != p_pir_borrowed) {
            p_next = &s_pir_slots[i];
            break;
        }
    }
    taskEXIT_CRITICAL();
    /* With one publisher and one borrower, a third slot is always free. */
    configASSERT(NULL != p_next);
    if (NULL == p_next) {
        return;
    }

    p_next->enabled                = p_config->pir_enabled;
    p_next->item_number            = p_config->pir_item_number;
    p_next->item.voice_text_size   = 0U;
    p_next->item.display_text_size = 0U;
    checkpoint_voice_item_t item   = {0};
    if (PLATFORM_ERR_OK == checkpoint_config_voice_item_get(p_config, p_next->item_number, &item)) {
        memcpy(p_next->item.voice_text, item.p_voice_text, item.voice_text_size);
        memcpy(p_next->item.display_text, item.p_display_text, item.display_text_size);
        p_next->item.voice_text_size   = item.voice_text_size;
        p_next->item.display_text_size = item.display_text_size;
        p_next->voice_repeat           = item.voice_repeat;
        p_next->display_cycles         = item.display_cycles;
    }

    taskENTER_CRITICAL();
    p_next->enable_epoch = p_pir_published->enable_epoch;
    p_next->enable_edge  = p_pir_published->enable_edge;
    if (0U == p_pir_published->enabled && 0U != p_next->enabled) {
        p_next->enable_epoch++;
        p_next->enable_edge = pf_pir_edge_count();
    }
    p_pir_published = p_next;
    taskEXIT_CRITICAL();
}

static platform_err_t checkpoint_pir_config_changed(const checkpoint_config_t *p_config,
                                                    platform_err_t             ret) {
    if (PLATFORM_ERR_OK == ret) {
        checkpoint_pir_publish(p_config);
    }
    return checkpoint_config_mark_changed(ret);
}

static void checkpoint_comm_device_id_changed(void *p_context, uint8_t device_id) {
    checkpoint_config_t *p_config = p_context;
    if (NULL != p_config) {
        p_config->device_id = device_id;
        (void)checkpoint_config_mark_changed(PLATFORM_ERR_OK);
    }
}

static void checkpoint_comm_config_poll(void) {
    checkpoint_config_t *p_config     = &s_checkpoint_config;
    uint8_t              volume_level = 0U;
    if ((0U != s_checkpoint_storage_ready) &&
        (PLATFORM_ERR_OK == board_poll_app_volume_get(&volume_level)) &&
        (p_config->volume_level != volume_level)) {
        p_config->volume_level = volume_level;
        (void)checkpoint_config_mark_changed(PLATFORM_ERR_OK);
    }
    if (0U == s_checkpoint_save_pending) {
        return;
    }
    const uint32_t now_ms = plat_tick_get_ms();
    if ((uint32_t)(now_ms - s_checkpoint_save_since_ms) < s_checkpoint_save_wait_ms) {
        return;
    }

    if (NULL == p_config_access || 0U == p_config_access->pf_lock(0U)) {
        return;
    }
    uint8_t                                saved = 0U;
    const storage_filesystem_service_ret_t ret   = checkpoint_config_storage_save(p_config, &saved);
    p_config_access->pf_unlock();
    if (STORAGE_FILESYSTEM_SERVICE_RET_BUSY == ret) {
        return; /* Keep the newest settings pending until the reader closes. */
    }
    const uint32_t done_ms = plat_tick_get_ms();
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        s_checkpoint_save_pending = 0U;
        if (0U == saved) {
            plat_log_w("Checkpoint save deferred: reboot to apply imported configuration");
            return;
        }
        plat_log_i("Checkpoint QSPI saved: id=%02X took=%lu ms stack_free=%lu words",
                   (unsigned int)p_config->device_id, (unsigned long)(done_ms - now_ms),
                   (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    } else {
        s_checkpoint_save_since_ms = done_ms;
        s_checkpoint_save_wait_ms  = CHECKPOINT_SAVE_RETRY_MS;
        plat_log_w("Checkpoint QSPI save failed: ret=%d, retry scheduled", (int)ret);
    }
}

static platform_err_t checkpoint_comm_voice_set(void          *p_context,
                                                uint8_t        item_number,
                                                const uint8_t *p_text,
                                                uint16_t       text_size) {
    return checkpoint_pir_config_changed(p_context,
                                         checkpoint_config_voice_set(p_context, item_number, p_text,
                                                                     text_size));
}

static platform_err_t checkpoint_comm_voice_repeat_set(void *p_context, uint8_t repeat_count) {
    return checkpoint_pir_config_changed(p_context,
                                         checkpoint_config_voice_repeat_set(p_context,
                                                                            repeat_count));
}

static platform_err_t checkpoint_comm_display_set(void          *p_context,
                                                  uint8_t        item_number,
                                                  const uint8_t *p_text,
                                                  uint16_t       text_size) {
    return checkpoint_pir_config_changed(p_context,
                                         checkpoint_config_display_set(p_context, item_number,
                                                                       p_text, text_size));
}

static platform_err_t checkpoint_comm_display_repeat_set(void *p_context, uint8_t repeat_count) {
    return checkpoint_pir_config_changed(p_context,
                                         checkpoint_config_display_repeat_set(p_context,
                                                                              repeat_count));
}

static platform_err_t checkpoint_play_voice_item(const checkpoint_voice_item_t *p_voice_item,
                                                 audio_playback_origin_t        origin) {
    if (NULL == p_voice_item || 0U == p_voice_item->voice_text_size) {
        return PLATFORM_ERR_PARAM;
    }
    const audio_playback_voice_request_t request = {
        .encoding       = BSP_VOICE_SYNTHESIS_ENCODING_GBK,
        .p_text         = p_voice_item->p_voice_text,
        .text_size      = p_voice_item->voice_text_size,
        .repeat_count   = p_voice_item->voice_repeat,
        .p_caption_gbk  = p_voice_item->p_display_text,
        .caption_size   = p_voice_item->display_text_size,
        .caption_cycles = p_voice_item->display_cycles,
        .origin         = origin,
    };
    return audio_playback_app_voice_request(&request);
}

static platform_err_t checkpoint_comm_play(void *p_context, uint8_t item_number) {
    checkpoint_voice_item_t item = {0};
    const platform_err_t    ret  = checkpoint_config_voice_item_get(p_context, item_number, &item);
    return (PLATFORM_ERR_OK == ret) ? checkpoint_play_voice_item(&item, AUDIO_PLAYBACK_ORIGIN_COMM)
                                    : ret;
}

static platform_err_t checkpoint_comm_stop(void *p_context) {
    (void)p_context;
    return audio_playback_app_stop();
}

static platform_err_t checkpoint_comm_pir_enable_set(void *p_context, uint8_t enabled) {
    checkpoint_config_t *p_config = p_context;
    if (NULL == p_config) {
        return PLATFORM_ERR_PARAM;
    }

    const uint8_t        was_enabled = p_config->pir_enabled;
    const platform_err_t ret         = checkpoint_config_pir_enable_set(p_config, enabled);
    return (was_enabled != enabled) ? checkpoint_pir_config_changed(p_config, ret) : ret;
}

static platform_err_t checkpoint_comm_pir_item_set(void *p_context, uint8_t item_number) {
    return checkpoint_pir_config_changed(p_context,
                                         checkpoint_config_pir_item_set(p_context, item_number));
}

static platform_err_t
checkpoint_comm_setting_get(void *p_context, uint8_t command, uint8_t *p_value) {
    const checkpoint_config_t *p_config = p_context;
    if ((NULL == p_config) || (NULL == p_value)) {
        return PLATFORM_ERR_PARAM;
    }
    switch (command) {
        case PROTO_CHECKPOINT_PIR_ENABLE:
            *p_value = p_config->pir_enabled;
            break;
        case PROTO_CHECKPOINT_PIR_ITEM:
            *p_value = p_config->pir_item_number;
            break;
        case PROTO_CHECKPOINT_VOICE_REPEAT:
            *p_value = p_config->voice_repeat;
            break;
        case PROTO_CHECKPOINT_DISPLAY_REPEAT:
            *p_value = p_config->display_repeat;
            break;
        case PROTO_CHECKPOINT_PLAY:
            *p_value = audio_playback_app_is_playing();
            break;
        case PROTO_CHECKPOINT_LED_MODE:
            *p_value = p_config->led_mode;
            break;
        case PROTO_CHECKPOINT_VOLUME:
            return board_poll_app_volume_get(p_value);
        case PROTO_CHECKPOINT_FEATURES:
            *p_value = p_config->features;
            break;
        default:
            return PLATFORM_ERR_PARAM;
    }
    return PLATFORM_ERR_OK;
}

static platform_err_t
checkpoint_comm_output_setting_set(void *p_context, uint8_t command, uint8_t value) {
    checkpoint_config_t *p_config = p_context;
    if (NULL == p_config) {
        return PLATFORM_ERR_PARAM;
    }
    platform_err_t ret = PLATFORM_ERR_OK;
    switch (command) {
        case PROTO_CHECKPOINT_LED_MODE:
            ret = checkpoint_config_led_mode_set(p_config, value);
            break;
        case PROTO_CHECKPOINT_VOLUME:
            ret = board_poll_app_volume_set(value);
            if (PLATFORM_ERR_OK == ret) {
                p_config->volume_level = value;
            }
            break;
        case PROTO_CHECKPOINT_FEATURES:
            ret = checkpoint_config_features_set(p_config, value);
            break;
        default:
            return PLATFORM_ERR_PARAM;
    }
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    audio_playback_app_outputs_set(p_config->features, p_config->led_mode);
    return checkpoint_config_mark_changed(PLATFORM_ERR_OK);
}

static void checkpoint_pir_handle_edge(const checkpoint_pir_snapshot_t *p_snapshot,
                                       uint32_t                         edge,
                                       uint32_t                         now_ms) {
    if (s_pir_enable_epoch != p_snapshot->enable_epoch) {
        s_pir_enable_epoch  = p_snapshot->enable_epoch;
        s_pir_edge_accepted = 0U;
        if (edge == p_snapshot->enable_edge) {
            return; /* Do not replay edges recorded before PIR was enabled. */
        }
    }
    if (0U == p_snapshot->enabled ||
        (0U != s_pir_edge_accepted &&
         (now_ms - s_pir_last_accepted_ms) < CHECKPOINT_PIR_MIN_INTERVAL_MS)) {
        return;
    }
    s_pir_last_accepted_ms = now_ms;
    s_pir_edge_accepted    = 1U;

    const checkpoint_voice_item_t item = {
        .p_voice_text      = p_snapshot->item.voice_text,
        .p_display_text    = p_snapshot->item.display_text,
        .voice_text_size   = p_snapshot->item.voice_text_size,
        .display_text_size = p_snapshot->item.display_text_size,
        .voice_repeat      = p_snapshot->voice_repeat,
        .display_cycles    = p_snapshot->display_cycles,
    };
    const platform_err_t ret = checkpoint_play_voice_item(&item, AUDIO_PLAYBACK_ORIGIN_PIR);
    if (PLATFORM_ERR_OK == ret) {
        plat_log_i("PIR falling edge, voice enqueued: item=%u stack_free=%lu words",
                   (unsigned int)p_snapshot->item_number,
                   (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    } else {
        plat_log_w("PIR falling edge, voice not enqueued: item=%u ret=%d",
                   (unsigned int)p_snapshot->item_number, (int)ret);
    }
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t checkpoint_runtime_init(const qspi_access_t *p_access) {
    p_config_access = p_access;
    checkpoint_config_defaults(&s_checkpoint_config, PROTO_CHECKPOINT_DEFAULT_ID);
    uint8_t formatted = 0U;
    storage_filesystem_service_ret_t
        ret = storage_filesystem_service_init(CHECKPOINT_FLASH_TIMEOUT_MS, &formatted);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        plat_log_w("Checkpoint QSPI mount failed: ret=%d, defaults active", (int)ret);
        return 0U;
    }
    s_checkpoint_storage_ready = 1U;
    ret                        = checkpoint_config_storage_load(&s_checkpoint_config);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        plat_log_i("Checkpoint QSPI loaded: id=%02X stack_free=%lu words",
                   (unsigned int)s_checkpoint_config.device_id,
                   (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    } else if (STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND == ret) {
        plat_log_i("Checkpoint QSPI no config: defaults active, formatted=%u stack_free=%lu words",
                   (unsigned int)formatted, (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    } else {
        plat_log_w("Checkpoint QSPI load failed: ret=%d, defaults active", (int)ret);
    }
    return 1U;
}

void checkpoint_runtime_apply_startup_settings(void) {
    board_poll_app_prepare(s_checkpoint_config.volume_level);
    audio_playback_app_outputs_set(s_checkpoint_config.features, s_checkpoint_config.led_mode);
}

/* Called by the media worker with the QSPI mutex held. */
uint8_t checkpoint_runtime_import(const uint8_t *p_data, uint32_t size) {
    const storage_filesystem_service_ret_t ret = checkpoint_config_storage_import(p_data, size);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        plat_log_w("CONFIG_IMPORT failed: ret=%d, previous configuration kept", (int)ret);
        return 0U;
    }
    plat_log_i("CONFIG_IMPORT saved: reboot to apply");
    return 1U;
}

platform_err_t checkpoint_runtime_pir_init(uint32_t (*pf_edge_count)(void)) {
    if (NULL == pf_edge_count) {
        return PLATFORM_ERR_PARAM;
    }
    pf_pir_edge_count = pf_edge_count;
    checkpoint_pir_publish(&s_checkpoint_config);
    s_pir_enable_epoch  = p_pir_published->enable_epoch;
    s_pir_edge_consumed = pf_pir_edge_count();
    return PLATFORM_ERR_OK;
}

void checkpoint_runtime_pir_poll(uint32_t now_ms) {
    if (NULL == pf_pir_edge_count || s_pir_edge_consumed == pf_pir_edge_count()) {
        return;
    }

    taskENTER_CRITICAL();
    const checkpoint_pir_snapshot_t *p_snapshot = p_pir_published;
    p_pir_borrowed                              = p_snapshot;
    s_pir_edge_consumed                         = pf_pir_edge_count();
    taskEXIT_CRITICAL();

    /* Playback copies the text before returning. Never replay a rejected request. */
    checkpoint_pir_handle_edge(p_snapshot, s_pir_edge_consumed, now_ms);

    taskENTER_CRITICAL();
    p_pir_borrowed = NULL;
    taskEXIT_CRITICAL();
}

platform_err_t checkpoint_runtime_comm_start(const comm_app_io_t *p_io) {
    const comm_protocol_actions_t comm_actions =
        {.p_context               = &s_checkpoint_config,
         .pf_voice_set            = checkpoint_comm_voice_set,
         .pf_voice_repeat_set     = checkpoint_comm_voice_repeat_set,
         .pf_display_set          = checkpoint_comm_display_set,
         .pf_display_repeat_set   = checkpoint_comm_display_repeat_set,
         .pf_play                 = checkpoint_comm_play,
         .pf_stop                 = checkpoint_comm_stop,
         .pf_pir_enable_set       = checkpoint_comm_pir_enable_set,
         .pf_pir_item_set         = checkpoint_comm_pir_item_set,
         .pf_setting_get          = checkpoint_comm_setting_get,
         .pf_output_setting_set   = checkpoint_comm_output_setting_set,
         .pf_device_id_changed    = checkpoint_comm_device_id_changed,
         .pf_modem_config_request = remote_modem_app_config_request};
    return comm_app_init(p_io, &comm_actions, s_checkpoint_config.device_id,
                         checkpoint_comm_config_poll);
}

/* end of file ----------------------------------------------------------------------------------*/
