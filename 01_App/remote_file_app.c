/**
 **************************************************************************************************
 *@file               :   remote_file_app.c
 *@brief              :   Run remote firmware upgrades and MP3 transfers.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "remote_file_app.h"
#include "audio_catalog_service.h"
#include "audio_import_app.h"
#include "audio_playback_app.h"
#include "firmware_upgrade_app.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "storage_filesystem_service.h"

/* define ---------------------------------------------------------------------------------------*/
#define REMOTE_FILE_BLOCK_TIMEOUT_MS (3000U)
#define REMOTE_FILE_ATTEMPTS (4U)
#define REMOTE_FILE_READ_TIMEOUT_MS (30000U)
#define REMOTE_FILE_QSPI_LOCK_TIMEOUT_MS (30000U)
#define REMOTE_FILE_ERASE_WAIT_MS (300000U)
#define REMOTE_FILE_WAIT_REPORT_MS (5000U)
#define REMOTE_FILE_RESULT_TIMEOUT_MS (3000U)
#define REMOTE_FILE_REBOOT_DELAY_MS (1000U)
#define REMOTE_FILE_MP3_FREE_MARGIN_BYTES (16U * 1024U)
#define REMOTE_FILE_RX_QUEUE_DEPTH (2U)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum REMOTE_FILE_STAGE_T {
    REMOTE_FILE_IDLE = 0U,
    REMOTE_FILE_HEADER,
    REMOTE_FILE_IMAGE,
    REMOTE_FILE_MP3_OPEN,
    REMOTE_FILE_MP3_RECEIVE,
    REMOTE_FILE_MP3_WRITE,
    REMOTE_FILE_MP3_REOPEN,
    REMOTE_FILE_MP3_VERIFY,
    REMOTE_FILE_MP3_PUBLISH,
    REMOTE_FILE_MP3_CLEANUP,
    REMOTE_FILE_REPORT_RESULT,
    REMOTE_FILE_REBOOT_WAIT,
} remote_file_stage_t;

typedef enum REMOTE_FILE_TX_T {
    REMOTE_FILE_TX_IDLE = 0U,
    REMOTE_FILE_TX_PENDING,
    REMOTE_FILE_TX_SENT,
} remote_file_tx_t;

typedef struct REMOTE_FILE_MESSAGE_T {
    uint8_t  payload[PROTO_FILE_MAX_PAYLOAD];
    uint32_t session;
    uint32_t connection; /* Zero denotes the modem; Wi-Fi uses a TCP connection generation. */
    uint16_t size;
    uint8_t  command;
} remote_file_message_t;

typedef struct REMOTE_FILE_SESSION_T {
    remote_file_stage_t   stage;
    proto_file_result_t   result;
    uint32_t              id;
    uint32_t              connection;
    uint32_t              size;
    uint32_t              offset;
    uint32_t              read_started_ms;
    uint32_t              sent_ms;
    uint32_t              erase_wait_started_ms;
    uint32_t              erase_last_progress_ms;
    uint32_t              erase_wait_report_ms;
    uint32_t              result_stage_started_ms;
    uint32_t              mp3_crc;
    uint32_t              mp3_readback_crc;
    uint32_t              mp3_readback_bytes;
    uint32_t              mp3_io_started_ms;
    uint32_t              mp3_started_ms;
    uint32_t              mp3_link_ms;
    uint32_t              mp3_write_ms;
    uint32_t              mp3_verify_started_ms;
    uint32_t              mp3_verify_ms;
    uint32_t              mp3_id;
    uint32_t              mp3_expected_crc;
    audio_catalog_title_t mp3_title;
    uint16_t              requested;
    uint16_t              mp3_block_size;
    uint8_t               attempts;
    uint8_t               read_pending;
    uint8_t               read_timed_out;
    uint8_t               erase_waiting;
    uint8_t               type;
    uint8_t               mp3_writer_open;
    uint8_t               mp3_reader_open;
    uint8_t               mp3_temp_used;
    uint8_t               mp3_cleanup_warned;
} remote_file_session_t;

/* variables ------------------------------------------------------------------------------------*/
/* Leave room for a DATA and a competing START; each task owns its working copy. */
static StaticQueue_t s_rx_control;
static uint8_t       s_rx_storage[REMOTE_FILE_RX_QUEUE_DEPTH * sizeof(remote_file_message_t)];
static QueueHandle_t p_rx_queue;
static remote_file_message_t   s_modem_incoming;
static remote_file_message_t   s_wifi_incoming;
static remote_file_message_t   s_message;
static remote_file_session_t   s_session;
static remote_file_send_t      pf_modem_send_frame;
static remote_file_wifi_send_t pf_wifi_send_frame;
static qspi_access_t           s_mp3_lock;
/* Media task owns one block until its write finishes; also used for readback. */
static uint8_t s_mp3_block[PROTO_FILE_BLOCK_BYTES];
static uint8_t s_active;
static uint8_t s_modem_active;
/* The link callback updates TX state; the media task owns the session stage. */
static remote_file_tx_t s_result_tx;

/* private functions ----------------------------------------------------------------------------*/
static void remote_file_set_active(uint8_t active) {
    taskENTER_CRITICAL();
    s_active       = active;
    s_modem_active = (0U != active && 0U == s_session.connection);
    taskEXIT_CRITICAL();
}

static remote_file_tx_t remote_file_tx_state(void) {
    taskENTER_CRITICAL();
    const remote_file_tx_t state = s_result_tx;
    taskEXIT_CRITICAL();
    return state;
}

static void remote_file_tx_set(remote_file_tx_t state) {
    taskENTER_CRITICAL();
    s_result_tx = state;
    taskEXIT_CRITICAL();
}

static void remote_file_report_sent(platform_err_t result) {
    remote_file_tx_set((PLATFORM_ERR_OK == result) ? REMOTE_FILE_TX_SENT : REMOTE_FILE_TX_IDLE);
}

static platform_err_t remote_file_send(uint8_t               command,
                                       uint32_t              id,
                                       uint32_t              connection,
                                       const uint8_t        *p_data,
                                       uint16_t              size,
                                       remote_file_tx_done_t pf_done) {
    uint8_t      frame[PROTO_FILE_OVERHEAD + 6U] = {0};
    const size_t length = proto_file_encode(command, id, p_data, size, frame, sizeof(frame));
    if (0U == length) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U != connection) {
        return (NULL != pf_wifi_send_frame)
                   ? pf_wifi_send_frame(connection, frame, (uint16_t)length, pf_done)
                   : PLATFORM_ERR_HW;
    }
    return (NULL != pf_modem_send_frame) ? pf_modem_send_frame(frame, (uint16_t)length, pf_done)
                                         : PLATFORM_ERR_HW;
}

static void remote_file_finish(proto_file_result_t result) {
    s_session.stage                   = REMOTE_FILE_REPORT_RESULT;
    s_session.result                  = result;
    s_session.result_stage_started_ms = plat_tick_get_ms();
    remote_file_tx_set(REMOTE_FILE_TX_IDLE);
    plat_log_i("REMOTE_FILE result=%u bytes=%lu/%lu stack_free=%lu words", (unsigned int)result,
               (unsigned long)s_session.offset, (unsigned long)s_session.size,
               (unsigned long)uxTaskGetStackHighWaterMark(NULL));
}

static void remote_file_release(void) {
    s_session.stage = REMOTE_FILE_IDLE;
    audio_playback_app_remote_media_end();
    remote_file_set_active(0U);
}

static void remote_file_reboot(uint8_t result_sent) {
    plat_log_i("REMOTE_FILE rebooting into Boot; result sent=%u", (unsigned int)result_sent);
    plat_system_reset();
}

static void remote_file_report_poll(uint32_t now_ms) {
    const remote_file_tx_t tx     = remote_file_tx_state();
    const uint8_t          reboot = (PROTO_FILE_TYPE_FIRMWARE == s_session.type &&
                                     PROTO_FILE_OK == s_session.result);
    if (REMOTE_FILE_TX_SENT == tx) {
        if (0U == reboot) {
            remote_file_release();
        } else {
            s_session.stage                   = REMOTE_FILE_REBOOT_WAIT;
            s_session.result_stage_started_ms = now_ms;
        }
        return;
    }
    if ((now_ms - s_session.result_stage_started_ms) >= REMOTE_FILE_RESULT_TIMEOUT_MS) {
        if (0U != reboot) {
            remote_file_reboot(0U);
            return;
        }
        /* Do not reuse the callback state while a link send can still complete. */
        if (REMOTE_FILE_TX_PENDING != remote_file_tx_state()) {
            remote_file_release();
        }
        return;
    }

    if (REMOTE_FILE_TX_IDLE == tx) {
        const uint8_t result = (uint8_t)s_session.result;
        remote_file_tx_set(REMOTE_FILE_TX_PENDING);
        if (PLATFORM_ERR_OK != remote_file_send(PROTO_FILE_RESULT, s_session.id,
                                                s_session.connection, &result, sizeof(result),
                                                remote_file_report_sent)) {
            remote_file_tx_set(REMOTE_FILE_TX_IDLE);
        }
    }
}

static uint32_t remote_file_mp3_crc32(uint32_t crc, const uint8_t *p_data, uint32_t size) {
    for (uint32_t i = 0U; i < size; ++i) {
        crc ^= p_data[i];
        for (uint32_t bit = 0U; bit < 8U; ++bit) {
            crc = (crc >> 1U) ^ ((0U != (crc & 1U)) ? 0xEDB88320UL : 0U);
        }
    }
    return crc;
}

static void remote_file_request_block(uint16_t size, uint32_t now_ms) {
    uint8_t payload[6U] = {0};
    proto_file_put_u32(payload, s_session.offset);
    proto_file_put_u16(&payload[4U], size);
    if (PLATFORM_ERR_OK == remote_file_send(PROTO_FILE_READ, s_session.id, s_session.connection,
                                            payload, sizeof(payload), NULL)) {
        if (0U == s_session.read_pending) {
            s_session.read_pending    = 1U;
            s_session.read_started_ms = now_ms;
        }
        ++s_session.attempts;
        s_session.requested = size;
        s_session.sent_ms   = now_ms;
    }
}

static platform_err_t remote_file_read(void *p_context, uint8_t *p_data, uint32_t size) {
    (void)p_context;
    if (NULL == p_data || 0U == size || size > PROTO_FILE_BLOCK_BYTES ||
        s_session.offset > s_session.size || size > s_session.size - s_session.offset) {
        return PLATFORM_ERR_PARAM;
    }
    const uint32_t now_ms = plat_tick_get_ms();
    if (0U != s_session.erase_waiting) {
        plat_log_i("REMOTE_FILE erase ready after %lu ms",
                   (unsigned long)(now_ms - s_session.erase_wait_started_ms));
        s_session.erase_waiting = 0U;
    }
    if (0U == s_session.read_pending) {
        s_session.read_pending    = 1U;
        s_session.read_started_ms = now_ms;
    }
    if (PROTO_FILE_DATA == s_message.command && s_session.id == s_message.session &&
        s_session.connection == s_message.connection && 0U != s_session.attempts &&
        s_session.requested == size && size + 4U == s_message.size &&
        proto_file_get_u32(s_message.payload) == s_session.offset) {
        memcpy(p_data, &s_message.payload[4U], size);
        s_session.offset += size;
        s_session.attempts     = 0U;
        s_session.read_pending = 0U;
        s_message.command      = 0U;
        return PLATFORM_ERR_OK;
    }
    if ((now_ms - s_session.read_started_ms) >= REMOTE_FILE_READ_TIMEOUT_MS) {
        s_session.read_timed_out = 1U;
        return PLATFORM_ERR_TIMEOUT;
    }
    if (0U != s_session.attempts && (now_ms - s_session.sent_ms) < REMOTE_FILE_BLOCK_TIMEOUT_MS) {
        return PLATFORM_ERR_BUSY;
    }
    if (s_session.attempts >= REMOTE_FILE_ATTEMPTS) {
        s_session.read_timed_out = 1U;
        return PLATFORM_ERR_TIMEOUT;
    }

    remote_file_request_block((uint16_t)size, now_ms);
    return PLATFORM_ERR_BUSY;
}

static uint8_t remote_file_mp3_start_valid(uint32_t size, audio_catalog_title_t *p_title) {
    if (NULL == p_title || 0U == size || s_message.size <= PROTO_FILE_START_MP3_IMPORT_PREFIX ||
        0U == proto_file_get_u32(&s_message.payload[5U])) {
        return 0U;
    }
    const uint16_t title_size = s_message.size - PROTO_FILE_START_MP3_IMPORT_PREFIX;
    audio_catalog_title_set(p_title, &s_message.payload[PROTO_FILE_START_MP3_IMPORT_PREFIX],
                            title_size);
    return p_title->size == title_size;
}

static void remote_file_start(uint8_t local_busy, uint8_t storage_ready) {
    if (REMOTE_FILE_IDLE != s_session.stage && s_session.id == s_message.session &&
        s_session.connection == s_message.connection) {
        return;
    }
    const uint32_t        size   = proto_file_get_u32(&s_message.payload[1U]);
    const uint8_t         type   = s_message.payload[0U];
    audio_catalog_title_t title  = {0};
    uint8_t               result = PROTO_FILE_OK;
    if (0U != local_busy || REMOTE_FILE_IDLE != s_session.stage) {
        result = PROTO_FILE_BUSY;
    } else if (PROTO_FILE_TYPE_MP3_IMPORT == type) {
        if (0U == remote_file_mp3_start_valid(size, &title)) {
            result = PROTO_FILE_INVALID;
        } else if (0U == storage_ready || NULL == s_mp3_lock.pf_lock) {
            result = PROTO_FILE_STORAGE_ERROR;
        } else if (0U == audio_playback_app_qspi_edit_try_begin()) {
            result = PROTO_FILE_BUSY;
        }
    } else if (PROTO_FILE_TYPE_FIRMWARE != type ||
               PROTO_FILE_START_FIRMWARE_BYTES != s_message.size ||
               0U == firmware_upgrade_app_package_size_valid(size)) {
        result = PROTO_FILE_UNSUPPORTED;
    } else if (0U == storage_ready) {
        result = PROTO_FILE_STORAGE_ERROR;
    } else if (0U == audio_playback_app_remote_media_try_begin()) {
        result = PROTO_FILE_BUSY;
    }
    if (PROTO_FILE_OK != result) {
        /* A busy reply to a competing session is best effort and cannot stall the owner. */
        const platform_err_t ret = remote_file_send(PROTO_FILE_RESULT, s_message.session,
                                                    s_message.connection, &result, sizeof(result),
                                                    NULL);
        if (PLATFORM_ERR_OK != ret) {
            plat_log_w("REMOTE_FILE unable to reply to start: ret=%u", (unsigned int)ret);
        }
        return;
    }

    memset(&s_session, 0, sizeof(s_session));
    s_session.id                = s_message.session;
    s_session.connection        = s_message.connection;
    s_session.size              = size;
    s_session.type              = type;
    s_session.stage             = (PROTO_FILE_TYPE_MP3_IMPORT == type) ? REMOTE_FILE_MP3_OPEN
                                                                       : REMOTE_FILE_HEADER;
    s_session.mp3_crc           = UINT32_MAX;
    s_session.mp3_readback_crc  = UINT32_MAX;
    s_session.mp3_io_started_ms = plat_tick_get_ms();
    if (PROTO_FILE_TYPE_MP3_IMPORT == type) {
        s_session.mp3_started_ms   = s_session.mp3_io_started_ms;
        s_session.mp3_id           = proto_file_get_u32(&s_message.payload[5U]);
        s_session.mp3_expected_crc = proto_file_get_u32(&s_message.payload[9U]);
        s_session.mp3_title        = title;
    }
    remote_file_set_active(1U);
    plat_log_i("REMOTE_FILE started: session=%08lX bytes=%lu", (unsigned long)s_session.id,
               (unsigned long)size);
}

static void remote_file_mp3_stage(remote_file_stage_t stage) {
    s_session.stage             = stage;
    s_session.mp3_io_started_ms = plat_tick_get_ms();
}

static void remote_file_mp3_finish(proto_file_result_t result) {
    if (0U == s_session.mp3_temp_used) {
        remote_file_finish(result);
    } else {
        s_session.result = result;
        remote_file_mp3_stage(REMOTE_FILE_MP3_CLEANUP);
    }
}

static uint16_t remote_file_mp3_next_size(void) {
    const uint32_t remaining = s_session.size - s_session.offset;
    return (uint16_t)((remaining < PROTO_FILE_BLOCK_BYTES) ? remaining : PROTO_FILE_BLOCK_BYTES);
}

static void remote_file_mp3_receive(void) {
    const uint16_t       size = remote_file_mp3_next_size();
    const platform_err_t ret  = remote_file_read(NULL, s_mp3_block, size);
    if (PLATFORM_ERR_OK == ret) {
        s_session.mp3_link_ms += plat_tick_get_ms() - s_session.read_started_ms;
        s_session.mp3_crc = remote_file_mp3_crc32(s_session.mp3_crc, s_mp3_block, size);
        if (s_session.offset == s_session.size &&
            s_session.mp3_expected_crc != ~s_session.mp3_crc) {
            plat_log_e("REMOTE_FILE MP3 source_crc_mismatch id=%lu expected=%08lX actual=%08lX",
                       (unsigned long)s_session.mp3_id, (unsigned long)s_session.mp3_expected_crc,
                       (unsigned long)~s_session.mp3_crc);
            remote_file_mp3_finish(PROTO_FILE_INVALID);
            return;
        }
        s_session.mp3_block_size = size;
        remote_file_mp3_stage(REMOTE_FILE_MP3_WRITE);
        if (0U != s_session.connection && s_session.offset < s_session.size) {
            /* Overlap one Wi-Fi reply with storage; a busy TX queue falls back to RECEIVE. */
            remote_file_request_block(remote_file_mp3_next_size(), plat_tick_get_ms());
        }
    } else if (PLATFORM_ERR_BUSY != ret) {
        remote_file_mp3_finish((PLATFORM_ERR_TIMEOUT == ret) ? PROTO_FILE_TIMEOUT
                                                             : PROTO_FILE_INVALID);
    }
}

/* The media task holds the shared filesystem lock for each storage step below. */
static storage_filesystem_service_ret_t remote_file_mp3_remove(void) {
    const storage_filesystem_service_ret_t ret = storage_filesystem_service_file_remove(
        AUDIO_LIBRARY_REMOTE_TEMP_PATH);
    return (STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND == ret) ? STORAGE_FILESYSTEM_SERVICE_RET_OK
                                                             : ret;
}

static storage_filesystem_service_ret_t remote_file_mp3_open(void) {
    storage_filesystem_service_ret_t ret = audio_import_app_catalog_accept(s_session.mp3_id);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        /* A reset before publish may leave a temp file behind. */
        ret = remote_file_mp3_remove();
    }
    uint32_t free_bytes = 0U;
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        ret = storage_filesystem_service_space_get(&free_bytes);
    }
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        return ret;
    }
    if (free_bytes < REMOTE_FILE_MP3_FREE_MARGIN_BYTES ||
        s_session.size > free_bytes - REMOTE_FILE_MP3_FREE_MARGIN_BYTES) {
        return STORAGE_FILESYSTEM_SERVICE_RET_NO_SPACE;
    }
    ret = storage_filesystem_service_directory_ensure(AUDIO_LIBRARY_DIRECTORY);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        return ret;
    }
    s_session.mp3_temp_used = 1U;
    ret = storage_filesystem_service_stream_open(AUDIO_LIBRARY_REMOTE_TEMP_PATH);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        s_session.mp3_writer_open = 1U;
        remote_file_mp3_stage(REMOTE_FILE_MP3_RECEIVE);
    }
    return ret;
}

static storage_filesystem_service_ret_t remote_file_mp3_reopen(void) {
    storage_filesystem_service_ret_t ret = storage_filesystem_service_stream_close();
    s_session.mp3_writer_open            = 0U;
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        ret = storage_filesystem_service_reader_open(AUDIO_LIBRARY_REMOTE_TEMP_PATH);
    }
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        s_session.mp3_reader_open = 1U;
        remote_file_mp3_stage(REMOTE_FILE_MP3_VERIFY);
    }
    return ret;
}

static storage_filesystem_service_ret_t remote_file_mp3_publish(void) {
    storage_filesystem_service_ret_t ret = storage_filesystem_service_reader_close();
    s_session.mp3_reader_open            = 0U;
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        ret = audio_import_app_publish_staged(AUDIO_LIBRARY_REMOTE_TEMP_PATH, s_session.mp3_id,
                                              &s_session.mp3_title);
    }
    return ret;
}

static storage_filesystem_service_ret_t remote_file_mp3_cleanup(void) {
    storage_filesystem_service_ret_t ret = STORAGE_FILESYSTEM_SERVICE_RET_OK;
    if (0U != s_session.mp3_writer_open) {
        ret                       = storage_filesystem_service_stream_close();
        s_session.mp3_writer_open = 0U;
    } else if (0U != s_session.mp3_reader_open) {
        ret                       = storage_filesystem_service_reader_close();
        s_session.mp3_reader_open = 0U;
    }
    const storage_filesystem_service_ret_t removal = remote_file_mp3_remove();
    return (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) ? removal : ret;
}

static void remote_file_mp3_storage_poll(void) {
    const remote_file_stage_t stage = s_session.stage;
    if (0U == s_mp3_lock.pf_lock(0U)) {
        if (plat_tick_get_ms() - s_session.mp3_io_started_ms >= REMOTE_FILE_QSPI_LOCK_TIMEOUT_MS) {
            if (REMOTE_FILE_MP3_CLEANUP != stage) {
                plat_log_e("REMOTE_FILE MP3 storage_lock_timeout stage=%u", (unsigned int)stage);
                remote_file_mp3_finish(PROTO_FILE_STORAGE_ERROR);
            } else if (0U == s_session.mp3_cleanup_warned) {
                /* Keep ownership until the open stream can be released safely. */
                s_session.mp3_cleanup_warned = 1U;
                plat_log_e("REMOTE_FILE MP3 cleanup waiting for storage lock");
            }
        }
        return;
    }

    const uint32_t remaining = s_session.size - s_session.mp3_readback_bytes;
    const uint32_t expected  = (remaining < PROTO_FILE_BLOCK_BYTES) ? remaining
                                                                    : PROTO_FILE_BLOCK_BYTES;
    uint32_t       received  = 0U;
    storage_filesystem_service_ret_t ret = STORAGE_FILESYSTEM_SERVICE_RET_STATE;
    switch (stage) {
        case REMOTE_FILE_MP3_OPEN:
            ret = remote_file_mp3_open();
            break;
        case REMOTE_FILE_MP3_WRITE: {
            const uint32_t write_started_ms = plat_tick_get_ms();
            ret = storage_filesystem_service_stream_write(s_mp3_block, s_session.mp3_block_size);
            s_session.mp3_write_ms += plat_tick_get_ms() - write_started_ms;
            if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
                if (s_session.offset == s_session.size) {
                    s_session.mp3_verify_started_ms = plat_tick_get_ms();
                    remote_file_mp3_stage(REMOTE_FILE_MP3_REOPEN);
                } else {
                    remote_file_mp3_stage(REMOTE_FILE_MP3_RECEIVE);
                }
            }
            break;
        }
        case REMOTE_FILE_MP3_REOPEN:
            ret = remote_file_mp3_reopen();
            break;
        case REMOTE_FILE_MP3_VERIFY:
            /* A one-byte read after the expected end also detects unexpected extra data. */
            ret = storage_filesystem_service_reader_read(s_mp3_block,
                                                         (0U == expected) ? 1U : expected,
                                                         &received);
            break;
        case REMOTE_FILE_MP3_PUBLISH:
            ret = remote_file_mp3_publish();
            break;
        case REMOTE_FILE_MP3_CLEANUP:
            ret = remote_file_mp3_cleanup();
            break;
        default:
            break;
    }
    s_mp3_lock.pf_unlock();

    if (REMOTE_FILE_MP3_CLEANUP == stage) {
        if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
            plat_log_e("REMOTE_FILE MP3 cleanup_failed ret=%u", (unsigned int)ret);
            remote_file_finish(PROTO_FILE_STORAGE_ERROR);
        } else {
            remote_file_finish(s_session.result);
        }
    } else if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        plat_log_e("REMOTE_FILE MP3 storage_failed stage=%u ret=%u", (unsigned int)stage,
                   (unsigned int)ret);
        remote_file_mp3_finish((STORAGE_FILESYSTEM_SERVICE_RET_NO_SPACE == ret)
                                   ? PROTO_FILE_NO_SPACE
                                   : PROTO_FILE_STORAGE_ERROR);
    } else if (REMOTE_FILE_MP3_PUBLISH == stage) {
        s_session.mp3_temp_used = 0U;
        plat_log_i("REMOTE_FILE MP3 imported: id=%lu bytes=%lu crc32=%08lX "
                   "elapsed_ms=%lu link_ms=%lu write_ms=%lu verify_ms=%lu",
                   (unsigned long)s_session.mp3_id, (unsigned long)s_session.size,
                   (unsigned long)~s_session.mp3_readback_crc,
                   (unsigned long)(plat_tick_get_ms() - s_session.mp3_started_ms),
                   (unsigned long)s_session.mp3_link_ms, (unsigned long)s_session.mp3_write_ms,
                   (unsigned long)s_session.mp3_verify_ms);
        remote_file_finish(PROTO_FILE_OK);
    } else if (REMOTE_FILE_MP3_VERIFY == stage) {
        if (received != expected ||
            (0U == expected && s_session.mp3_readback_crc != s_session.mp3_crc)) {
            plat_log_e("REMOTE_FILE MP3 readback_mismatch offset=%lu bytes=%lu expected=%lu",
                       (unsigned long)s_session.mp3_readback_bytes, (unsigned long)received,
                       (unsigned long)expected);
            remote_file_mp3_finish(PROTO_FILE_STORAGE_ERROR);
        } else if (0U == expected) {
            s_session.mp3_verify_ms = plat_tick_get_ms() - s_session.mp3_verify_started_ms;
            remote_file_mp3_stage(REMOTE_FILE_MP3_PUBLISH);
        } else {
            s_session.mp3_readback_crc = remote_file_mp3_crc32(s_session.mp3_readback_crc,
                                                               s_mp3_block, received);
            s_session.mp3_readback_bytes += received;
            s_session.mp3_io_started_ms = plat_tick_get_ms();
        }
    }
}

static uint8_t remote_file_erase_allowed(void) {
    const uint8_t allowed = audio_playback_app_qspi_erase_allowed();
    if (0U != allowed && 0U != s_session.erase_waiting) {
        s_session.erase_last_progress_ms = plat_tick_get_ms();
    }
    return allowed;
}

static void remote_file_erase_wait_ms(uint32_t delay_ms) {
    const TickType_t ticks = pdMS_TO_TICKS(delay_ms);
    vTaskDelay((0U == ticks) ? 1U : ticks);
}

static void remote_file_wait_for_erase(void) {
    const uint32_t now_ms = plat_tick_get_ms();
    if (0U == s_session.erase_waiting) {
        s_session.erase_waiting          = 1U;
        s_session.erase_wait_started_ms  = now_ms;
        s_session.erase_last_progress_ms = now_ms;
        s_session.erase_wait_report_ms   = now_ms - REMOTE_FILE_WAIT_REPORT_MS;
        plat_log_i("REMOTE_FILE waiting for QSPI playback buffer before erase");
    }
    if ((now_ms - s_session.erase_last_progress_ms) >= REMOTE_FILE_ERASE_WAIT_MS) {
        plat_log_w("REMOTE_FILE erase wait expired");
        firmware_upgrade_app_cancel();
        remote_file_finish(PROTO_FILE_BUSY);
        return;
    }
    if ((now_ms - s_session.erase_wait_report_ms) >= REMOTE_FILE_WAIT_REPORT_MS) {
        const uint8_t reason = PROTO_FILE_WAIT_AUDIO;
        if (PLATFORM_ERR_OK == remote_file_send(PROTO_FILE_WAIT, s_session.id, s_session.connection,
                                                &reason, sizeof(reason), NULL)) {
            s_session.erase_wait_report_ms = now_ms;
        }
    }
}

static void remote_file_upgrade_poll(void) {
    if (REMOTE_FILE_HEADER == s_session.stage) {
        /* start() calls the reader for the 112-byte header and validates it. */
        const firmware_upgrade_io_t io = {
            .pf_read              = remote_file_read,
            .pf_erase_allowed     = remote_file_erase_allowed,
            .pf_erase_wait_ms     = remote_file_erase_wait_ms,
            .lock_wait_timeout_ms = REMOTE_FILE_QSPI_LOCK_TIMEOUT_MS,
        };
        firmware_upgrade_package_info_t info = {0};
        const platform_err_t ret = firmware_upgrade_app_start(s_session.size, &io, &info);
        if (PLATFORM_ERR_OK == ret) {
            s_session.stage = REMOTE_FILE_IMAGE;
        } else if (PLATFORM_ERR_BUSY != ret) {
            remote_file_finish((PLATFORM_ERR_TIMEOUT == ret) ? PROTO_FILE_TIMEOUT
                               : (PLATFORM_ERR_PARAM == ret) ? PROTO_FILE_INVALID
                                                             : PROTO_FILE_STORAGE_ERROR);
        }
        return;
    }
    const firmware_upgrade_progress_t progress = firmware_upgrade_app_poll(NULL);
    if (FIRMWARE_UPGRADE_PROGRESS_DONE == progress) {
        remote_file_finish(PROTO_FILE_OK);
    } else if (FIRMWARE_UPGRADE_PROGRESS_INVALID == progress) {
        remote_file_finish(PROTO_FILE_INVALID);
    } else if (FIRMWARE_UPGRADE_PROGRESS_ERASE_DEFERRED == progress) {
        remote_file_wait_for_erase();
    } else if (FIRMWARE_UPGRADE_PROGRESS_WORKING != progress) {
        remote_file_finish((0U != s_session.read_timed_out) ? PROTO_FILE_TIMEOUT
                                                            : PROTO_FILE_STORAGE_ERROR);
    }
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t remote_file_app_init(remote_file_send_t      pf_modem_send,
                             remote_file_wifi_send_t pf_wifi_send,
                             const qspi_access_t    *p_mp3_lock) {
    if ((NULL == pf_modem_send && NULL == pf_wifi_send) || NULL != p_rx_queue) {
        return 0U;
    }
    pf_modem_send_frame = pf_modem_send;
    pf_wifi_send_frame  = pf_wifi_send;
    if (NULL != p_mp3_lock && NULL != p_mp3_lock->pf_lock && NULL != p_mp3_lock->pf_unlock) {
        s_mp3_lock = *p_mp3_lock;
    }
    p_rx_queue = xQueueCreateStatic(REMOTE_FILE_RX_QUEUE_DEPTH, sizeof(s_message), s_rx_storage,
                                    &s_rx_control);
    if (NULL != p_rx_queue) {
        plat_log_i("REMOTE_FILE ready: background transfer enabled");
    }
    return NULL != p_rx_queue;
}

static void remote_file_receive(uint32_t                  connection,
                                const proto_file_frame_t *p_frame,
                                remote_file_message_t    *p_incoming) {
    if (NULL == p_rx_queue || NULL == p_frame || NULL == p_frame->p_payload ||
        0U == p_frame->session ||
        !((PROTO_FILE_START == p_frame->command &&
           p_frame->size >= PROTO_FILE_START_FIRMWARE_BYTES &&
           p_frame->size <= PROTO_FILE_START_MAX_BYTES) ||
          (PROTO_FILE_DATA == p_frame->command && p_frame->size > 4U &&
           p_frame->size <= sizeof(p_incoming->payload)))) {
        return;
    }
    p_incoming->session    = p_frame->session;
    p_incoming->connection = connection;
    p_incoming->command    = p_frame->command;
    p_incoming->size       = p_frame->size;
    memcpy(p_incoming->payload, p_frame->p_payload, p_frame->size);
    /* Stop-and-wait retries a DATA frame if the queue is full. */
    (void)xQueueSend(p_rx_queue, p_incoming, 0U);
}

void remote_file_app_receive(const proto_file_frame_t *p_frame) {
    remote_file_receive(0U, p_frame, &s_modem_incoming);
}

void remote_file_app_wifi_receive(uint32_t connection, const proto_file_frame_t *p_frame) {
    if (0U != connection) {
        remote_file_receive(connection, p_frame, &s_wifi_incoming);
    }
}

uint8_t remote_file_app_is_active(void) {
    taskENTER_CRITICAL();
    const uint8_t active = s_active;
    taskEXIT_CRITICAL();
    return active;
}

uint8_t remote_file_app_modem_is_active(void) {
    taskENTER_CRITICAL();
    const uint8_t active = s_modem_active;
    taskEXIT_CRITICAL();
    return active;
}

void remote_file_app_poll(uint8_t local_busy, uint8_t storage_ready) {
    if (NULL == p_rx_queue) {
        return;
    }
    const uint32_t now_ms = plat_tick_get_ms();
    s_message.command     = 0U;
    /* Leave the reply queued until the current block no longer owns s_mp3_block. */
    const uint8_t keep_prefetched_data = (REMOTE_FILE_MP3_WRITE == s_session.stage &&
                                          0U != s_session.connection && 0U != s_session.attempts);
    if (0U == keep_prefetched_data && pdTRUE == xQueueReceive(p_rx_queue, &s_message, 0U) &&
        PROTO_FILE_START == s_message.command) {
        remote_file_start(local_busy, storage_ready);
    }

    switch (s_session.stage) {
        case REMOTE_FILE_IDLE:
            break;
        case REMOTE_FILE_HEADER:
        case REMOTE_FILE_IMAGE:
            remote_file_upgrade_poll();
            break;
        case REMOTE_FILE_MP3_RECEIVE:
            remote_file_mp3_receive();
            break;
        case REMOTE_FILE_MP3_OPEN:
        case REMOTE_FILE_MP3_WRITE:
        case REMOTE_FILE_MP3_REOPEN:
        case REMOTE_FILE_MP3_VERIFY:
        case REMOTE_FILE_MP3_PUBLISH:
        case REMOTE_FILE_MP3_CLEANUP:
            remote_file_mp3_storage_poll();
            break;
        case REMOTE_FILE_REPORT_RESULT:
            remote_file_report_poll(now_ms);
            break;
        case REMOTE_FILE_REBOOT_WAIT:
            if ((now_ms - s_session.result_stage_started_ms) >= REMOTE_FILE_REBOOT_DELAY_MS) {
                remote_file_reboot(1U);
            }
            break;
    }
}

/* end of file ----------------------------------------------------------------------------------*/
