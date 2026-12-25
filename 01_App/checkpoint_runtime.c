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
#include "semphr.h"
#include "checkpoint_runtime.h"
#include "audio_playback_app.h"
#include "audio_volume_app.h"
#include "checkpoint_persist_app.h"
#include "pir_trigger_service.h"
#include "storage_filesystem_service.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "proto_checkpoint.h"

/* define   -------------------------------------------------------------------------------------*/
#define CHECKPOINT_FLASH_TIMEOUT_MS         (100U)
#define CHECKPOINT_SAVE_QUIET_MS            (250U)
#define CHECKPOINT_VOLUME_SAVE_QUIET_MS     (2000U)

/* typedef --------------------------------------------------------------------------------------*/

typedef struct CHECKPOINT_PIR_SNAPSHOT_T {
    checkpoint_item_config_t item;
    pir_trigger_snapshot_t   trigger;
    uint8_t                  item_number;
    uint8_t                  voice_repeat;
    uint8_t                  display_cycles;
} checkpoint_pir_snapshot_t;

/* variables ------------------------------------------------------------------------------------*/
/* Shared by the serial entry points; media uses only the storage import API. */
static checkpoint_config_t s_checkpoint_config;
static StaticSemaphore_t   s_checkpoint_lock_storage;
static SemaphoreHandle_t   p_checkpoint_lock;
static uint8_t             s_checkpoint_id_pending;
static uint8_t             s_checkpoint_storage_ready;
static uint32_t            s_checkpoint_save_quiet_ms; /* Zero when no save is pending. */
static uint32_t            s_checkpoint_save_since_ms;
/* One slot can be published and one borrowed by board polling while COMM fills
 * the third. Only slot selection and publication need a critical section. */
static checkpoint_pir_snapshot_t        s_pir_slots[3U];
static const checkpoint_pir_snapshot_t *p_pir_published = &s_pir_slots[0U];
static const checkpoint_pir_snapshot_t *p_pir_borrowed;
static uint32_t (*pf_pir_edge_count)(void);
static uint32_t s_pir_edge_consumed;

/* private functions  --------------------------------------------------------------------------*/
_Static_assert(PROTO_CHECKPOINT_DISPLAY_TEXT_MAX_BYTES == CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES,
               "Protocol and configuration caption limits must match");
_Static_assert(AUDIO_PLAYBACK_APP_CAPTION_MAX_BYTES >= CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES,
               "Playback caption capacity is too small");
_Static_assert(PROTO_CHECKPOINT_VOLUME_MAX == CHECKPOINT_CONFIG_VOLUME_MAX,
               "Protocol and configuration volume limits must match");

static void checkpoint_config_schedule_save(uint32_t quiet_ms) {
    /* A pending save for other settings keeps its shorter delay. */
    if (0U != s_checkpoint_storage_ready &&
        (0U == s_checkpoint_save_quiet_ms || quiet_ms <= s_checkpoint_save_quiet_ms)) {
        s_checkpoint_save_quiet_ms = quiet_ms;
        s_checkpoint_save_since_ms = plat_tick_get_ms();
    }
}

static platform_err_t checkpoint_config_mark_changed(platform_err_t ret) {
    if (PLATFORM_ERR_OK == ret) {
        checkpoint_config_schedule_save(CHECKPOINT_SAVE_QUIET_MS);
    }
    return ret;
}

static void checkpoint_volume_changed(checkpoint_config_t *p_config, uint8_t level) {
    if (p_config->volume_level != level) {
        p_config->volume_level = level;
        checkpoint_config_schedule_save(CHECKPOINT_VOLUME_SAVE_QUIET_MS);
    }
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

    p_next->trigger.enabled        = p_config->pir_enabled;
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
    p_next->trigger.enable_epoch = p_pir_published->trigger.enable_epoch;
    p_next->trigger.enable_edge  = p_pir_published->trigger.enable_edge;
    if (0U == p_pir_published->trigger.enabled && 0U != p_next->trigger.enabled) {
        p_next->trigger.enable_epoch++;
        p_next->trigger.enable_edge = pf_pir_edge_count();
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

static void checkpoint_config_poll(void) {
    if (0U == s_checkpoint_storage_ready || NULL == p_checkpoint_lock) {
        return;
    }
    uint8_t volume_level = 0U;
    const platform_err_t volume_ret = audio_volume_app_get(&volume_level);
    if (pdTRUE != xSemaphoreTake(p_checkpoint_lock, 0U)) {
        return;
    }
    if (PLATFORM_ERR_OK == volume_ret) {
        checkpoint_volume_changed(&s_checkpoint_config, volume_level);
    }
    const uint32_t now_ms = plat_tick_get_ms();
    if (0U != s_checkpoint_save_quiet_ms &&
        (uint32_t)(now_ms - s_checkpoint_save_since_ms) >= s_checkpoint_save_quiet_ms &&
        0U != checkpoint_persist_app_submit(&s_checkpoint_config)) {
        s_checkpoint_save_quiet_ms = 0U;
    }
    (void)xSemaphoreGive(p_checkpoint_lock);
}

static platform_err_t checkpoint_action_voice_set(void          *p_context,
                                                uint8_t        item_number,
                                                const uint8_t *p_text,
                                                uint16_t       text_size) {
    return checkpoint_pir_config_changed(p_context,
                                         checkpoint_config_voice_set(p_context, item_number, p_text,
                                                                     text_size));
}

static platform_err_t checkpoint_action_voice_repeat_set(void *p_context, uint8_t repeat_count) {
    return checkpoint_pir_config_changed(p_context,
                                         checkpoint_config_voice_repeat_set(p_context,
                                                                            repeat_count));
}

static platform_err_t checkpoint_action_display_set(void          *p_context,
                                                  uint8_t        item_number,
                                                  const uint8_t *p_text,
                                                  uint16_t       text_size) {
    return checkpoint_pir_config_changed(p_context,
                                         checkpoint_config_display_set(p_context, item_number,
                                                                       p_text, text_size));
}

static platform_err_t checkpoint_action_display_repeat_set(void *p_context, uint8_t repeat_count) {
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

static platform_err_t checkpoint_play_item(const checkpoint_config_t *p_config,
                                           uint8_t                    item_number,
                                           audio_playback_origin_t    origin) {
    checkpoint_voice_item_t item = {0};
    const platform_err_t    ret  = checkpoint_config_voice_item_get(p_config, item_number, &item);
    return (PLATFORM_ERR_OK == ret) ? checkpoint_play_voice_item(&item, origin) : ret;
}

static platform_err_t checkpoint_action_play(void *p_context, uint8_t item_number) {
    return checkpoint_play_item(p_context, item_number, AUDIO_PLAYBACK_ORIGIN_COMM);
}

static platform_err_t checkpoint_action_stop(void *p_context) {
    (void)p_context;
    return audio_playback_app_stop();
}

static platform_err_t checkpoint_action_pir_enable_set(void *p_context, uint8_t enabled) {
    checkpoint_config_t *p_config = p_context;
    if (NULL == p_config) {
        return PLATFORM_ERR_PARAM;
    }

    const uint8_t        was_enabled = p_config->pir_enabled;
    const platform_err_t ret         = checkpoint_config_pir_enable_set(p_config, enabled);
    return (was_enabled != enabled) ? checkpoint_pir_config_changed(p_config, ret) : ret;
}

static platform_err_t checkpoint_action_pir_item_set(void *p_context, uint8_t item_number) {
    return checkpoint_pir_config_changed(p_context,
                                         checkpoint_config_pir_item_set(p_context, item_number));
}

static platform_err_t
checkpoint_action_setting_get(void *p_context, uint8_t command, uint8_t *p_value) {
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
            return audio_volume_app_get(p_value);
        case PROTO_CHECKPOINT_FEATURES:
            *p_value = p_config->features;
            break;
        default:
            return PLATFORM_ERR_PARAM;
    }
    return PLATFORM_ERR_OK;
}

static platform_err_t
checkpoint_action_output_setting_set(void *p_context, uint8_t command, uint8_t value) {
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
            /* The periodic snapshot captures the applied level, including panel changes. */
            return audio_volume_app_set(value);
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

static void checkpoint_pir_play(const checkpoint_pir_snapshot_t *p_snapshot) {
    if (NULL == p_snapshot) {
        return;
    }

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
platform_err_t checkpoint_runtime_play_rtc_item(uint32_t id) {
    if (0U == id || id > CHECKPOINT_CONFIG_ITEM_COUNT) {
        return PLATFORM_ERR_PARAM;
    }
    if (NULL == p_checkpoint_lock) {
        return PLATFORM_ERR_HW;
    }
    if (pdTRUE != xSemaphoreTake(p_checkpoint_lock, 0U)) {
        return PLATFORM_ERR_BUSY;
    }
    const platform_err_t ret = checkpoint_play_item(&s_checkpoint_config, (uint8_t)id,
                                                    AUDIO_PLAYBACK_ORIGIN_RTC);
    (void)xSemaphoreGive(p_checkpoint_lock);
    return ret;
}

uint8_t checkpoint_runtime_init(uint8_t eeprom_ready) {
    p_checkpoint_lock = xSemaphoreCreateMutexStatic(&s_checkpoint_lock_storage);
    checkpoint_config_defaults(&s_checkpoint_config, PROTO_CHECKPOINT_DEFAULT_ID);
    uint8_t formatted = 0U;
    const storage_filesystem_service_ret_t ret =
        storage_filesystem_service_init(CHECKPOINT_FLASH_TIMEOUT_MS, &formatted);
    const uint8_t qspi_mounted = STORAGE_FILESYSTEM_SERVICE_RET_OK == ret;
    if (0U == qspi_mounted) {
        plat_log_w("QSPI filesystem mount failed: ret=%d", (int)ret);
    }
    s_checkpoint_storage_ready = checkpoint_persist_app_start(&s_checkpoint_config, eeprom_ready);
    return qspi_mounted;
}

void checkpoint_runtime_apply_startup_settings(void) {
    audio_volume_app_prepare(s_checkpoint_config.volume_level);
    audio_playback_app_outputs_set(s_checkpoint_config.features, s_checkpoint_config.led_mode);
}

platform_err_t checkpoint_runtime_pir_init(uint32_t (*pf_edge_count)(void)) {
    if (NULL == pf_edge_count) {
        return PLATFORM_ERR_PARAM;
    }
    pf_pir_edge_count = pf_edge_count;
    checkpoint_pir_publish(&s_checkpoint_config);
    pir_trigger_service_init(p_pir_published->trigger.enable_epoch);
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

    /* Consume busy edges without extending the PIR trigger interval. */
    if (AUDIO_PLAYBACK_IDLE == audio_playback_app_status_get().state &&
        pir_trigger_service_accept_edge(&p_snapshot->trigger, s_pir_edge_consumed, now_ms)) {
        /* Playback copies the text before returning. Never replay a rejected request. */
        checkpoint_pir_play(p_snapshot);
    }

    taskENTER_CRITICAL();
    p_pir_borrowed = NULL;
    taskEXIT_CRITICAL();
}

uint8_t checkpoint_runtime_device_id(void) {
    taskENTER_CRITICAL();
    const uint8_t id = s_checkpoint_config.device_id;
    taskEXIT_CRITICAL();
    return id;
}

void checkpoint_runtime_request(const proto_checkpoint_request_t *p_request,
                                uint8_t                           checksum_ok,
                                comm_checkpoint_send_fn_t         pf_send,
                                void                             *p_send_context) {
    static const comm_checkpoint_actions_t s_actions =
        {.p_context             = &s_checkpoint_config,
         .pf_voice_set          = checkpoint_action_voice_set,
         .pf_voice_repeat_set   = checkpoint_action_voice_repeat_set,
         .pf_display_set        = checkpoint_action_display_set,
         .pf_display_repeat_set = checkpoint_action_display_repeat_set,
         .pf_play               = checkpoint_action_play,
         .pf_stop               = checkpoint_action_stop,
         .pf_pir_enable_set     = checkpoint_action_pir_enable_set,
         .pf_pir_item_set       = checkpoint_action_pir_item_set,
         .pf_setting_get        = checkpoint_action_setting_get,
         .pf_output_setting_set = checkpoint_action_output_setting_set};
    if (NULL == p_request || NULL == pf_send || NULL == p_checkpoint_lock) {
        return;
    }

    const uint8_t valid = (0U != checksum_ok && 0U != proto_checkpoint_payload_valid(p_request));
    const uint8_t discovery  = PROTO_CHECKPOINT_DISCOVERY_ID == p_request->id;
    const uint8_t id_command = PROTO_CHECKPOINT_DEVICE_ID == p_request->command;
    if (0U != discovery &&
        (0U == valid || 0U == id_command || PROTO_CHECKPOINT_QUERY != p_request->p_payload[0U])) {
        return;
    }

    /* The mutex covers RAM and nonblocking submission only. Never hold it over TX or I2C. */
    (void)xSemaphoreTake(p_checkpoint_lock, portMAX_DELAY);
    const uint8_t old_id = s_checkpoint_config.device_id;
    if (0U == discovery && old_id != p_request->id) {
        (void)xSemaphoreGive(p_checkpoint_lock);
        return;
    }
    uint8_t       status         = PROTO_CHECKPOINT_ACK_FAILED;
    uint8_t       update_id      = 0U;
    uint8_t       new_id         = old_id;
    const uint8_t volume_command = (0U != valid && PROTO_CHECKPOINT_VOLUME == p_request->command);
    if (0U != valid && 0U != id_command) {
        new_id = p_request->p_payload[0U];
        if (0U != discovery) {
            status = old_id;
        } else if (0U == s_checkpoint_id_pending &&
                   0U != checkpoint_config_device_id_valid(new_id)) {
            status                  = PROTO_CHECKPOINT_ACK_OK;
            update_id               = (old_id != new_id);
            s_checkpoint_id_pending = update_id;
        }
    } else if (0U != valid && 0U == volume_command) {
        status = comm_protocol_service_checkpoint_status(&s_actions, p_request);
    }
    (void)xSemaphoreGive(p_checkpoint_lock);

    if (0U != volume_command) {
        status = comm_protocol_service_checkpoint_status(&s_actions, p_request);
    }
    uint8_t              reply[PROTO_CHECKPOINT_REPLY_SIZE];
    const size_t         size = proto_checkpoint_encode_reply(reply, sizeof(reply), p_request->id,
                                                              p_request->command, status);
    const platform_err_t tx   = (0U != size) ? pf_send(p_send_context, reply, (uint16_t)size)
                                             : PLATFORM_ERR_PARAM;
    if (0U != update_id) {
        (void)xSemaphoreTake(p_checkpoint_lock, portMAX_DELAY);
        if (PLATFORM_ERR_OK == tx) {
            taskENTER_CRITICAL();
            s_checkpoint_config.device_id = new_id;
            taskEXIT_CRITICAL();
            checkpoint_config_schedule_save(CHECKPOINT_SAVE_QUIET_MS);
        }
        s_checkpoint_id_pending = 0U;
        (void)xSemaphoreGive(p_checkpoint_lock);
        if (PLATFORM_ERR_OK == tx) {
            plat_log_i("CHECKPOINT id_changed old=%02X new=%02X", (unsigned int)old_id,
                       (unsigned int)new_id);
        }
    }
    if (PLATFORM_ERR_OK != tx) {
        plat_log_w("CHECKPOINT reply_failed cmd=%02X ret=%d", (unsigned int)p_request->command,
                   (int)tx);
    }
}

platform_err_t checkpoint_runtime_comm_start(const comm_app_io_t *p_io) {
    if (NULL == p_checkpoint_lock) {
        return PLATFORM_ERR_HW;
    }
    const comm_protocol_actions_t actions = {
        .pf_checkpoint    = checkpoint_runtime_request,
        .pf_checkpoint_id = checkpoint_runtime_device_id,
    };
    return comm_app_init(p_io, &actions, checkpoint_config_poll);
}

/* end of file ----------------------------------------------------------------------------------*/
