/**
 **************************************************************************************************
 *@file               :   remote_file_app.c
 *@brief              :   Hand a remote firmware stream to the existing upgrade worker.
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
#include "audio_playback_app.h"
#include "firmware_upgrade_app.h"
#include "plat_log.h"
#include "plat_sys.h"

/* define ---------------------------------------------------------------------------------------*/
#define REMOTE_FILE_BLOCK_TIMEOUT_MS (3000U)
#define REMOTE_FILE_ATTEMPTS (4U)
#define REMOTE_FILE_READ_TIMEOUT_MS (30000U)
#define REMOTE_FILE_QSPI_LOCK_TIMEOUT_MS (30000U)
#define REMOTE_FILE_ERASE_WAIT_MS (300000U)
#define REMOTE_FILE_WAIT_REPORT_MS (5000U)
#define REMOTE_FILE_RESULT_TIMEOUT_MS (3000U)
#define REMOTE_FILE_REBOOT_DELAY_MS (1000U)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum REMOTE_FILE_STAGE_T {
    REMOTE_FILE_IDLE = 0U,
    REMOTE_FILE_HEADER,
    REMOTE_FILE_IMAGE,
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
    uint16_t size;
    uint8_t  command;
} remote_file_message_t;

typedef struct REMOTE_FILE_SESSION_T {
    remote_file_stage_t stage;
    proto_file_result_t result;
    uint32_t            id;
    uint32_t            size;
    uint32_t            offset;
    uint32_t            read_started_ms;
    uint32_t            sent_ms;
    uint32_t            erase_wait_started_ms;
    uint32_t            erase_last_progress_ms;
    uint32_t            erase_wait_report_ms;
    uint32_t            result_stage_started_ms;
    uint16_t            requested;
    uint8_t             attempts;
    uint8_t             read_pending;
    uint8_t             read_timed_out;
    uint8_t             erase_waiting;
} remote_file_session_t;

/* variables ------------------------------------------------------------------------------------*/
/* One queued frame; the receiver and media task each own their respective working copy. */
static StaticQueue_t         s_rx_control;
static uint8_t               s_rx_storage[sizeof(remote_file_message_t)];
static QueueHandle_t         p_rx_queue;
static remote_file_message_t s_incoming;
static remote_file_message_t s_message;
static remote_file_session_t s_session;
static remote_file_send_t    pf_send_frame;
static uint8_t               s_active;
/* The modem callback updates TX state; the media task owns the session stage. */
static remote_file_tx_t      s_result_tx;

/* private functions ----------------------------------------------------------------------------*/
static void remote_file_set_active(uint8_t active) {
    taskENTER_CRITICAL();
    s_active = active;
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
                                       const uint8_t        *p_data,
                                       uint16_t              size,
                                       remote_file_tx_done_t pf_done) {
    uint8_t      frame[PROTO_FILE_OVERHEAD + 6U] = {0};
    const size_t length = proto_file_encode(command, id, p_data, size, frame, sizeof(frame));
    if (0U == length || NULL == pf_send_frame) {
        return PLATFORM_ERR_PARAM;
    }
    return pf_send_frame(frame, (uint16_t)length, pf_done);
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
    const remote_file_tx_t tx = remote_file_tx_state();
    if (REMOTE_FILE_TX_SENT == tx) {
        if (PROTO_FILE_OK != s_session.result) {
            remote_file_release();
        } else {
            s_session.stage                   = REMOTE_FILE_REBOOT_WAIT;
            s_session.result_stage_started_ms = now_ms;
        }
        return;
    }
    if ((now_ms - s_session.result_stage_started_ms) >= REMOTE_FILE_RESULT_TIMEOUT_MS) {
        if (PROTO_FILE_OK == s_session.result) {
            remote_file_reboot(0U);
            return;
        }
        /* Do not reuse the callback state if a modem command can still complete. */
        if (REMOTE_FILE_TX_PENDING != remote_file_tx_state()) {
            remote_file_release();
        }
        return;
    }

    if (REMOTE_FILE_TX_IDLE == tx) {
        const uint8_t result = (uint8_t)s_session.result;
        remote_file_tx_set(REMOTE_FILE_TX_PENDING);
        if (PLATFORM_ERR_OK != remote_file_send(PROTO_FILE_RESULT, s_session.id, &result,
                                                sizeof(result), remote_file_report_sent)) {
            remote_file_tx_set(REMOTE_FILE_TX_IDLE);
        }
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
        0U != s_session.attempts && s_session.requested == size && size + 4U == s_message.size &&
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

    uint8_t payload[6U] = {0};
    proto_file_put_u32(payload, s_session.offset);
    proto_file_put_u16(&payload[4U], (uint16_t)size);
    if (PLATFORM_ERR_OK ==
        remote_file_send(PROTO_FILE_READ, s_session.id, payload, sizeof(payload), NULL)) {
        ++s_session.attempts;
        s_session.requested = (uint16_t)size;
        s_session.sent_ms   = now_ms;
    }
    return PLATFORM_ERR_BUSY;
}

static void remote_file_start(uint8_t local_busy, uint8_t storage_ready) {
    if (REMOTE_FILE_IDLE != s_session.stage && s_session.id == s_message.session) {
        return;
    }
    const uint32_t size   = proto_file_get_u32(&s_message.payload[1U]);
    uint8_t        result = PROTO_FILE_OK;
    if (0U != local_busy || REMOTE_FILE_IDLE != s_session.stage) {
        result = PROTO_FILE_BUSY;
    } else if (PROTO_FILE_TYPE_FIRMWARE != s_message.payload[0U] ||
               0U == firmware_upgrade_app_package_size_valid(size)) {
        result = PROTO_FILE_UNSUPPORTED;
    } else if (0U == storage_ready) {
        result = PROTO_FILE_STORAGE_ERROR;
    } else if (0U == audio_playback_app_remote_media_try_begin()) {
        result = PROTO_FILE_BUSY;
    }
    if (PROTO_FILE_OK != result) {
        /* A busy reply to a competing session is best effort and cannot stall the owner. */
        const platform_err_t ret = remote_file_send(PROTO_FILE_RESULT, s_message.session, &result,
                                                    sizeof(result), NULL);
        if (PLATFORM_ERR_OK != ret) {
            plat_log_w("REMOTE_FILE unable to reply to start: ret=%u", (unsigned int)ret);
        }
        return;
    }

    memset(&s_session, 0, sizeof(s_session));
    s_session.id    = s_message.session;
    s_session.size  = size;
    s_session.stage = REMOTE_FILE_HEADER;
    remote_file_set_active(1U);
    plat_log_i("REMOTE_FILE started: session=%08lX bytes=%lu", (unsigned long)s_session.id,
               (unsigned long)size);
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
        if (PLATFORM_ERR_OK ==
            remote_file_send(PROTO_FILE_WAIT, s_session.id, &reason, sizeof(reason), NULL)) {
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
uint8_t remote_file_app_init(remote_file_send_t pf_send) {
    if (NULL == pf_send || NULL != p_rx_queue) {
        return 0U;
    }
    pf_send_frame = pf_send;
    p_rx_queue    = xQueueCreateStatic(1U, sizeof(s_incoming), s_rx_storage, &s_rx_control);
    if (NULL != p_rx_queue) {
        plat_log_i("REMOTE_FILE ready: background transfer enabled");
    }
    return NULL != p_rx_queue;
}

void remote_file_app_receive(const proto_file_frame_t *p_frame) {
    if (NULL == p_rx_queue || NULL == p_frame || NULL == p_frame->p_payload ||
        0U == p_frame->session ||
        !((PROTO_FILE_START == p_frame->command && 5U == p_frame->size) ||
          (PROTO_FILE_DATA == p_frame->command && p_frame->size > 4U &&
           p_frame->size <= sizeof(s_incoming.payload)))) {
        return;
    }
    s_incoming.session = p_frame->session;
    s_incoming.command = p_frame->command;
    s_incoming.size    = p_frame->size;
    memcpy(s_incoming.payload, p_frame->p_payload, p_frame->size);
    /* Stop-and-wait allows a full slot to drop duplicates; the device retries. */
    (void)xQueueSend(p_rx_queue, &s_incoming, 0U);
}

uint8_t remote_file_app_is_active(void) {
    taskENTER_CRITICAL();
    const uint8_t active = s_active;
    taskEXIT_CRITICAL();
    return active;
}

void remote_file_app_poll(uint8_t local_busy, uint8_t storage_ready) {
    if (NULL == p_rx_queue) {
        return;
    }
    const uint32_t now_ms = plat_tick_get_ms();
    s_message.command     = 0U;
    if (pdTRUE == xQueueReceive(p_rx_queue, &s_message, 0U) &&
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
