/**
 ******************************************************************************
 *@file               :   audio_playback_app.c
 *@brief              :   Connect the audio services to FreeRTOS tasks.
 *@version            :   V1.0
 ******************************************************************************
 */

#include <stdbool.h>
#include <stddef.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "ff.h"
#include "audio_playback_app.h"
#include "audio_catalog_service.h"
#include "audio_import_app.h"
#include "audio_pcm_block.h"
#include "audio_player_service.h"
#include "checkpoint_config.h"
#include "mp3_decoder_service.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "voice_presentation_app.h"
#include "hub_display_app.h"
#include "sd_card_presence_app.h"
#include "sd_disk_state.h"
#include "storage_filesystem_service.h"

#define AUDIO_APP_PCM_BLOCK_COUNT             (4U)
#define AUDIO_APP_START_PREBUFFER_BLOCKS      (AUDIO_APP_PCM_BLOCK_COUNT)
#define AUDIO_APP_QSPI_ERASE_MIN_READY_MS      (45U) /* Trial: 18 ms measured plus refill margin. */
#define AUDIO_APP_PLAYER_COMMAND_COUNT        (4U)
#define AUDIO_APP_LOCAL_VOICE_SLOT_COUNT      (2U)
#define AUDIO_APP_COMM_VOICE_SLOT             (AUDIO_APP_LOCAL_VOICE_SLOT_COUNT)
#define AUDIO_APP_VOICE_SLOT_COUNT            (AUDIO_APP_COMM_VOICE_SLOT + 1U)
#define AUDIO_APP_DECODE_COMMAND_COUNT        (1U)
#define AUDIO_APP_PLAYER_STACK_WORDS          (512U)
#define AUDIO_APP_DECODER_STACK_WORDS         (6144U)
#define AUDIO_APP_PLAYER_PRIORITY             (6U)
#define AUDIO_APP_DECODER_PRIORITY            (5U)
#define AUDIO_APP_DECODER_WAIT_MS             (20U)
#define AUDIO_APP_STORAGE_LOCK_MS             (100U)
#define AUDIO_APP_STORAGE_OPEN_LOCK_MS        (500U)
#define AUDIO_APP_CS4344_WARMUP_MS            (500U)
#define AUDIO_APP_CS4344_WARMUP_RATE_HZ       (44100U)
#define AUDIO_APP_CS4344_WARMUP_SESSION_ID    (UINT32_MAX)
#define AUDIO_APP_VOICE_SYNTHESIS_POLL_MS         (10U)
/* The chip manual allows simple UART commands 650 ms after power-on. */
#define AUDIO_APP_VOICE_STARTUP_PROBE_MS       (650U)
#define AUDIO_APP_VOICE_READY_PROBE_INTERVAL_MS (100U)
#define AUDIO_APP_VOICE_READY_PROBE_SEND_MS      (20U)
#define AUDIO_APP_VOICE_READY_REPLY_WINDOW_MS   (500U)
#define AUDIO_APP_VOICE_HANDOFF_GAP_MS           (35U) /* TTS commands need >30 ms between frames. */
#define AUDIO_APP_VOICE_SYNTHESIS_SEND_TIMEOUT_MS (100U)

#define AUDIO_APP_PLAYER_NOTIFY_COMMAND       (1UL << 0)
#define AUDIO_APP_PLAYER_NOTIFY_PCM_READY     (1UL << 1)
#define AUDIO_APP_PLAYER_NOTIFY_DECODE_EOF    (1UL << 2)
#define AUDIO_APP_PLAYER_NOTIFY_DECODE_ERROR  (1UL << 3)
#define AUDIO_APP_PLAYER_NOTIFY_DMA_HALF      (1UL << 4)
#define AUDIO_APP_PLAYER_NOTIFY_DMA_FULL      (1UL << 5)
#define AUDIO_APP_PLAYER_NOTIFY_DMA_ERROR     (1UL << 6)
#define AUDIO_APP_PLAYER_NOTIFY_DECODE_DONE   (1UL << 7)
#define AUDIO_APP_PLAYER_NOTIFY_MEDIA       (1UL << 8)

typedef enum AUDIO_APP_PLAYER_COMMAND_TYPE_T
{
    AUDIO_APP_PLAYER_COMMAND_PLAY_MP3 = 0U,
    AUDIO_APP_PLAYER_COMMAND_PLAY_VOICE_SYNTHESIS,
    AUDIO_APP_PLAYER_COMMAND_STOP,
    AUDIO_APP_PLAYER_COMMAND_EMERGENCY,
    AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_LOOP,
    AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_SEQUENCE,
} audio_app_player_command_type_t;

typedef enum AUDIO_APP_MEDIA_OWNER_T {
    AUDIO_APP_MEDIA_NONE = 0U,
    AUDIO_APP_MEDIA_LOCAL,
    AUDIO_APP_MEDIA_REMOTE,
    AUDIO_APP_MEDIA_QSPI_EDIT,
} audio_app_media_owner_t;

typedef struct AUDIO_APP_PLAYER_COMMAND_T
{
    audio_app_player_command_type_t type;
    audio_data_source_t             source;
    bsp_voice_synthesis_encoding_t  voice_encoding;
    uint16_t                        voice_text_size;
    uint16_t                        caption_size;
    uint8_t                         caption_cycles;
    uint8_t                         voice_only;
    uint8_t                         voice_repeat_count;
    uint8_t                         emergency_active;
    uint32_t                        sd_generation;
    uint32_t                        track_id;
    audio_playback_origin_t         origin;
    uint8_t                         voice_slot;
} audio_app_player_command_t;

typedef struct AUDIO_APP_VOICE_SLOT_T {
    uint8_t                         text[AUDIO_PLAYBACK_APP_VOICE_TEXT_MAX_BYTES];
    uint8_t                         caption[AUDIO_PLAYBACK_APP_CAPTION_MAX_BYTES];
    audio_playback_voice_complete_t pf_complete;
    uint8_t                         reserved;
} audio_app_voice_slot_t;

typedef struct AUDIO_APP_VOICE_PROBE_T {
    uint32_t started_ms;
    uint32_t last_probe_ms;
    uint8_t  probe_sent;
} audio_app_voice_probe_t;

typedef struct AUDIO_APP_DECODE_COMMAND_T
{
    audio_data_source_t source;
    uint32_t            session_id;
    uint32_t            sd_generation;
    uint32_t            track_id;
} audio_app_decode_command_t;

typedef struct AUDIO_APP_PLAYER_RUNTIME_T {
    uint32_t                   session_id;
    uint32_t                   loop_track_id;
    uint32_t                   active_track_id;
    size_t                     sequence_index;
    uint8_t                    decoder_eof;
    uint8_t                    mp3_next_pending;
    uint8_t                    sd_active;
    uint32_t                   sd_generation;
    uint8_t                    active_voice_only;
    audio_app_player_command_t replacement;
    uint8_t                    replacement_pending;
    uint8_t                    emergency_active;
    audio_app_voice_probe_t    comm_probe;
    uint8_t                    comm_probe_active;
    uint8_t                    comm_probe_handoff;
} audio_app_player_runtime_t;

typedef struct AUDIO_APP_FATFS_SOURCE_T
{
    FATFS        filesystem;
    FIL          file;
    const TCHAR *p_path;
    uint8_t      is_mounted;
    uint8_t      is_open;
    uint32_t     sd_generation;
} audio_app_fatfs_source_t;

static const TCHAR audio_app_default_mp3_path[] =
{
    (TCHAR)'0', (TCHAR)':', (TCHAR)'/',
    (TCHAR)0x597DU, (TCHAR)0x597DU,
    (TCHAR)0x5B66U, (TCHAR)0x4E60U,
    (TCHAR)'.', (TCHAR)'m', (TCHAR)'p', (TCHAR)'3', (TCHAR)0
};

static audio_app_fatfs_source_t audio_app_default_fatfs_source =
{
    .p_path = audio_app_default_mp3_path
};

static audio_pcm_block_t       audio_app_pcm_blocks[AUDIO_APP_PCM_BLOCK_COUNT];
static audio_pcm_block_t       audio_app_startup_silence_block;
static audio_player_service_t  audio_app_player_service;
static mp3_decoder_service_t   audio_app_decoder_service;
static volatile mp3_decoder_service_status_t audio_app_decoder_last_status;
/* Player retains reservation until decoder acknowledges file cleanup. */
static uint8_t  audio_app_decoder_inflight;
static uint8_t  s_qspi_decoder_inflight;
static uint32_t s_ready_pcm_ms;
static uint8_t  s_ready_pcm_refilled;
static uint8_t  audio_app_decoder_cancelled;
static uint32_t audio_app_decoder_finished_session;

static QueueHandle_t audio_app_free_queue;
static QueueHandle_t audio_app_ready_queue;
static QueueHandle_t audio_app_player_command_queue;
static QueueHandle_t audio_app_decode_command_queue;
/* Dedicated to voice TX so waiting never consumes the player's other notifications. */
static StaticSemaphore_t s_audio_app_voice_tx_control;
static SemaphoreHandle_t p_audio_app_voice_tx_done;
static uint8_t s_output_features = CHECKPOINT_CONFIG_FEATURE_DEFAULT;
static uint8_t s_output_led_mode = CHECKPOINT_CONFIG_LED_MODE_DEFAULT;
static uint8_t s_active_features;
static uint8_t s_active_led_mode;
static audio_playback_origin_t s_active_origin;
static audio_app_media_owner_t s_media_owner;
static uint8_t           s_media_stop_pending;
static audio_playback_status_t s_playback_status = {.state = AUDIO_PLAYBACK_UNAVAILABLE};
static TaskHandle_t            audio_app_player_task_handle;
static TaskHandle_t            audio_app_decoder_task_handle;
static volatile uint8_t        audio_app_ignore_output_events;
/* Ordinary requests keep their two slots. The last slot belongs to the player
 * and holds COMM text only after the player commits to starting that request. */
static audio_app_voice_slot_t  s_voice_slots[AUDIO_APP_VOICE_SLOT_COUNT];
static audio_app_voice_slot_t *p_active_voice;
/* One replaceable COMM request, plus storage for its text. The mutex protects
 * publication and claiming; no audio or display I/O runs with it held. */
static StaticSemaphore_t          s_comm_request_mutex;
static SemaphoreHandle_t          p_comm_request_mutex;
static audio_app_player_command_t s_comm_request;
static audio_app_voice_slot_t     s_comm_request_voice;
static uint32_t                   s_comm_request_revision;
static uint8_t                    s_comm_request_pending;
static const uint8_t           s_origin_priority[AUDIO_PLAYBACK_ORIGIN_NUM] = {
    [AUDIO_PLAYBACK_ORIGIN_COMM] = 3U,
    [AUDIO_PLAYBACK_ORIGIN_PIR]  = 2U,
    [AUDIO_PLAYBACK_ORIGIN_RTC]  = 1U,
};

static StaticQueue_t audio_app_free_queue_control;
static StaticQueue_t audio_app_ready_queue_control;
static StaticQueue_t audio_app_player_command_queue_control;
static StaticQueue_t audio_app_decode_command_queue_control;
static uint8_t audio_app_free_queue_storage[
    AUDIO_APP_PCM_BLOCK_COUNT * sizeof(audio_pcm_block_t *)];
static uint8_t audio_app_ready_queue_storage[
    AUDIO_APP_PCM_BLOCK_COUNT * sizeof(audio_pcm_block_t *)];
static uint8_t audio_app_player_command_queue_storage[
    AUDIO_APP_PLAYER_COMMAND_COUNT * sizeof(audio_app_player_command_t)];
static uint8_t audio_app_decode_command_queue_storage[
    AUDIO_APP_DECODE_COMMAND_COUNT * sizeof(audio_app_decode_command_t)];

static StaticTask_t audio_app_player_task_control;
static StaticTask_t audio_app_decoder_task_control;
static StackType_t  audio_app_player_stack[AUDIO_APP_PLAYER_STACK_WORDS];
static StackType_t  audio_app_decoder_stack[AUDIO_APP_DECODER_STACK_WORDS];

static audio_data_status_t audio_app_fatfs_open(void *p_context);
static audio_data_status_t audio_app_fatfs_read(void     *p_context,
                                                uint8_t  *p_buffer,
                                                uint32_t  buffer_size,
                                                uint32_t *p_read_size);
static audio_data_status_t audio_app_fatfs_seek(void    *p_context,
                                                uint32_t offset);
static void audio_app_fatfs_close(void *p_context);
static void audio_app_output_callback(bsp_audio_output_event_t event);
static platform_err_t audio_app_cs4344_warmup(void);
static void audio_app_player_task(void *p_parameter);
static void audio_app_decoder_task(void *p_parameter);
static void audio_app_voice_request_finish(platform_err_t result);
static void audio_app_player_commands_process(
    audio_app_player_runtime_t *p_runtime);
static void audio_app_voice_synthesis_process(const audio_app_player_runtime_t *p_runtime);
static void audio_app_voice_presentation_finish(void);
static void audio_app_voice_presentation_abort(void);
static void audio_app_mp3_events_process(
    uint32_t                    notify_bits,
    audio_app_player_runtime_t *p_runtime);

static const audio_data_source_ops_t audio_app_fatfs_source_ops =
{
    audio_app_fatfs_open,
    audio_app_fatfs_read,
    audio_app_fatfs_seek,
    audio_app_fatfs_close
};

static const audio_data_source_t audio_app_default_source =
{
    &audio_app_fatfs_source_ops,
    &audio_app_default_fatfs_source
};

static const qspi_access_t *p_audio_app_storage_access;
/* Player task owns the snapshot. Only track IDs are retained between songs. */
static audio_catalog_t s_stored_catalog;

static audio_data_status_t audio_app_storage_open(void *p_context) {
    const uint32_t *p_id = p_context;
    if (NULL == p_id || 0U == *p_id) {
        return AUDIO_DATA_STATUS_PARAM;
    }

    char      path[AUDIO_LIBRARY_TRACK_PATH_CAPACITY] = {0};
    const int length = snprintf(path, sizeof(path), AUDIO_LIBRARY_TRACK_PATH_FORMAT,
                                (unsigned long)*p_id);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        return AUDIO_DATA_STATUS_PARAM;
    }
    /* A save may already hold the lock before the reader opens. Allow a longer
     * wait here, before decoding and output start. */
    if (0U == p_audio_app_storage_access->pf_lock(AUDIO_APP_STORAGE_OPEN_LOCK_MS)) {
        plat_log_w("Audio QSPI open lock timeout: id=%lu", (unsigned long)*p_id);
        return AUDIO_DATA_STATUS_IO;
    }

    const storage_filesystem_service_ret_t ret = storage_filesystem_service_reader_open(path);
    p_audio_app_storage_access->pf_unlock();
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        plat_log_w("Audio QSPI open failed: id=%lu ret=%u", (unsigned long)*p_id,
                   (unsigned int)ret);
        return AUDIO_DATA_STATUS_IO;
    }
    plat_log_i("Audio QSPI opened: id=%lu", (unsigned long)*p_id);
    return AUDIO_DATA_STATUS_OK;
}

static audio_data_status_t audio_app_storage_read(void     *p_context,
                                                  uint8_t  *p_buffer,
                                                  uint32_t  capacity,
                                                  uint32_t *p_read_size) {
    if (NULL == p_context || NULL == p_buffer || 0U == capacity || NULL == p_read_size) {
        return AUDIO_DATA_STATUS_PARAM;
    }
    *p_read_size = 0U;
    if (0U == p_audio_app_storage_access->pf_lock(AUDIO_APP_STORAGE_LOCK_MS)) {
        plat_log_w("Audio QSPI read lock timeout");
        return AUDIO_DATA_STATUS_IO;
    }

    const storage_filesystem_service_ret_t
        ret = storage_filesystem_service_reader_read(p_buffer, capacity, p_read_size);
    p_audio_app_storage_access->pf_unlock();
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        plat_log_w("Audio QSPI read failed: ret=%u", (unsigned int)ret);
        return AUDIO_DATA_STATUS_IO;
    }
    return (0U == *p_read_size) ? AUDIO_DATA_STATUS_EOF : AUDIO_DATA_STATUS_OK;
}

static audio_data_status_t audio_app_storage_seek(void *p_context, uint32_t offset) {
    if (NULL == p_context) {
        return AUDIO_DATA_STATUS_PARAM;
    }
    if (0U == p_audio_app_storage_access->pf_lock(AUDIO_APP_STORAGE_LOCK_MS)) {
        return AUDIO_DATA_STATUS_IO;
    }
    const storage_filesystem_service_ret_t ret = storage_filesystem_service_reader_seek(offset);
    p_audio_app_storage_access->pf_unlock();
    if (STORAGE_FILESYSTEM_SERVICE_RET_PARAM == ret) {
        return AUDIO_DATA_STATUS_PARAM;
    }
    return (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) ? AUDIO_DATA_STATUS_OK : AUDIO_DATA_STATUS_IO;
}

static void audio_app_storage_close(void *p_context) {
    if (NULL == p_context) {
        return;
    }
    /* Finish teardown before releasing the decoder session. The lock owner performs
     * bounded storage operations and cannot wait for the decoder while holding it. */
    if (0U == p_audio_app_storage_access->pf_lock(QSPI_ACCESS_WAIT_FOREVER)) {
        plat_log_e("Audio QSPI close lock unavailable");
        return;
    }
    const storage_filesystem_service_ret_t ret = storage_filesystem_service_reader_close();
    p_audio_app_storage_access->pf_unlock();
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        plat_log_w("Audio QSPI close failed: ret=%u", (unsigned int)ret);
    }
}

static const audio_data_source_ops_t s_audio_app_storage_ops = {
    .open  = audio_app_storage_open,
    .read  = audio_app_storage_read,
    .seek  = audio_app_storage_seek,
    .close = audio_app_storage_close,
};

static void audio_app_voice_slot_release(audio_app_voice_slot_t *p_slot) {
    taskENTER_CRITICAL();
    p_slot->reserved = 0U;
    taskEXIT_CRITICAL();
}

static void audio_app_voice_slot_finish(audio_app_voice_slot_t *p_slot, platform_err_t result) {
    const audio_playback_voice_complete_t pf_complete = p_slot->pf_complete;
    audio_app_voice_slot_release(p_slot);
    if (NULL != pf_complete) {
        pf_complete(result);
    }
}

static void audio_app_voice_request_finish(platform_err_t result) {
    audio_app_voice_slot_t *p_slot = p_active_voice;
    if (NULL != p_slot) {
        p_active_voice = NULL;
        audio_app_voice_slot_finish(p_slot, result);
    }
}

static uint8_t audio_app_comm_request_peek(audio_app_player_command_type_t *p_type,
                                           uint32_t                        *p_revision) {
    (void)xSemaphoreTake(p_comm_request_mutex, portMAX_DELAY);
    const uint8_t pending = s_comm_request_pending;
    if (0U != pending) {
        if (NULL != p_type) {
            *p_type = s_comm_request.type;
        }
        if (NULL != p_revision) {
            *p_revision = s_comm_request_revision;
        }
    }
    (void)xSemaphoreGive(p_comm_request_mutex);
    return pending;
}

/* Claim only the request we checked. A newer play or an earlier queued stop wins. */
static uint8_t audio_app_comm_request_take(uint32_t                    revision,
                                           audio_app_player_command_t *p_command) {
    (void)xSemaphoreTake(p_comm_request_mutex, portMAX_DELAY);
    const uint8_t take = (0U != s_comm_request_pending && revision == s_comm_request_revision &&
                          0U == uxQueueMessagesWaiting(audio_app_player_command_queue));
    if (0U != take) {
        if (NULL != p_command) {
            *p_command = s_comm_request;
            if (AUDIO_APP_PLAYER_COMMAND_PLAY_VOICE_SYNTHESIS == p_command->type) {
                audio_app_voice_slot_t *p_slot = &s_voice_slots[AUDIO_APP_COMM_VOICE_SLOT];
                memcpy(p_slot->text, s_comm_request_voice.text, p_command->voice_text_size);
                memcpy(p_slot->caption, s_comm_request_voice.caption, p_command->caption_size);
            }
        }
        s_comm_request_pending = 0U;
    }
    (void)xSemaphoreGive(p_comm_request_mutex);
    return take;
}

static uint8_t audio_app_qspi_edit_active(void) {
    taskENTER_CRITICAL();
    const uint8_t active = (AUDIO_APP_MEDIA_QSPI_EDIT == s_media_owner);
    taskEXIT_CRITICAL();
    return active;
}

static platform_err_t audio_app_comm_request_submit(const audio_app_player_command_t     *p_command,
                                                    const audio_playback_voice_request_t *p_voice) {
    if (NULL == p_comm_request_mutex || NULL == audio_app_player_task_handle) {
        return PLATFORM_ERR_HW;
    }
    (void)xSemaphoreTake(p_comm_request_mutex, portMAX_DELAY);
    taskENTER_CRITICAL();
    const uint8_t allowed = (AUDIO_APP_MEDIA_LOCAL != s_media_owner) &&
                            (AUDIO_APP_MEDIA_QSPI_EDIT != s_media_owner || NULL != p_voice);
    taskEXIT_CRITICAL();
    if (0U == allowed) {
        (void)xSemaphoreGive(p_comm_request_mutex);
        return PLATFORM_ERR_BUSY;
    }
    s_comm_request = *p_command;
    if (NULL != p_voice) {
        memcpy(s_comm_request_voice.text, p_voice->p_text, p_voice->text_size);
        if (0U != p_voice->caption_size) {
            memcpy(s_comm_request_voice.caption, p_voice->p_caption_gbk, p_voice->caption_size);
        }
    }
    ++s_comm_request_revision;
    s_comm_request_pending = 1U;
    (void)xSemaphoreGive(p_comm_request_mutex);
    (void)xTaskNotify(audio_app_player_task_handle, AUDIO_APP_PLAYER_NOTIFY_COMMAND, eSetBits);
    return PLATFORM_ERR_OK;
}

/* Gate the built-in SD source only; a debounced snapshot is not a hotplug lock. */
static platform_err_t audio_app_sd_start_check(const char *p_stage)
{
    uint8_t present;
    platform_err_t result = sd_card_presence_app_get(&present);

    if(PLATFORM_ERR_OK != result)
    {
        plat_log_w("Audio SD %s rejected: card state unconfirmed, ret=%d",
                   p_stage, (int)result);
        return result;
    }
    if(0U == present)
    {
        plat_log_w("Audio SD %s rejected: no card", p_stage);
        return PLATFORM_ERR_HW;
    }
    return PLATFORM_ERR_OK;
}

static uint8_t audio_app_sd_session_valid(uint32_t expected_generation)
{
    uint8_t present;
    uint32_t generation;

    return (uint8_t)((PLATFORM_ERR_OK == sd_card_presence_app_snapshot_get(
                         &present, &generation)) &&
                     (0U != present) && (generation == expected_generation));
}

static uint8_t audio_app_decoder_is_cancelled(void)
{
    uint8_t cancelled;
    taskENTER_CRITICAL();
    cancelled = audio_app_decoder_cancelled;
    taskEXIT_CRITICAL();
    return cancelled;
}

static audio_data_status_t audio_app_fatfs_open(void *p_context)
{
    audio_app_fatfs_source_t *p_source =
        (audio_app_fatfs_source_t *)p_context;
    FRESULT result;

    if((NULL == p_source) || (NULL == p_source->p_path) ||
       (0U != p_source->is_open))
    {
        return AUDIO_DATA_STATUS_PARAM;
    }

    if((PLATFORM_ERR_OK != audio_app_sd_start_check("open")) ||
       (0U == audio_app_sd_session_valid(p_source->sd_generation)))
    {
        return AUDIO_DATA_STATUS_IO;
    }
    if(0U != p_source->is_mounted)
    {
        result = f_mount(NULL, _T("0:"), 0U);
        if(FR_OK != result)
        {
            plat_log_e("Audio SD unmount retry ret=%u", (unsigned int)result);
            return AUDIO_DATA_STATUS_IO;
        }
        p_source->is_mounted = 0U;
    }
    /* The SD slot is owned by this decoder. Always reinitialize after unmount;
     * generated disk_initialize otherwise reuses a cached old card. */
    sd_disk_invalidate();
    result = f_mount(&p_source->filesystem, _T("0:"), 1U);
    if(FR_OK != result)
    {
        /* Immediate mount can register the object even if media initialization fails. */
        const FRESULT unmount_result = f_mount(NULL, _T("0:"), 0U);
        p_source->is_mounted = (uint8_t)(FR_OK != unmount_result);
        if (FR_OK != unmount_result) {
            plat_log_e("Audio SD unmount after mount failure ret=%u",
                       (unsigned int)unmount_result);
        }
        return AUDIO_DATA_STATUS_IO;
    }
    p_source->is_mounted = 1U;

    result = f_open(&p_source->file, p_source->p_path, FA_READ);
    if(FR_OK != result)
    {
        FRESULT unmount_result = f_mount(NULL, _T("0:"), 0U);
        p_source->is_mounted = (uint8_t)(FR_OK != unmount_result);
        if(FR_OK != unmount_result)
        {
            plat_log_e("Audio SD unmount after open failure ret=%u",
                       (unsigned int)unmount_result);
        }
        return AUDIO_DATA_STATUS_IO;
    }
    p_source->is_open = 1U;
    return AUDIO_DATA_STATUS_OK;
}

static audio_data_status_t audio_app_fatfs_read(void     *p_context,
                                                uint8_t  *p_buffer,
                                                uint32_t  buffer_size,
                                                uint32_t *p_read_size)
{
    audio_app_fatfs_source_t *p_source =
        (audio_app_fatfs_source_t *)p_context;
    FRESULT result;
    UINT    read_size = 0U;

    if((NULL == p_source) || (NULL == p_buffer) ||
       (NULL == p_read_size) || (0U == buffer_size) ||
       (0U == p_source->is_open) || (buffer_size > (uint32_t)UINT_MAX))
    {
        return AUDIO_DATA_STATUS_PARAM;
    }

    *p_read_size = 0U;
    if(0U == audio_app_sd_session_valid(p_source->sd_generation))
    {
        return AUDIO_DATA_STATUS_IO;
    }
    result = f_read(&p_source->file,
                    p_buffer,
                    (UINT)buffer_size,
                    &read_size);
    if(0U == audio_app_sd_session_valid(p_source->sd_generation))
    {
        return AUDIO_DATA_STATUS_IO;
    }
    *p_read_size = (uint32_t)read_size;
    if(FR_OK != result)
    {
        return AUDIO_DATA_STATUS_IO;
    }
    return (read_size < (UINT)buffer_size) ? AUDIO_DATA_STATUS_EOF :
                                             AUDIO_DATA_STATUS_OK;
}

static audio_data_status_t audio_app_fatfs_seek(void    *p_context,
                                                uint32_t offset)
{
    audio_app_fatfs_source_t *p_source =
        (audio_app_fatfs_source_t *)p_context;

    if((NULL == p_source) || (0U == p_source->is_open))
    {
        return AUDIO_DATA_STATUS_PARAM;
    }
    if(0U == audio_app_sd_session_valid(p_source->sd_generation))
    {
        return AUDIO_DATA_STATUS_IO;
    }
    return (FR_OK == f_lseek(&p_source->file, (FSIZE_t)offset)) ?
           AUDIO_DATA_STATUS_OK : AUDIO_DATA_STATUS_IO;
}

static void audio_app_fatfs_close(void *p_context)
{
    audio_app_fatfs_source_t *p_source =
        (audio_app_fatfs_source_t *)p_context;

    if(NULL == p_source)
    {
        return;
    }
    if(0U != p_source->is_open)
    {
        FRESULT close_result = f_close(&p_source->file);
        if(FR_OK != close_result)
        {
            plat_log_w("Audio SD close ret=%u (media may be removed)",
                       (unsigned int)close_result);
        }
        p_source->is_open = 0U;
    }
    if(0U != p_source->is_mounted)
    {
        FRESULT unmount_result = f_mount(NULL, _T("0:"), 0U);
        p_source->is_mounted = (uint8_t)(FR_OK != unmount_result);
        if(FR_OK != unmount_result)
        {
            plat_log_e("Audio SD unmount ret=%u; retry before next open",
                       (unsigned int)unmount_result);
        }
    }
    /* Even a failed read-only f_close cannot retain a usable old file object. */
    memset(&p_source->file, 0, sizeof(p_source->file));
    sd_disk_invalidate();
}

static void audio_app_output_callback(bsp_audio_output_event_t event)
{
    BaseType_t higher_priority_task_woken = pdFALSE;
    uint32_t notify_bits = 0U;

    if(0U != audio_app_ignore_output_events)
    {
        return;
    }

    if(0U != ((uint32_t)event &
              (uint32_t)BSP_AUDIO_OUTPUT_EVENT_FIRST_HALF_WRITABLE))
    {
        notify_bits |= AUDIO_APP_PLAYER_NOTIFY_DMA_HALF;
    }
    if(0U != ((uint32_t)event &
              (uint32_t)BSP_AUDIO_OUTPUT_EVENT_SECOND_HALF_WRITABLE))
    {
        notify_bits |= AUDIO_APP_PLAYER_NOTIFY_DMA_FULL;
    }
    if(0U != ((uint32_t)event &
              (uint32_t)BSP_AUDIO_OUTPUT_EVENT_ERROR))
    {
        notify_bits |= AUDIO_APP_PLAYER_NOTIFY_DMA_ERROR;
    }

    if((0U != notify_bits) && (NULL != audio_app_player_task_handle))
    {
        (void)xTaskNotifyFromISR(audio_app_player_task_handle,
                                 notify_bits,
                                 eSetBits,
                                 &higher_priority_task_woken);
        portYIELD_FROM_ISR(higher_priority_task_woken);
    }
}

static platform_err_t audio_app_cs4344_warmup(void)
{
    platform_err_t ret;
    platform_err_t stop_ret;

    memset(&audio_app_startup_silence_block,
           0,
           sizeof(audio_app_startup_silence_block));
    audio_app_startup_silence_block.session_id =
        AUDIO_APP_CS4344_WARMUP_SESSION_ID;
    audio_app_startup_silence_block.sample_rate_hz =
        AUDIO_APP_CS4344_WARMUP_RATE_HZ;

    ret = audio_player_service_prepare(&audio_app_player_service,
                                       AUDIO_APP_CS4344_WARMUP_SESSION_ID);
    if(PLATFORM_ERR_OK != ret)
    {
        return ret;
    }

    audio_app_ignore_output_events = 1U;
    ret = audio_player_service_start(&audio_app_player_service,
                                     &audio_app_startup_silence_block,
                                     &audio_app_startup_silence_block);
    if(PLATFORM_ERR_OK == ret)
    {
        vTaskDelay(pdMS_TO_TICKS(AUDIO_APP_CS4344_WARMUP_MS));
    }
    stop_ret = audio_player_service_stop(&audio_app_player_service);
    audio_app_ignore_output_events = 0U;

    return (PLATFORM_ERR_OK != ret) ? ret : stop_ret;
}

static void audio_app_block_return(audio_pcm_block_t *p_block)
{
    if(NULL != p_block)
    {
        (void)xQueueSend(audio_app_free_queue, &p_block, portMAX_DELAY);
    }
}

static uint32_t audio_app_pcm_block_duration_ms(const audio_pcm_block_t *p_block) {
    return (0U != p_block->sample_rate_hz)
               ? ((uint32_t)p_block->frame_count * 1000U) / p_block->sample_rate_hz
               : 0U;
}

/* Update the duration with the queue operation so the media task sees one snapshot. */
static BaseType_t audio_app_ready_block_send(audio_pcm_block_t *p_block, uint8_t is_new_pcm) {
    const uint32_t duration_ms = audio_app_pcm_block_duration_ms(p_block);
    taskENTER_CRITICAL();
    /* A block held by the caller came from the same pool and guarantees a free slot. */
    const BaseType_t result = xQueueSend(audio_app_ready_queue, &p_block, 0U);
    if (pdPASS == result) {
        s_ready_pcm_ms += duration_ms;
        if (0U != is_new_pcm && 0U != duration_ms) {
            s_ready_pcm_refilled = 1U;
        }
    }
    taskEXIT_CRITICAL();
    return result;
}

static audio_pcm_block_t *audio_app_ready_block_take(void) {
    audio_pcm_block_t *p_block = NULL;
    taskENTER_CRITICAL();
    if (pdPASS == xQueueReceive(audio_app_ready_queue, &p_block, 0U)) {
        s_ready_pcm_ms -= audio_app_pcm_block_duration_ms(p_block);
    }
    taskEXIT_CRITICAL();
    return p_block;
}

static void audio_app_ready_queue_flush(void)
{
    audio_pcm_block_t *p_block = audio_app_ready_block_take();

    while (NULL != p_block) {
        audio_app_block_return(p_block);
        p_block = audio_app_ready_block_take();
    }
}

static audio_pcm_block_t *audio_app_active_block_take(void)
{
    audio_pcm_block_t *p_block = audio_app_ready_block_take();

    while (NULL != p_block) {
        if (p_block->session_id == audio_app_player_service.session_id) {
            return p_block;
        }
        audio_app_block_return(p_block);
        p_block = audio_app_ready_block_take();
    }
    return NULL;
}

static void audio_app_decoder_stop_request(void)
{
    taskENTER_CRITICAL();
    if(0U != audio_app_decoder_inflight)
    {
        audio_app_decoder_cancelled = 1U;
    }
    taskEXIT_CRITICAL();
}

static void audio_app_mp3_plan_clear(audio_app_player_runtime_t *p_runtime) {
    p_runtime->loop_track_id    = 0U;
    p_runtime->sequence_index   = 0U;
    p_runtime->mp3_next_pending = 0U;
    s_stored_catalog.count      = 0U;
}

static platform_err_t audio_app_player_output_stop(void) {
    const platform_err_t ret = audio_player_service_stop(&audio_app_player_service);
    audio_app_ready_queue_flush();
    return ret;
}

static platform_err_t audio_app_player_stop(audio_app_player_runtime_t *p_runtime,
                                            uint8_t                     decoder_stop_required) {
    audio_app_mp3_plan_clear(p_runtime);
    if (0U != decoder_stop_required) {
        audio_app_decoder_stop_request();
    }
    return audio_app_player_output_stop();
}

static void audio_app_player_start_if_ready(audio_app_player_runtime_t *p_runtime)
{
    audio_pcm_block_t *p_first_block = NULL;
    audio_pcm_block_t *p_second_block = NULL;
    platform_err_t ret;

    if(AUDIO_PLAYER_SERVICE_STATE_PREPARING !=
       audio_player_service_state_get(&audio_app_player_service))
    {
        return;
    }

    if((0U == p_runtime->decoder_eof) &&
       (uxQueueMessagesWaiting(audio_app_ready_queue) <
        AUDIO_APP_START_PREBUFFER_BLOCKS))
    {
        return;
    }

    p_first_block = audio_app_active_block_take();
    if(NULL == p_first_block)
    {
        return;
    }
    p_second_block = audio_app_active_block_take();
    if(NULL == p_second_block)
    {
        if(0U == p_runtime->decoder_eof)
        {
            if (pdPASS != audio_app_ready_block_send(p_first_block, 0U)) {
                audio_app_block_return(p_first_block);
                (void)audio_app_player_stop(p_runtime, 1U);
            }
            return;
        }
        memset(&audio_app_startup_silence_block,
               0,
               sizeof(audio_app_startup_silence_block));
        audio_app_startup_silence_block.session_id =
            p_first_block->session_id;
        audio_app_startup_silence_block.sample_rate_hz =
            p_first_block->sample_rate_hz;
        p_second_block = &audio_app_startup_silence_block;
    }

    /* Presentation cleanup cannot veto an audio start. */
    audio_app_voice_presentation_abort();
    ret = audio_player_service_unmute(&audio_app_player_service);
    if(PLATFORM_ERR_OK == ret)
    {
        ret = audio_player_service_start(&audio_app_player_service,
                                         p_first_block,
                                         p_second_block);
    }
    audio_app_block_return(p_first_block);
    if(p_second_block != &audio_app_startup_silence_block)
    {
        audio_app_block_return(p_second_block);
    }

    plat_log_i("Audio MP3 output start ret=%d, rate=%lu",
               (int32_t)ret,
               (unsigned long)audio_app_player_service.sample_rate_hz);
    if(PLATFORM_ERR_OK != ret)
    {
        (void)audio_app_player_stop(p_runtime, 1U);
    }
}

static void audio_app_player_refill(bsp_audio_output_event_t    event,
                                    audio_app_player_runtime_t *p_runtime) {
    audio_pcm_block_t *p_block = NULL;
    platform_err_t ret;

    p_block = audio_app_active_block_take();
    ret = audio_player_service_refill(&audio_app_player_service,
                                      event,
                                      p_block,
                                      (uint8_t)((NULL == p_block) &&
                                                (0U == p_runtime->decoder_eof)));
    audio_app_block_return(p_block);

    if(PLATFORM_ERR_OK != ret)
    {
        plat_log_e("Audio MP3 refill failed, ret=%d", (int32_t)ret);
        (void)audio_app_player_stop(p_runtime, 1U);
        return;
    }
    if((NULL == p_block) && (0U == p_runtime->decoder_eof))
    {
        plat_log_w("Audio MP3 underrun, count=%lu",
                   (unsigned long)audio_app_player_service.underrun_count);
    }
}

static void audio_app_mp3_request_handle(
    const audio_app_player_command_t *p_command,
    audio_app_player_runtime_t       *p_runtime)
{
    audio_app_decode_command_t decode_command;
    platform_err_t ret;
    uint8_t decoder_busy;



    if((&audio_app_fatfs_source_ops == p_command->source.p_ops) &&
       (PLATFORM_ERR_OK != audio_app_sd_start_check("start")))
    {
        return;
    }
    if((&audio_app_fatfs_source_ops == p_command->source.p_ops) &&
       (0U == audio_app_sd_session_valid(p_command->sd_generation)))
    {
        plat_log_w("Audio SD start rejected: card changed after enqueue");
        return;
    }
    if(AUDIO_PLAYER_SERVICE_STATE_IDLE !=
       audio_player_service_state_get(&audio_app_player_service))
    {
        plat_log_w("Audio MP3 request rejected: player busy");
        return;
    }

    taskENTER_CRITICAL();
    decoder_busy = audio_app_decoder_inflight;
    taskEXIT_CRITICAL();
    if(0U != decoder_busy)
    {
        plat_log_w("Audio MP3 request rejected: decoder cleanup pending");
        return;
    }

    p_runtime->session_id++;
    if(0U == p_runtime->session_id)
    {
        p_runtime->session_id = 1U;
    }
    p_runtime->decoder_eof = 0U;
    ret = audio_player_service_prepare(&audio_app_player_service,
                                       p_runtime->session_id);
    if(PLATFORM_ERR_OK == ret)
    {
        decode_command.source = p_command->source;
        decode_command.session_id = p_runtime->session_id;
        decode_command.sd_generation = p_command->sd_generation;
        decode_command.track_id      = p_command->track_id;
        taskENTER_CRITICAL();
        if (AUDIO_APP_MEDIA_QSPI_EDIT == s_media_owner && 0U != decode_command.track_id) {
            ret = PLATFORM_ERR_BUSY;
        } else {
            audio_app_decoder_cancelled = 0U;
            audio_app_decoder_inflight  = 1U;
            s_qspi_decoder_inflight     = (0U != decode_command.track_id);
            s_ready_pcm_refilled        = 0U;
        }
        taskEXIT_CRITICAL();
    }
    if (PLATFORM_ERR_OK == ret) {
        if (pdPASS != xQueueSend(audio_app_decode_command_queue, &decode_command, 0U)) {
            ret = PLATFORM_ERR_BUSY;
            taskENTER_CRITICAL();
            audio_app_decoder_inflight = 0U;
            s_qspi_decoder_inflight    = 0U;
            taskEXIT_CRITICAL();
        } else {
            p_runtime->active_track_id = p_command->track_id;
            p_runtime->sd_active = (uint8_t)(
                &audio_app_fatfs_source_ops == p_command->source.p_ops);
            p_runtime->sd_generation = p_command->sd_generation;
            if (AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_LOOP == p_command->type) {
                p_runtime->loop_track_id = p_command->track_id;
                plat_log_i("MP3 loop_round_queued id=%lu session=%lu",
                           (unsigned long)p_command->track_id,
                           (unsigned long)p_runtime->session_id);
            }
        }
    }
    plat_log_i("Audio MP3 prepare ret=%d, session=%lu",
               (int32_t)ret,
               (unsigned long)p_runtime->session_id);
    if(PLATFORM_ERR_OK != ret)
    {
        (void)audio_app_player_stop(p_runtime, 0U);
    }
}

static platform_err_t audio_app_voice_ready_poll(audio_app_voice_probe_t *p_probe,
                                                 uint32_t                 probe_after_ms,
                                                 uint8_t                  handoff) {
    const uint32_t now_ms     = plat_tick_get_ms();
    const uint32_t elapsed_ms = now_ms - p_probe->started_ms;
    const uint8_t  timed_out  = (elapsed_ms >= probe_after_ms) &&
                                (elapsed_ms - probe_after_ms >=
                                 AUDIO_APP_VOICE_READY_REPLY_WINDOW_MS);
    platform_err_t ret        = PLATFORM_ERR_BUSY;
    if (0U != handoff) {
        if (elapsed_ms >= AUDIO_APP_VOICE_HANDOFF_GAP_MS) {
            ret = audio_player_service_voice_handoff_poll(&audio_app_player_service);
        }
    } else {
        uint32_t probe_timeout_ms = 0U;
        if (0U == timed_out && elapsed_ms >= probe_after_ms &&
            (0U == p_probe->probe_sent ||
             now_ms - p_probe->last_probe_ms >= AUDIO_APP_VOICE_READY_PROBE_INTERVAL_MS)) {
            probe_timeout_ms       = AUDIO_APP_VOICE_READY_PROBE_SEND_MS;
            p_probe->last_probe_ms = now_ms;
            p_probe->probe_sent    = 1U;
        }
        ret = audio_player_service_voice_ready_poll(&audio_app_player_service, probe_timeout_ms);
    }
    return (PLATFORM_ERR_BUSY == ret && 0U != timed_out) ? PLATFORM_ERR_TIMEOUT : ret;
}

/* Startup and the existing local prompt paths wait in the player task only. */
static platform_err_t
audio_app_voice_ready_wait(uint32_t started_ms, uint32_t probe_after_ms, uint8_t handoff) {
    audio_app_voice_probe_t probe = {.started_ms = started_ms};
    for (;;) {
        const platform_err_t ret = audio_app_voice_ready_poll(&probe, probe_after_ms, handoff);
        if (PLATFORM_ERR_BUSY != ret) {
            return ret;
        }
        vTaskDelay(pdMS_TO_TICKS(AUDIO_APP_VOICE_SYNTHESIS_POLL_MS));
    }
}

static uint8_t audio_app_voice_preserves_presentation(const audio_app_player_runtime_t *p_runtime) {
    return (AUDIO_PLAYBACK_ORIGIN_PIR == s_active_origin && 0U != p_runtime->active_voice_only);
}

static void audio_app_voice_synthesis_request_handle(
    const audio_app_player_command_t *p_command, audio_app_player_runtime_t *p_runtime) {
    audio_player_service_state_t player_state;
    platform_err_t ret;

    p_active_voice = &s_voice_slots[p_command->voice_slot];
    player_state = audio_player_service_state_get(&audio_app_player_service);
    if(AUDIO_PLAYER_SERVICE_STATE_IDLE != player_state)
    {
        plat_log_w("Voice synthesis request rejected: player busy, state=%u",
                   (unsigned int)player_state);
        audio_app_voice_request_finish(PLATFORM_ERR_BUSY);
        return;
    }

    ret = audio_app_voice_ready_wait(plat_tick_get_ms(), 0U, 0U);
    if (PLATFORM_ERR_OK != ret) {
        plat_log_w("Voice synthesis request rejected: chip not ready, ret=%d", (int32_t)ret);
        audio_app_voice_request_finish(ret);
        return;
    }
    if (AUDIO_PLAYBACK_ORIGIN_COMM != p_command->origin &&
        AUDIO_PLAYBACK_ORIGIN_MEDIA != p_command->origin &&
        0U != audio_app_comm_request_peek(NULL, NULL)) {
        audio_app_voice_request_finish(PLATFORM_ERR_BUSY);
        return;
    }

    if (AUDIO_PLAYBACK_ORIGIN_PIR == p_command->origin &&
        0U != voice_presentation_app_is_active()) {
        p_runtime->active_voice_only = 1U;
    }
    if (0U == audio_app_voice_preserves_presentation(p_runtime)) {
        audio_app_voice_presentation_abort();
    }
    ret = audio_player_service_voice_synthesis_start(&audio_app_player_service,
                                                     p_command->voice_encoding,
                                                     p_active_voice->text,
                                                     p_command->voice_text_size,
                                                     p_command->voice_repeat_count,
                                                     plat_tick_get_ms(),
                                                     AUDIO_APP_VOICE_SYNTHESIS_SEND_TIMEOUT_MS);
    if (PLATFORM_ERR_OK == ret) {
        platform_err_t presentation_ret;

        plat_log_i("Voice synthesis playback started, rounds=%u",
                   (unsigned int)((0U == p_command->voice_repeat_count)
                                      ? 1U
                                      : p_command->voice_repeat_count));
        if (0U != p_runtime->active_voice_only) {
            return;
        }
        const uint8_t has_caption = (0U != p_command->caption_size);
        presentation_ret = voice_presentation_app_start(
            has_caption ? p_active_voice->caption : p_active_voice->text,
            has_caption ? p_command->caption_size : p_command->voice_text_size,
            p_command->caption_cycles,
            (0U != (s_active_features & CHECKPOINT_CONFIG_FEATURE_DISPLAY)),
            (0U != (s_active_features & CHECKPOINT_CONFIG_FEATURE_LED)), s_active_led_mode);
        if(PLATFORM_ERR_OK != presentation_ret)
        {
            plat_log_e("Voice presentation start failed, ret=%d",
                       (int32_t)presentation_ret);
        }
    } else {
        plat_log_e("Voice synthesis start failed, ret=%d", (int32_t)ret);
        audio_app_voice_request_finish(ret);
    }
}

static void audio_app_voice_presentation_finish(void) {
    const platform_err_t ret = voice_presentation_app_audio_finished();
    if (PLATFORM_ERR_OK != ret) {
        plat_log_e("Voice presentation finish failed, ret=%d", (int32_t)ret);
    }
}

static void audio_app_voice_presentation_abort(void)
{
    platform_err_t ret;

    ret = voice_presentation_app_abort();
    if(PLATFORM_ERR_OK != ret)
    {
        plat_log_e("Voice presentation abort failed, ret=%d",
                   (int32_t)ret);
    }
}

static platform_err_t audio_app_stop_handle(audio_app_player_runtime_t *p_runtime) {
    audio_player_service_state_t player_state;
    uint8_t decoder_stop_required;

    player_state = audio_player_service_state_get(&audio_app_player_service);
    decoder_stop_required = (uint8_t)(
        (AUDIO_PLAYER_SERVICE_STATE_PREPARING == player_state) ||
        (AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 == player_state));
    const platform_err_t ret = audio_app_player_stop(p_runtime, decoder_stop_required);
    if (AUDIO_PLAYER_SERVICE_STATE_PLAYING_VOICE_SYNTHESIS != player_state ||
        0U == audio_app_voice_preserves_presentation(p_runtime)) {
        audio_app_voice_presentation_abort();
    }
    if(AUDIO_PLAYER_SERVICE_STATE_PLAYING_VOICE_SYNTHESIS == player_state)
    {
        audio_app_voice_request_finish(PLATFORM_ERR_BUSY);
    }
    plat_log_i("Audio stop ret=%d", (int32_t)ret);
    return ret;
}

static void audio_app_emergency_handle(const audio_app_player_runtime_t *p_runtime,
                                       uint8_t                           emergency_active) {
    const audio_player_service_state_t player_state =
        audio_player_service_state_get(&audio_app_player_service);
    if ((AUDIO_PLAYER_SERVICE_STATE_PREPARING == player_state) ||
        (AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 == player_state)) {
        audio_app_decoder_stop_request();
    }
    const platform_err_t ret =
        audio_player_service_emergency_set(&audio_app_player_service, emergency_active);
    audio_app_ready_queue_flush();
    if ((0U != emergency_active) &&
        (AUDIO_PLAYER_SERVICE_STATE_PLAYING_VOICE_SYNTHESIS == player_state)) {
        /* Finish this TTS presentation normally; a voice-only PIR owns no display. */
        if (0U == audio_app_voice_preserves_presentation(p_runtime)) {
            audio_app_voice_presentation_finish();
        }
        audio_app_voice_request_finish(PLATFORM_ERR_BUSY);
    }
    plat_log_i("Audio emergency=%u ret=%d", (unsigned int)emergency_active, (int32_t)ret);
}

static void audio_app_play_reject(const audio_app_player_command_t *p_command,
                                  platform_err_t                    result) {
    if (AUDIO_APP_PLAYER_COMMAND_PLAY_VOICE_SYNTHESIS == p_command->type) {
        audio_app_voice_slot_finish(&s_voice_slots[p_command->voice_slot], result);
    }
    plat_log_w("Audio request rejected: origin=%u ret=%d", (unsigned int)p_command->origin,
               (int32_t)result);
}

static void audio_app_replacement_cancel(audio_app_player_runtime_t *p_runtime) {
    if (0U != p_runtime->replacement_pending) {
        p_runtime->replacement_pending = 0U;
        audio_app_play_reject(&p_runtime->replacement, PLATFORM_ERR_BUSY);
    }
}

static uint8_t audio_app_local_media_active(void) {
    taskENTER_CRITICAL();
    const uint8_t active = (AUDIO_APP_MEDIA_LOCAL == s_media_owner);
    taskEXIT_CRITICAL();
    return active;
}

/* Caller holds the critical section. Only local media work suspends playback. */
static uint8_t audio_app_media_allows_play(audio_playback_origin_t origin) {
    return AUDIO_APP_MEDIA_LOCAL != s_media_owner || AUDIO_PLAYBACK_ORIGIN_MEDIA == origin;
}

static void audio_app_media_stop_process(audio_app_player_runtime_t *p_runtime) {
    taskENTER_CRITICAL();
    const uint8_t stop_pending = s_media_stop_pending;
    taskEXIT_CRITICAL();
    if (0U == stop_pending) {
        return;
    }
    (void)xSemaphoreTake(p_comm_request_mutex, portMAX_DELAY);
    s_comm_request_pending = 0U;
    (void)xSemaphoreGive(p_comm_request_mutex);
    audio_app_replacement_cancel(p_runtime);
    if (0U == p_runtime->emergency_active) {
        /* Also abort any caption still scrolling after normal audio ended. */
        (void)audio_app_stop_handle(p_runtime);
    }
    taskENTER_CRITICAL();
    s_media_stop_pending = 0U;
    taskEXIT_CRITICAL();
}

static void audio_app_sequence_play_track(audio_app_player_runtime_t *p_runtime) {
    if (p_runtime->sequence_index >= s_stored_catalog.count) {
        plat_log_i("MP3 sequence_complete tracks=%u", (unsigned int)s_stored_catalog.count);
        audio_app_mp3_plan_clear(p_runtime);
        return;
    }
    const uint32_t id = s_stored_catalog.ids[p_runtime->sequence_index];
    if (0U != audio_app_local_media_active()) {
        audio_app_mp3_plan_clear(p_runtime);
        return;
    }
    const audio_app_player_command_t command = {
        .type     = AUDIO_APP_PLAYER_COMMAND_PLAY_MP3,
        .track_id = id,
        .origin   = s_active_origin,
    };
    audio_app_mp3_request_handle(&command, p_runtime);
    if (AUDIO_PLAYER_SERVICE_STATE_PREPARING !=
        audio_player_service_state_get(&audio_app_player_service)) {
        plat_log_w("MP3 sequence_start_failed id=%lu", (unsigned long)id);
        audio_app_mp3_plan_clear(p_runtime);
        return;
    }
    plat_log_i("MP3 sequence_track_queued id=%lu index=%u tracks=%u", (unsigned long)id,
               (unsigned int)(p_runtime->sequence_index + 1U),
               (unsigned int)s_stored_catalog.count);
}

static void audio_app_play_start(const audio_app_player_command_t *p_command,
                                 audio_app_player_runtime_t       *p_runtime) {
    if ((0U != p_command->track_id ||
         AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_SEQUENCE == p_command->type) &&
        0U != audio_app_qspi_edit_active()) {
        audio_app_play_reject(p_command, PLATFORM_ERR_BUSY);
        return;
    }
    if (0U != audio_player_service_voice_handoff_required(&audio_app_player_service)) {
        /* Analog TTS and MP3 share the amplifier. Verify TTS is idle before
         * allowing the next request to unmute, even if it plays MP3. */
        const uint32_t       started_ms = plat_tick_get_ms();
        const platform_err_t ret        = audio_app_voice_ready_wait(started_ms, 0U, 1U);
        if (PLATFORM_ERR_OK != ret) {
            plat_log_w("Audio TTS handoff not ready: origin=%u ret=%d elapsed=%lu ms",
                       (unsigned int)p_command->origin, (int32_t)ret,
                       (unsigned long)(plat_tick_get_ms() - started_ms));
            audio_app_play_reject(p_command, ret);
            return;
        }
    }
    audio_app_mp3_plan_clear(p_runtime);
    p_runtime->active_voice_only = p_command->voice_only;
    taskENTER_CRITICAL();
    s_active_origin   = p_command->origin;
    s_active_features = s_output_features;
    s_active_led_mode = s_output_led_mode;
    taskEXIT_CRITICAL();
    audio_app_player_service.speaker_disabled =
        (0U == (s_active_features & CHECKPOINT_CONFIG_FEATURE_SPEAKER));
    if (AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_SEQUENCE == p_command->type) {
        if (0U != audio_app_decoder_inflight) {
            audio_app_play_reject(p_command, PLATFORM_ERR_BUSY);
            return;
        }
        const platform_err_t ret = audio_import_app_catalog_snapshot(&s_stored_catalog);
        if (PLATFORM_ERR_OK != ret) {
            plat_log_w("MP3 sequence_catalog_failed ret=%d", (int32_t)ret);
            return;
        }
        if (0U == s_stored_catalog.count) {
            plat_log_i("MP3 sequence_empty");
            return;
        }
        audio_app_sequence_play_track(p_runtime);
    } else if (AUDIO_APP_PLAYER_COMMAND_PLAY_MP3 == p_command->type ||
        AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_LOOP == p_command->type) {
        audio_app_mp3_request_handle(p_command, p_runtime);
    } else {
        audio_app_voice_synthesis_request_handle(p_command, p_runtime);
    }
}

static void audio_app_play_handle(const audio_app_player_command_t *p_command,
                                  audio_app_player_runtime_t       *p_runtime) {
    const audio_player_service_state_t state = audio_player_service_state_get(
        &audio_app_player_service);
    taskENTER_CRITICAL();
    const uint8_t allowed = audio_app_media_allows_play(p_command->origin);
    const uint8_t decoder_busy = audio_app_decoder_inflight;
    taskEXIT_CRITICAL();
    if (0U == allowed || 0U != p_runtime->emergency_active ||
        AUDIO_PLAYER_SERVICE_STATE_EMERGENCY == state ||
        AUDIO_PLAYER_SERVICE_STATE_ERROR == state) {
        audio_app_play_reject(p_command, PLATFORM_ERR_BUSY);
        return;
    }
    /* PIR and RTC triggers expire if the audio path is occupied before start. */
    if ((AUDIO_PLAYBACK_ORIGIN_PIR == p_command->origin ||
         AUDIO_PLAYBACK_ORIGIN_RTC == p_command->origin) &&
        (AUDIO_PLAYER_SERVICE_STATE_IDLE != state || 0U != decoder_busy ||
         0U != p_runtime->replacement_pending || 0U != p_runtime->mp3_next_pending)) {
        audio_app_play_reject(p_command, PLATFORM_ERR_BUSY);
        return;
    }
    if (AUDIO_PLAYBACK_ORIGIN_MEDIA != p_command->origin &&
        0U != audio_app_comm_request_peek(NULL, NULL)) {
        audio_app_play_reject(p_command, PLATFORM_ERR_BUSY);
        return;
    }
    if (0U == p_runtime->replacement_pending && 0U == p_runtime->mp3_next_pending &&
        AUDIO_PLAYER_SERVICE_STATE_IDLE == state) {
        if (0U == decoder_busy) {
            audio_app_play_start(p_command, p_runtime);
        } else {
            p_runtime->replacement         = *p_command;
            p_runtime->replacement_pending = 1U;
        }
        return;
    }

    const audio_playback_origin_t owner = (0U != p_runtime->replacement_pending)
                                              ? p_runtime->replacement.origin
                                              : s_active_origin;
    /* Keep menu prompts and board tests protected; volume feedback can yield. */
    if ((AUDIO_PLAYBACK_ORIGIN_LOCAL == owner &&
         ((0U != p_runtime->replacement_pending) || (0U == p_runtime->active_voice_only))) ||
        s_origin_priority[p_command->origin] <= s_origin_priority[owner]) {
        audio_app_play_reject(p_command, PLATFORM_ERR_BUSY);
        return;
    }

    if (0U != p_runtime->replacement_pending) {
        audio_app_replacement_cancel(p_runtime);
    } else {
        const platform_err_t ret = audio_app_stop_handle(p_runtime);
        if (PLATFORM_ERR_OK != ret) {
            audio_app_play_reject(p_command, ret);
            return;
        }
    }
    p_runtime->replacement         = *p_command;
    p_runtime->replacement_pending = 1U;
    plat_log_i("Audio replacement accepted: origin=%u previous=%u", (unsigned int)p_command->origin,
               (unsigned int)owner);
}

static void audio_app_comm_request_reject(uint32_t revision, const char *p_phase,
                                         platform_err_t result) {
    if (0U != audio_app_comm_request_take(revision, NULL)) {
        plat_log_w("Audio comm_rejected phase=%s ret=%d", p_phase, (int32_t)result);
    }
}

static void audio_app_comm_request_process(audio_app_player_runtime_t *p_runtime) {
    audio_app_player_command_type_t type     = AUDIO_APP_PLAYER_COMMAND_PLAY_MP3;
    uint32_t                        revision = 0U;
    if (0U == audio_app_comm_request_peek(&type, &revision)) {
        p_runtime->comm_probe_active = 0U;
        return;
    }
    const audio_player_service_state_t state = audio_player_service_state_get(
        &audio_app_player_service);
    const uint8_t active          = (AUDIO_PLAYER_SERVICE_STATE_IDLE != state ||
                                     0U != p_runtime->mp3_next_pending);
    const uint8_t local_protected = (0U != p_runtime->replacement_pending)
                                        ? AUDIO_PLAYBACK_ORIGIN_LOCAL ==
                                              p_runtime->replacement.origin
                                        : (0U != active &&
                                           AUDIO_PLAYBACK_ORIGIN_LOCAL == s_active_origin &&
                                           0U == p_runtime->active_voice_only);
    if (0U != p_runtime->emergency_active || 0U != audio_app_local_media_active() ||
        (AUDIO_APP_PLAYER_COMMAND_PLAY_VOICE_SYNTHESIS != type &&
         0U != audio_app_qspi_edit_active()) ||
        AUDIO_PLAYER_SERVICE_STATE_EMERGENCY == state ||
        AUDIO_PLAYER_SERVICE_STATE_ERROR == state || 0U != local_protected) {
        audio_app_comm_request_reject(revision, "arbitration", PLATFORM_ERR_BUSY);
        return;
    }
    audio_app_replacement_cancel(p_runtime);
    if (0U != active) {
        const audio_playback_origin_t previous = s_active_origin;
        const platform_err_t          ret      = audio_app_stop_handle(p_runtime);
        if (PLATFORM_ERR_OK != ret) {
            audio_app_comm_request_reject(revision, "stop", ret);
            return;
        }
        plat_log_i("Audio replacement accepted: origin=%u previous=%u",
                   (unsigned int)AUDIO_PLAYBACK_ORIGIN_COMM, (unsigned int)previous);
    }
    /* Keep the request in the replaceable inbox until both old audio paths are safe. */
    if (0U != audio_app_decoder_inflight) {
        return;
    }
    const uint8_t handoff = audio_player_service_voice_handoff_required(&audio_app_player_service);
    if (0U != handoff || AUDIO_APP_PLAYER_COMMAND_PLAY_VOICE_SYNTHESIS == type) {
        if (0U == p_runtime->comm_probe_active || handoff != p_runtime->comm_probe_handoff) {
            p_runtime->comm_probe = (audio_app_voice_probe_t){.started_ms = plat_tick_get_ms()};
            p_runtime->comm_probe_active  = 1U;
            p_runtime->comm_probe_handoff = handoff;
        }
        const platform_err_t ret = audio_app_voice_ready_poll(&p_runtime->comm_probe, 0U, handoff);
        if (PLATFORM_ERR_BUSY == ret) {
            return;
        }
        p_runtime->comm_probe_active = 0U;
        if (PLATFORM_ERR_OK != ret) {
            audio_app_comm_request_reject(revision, (0U != handoff) ? "tts_busy" : "tts_ready",
                                          ret);
            return;
        }
    }
    audio_app_player_command_t command = {0};
    if (0U != audio_app_comm_request_take(revision, &command)) {
        audio_app_play_start(&command, p_runtime);
    }
}

static void audio_app_replacement_process(audio_app_player_runtime_t *p_runtime) {
    if (0U == p_runtime->replacement_pending || 0U != audio_app_comm_request_peek(NULL, NULL)) {
        return;
    }
    /* Only this task clears the in-flight flag after the decoder closes its source. */
    if (0U != audio_app_decoder_inflight) {
        return;
    }
    p_runtime->replacement_pending = 0U;
    audio_app_play_handle(&p_runtime->replacement, p_runtime);
}

static void audio_app_mp3_next_process(audio_app_player_runtime_t *p_runtime) {
    /* Only advance once the decoder has closed the previous file. */
    if (0U == p_runtime->mp3_next_pending || 0U != audio_app_decoder_inflight ||
        0U != audio_app_comm_request_peek(NULL, NULL)) {
        return;
    }
    p_runtime->mp3_next_pending = 0U;
    if (0U != s_stored_catalog.count) {
        ++p_runtime->sequence_index;
        audio_app_sequence_play_track(p_runtime);
        return;
    }
    const audio_app_player_command_t command = {
        .type     = AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_LOOP,
        .track_id = p_runtime->loop_track_id,
        .origin   = s_active_origin,
    };
    audio_app_mp3_plan_clear(p_runtime);
    audio_app_play_handle(&command, p_runtime);
}

static void audio_app_stop_command_process(audio_app_player_runtime_t *p_runtime) {
    if (0U != p_runtime->emergency_active || 0U != audio_app_local_media_active()) {
        return;
    }
    const audio_player_service_state_t state = audio_player_service_state_get(
        &audio_app_player_service);
    if (AUDIO_PLAYER_SERVICE_STATE_IDLE == state && 0U == p_runtime->mp3_next_pending &&
        0U == p_runtime->replacement_pending) {
        return;
    }
    audio_app_replacement_cancel(p_runtime);
    /* The stop handler logs the result and clears the loop before cleanup. */
    (void)audio_app_stop_handle(p_runtime);
}

static void audio_app_status_publish(const audio_app_player_runtime_t *p_runtime) {
    audio_playback_status_t            status = {0};
    const audio_player_service_state_t state  = audio_player_service_state_get(
        &audio_app_player_service);
    taskENTER_CRITICAL();
    const uint8_t decoder_busy = audio_app_decoder_inflight;
    taskEXIT_CRITICAL();
    switch (state) {
        case AUDIO_PLAYER_SERVICE_STATE_PREPARING:
            status.state = AUDIO_PLAYBACK_PREPARING;
            break;
        case AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344:
        case AUDIO_PLAYER_SERVICE_STATE_PLAYING_VOICE_SYNTHESIS:
            status.state = AUDIO_PLAYBACK_PLAYING;
            break;
        case AUDIO_PLAYER_SERVICE_STATE_IDLE:
            if (0U != p_runtime->mp3_next_pending || 0U != p_runtime->replacement_pending ||
                0U != audio_app_comm_request_peek(NULL, NULL)) {
                status.state = AUDIO_PLAYBACK_PREPARING;
            } else if (0U != decoder_busy) {
                status.state = AUDIO_PLAYBACK_STOPPING;
            }
            break;
        default:
            status.state = AUDIO_PLAYBACK_UNAVAILABLE;
            break;
    }
    if (AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 == state ||
        AUDIO_PLAYER_SERVICE_STATE_PREPARING == state || 0U != p_runtime->mp3_next_pending) {
        status.track_id = p_runtime->active_track_id;
        if (0U != status.track_id) {
            status.mode = (0U != s_stored_catalog.count)     ? AUDIO_PLAYBACK_MODE_SEQUENCE
                          : (0U != p_runtime->loop_track_id) ? AUDIO_PLAYBACK_MODE_LOOP
                                                             : AUDIO_PLAYBACK_MODE_SINGLE;
        }
    }
    taskENTER_CRITICAL();
    s_playback_status = status;
    taskEXIT_CRITICAL();
}

static void audio_app_player_commands_process(
    audio_app_player_runtime_t *p_runtime)
{
    audio_app_player_command_t command;

    while(pdPASS == xQueueReceive(audio_app_player_command_queue,
                                   &command,
                                   0U))
    {
        switch(command.type)
        {
            case AUDIO_APP_PLAYER_COMMAND_PLAY_MP3:
            case AUDIO_APP_PLAYER_COMMAND_PLAY_VOICE_SYNTHESIS:
            case AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_SEQUENCE:
                audio_app_play_handle(&command, p_runtime);
                break;

            case AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_LOOP:
                if (command.track_id != p_runtime->loop_track_id) {
                    audio_app_play_handle(&command, p_runtime);
                }
                break;

            case AUDIO_APP_PLAYER_COMMAND_STOP:
                audio_app_stop_command_process(p_runtime);
                break;

            case AUDIO_APP_PLAYER_COMMAND_EMERGENCY:
                p_runtime->emergency_active = command.emergency_active;
                audio_app_mp3_plan_clear(p_runtime);
                audio_app_replacement_cancel(p_runtime);
                audio_app_emergency_handle(p_runtime, command.emergency_active);
                break;

            default:
                plat_log_e("Audio invalid player command=%u",
                           (unsigned int)command.type);
                break;
        }
    }
}

static void audio_app_voice_synthesis_process(const audio_app_player_runtime_t *p_runtime) {
    audio_player_voice_event_t  event = AUDIO_PLAYER_VOICE_EVENT_NONE;
    platform_err_t              ret   = PLATFORM_ERR_OK;

    if(AUDIO_PLAYER_SERVICE_STATE_PLAYING_VOICE_SYNTHESIS !=
       audio_player_service_state_get(&audio_app_player_service))
    {
        return;
    }

    const uint8_t preserve_presentation = audio_app_voice_preserves_presentation(p_runtime);
    ret = audio_player_service_voice_synthesis_process(
        &audio_app_player_service, plat_tick_get_ms(), &event);
    if (PLATFORM_ERR_OK != ret) {
        if (0U != (event & AUDIO_PLAYER_VOICE_EVENT_INTERRUPTED)) {
            plat_log_e("Voice synthesis interrupted during playback, ret=%d", (int32_t)ret);
        } else {
            plat_log_e("Voice synthesis process failed, ret=%d", (int32_t)ret);
        }
        if (0U == preserve_presentation) {
            audio_app_voice_presentation_abort();
        }
        audio_app_voice_request_finish(ret);
        return;
    }
    if (0U != (event & AUDIO_PLAYER_VOICE_EVENT_ACCEPTED)) {
        plat_log_i("Voice synthesis command accepted");
    }
    if (0U != (event & AUDIO_PLAYER_VOICE_EVENT_REJECTED)) {
        plat_log_e("Voice synthesis command rejected");
        if (0U == preserve_presentation) {
            audio_app_voice_presentation_abort();
        }
        audio_app_voice_request_finish(PLATFORM_ERR_HW);
        return;
    }
    if (0U != (event & AUDIO_PLAYER_VOICE_EVENT_SPEAKING)) {
        plat_log_i("Voice synthesis speaking");
    }
    if (0U != (event & AUDIO_PLAYER_VOICE_EVENT_COMPLETED)) {
        plat_log_i("Voice synthesis playback complete");
        if (0U == preserve_presentation) {
            audio_app_voice_presentation_finish();
        }
        audio_app_voice_request_finish(PLATFORM_ERR_OK);
        plat_log_i("Audio player stack min free=%lu words",
                   (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    }
}

static void audio_app_mp3_events_process(
    uint32_t                    notify_bits,
    audio_app_player_runtime_t *p_runtime)
{
    audio_player_service_state_t state =
        audio_player_service_state_get(&audio_app_player_service);
    if((AUDIO_PLAYER_SERVICE_STATE_PREPARING != state) &&
       (AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 != state))
    {
        return;
    }
    if(0U != (notify_bits & AUDIO_APP_PLAYER_NOTIFY_DECODE_ERROR))
    {
        if (p_runtime->sequence_index < s_stored_catalog.count) {
            plat_log_e("MP3 sequence_decode_failed id=%lu status=%u",
                       (unsigned long)s_stored_catalog.ids[p_runtime->sequence_index],
                       (unsigned int)audio_app_decoder_last_status);
        } else {
            plat_log_e("Audio MP3 decode failed, status=%u",
                       (unsigned int)audio_app_decoder_last_status);
        }
        (void)audio_app_player_stop(p_runtime, 0U);
    }
    if(0U != (notify_bits & AUDIO_APP_PLAYER_NOTIFY_DECODE_EOF))
    {
        p_runtime->decoder_eof = 1U;
        plat_log_i("Audio MP3 decoder EOF");
    }
    if(AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 !=
       audio_player_service_state_get(&audio_app_player_service))
    {
        return;
    }

    if(0U != (notify_bits & AUDIO_APP_PLAYER_NOTIFY_DMA_HALF))
    {
        audio_app_player_refill(BSP_AUDIO_OUTPUT_EVENT_FIRST_HALF_WRITABLE, p_runtime);
    }
    if(0U != (notify_bits & AUDIO_APP_PLAYER_NOTIFY_DMA_FULL))
    {
        audio_app_player_refill(BSP_AUDIO_OUTPUT_EVENT_SECOND_HALF_WRITABLE, p_runtime);
    }
    if(0U != (notify_bits & AUDIO_APP_PLAYER_NOTIFY_DMA_ERROR))
    {
        plat_log_e("Audio MP3 EDMA error");
        (void)audio_app_player_stop(p_runtime, 1U);
    }
    else if((AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 ==
             audio_player_service_state_get(&audio_app_player_service)) &&
            (0U != p_runtime->decoder_eof) &&
            (0U == uxQueueMessagesWaiting(audio_app_ready_queue)) &&
            (0U == audio_player_service_has_pending_audio(
                      &audio_app_player_service)))
    {
        plat_log_i("Audio MP3 playback complete, underrun=%lu",
                   (unsigned long)audio_app_player_service.underrun_count);
        const platform_err_t ret = audio_app_player_output_stop();
        if (PLATFORM_ERR_OK == ret &&
            (0U != p_runtime->loop_track_id || 0U != s_stored_catalog.count)) {
            p_runtime->mp3_next_pending = 1U;
        } else {
            audio_app_mp3_plan_clear(p_runtime);
            if (PLATFORM_ERR_OK != ret) {
                plat_log_w("MP3 output_stop_failed ret=%d", (int32_t)ret);
            }
        }
        plat_log_i("Audio player stack min free=%lu words",
                   (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    }
}

static void audio_app_mp3_start_process(audio_app_player_runtime_t *p_runtime) {
    if (AUDIO_PLAYER_SERVICE_STATE_PREPARING !=
            audio_player_service_state_get(&audio_app_player_service) ||
        0U != audio_app_comm_request_peek(NULL, NULL)) {
        return;
    }
    audio_app_player_start_if_ready(p_runtime);
    if (0U != p_runtime->decoder_eof && 0U != p_runtime->active_track_id &&
        AUDIO_PLAYER_SERVICE_STATE_PREPARING ==
            audio_player_service_state_get(&audio_app_player_service)) {
        plat_log_w("MP3 track_no_audio id=%lu", (unsigned long)p_runtime->active_track_id);
        (void)audio_app_player_stop(p_runtime, 0U);
    }
}

static void audio_app_sd_removal_process(audio_app_player_runtime_t *p_runtime)
{
    audio_player_service_state_t state;

    if(0U == p_runtime->sd_active)
    {
        return;
    }
    state = audio_player_service_state_get(&audio_app_player_service);
    if((AUDIO_PLAYER_SERVICE_STATE_PREPARING != state) &&
       (AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 != state))
    {
        p_runtime->sd_active = 0U;
        return;
    }
    if(0U == audio_app_sd_session_valid(p_runtime->sd_generation))
    {
        plat_log_w("Audio SD removed: stopping session=%lu",
                   (unsigned long)p_runtime->session_id);
        (void)audio_app_player_stop(p_runtime, 1U);
        p_runtime->sd_active = 0U;
        p_runtime->decoder_eof = 0U;
    }
}

static void audio_app_decoder_completion_process(uint32_t notify_bits,
                                                audio_app_player_runtime_t *p_runtime)
{
    uint32_t finished_session;
    uint8_t cancelled;
    audio_player_service_state_t state;

    if(0U == (notify_bits & AUDIO_APP_PLAYER_NOTIFY_DECODE_DONE))
    {
        return;
    }
    taskENTER_CRITICAL();
    finished_session = audio_app_decoder_finished_session;
    cancelled = audio_app_decoder_cancelled;
    if (finished_session == p_runtime->session_id) {
        audio_app_decoder_inflight  = 0U;
        s_qspi_decoder_inflight     = 0U;
        audio_app_decoder_cancelled = 0U;
    }
    taskEXIT_CRITICAL();
    if(finished_session != p_runtime->session_id)
    {
        return;
    }
    /* A read may have failed before the debounced removal was published. */
    if((0U != cancelled) &&
       ((AUDIO_PLAYER_SERVICE_STATE_PREPARING ==
         audio_player_service_state_get(&audio_app_player_service)) ||
        (AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 ==
         audio_player_service_state_get(&audio_app_player_service))))
    {
        (void)audio_app_player_stop(p_runtime, 0U);
    }
    state = audio_player_service_state_get(&audio_app_player_service);
    if((AUDIO_PLAYER_SERVICE_STATE_PREPARING != state) &&
       (AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 != state))
    {
        audio_app_ready_queue_flush();
        p_runtime->sd_active = 0U;
    }
    plat_log_i("Audio MP3 decoder cleanup complete: session=%lu",
               (unsigned long)finished_session);
}

static uint8_t audio_app_voice_tx_take(uint32_t timeout_ms) {
    return (pdPASS == xSemaphoreTake(p_audio_app_voice_tx_done, pdMS_TO_TICKS(timeout_ms))) ? 1U
                                                                                            : 0U;
}

static void audio_app_voice_tx_signal_from_isr(void) {
    BaseType_t higher_priority_task_woken = pdFALSE;
    if (pdPASS == xSemaphoreGiveFromISR(p_audio_app_voice_tx_done, &higher_priority_task_woken)) {
        portYIELD_FROM_ISR(higher_priority_task_woken);
    }
}

static void audio_app_player_task(void *p_parameter)
{
    static const bsp_voice_synthesis_tx_sync_t s_voice_tx_sync = {
        .pf_take            = audio_app_voice_tx_take,
        .pf_signal_from_isr = audio_app_voice_tx_signal_from_isr,
    };
    audio_app_player_runtime_t runtime = {0};
    audio_player_service_state_t player_state;
    platform_err_t ret;
    uint32_t notify_bits;
    TickType_t wait_ticks;

    (void)p_parameter;
    ret = audio_player_service_init(&audio_app_player_service,
                                    audio_app_output_callback,
                                    &s_voice_tx_sync);
    plat_log_i("Audio player service init ret=%d", (int32_t)ret);
    if(PLATFORM_ERR_OK == ret)
    {
        const uint32_t voice_rx_start_ms = plat_tick_get_ms();
        ret = audio_app_cs4344_warmup();
        plat_log_i("Audio CS4344 silent warmup %lu ms ret=%d",
                   (unsigned long)AUDIO_APP_CS4344_WARMUP_MS,
                   (int32_t)ret);
        if (AUDIO_PLAYER_SERVICE_STATE_IDLE ==
            audio_player_service_state_get(&audio_app_player_service)) {
            ret = audio_app_voice_ready_wait(voice_rx_start_ms, AUDIO_APP_VOICE_STARTUP_PROBE_MS,
                                            0U);
            if (PLATFORM_ERR_OK == ret) {
                plat_log_i("Voice synthesis ready: startup reply confirmed");
            } else {
                plat_log_w("Voice synthesis startup not confirmed, ret=%d", (int32_t)ret);
            }
        }
    }

    audio_app_status_publish(&runtime);
    for(;;)
    {
        notify_bits = 0U;
        player_state = audio_player_service_state_get(
            &audio_app_player_service);
        wait_ticks = ((AUDIO_PLAYER_SERVICE_STATE_PLAYING_VOICE_SYNTHESIS == player_state) ||
                      (0U != audio_app_comm_request_peek(NULL, NULL)) ||
                      (0U != voice_presentation_app_is_active()) || (0U != runtime.sd_active))
                         ? pdMS_TO_TICKS(AUDIO_APP_VOICE_SYNTHESIS_POLL_MS)
                         : portMAX_DELAY;
        (void)xTaskNotifyWait(
            0U,
            UINT32_MAX,
            &notify_bits,
            wait_ticks);

        audio_app_sd_removal_process(&runtime);
        /* Consume old-session events and cleanup before accepting new work. */
        audio_app_mp3_events_process(notify_bits, &runtime);
        audio_app_decoder_completion_process(notify_bits, &runtime);
        if (0U != (notify_bits & AUDIO_APP_PLAYER_NOTIFY_MEDIA)) {
            audio_app_media_stop_process(&runtime);
        }
        if(0U != (notify_bits & AUDIO_APP_PLAYER_NOTIFY_COMMAND))
        {
            audio_app_player_commands_process(&runtime);
        }
        audio_app_comm_request_process(&runtime);
        audio_app_replacement_process(&runtime);
        audio_app_mp3_next_process(&runtime);
        audio_app_mp3_start_process(&runtime);
        audio_app_voice_synthesis_process(&runtime);
        audio_app_status_publish(&runtime);
        if(0U != voice_presentation_app_is_active())
        {
            ret = voice_presentation_app_process();
            if(PLATFORM_ERR_OK != ret)
            {
                plat_log_e("Voice presentation process failed, ret=%d",
                           (int32_t)ret);
            }
        }
    }
}

static void audio_app_decoder_task(void *p_parameter)
{
    audio_app_decode_command_t command;
    audio_pcm_block_t *p_block;
    mp3_decoder_service_status_t status;
    uint32_t completion_bits;
    uint8_t stopped;
    uint8_t uses_sd;

    (void)p_parameter;
    mp3_decoder_service_init(&audio_app_decoder_service);
    for(;;)
    {
        (void)xQueueReceive(audio_app_decode_command_queue, &command, portMAX_DELAY);
        if (0U != command.track_id) {
            command.source.p_ops     = &s_audio_app_storage_ops;
            command.source.p_context = &command.track_id;
        }
        uses_sd = (uint8_t)(&audio_app_fatfs_source_ops == command.source.p_ops);
        completion_bits = AUDIO_APP_PLAYER_NOTIFY_DECODE_DONE;
        stopped = (uint8_t)((0U != audio_app_decoder_is_cancelled()) ||
                  ((0U != uses_sd) &&
                   (0U == audio_app_sd_session_valid(command.sd_generation))));
        uint8_t has_sd_slot = 0U;
        status = MP3_DECODER_SERVICE_STATUS_OK;
        if (0U == stopped && 0U != uses_sd) {
            has_sd_slot = sd_card_presence_app_slot_try_acquire();
            if (0U == has_sd_slot) {
                plat_log_w("Audio SD card busy; TF upgrade owns the slot");
                status = MP3_DECODER_SERVICE_STATUS_IO;
            }
        }
        if(0U == stopped && MP3_DECODER_SERVICE_STATUS_OK == status)
        {
            if((0U != uses_sd) && (NULL != command.source.p_context))
            {
                ((audio_app_fatfs_source_t *)command.source.p_context)->sd_generation =
                    command.sd_generation;
            }
            status = mp3_decoder_service_start(&audio_app_decoder_service,
                                               &command.source, command.session_id);
            plat_log_i("Audio MP3 decoder start status=%u", (unsigned int)status);
        }
        if(MP3_DECODER_SERVICE_STATUS_OK != status)
        {
            completion_bits |= AUDIO_APP_PLAYER_NOTIFY_DECODE_ERROR;
        }
        while((0U == stopped) && (MP3_DECODER_SERVICE_STATUS_OK == status))
        {
            stopped = (uint8_t)((0U != audio_app_decoder_is_cancelled()) ||
                      ((0U != uses_sd) &&
                       (0U == audio_app_sd_session_valid(command.sd_generation))));
            if(0U != stopped)
            {
                break;
            }
            if(pdPASS != xQueueReceive(audio_app_free_queue, &p_block,
                                       pdMS_TO_TICKS(AUDIO_APP_DECODER_WAIT_MS)))
            {
                continue;
            }
            stopped = (uint8_t)((0U != audio_app_decoder_is_cancelled()) ||
                      ((0U != uses_sd) &&
                       (0U == audio_app_sd_session_valid(command.sd_generation))));
            if(0U != stopped)
            {
                audio_app_block_return(p_block);
                break;
            }
            status = mp3_decoder_service_process(&audio_app_decoder_service, p_block);
            stopped = (uint8_t)((0U != audio_app_decoder_is_cancelled()) ||
                      ((0U != uses_sd) &&
                       (0U == audio_app_sd_session_valid(command.sd_generation))));
            if(0U != stopped)
            {
                audio_app_block_return(p_block);
                break;
            }
            if(MP3_DECODER_SERVICE_STATUS_PCM_READY == status)
            {
                if (pdPASS != audio_app_ready_block_send(p_block, 1U)) {
                    audio_app_block_return(p_block);
                    status = MP3_DECODER_SERVICE_STATUS_IO;
                    completion_bits |= AUDIO_APP_PLAYER_NOTIFY_DECODE_ERROR;
                    break;
                }
                (void)xTaskNotify(audio_app_player_task_handle,
                                  AUDIO_APP_PLAYER_NOTIFY_PCM_READY, eSetBits);
                status = MP3_DECODER_SERVICE_STATUS_OK;
            }
            else
            {
                audio_app_block_return(p_block);
                if(MP3_DECODER_SERVICE_STATUS_AGAIN == status)
                {
                    vTaskDelay(1U);
                    status = MP3_DECODER_SERVICE_STATUS_OK;
                }
                else if(MP3_DECODER_SERVICE_STATUS_EOF == status)
                {
                    completion_bits |= AUDIO_APP_PLAYER_NOTIFY_DECODE_EOF;
                    break;
                }
                else
                {
                    completion_bits |= AUDIO_APP_PLAYER_NOTIFY_DECODE_ERROR;
                    break;
                }
            }
        }
        /* Only the decoder closes its file, before publishing completion. */
        mp3_decoder_service_stop(&audio_app_decoder_service);
        if (0U != has_sd_slot) {
            sd_card_presence_app_slot_release();
        }
        taskENTER_CRITICAL();
        audio_app_decoder_last_status = status;
        audio_app_decoder_finished_session = command.session_id;
        taskEXIT_CRITICAL();
        (void)xTaskNotify(audio_app_player_task_handle, completion_bits, eSetBits);
        plat_log_i("Audio decoder stack min free=%lu words",
                   (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    }
}

platform_err_t audio_playback_app_init(const qspi_access_t *p_storage_access)
{
    uint32_t block_index;
    audio_pcm_block_t *p_block;

    if (NULL != p_storage_access &&
        (NULL == p_storage_access->pf_lock || NULL == p_storage_access->pf_unlock)) {
        return PLATFORM_ERR_PARAM;
    }

    audio_app_free_queue = xQueueCreateStatic(
        AUDIO_APP_PCM_BLOCK_COUNT,
        sizeof(audio_pcm_block_t *),
        audio_app_free_queue_storage,
        &audio_app_free_queue_control);
    audio_app_ready_queue = xQueueCreateStatic(
        AUDIO_APP_PCM_BLOCK_COUNT,
        sizeof(audio_pcm_block_t *),
        audio_app_ready_queue_storage,
        &audio_app_ready_queue_control);
    audio_app_player_command_queue = xQueueCreateStatic(
        AUDIO_APP_PLAYER_COMMAND_COUNT,
        sizeof(audio_app_player_command_t),
        audio_app_player_command_queue_storage,
        &audio_app_player_command_queue_control);
    audio_app_decode_command_queue = xQueueCreateStatic(
        AUDIO_APP_DECODE_COMMAND_COUNT,
        sizeof(audio_app_decode_command_t),
        audio_app_decode_command_queue_storage,
        &audio_app_decode_command_queue_control);
    p_audio_app_voice_tx_done = xSemaphoreCreateBinaryStatic(&s_audio_app_voice_tx_control);
    p_comm_request_mutex      = xSemaphoreCreateMutexStatic(&s_comm_request_mutex);

    if ((NULL == audio_app_free_queue) || (NULL == audio_app_ready_queue) ||
        (NULL == audio_app_player_command_queue) || (NULL == audio_app_decode_command_queue) ||
        (NULL == p_audio_app_voice_tx_done) || (NULL == p_comm_request_mutex)) {
        return PLATFORM_ERR_HW;
    }

    for(block_index = 0U;
        block_index < AUDIO_APP_PCM_BLOCK_COUNT;
        block_index++)
    {
        p_block = &audio_app_pcm_blocks[block_index];
        if(pdPASS != xQueueSend(audio_app_free_queue, &p_block, 0U))
        {
            return PLATFORM_ERR_HW;
        }
    }

    p_audio_app_storage_access = p_storage_access;
    audio_app_decoder_task_handle = xTaskCreateStatic(
        audio_app_decoder_task,
        "mp3_decode",
        AUDIO_APP_DECODER_STACK_WORDS,
        NULL,
        AUDIO_APP_DECODER_PRIORITY,
        audio_app_decoder_stack,
        &audio_app_decoder_task_control);
    audio_app_player_task_handle = xTaskCreateStatic(
        audio_app_player_task,
        "audio_player",
        AUDIO_APP_PLAYER_STACK_WORDS,
        NULL,
        AUDIO_APP_PLAYER_PRIORITY,
        audio_app_player_stack,
        &audio_app_player_task_control);
    if((NULL == audio_app_decoder_task_handle) ||
       (NULL == audio_app_player_task_handle))
    {
        return PLATFORM_ERR_HW;
    }
    return PLATFORM_ERR_OK;
}

static platform_err_t audio_app_mp3_enqueue(const audio_app_player_command_t *p_command) {
    if (NULL == p_command || NULL == audio_app_player_command_queue ||
        NULL == audio_app_player_task_handle) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U != audio_app_local_media_active() ||
        pdPASS != xQueueSend(audio_app_player_command_queue, p_command, 0U)) {
        return PLATFORM_ERR_BUSY;
    }
    (void)xTaskNotify(audio_app_player_task_handle, AUDIO_APP_PLAYER_NOTIFY_COMMAND, eSetBits);
    return PLATFORM_ERR_OK;
}

static bool audio_app_rtc_can_submit(bool qspi) {
    taskENTER_CRITICAL();
    const bool idle = AUDIO_PLAYER_SERVICE_STATE_IDLE ==
                          audio_player_service_state_get(&audio_app_player_service) &&
                      0U == audio_app_decoder_inflight &&
                      0U != audio_app_media_allows_play(AUDIO_PLAYBACK_ORIGIN_RTC) &&
                      (!qspi || AUDIO_APP_MEDIA_QSPI_EDIT != s_media_owner);
    taskEXIT_CRITICAL();
    if (!idle || 0U != uxQueueMessagesWaiting(audio_app_player_command_queue) ||
        pdTRUE != xSemaphoreTake(p_comm_request_mutex, 0U)) {
        return false;
    }
    const bool comm_idle = 0U == s_comm_request_pending;
    (void)xSemaphoreGive(p_comm_request_mutex);
    return comm_idle;
}

audio_playback_status_t audio_playback_app_status_get(void) {
    taskENTER_CRITICAL();
    const audio_playback_status_t status = s_playback_status;
    taskEXIT_CRITICAL();
    return status;
}

platform_err_t audio_playback_app_play_control(audio_playback_mode_t   mode,
                                               uint32_t                track_id,
                                               audio_playback_origin_t origin) {
    if (AUDIO_PLAYBACK_ORIGIN_COMM != origin &&
        (AUDIO_PLAYBACK_ORIGIN_RTC != origin || AUDIO_PLAYBACK_MODE_SINGLE != mode)) {
        return PLATFORM_ERR_PARAM;
    }
    audio_app_player_command_type_t type = AUDIO_APP_PLAYER_COMMAND_PLAY_MP3;
    switch (mode) {
        case AUDIO_PLAYBACK_MODE_SINGLE:
            break;
        case AUDIO_PLAYBACK_MODE_LOOP:
            type = AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_LOOP;
            break;
        case AUDIO_PLAYBACK_MODE_SEQUENCE:
            type = AUDIO_APP_PLAYER_COMMAND_PLAY_STORED_SEQUENCE;
            break;
        default:
            return PLATFORM_ERR_PARAM;
    }
    if ((0U == track_id) != (AUDIO_PLAYBACK_MODE_SEQUENCE == mode)) {
        return PLATFORM_ERR_PARAM;
    }
    if (NULL == p_audio_app_storage_access) {
        return PLATFORM_ERR_HW;
    }
    const audio_app_player_command_t command = {
        .type     = type,
        .track_id = track_id,
        .origin   = origin,
    };
    if (AUDIO_PLAYBACK_ORIGIN_RTC == origin) {
        if (NULL == audio_app_player_command_queue || NULL == p_comm_request_mutex) {
            return PLATFORM_ERR_HW;
        }
        return audio_app_rtc_can_submit(true) ? audio_app_mp3_enqueue(&command) : PLATFORM_ERR_BUSY;
    }
    return audio_app_comm_request_submit(&command, NULL);
}

platform_err_t audio_playback_app_play(
    const audio_data_source_t *p_source)
{
    audio_app_player_command_t command;
    platform_err_t result;
    uint32_t sd_generation = 0U;
    uint8_t present;

    if((NULL == p_source) || (NULL == p_source->p_ops) ||
       (NULL == audio_app_player_command_queue) ||
       (NULL == audio_app_player_task_handle))
    {
        return PLATFORM_ERR_PARAM;
    }
    if(&audio_app_fatfs_source_ops == p_source->p_ops)
    {
        result = audio_app_sd_start_check("request");
        if(PLATFORM_ERR_OK != result)
        {
            return result;
        }
        result = sd_card_presence_app_snapshot_get(&present, &sd_generation);
        if(PLATFORM_ERR_OK != result)
        {
            return result;
        }
        if(0U == present)
        {
            return PLATFORM_ERR_HW;
        }
    }
    memset(&command, 0, sizeof(command));
    command.type = AUDIO_APP_PLAYER_COMMAND_PLAY_MP3;
    command.source = *p_source;
    command.sd_generation = sd_generation;
    return audio_app_mp3_enqueue(&command);
}

platform_err_t audio_playback_app_play_default(void)
{
    return audio_playback_app_play(&audio_app_default_source);
}

platform_err_t audio_playback_app_voice_request(
    const audio_playback_voice_request_t *p_request) {
    if ((NULL == p_request) || (NULL == p_request->p_text) ||
        ((uint32_t)p_request->origin >= AUDIO_PLAYBACK_ORIGIN_NUM) ||
        (0U == p_request->text_size) ||
        (p_request->text_size > AUDIO_PLAYBACK_APP_VOICE_TEXT_MAX_BYTES) ||
        (p_request->caption_size > AUDIO_PLAYBACK_APP_CAPTION_MAX_BYTES) ||
        (p_request->caption_cycles > HUB_DISPLAY_APP_SCROLL_CYCLES_MAX) ||
        ((0U != p_request->caption_size) &&
         (NULL == p_request->p_caption_gbk)) ||
        (p_request->repeat_count > AUDIO_PLAYER_VOICE_REPEAT_MAX) ||
        (NULL == audio_app_player_command_queue) ||
        (NULL == audio_app_player_task_handle)) {
        return PLATFORM_ERR_PARAM;
    }

    audio_app_player_command_t command = {
        .type               = AUDIO_APP_PLAYER_COMMAND_PLAY_VOICE_SYNTHESIS,
        .voice_encoding     = p_request->encoding,
        .voice_text_size    = p_request->text_size,
        .caption_size       = p_request->caption_size,
        .caption_cycles     = p_request->caption_cycles,
        .voice_only         = p_request->voice_only,
        .voice_repeat_count = p_request->repeat_count,
        .origin             = p_request->origin,
    };
    if (AUDIO_PLAYBACK_ORIGIN_COMM == p_request->origin) {
        if (NULL != p_request->pf_complete) {
            return PLATFORM_ERR_PARAM;
        }
        command.voice_slot = AUDIO_APP_COMM_VOICE_SLOT;
        return audio_app_comm_request_submit(&command, p_request);
    }
    if (AUDIO_PLAYBACK_ORIGIN_PIR == p_request->origin &&
        0U != audio_app_comm_request_peek(NULL, NULL)) {
        return PLATFORM_ERR_BUSY;
    }
    if (AUDIO_PLAYBACK_ORIGIN_RTC == p_request->origin &&
        (NULL == p_comm_request_mutex || !audio_app_rtc_can_submit(false))) {
        return PLATFORM_ERR_BUSY;
    }

    uint8_t slot = AUDIO_APP_LOCAL_VOICE_SLOT_COUNT;
    taskENTER_CRITICAL();
    const audio_player_service_state_t state = audio_player_service_state_get(
        &audio_app_player_service);
    const uint8_t pir_blocked  = (AUDIO_PLAYBACK_ORIGIN_PIR == p_request->origin &&
                                  AUDIO_PLAYER_SERVICE_STATE_IDLE != state &&
                                  (AUDIO_PLAYBACK_ORIGIN_PIR == s_active_origin ||
                                   AUDIO_PLAYBACK_ORIGIN_COMM == s_active_origin));
    const uint8_t media_prompt = (AUDIO_PLAYBACK_ORIGIN_MEDIA == p_request->origin);
    const uint8_t prompt = (AUDIO_PLAYBACK_ORIGIN_LOCAL == p_request->origin || 0U != media_prompt);
    if (0U == pir_blocked && 0U != audio_app_media_allows_play(p_request->origin) &&
        (0U == prompt || (0U == s_voice_slots[0U].reserved && 0U == s_voice_slots[1U].reserved))) {
        for (uint8_t index = 0U; index < AUDIO_APP_LOCAL_VOICE_SLOT_COUNT; ++index) {
            if (0U == s_voice_slots[index].reserved) {
                s_voice_slots[index].reserved = 1U;
                slot                          = index;
                break;
            }
        }
    }
    taskEXIT_CRITICAL();
    if (AUDIO_APP_LOCAL_VOICE_SLOT_COUNT == slot) {
        return PLATFORM_ERR_BUSY;
    }

    audio_app_voice_slot_t *p_slot = &s_voice_slots[slot];
    p_slot->pf_complete            = p_request->pf_complete;
    memcpy(p_slot->text, p_request->p_text, p_request->text_size);
    if (0U != p_request->caption_size) {
        memcpy(p_slot->caption, p_request->p_caption_gbk, p_request->caption_size);
    }
    command.voice_slot = slot;
    if (pdPASS != xQueueSend(audio_app_player_command_queue, &command, 0U)) {
        audio_app_voice_slot_release(p_slot);
        return PLATFORM_ERR_BUSY;
    }
    (void)xTaskNotify(audio_app_player_task_handle,
                      AUDIO_APP_PLAYER_NOTIFY_COMMAND, eSetBits);
    return PLATFORM_ERR_OK;
}

platform_err_t
audio_playback_app_voice_speak(bsp_voice_synthesis_encoding_t encoding,
                               const uint8_t                 *p_text,
                               uint16_t                       text_size) {
    const audio_playback_voice_request_t request = {
        .encoding     = encoding,
        .p_text       = p_text,
        .text_size    = text_size,
        .repeat_count = 1U,
        .voice_only   = 1U,
    };

    return audio_playback_app_voice_request(&request);
}

platform_err_t audio_playback_app_stop(void) {
    audio_app_player_command_t command;

    if ((NULL == audio_app_player_command_queue) || (NULL == p_comm_request_mutex) ||
        (NULL == audio_app_player_task_handle)) {
        return PLATFORM_ERR_HW;
    }
    if (0U != audio_app_local_media_active()) {
        return PLATFORM_ERR_BUSY;
    }
    memset(&command, 0, sizeof(command));
    command.type = AUDIO_APP_PLAYER_COMMAND_STOP;
    (void)xSemaphoreTake(p_comm_request_mutex, portMAX_DELAY);
    if (pdPASS != xQueueSend(audio_app_player_command_queue, &command, 0U)) {
        (void)xSemaphoreGive(p_comm_request_mutex);
        return PLATFORM_ERR_BUSY;
    }
    /* A later COMM request may still start after this ordered stop. */
    s_comm_request_pending = 0U;
    (void)xSemaphoreGive(p_comm_request_mutex);
    (void)xTaskNotify(audio_app_player_task_handle,
                      AUDIO_APP_PLAYER_NOTIFY_COMMAND,
                      eSetBits);
    return PLATFORM_ERR_OK;
}

uint8_t audio_playback_app_media_begin(void) {
    taskENTER_CRITICAL();
    if (AUDIO_APP_MEDIA_REMOTE == s_media_owner || AUDIO_APP_MEDIA_QSPI_EDIT == s_media_owner) {
        taskEXIT_CRITICAL();
        return 0U;
    }
    s_media_owner        = AUDIO_APP_MEDIA_LOCAL;
    s_media_stop_pending = (NULL != audio_app_player_task_handle);
    taskEXIT_CRITICAL();
    /* A separate notification can interrupt playback even if its command queue is full. */
    if (NULL != audio_app_player_task_handle) {
        (void)xTaskNotify(audio_app_player_task_handle, AUDIO_APP_PLAYER_NOTIFY_MEDIA, eSetBits);
    }
    return 1U;
}

uint8_t audio_playback_app_media_ready(void) {
    taskENTER_CRITICAL();
    const uint8_t ready = (AUDIO_APP_MEDIA_LOCAL == s_media_owner && 0U == s_media_stop_pending &&
                           0U == audio_app_decoder_inflight);
    taskEXIT_CRITICAL();
    return ready;
}

void audio_playback_app_media_end(void) {
    taskENTER_CRITICAL();
    if (AUDIO_APP_MEDIA_LOCAL == s_media_owner) {
        s_media_owner        = AUDIO_APP_MEDIA_NONE;
        s_media_stop_pending = 0U;
    }
    taskEXIT_CRITICAL();
}

uint8_t audio_playback_app_remote_media_try_begin(void) {
    taskENTER_CRITICAL();
    const uint8_t ready = (AUDIO_APP_MEDIA_NONE == s_media_owner);
    if (0U != ready) {
        s_media_owner = AUDIO_APP_MEDIA_REMOTE;
    }
    taskEXIT_CRITICAL();
    return ready;
}

uint8_t audio_playback_app_qspi_edit_try_begin(void) {
    taskENTER_CRITICAL();
    const uint8_t ready = (AUDIO_APP_MEDIA_NONE == s_media_owner && 0U == s_qspi_decoder_inflight &&
                           0U == s_playback_status.track_id);
    if (0U != ready) {
        s_media_owner = AUDIO_APP_MEDIA_QSPI_EDIT;
    }
    taskEXIT_CRITICAL();
    return ready;
}

uint8_t audio_playback_app_qspi_erase_allowed(void) {
    uint8_t allowed = 0U;
    taskENTER_CRITICAL();
    if (0U == s_qspi_decoder_inflight) {
        allowed = 1U;
    } else if (0U == audio_app_decoder_cancelled && 0U != s_ready_pcm_refilled &&
               AUDIO_APP_QSPI_ERASE_MIN_READY_MS <= s_ready_pcm_ms) {
        /* Only count queued PCM; the DMA halves add headroom but are not part of the grant. */
        s_ready_pcm_refilled = 0U;
        allowed              = 1U;
    }
    taskEXIT_CRITICAL();
    return allowed;
}

void audio_playback_app_remote_media_end(void) {
    taskENTER_CRITICAL();
    if (AUDIO_APP_MEDIA_REMOTE == s_media_owner || AUDIO_APP_MEDIA_QSPI_EDIT == s_media_owner) {
        s_media_owner = AUDIO_APP_MEDIA_NONE;
    }
    taskEXIT_CRITICAL();
}

void audio_playback_app_outputs_set(uint8_t features, uint8_t led_mode) {
    taskENTER_CRITICAL();
    s_output_features = features;
    s_output_led_mode = led_mode;
    taskEXIT_CRITICAL();
}

uint8_t audio_playback_app_is_playing(void) {
    taskENTER_CRITICAL();
    const audio_player_service_state_t state =
        audio_player_service_state_get(&audio_app_player_service);
    taskEXIT_CRITICAL();
    return (AUDIO_PLAYER_SERVICE_STATE_PREPARING == state) ||
           (AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344 == state) ||
           (AUDIO_PLAYER_SERVICE_STATE_PLAYING_VOICE_SYNTHESIS == state) ||
           (AUDIO_PLAYER_SERVICE_STATE_EMERGENCY == state);
}

platform_err_t audio_playback_app_emergency_set(uint8_t is_active)
{
    audio_app_player_command_t command;

    if((is_active > 1U) || (NULL == audio_app_player_command_queue) ||
       (NULL == audio_app_player_task_handle))
    {
        return PLATFORM_ERR_PARAM;
    }
    memset(&command, 0, sizeof(command));
    command.type = AUDIO_APP_PLAYER_COMMAND_EMERGENCY;
    command.emergency_active = is_active;
    if(pdPASS != xQueueSend(audio_app_player_command_queue, &command, 0U))
    {
        return PLATFORM_ERR_BUSY;
    }
    (void)xTaskNotify(audio_app_player_task_handle,
                      AUDIO_APP_PLAYER_NOTIFY_COMMAND,
                      eSetBits);
    return PLATFORM_ERR_OK;
}
