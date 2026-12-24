/**
 **************************************************************************************************
 *@file               :   wifi_app.c
 *@brief              :   Own the Wi-Fi link for control, business and logs.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "wifi_app.h"
#include "checkpoint_runtime.h"
#include "comm_app.h"
#include "comm_protocol_service.h"
#ifdef USE_DEBUG_LOG
#include "logger.h"
#include "plat_log.h"
#include "plat_sys.h"
#endif
#include "wifi_link_service.h"
/* define ---------------------------------------------------------------------------------------*/
#define WIFI_APP_STACK_WORDS      (640U)
#define WIFI_APP_READY_TIMEOUT_MS (5000U)
#define WIFI_APP_REPLY_TIMEOUT_MS (2000U)
#define WIFI_APP_CONFIG_TIMEOUT_MS (7000U) /* One budget for the write reply and ESP restart. */
#define WIFI_APP_FRAME_TIMEOUT_MS (60U) /* Idle timeout for a partial UART frame. */
#define WIFI_APP_BUSINESS_TIMEOUT_MS (2000U) /* Bound a stalled inner frame across TCP segments. */
#define WIFI_APP_LOG_QUEUE_DEPTH  (8U)
#define WIFI_APP_LOG_INTERVAL_MS (50U) /* Keep at most one log in flight between RX passes. */
#define WIFI_APP_FILE_REPLY_BYTES (PROTO_FILE_OVERHEAD + 6U)
#define WIFI_APP_CHECKPOINT_BYTES (PROTO_CHECKPOINT_VOICE_TEXT_MAX_BYTES > \
                                   PROTO_CHECKPOINT_DISPLAY_TEXT_MAX_BYTES ? \
                                   PROTO_CHECKPOINT_VOICE_TEXT_MAX_BYTES : \
                                   PROTO_CHECKPOINT_DISPLAY_TEXT_MAX_BYTES)
#define WIFI_APP_BUSINESS_BYTES (WIFI_APP_CHECKPOINT_BYTES > PROTO_FILE_MAX_FRAME ? \
                                 WIFI_APP_CHECKPOINT_BYTES : PROTO_FILE_MAX_FRAME)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum WIFI_APP_STATE_T {
    WIFI_APP_IDLE          = 0U,
    WIFI_APP_WAIT_READY    = 1U,
    WIFI_APP_WAIT_REPLY    = 2U,
    WIFI_APP_PASSED        = 3U,
    WIFI_APP_START_FAILED  = 4U,
    WIFI_APP_READY_TIMEOUT = 6U,
    WIFI_APP_TX_FAILED     = 7U,
    WIFI_APP_REPLY_TIMEOUT = 8U,
    WIFI_APP_ESP_ERROR     = 9U,
} wifi_app_state_t;

typedef struct WIFI_APP_DEBUG_T {
    wifi_app_state_t          state;
    platform_err_t            last_io_ret;
    uint32_t                  rx_errors;
    uint32_t                  esp_error_count;
    uint32_t                  stack_free_words;
    uint32_t                  frame_losses;
    uint32_t                  modbus_replies;
    uint32_t                  log_sent;
    uint32_t                  log_queue_drops;
    uint32_t                  log_offline_drops;
    uint32_t                  log_tx_failures;
    wifi_link_config_status_t config_status;
    platform_err_t            config_tx_ret;
    bool                      log_ready;
    bool                      log_connected;
    bool                      apcfg_valid;
} wifi_app_debug_t;

typedef struct WIFI_APP_CONFIG_REQUEST_T {
    wifi_link_apcfg_t apcfg;
    bool              factory_reset;
} wifi_app_config_request_t;

typedef struct WIFI_APP_FILE_REPLY_T {
    remote_file_tx_done_t pf_done;
    uint32_t              connection;
    uint16_t              size;
    uint8_t               data[WIFI_APP_FILE_REPLY_BYTES];
} wifi_app_file_reply_t;

/* variables ------------------------------------------------------------------------------------*/
/* The Wi-Fi task owns the snapshot except for locked logger drop counters. */
volatile wifi_app_debug_t      g_wifi_app_debug;
static wifi_link_service_t     s_link;
static comm_protocol_service_t s_protocol;
/* Aligned storage shared by all business parsers and synchronous Modbus replies. */
static uint16_t
    s_protocol_storage[(WIFI_APP_BUSINESS_BYTES + sizeof(uint16_t) - 1U) / sizeof(uint16_t)];
static TickType_t   s_last_business_ticks;
static StaticTask_t s_task_tcb;
/* RX and shared protocol actions run on this stack; verify high water on the board. */
static StackType_t   s_task_stack[WIFI_APP_STACK_WORDS];
static TaskHandle_t  p_rx_task;
static bool          s_task_created;
static StaticQueue_t s_file_queue;
static uint8_t       s_file_queue_storage[sizeof(wifi_app_file_reply_t)];
static QueueHandle_t p_file_queue;
/* One request at a time. The COMM task posts it; only the Wi-Fi task touches UART5. */
static wifi_app_config_request_t s_config_request;
static bool                      s_config_accepting;
static bool                      s_config_queued;
static wifi_link_info_t          s_read_config;
static platform_err_t            s_config_read_result = PLATFORM_ERR_HW;
static TickType_t                s_config_start_ticks;

_Static_assert(WIFI_LINK_SSID_MAX == PROTO_CONFIG_SSID_MAX, "CFG SSID limit mismatch");
_Static_assert(WIFI_LINK_PASSWORD_MAX == PROTO_CONFIG_PASSWORD_MAX, "CFG password limit mismatch");
_Static_assert(WIFI_LINK_VERSION_MAX == PROTO_CONFIG_WIFI_VERSION_MAX,
               "CFG version limit mismatch");
_Static_assert(PROTO_FILE_MAX_FRAME <= PROTO_WIFI_LINK_PAYLOAD_MAX,
               "A complete file frame must fit in one Wi-Fi frame");

#ifdef USE_DEBUG_LOG
/* Wi-Fi is the sole consumer. No second logger task or transport queue is required. */
static StaticQueue_t s_log_queue;
static uint8_t       s_log_queue_storage[WIFI_APP_LOG_QUEUE_DEPTH * sizeof(logger_record_t)];
static QueueHandle_t p_log_queue;
static bool          s_log_accepting;
static TickType_t    s_last_log_ticks;
_Static_assert(sizeof(((logger_record_t *)0)->data) <= PROTO_WIFI_LINK_PAYLOAD_MAX,
               "One log record must fit in one Wi-Fi frame");
#endif

/* private functions ----------------------------------------------------------------------------*/
static void wifi_app_rx_isr(void) {
    BaseType_t wake = pdFALSE;
    vTaskNotifyGiveFromISR(p_rx_task, &wake);
    portYIELD_FROM_ISR(wake);
}

static void wifi_app_business_reset(void) {
    comm_protocol_service_reset(&s_protocol);
}

static void wifi_app_file_receive(const proto_file_frame_t *p_frame) {
    remote_file_app_wifi_receive(s_link.business_connection, p_frame);
}

static bool wifi_app_file_poll(void) {
    wifi_app_file_reply_t reply = {0};
    if (pdPASS != xQueueReceive(p_file_queue, &reply, 0U)) {
        return false;
    }
    const platform_err_t ret = (s_link.connected && reply.connection == s_link.business_connection)
                                   ? wifi_link_service_send(&s_link, reply.data, reply.size)
                                   : PLATFORM_ERR_HW;
    if (NULL != reply.pf_done) {
        reply.pf_done(ret);
    }
    return true;
}

static platform_err_t wifi_app_config_submit(const wifi_app_config_request_t *p_request) {
    TaskHandle_t p_task = NULL;
    taskENTER_CRITICAL();
    if (s_config_accepting) {
        s_config_request   = *p_request;
        s_config_queued    = true;
        s_config_accepting = false;
        p_task             = p_rx_task;
    }
    taskEXIT_CRITICAL();
    if (NULL == p_task) {
        return PLATFORM_ERR_BUSY;
    }
    xTaskNotifyGive(p_task);
    return PLATFORM_ERR_OK;
}

static void wifi_app_config_poll(TickType_t now, TickType_t *p_wait_ticks, wifi_app_state_t state) {
    wifi_app_config_request_t request  = {0};
    bool                      dispatch = false;
    taskENTER_CRITICAL();
    if (s_config_queued) {
        request              = s_config_request;
        s_config_request     = (wifi_app_config_request_t){0};
        s_config_queued      = false;
        s_config_read_result = PLATFORM_ERR_BUSY;
        dispatch             = true;
    }
    taskEXIT_CRITICAL();

    if (dispatch) {
        s_config_start_ticks             = now;
        const wifi_link_apcfg_t *p_apcfg = request.factory_reset ? NULL : &request.apcfg;
        const platform_err_t     ret     = wifi_link_service_config(&s_link, p_apcfg);
        g_wifi_app_debug.config_tx_ret   = ret;
        if (PLATFORM_ERR_BUSY == ret || PLATFORM_ERR_PARAM == ret) {
            /* The link can restart between accepting the request and dispatching it. */
            s_link.config_status = WIFI_LINK_CONFIG_INTERRUPTED;
        }
    }
    if (wifi_link_service_config_pending(&s_link)) {
        const TickType_t elapsed = now - s_config_start_ticks;
        const TickType_t budget  = pdMS_TO_TICKS(WIFI_APP_CONFIG_TIMEOUT_MS);
        if (elapsed >= budget) {
            wifi_link_service_config_timeout(&s_link);
        } else if (budget - elapsed < *p_wait_ticks) {
            *p_wait_ticks = budget - elapsed;
        }
    }

#ifdef USE_DEBUG_LOG
    if ((dispatch || g_wifi_app_debug.config_status != s_link.config_status) &&
        !wifi_link_service_config_pending(&s_link)) {
        if (WIFI_LINK_CONFIG_APPLIED == s_link.config_status) {
            plat_log_i("WIFI CFG applied; ESP restarted");
        } else {
            plat_log_w("WIFI CFG incomplete: status=%u tx=%d", (unsigned int)s_link.config_status,
                       (int)g_wifi_app_debug.config_tx_ret);
        }
    }
#endif
    g_wifi_app_debug.config_status = s_link.config_status;
    const bool ready               = wifi_link_service_config_ready(&s_link);
    taskENTER_CRITICAL();
    if (!s_config_queued) {
        s_config_accepting = ready;
        if (WIFI_APP_WAIT_READY == state || WIFI_LINK_PROBE_PENDING == s_link.probe ||
            wifi_link_service_config_pending(&s_link)) {
            s_config_read_result = PLATFORM_ERR_BUSY;
        } else if (s_link.apcfg_valid && !s_link.config_sync_lost) {
            s_read_config        = s_link.info;
            s_config_read_result = PLATFORM_ERR_OK;
        } else {
            s_config_read_result = PLATFORM_ERR_HW;
        }
    }
    taskEXIT_CRITICAL();
}

static platform_err_t
wifi_app_reply_send(comm_protocol_reply_kind_t kind, const uint8_t *p_data, uint16_t size) {
    if (COMM_PROTOCOL_REPLY_CHECKPOINT != kind && COMM_PROTOCOL_REPLY_MODBUS != kind &&
        COMM_PROTOCOL_REPLY_CONFIG != kind && COMM_PROTOCOL_REPLY_MP3 != kind) {
        return PLATFORM_ERR_PARAM;
    }
    const platform_err_t ret     = wifi_link_service_send(&s_link, p_data, size);
    g_wifi_app_debug.last_io_ret = ret;
    if (PLATFORM_ERR_OK == ret && COMM_PROTOCOL_REPLY_MODBUS == kind) {
        ++g_wifi_app_debug.modbus_replies;
    }
    return ret;
}

static void wifi_app_business_data(const uint8_t *p_data, size_t size) {
    if (NULL == p_data || 0U == size || size > PROTO_WIFI_LINK_PAYLOAD_MAX) {
        return;
    }
    const TickType_t now = xTaskGetTickCount();
    if (0U != comm_protocol_service_partial_size(&s_protocol) &&
        now - s_last_business_ticks >= pdMS_TO_TICKS(WIFI_APP_BUSINESS_TIMEOUT_MS)) {
        wifi_app_business_reset();
    }
    s_last_business_ticks = now;
    comm_protocol_service_feed(&s_protocol, p_data, (uint16_t)size);
}

#ifdef USE_DEBUG_LOG
static void wifi_app_log_submit(const logger_record_t *p_record) {
    if (NULL == p_record || 0U == p_record->size || sizeof(p_record->data) < p_record->size) {
        return;
    }

    BaseType_t queued = pdFAIL;
    /* Serialize the connection check with a zero-wait copy or a disconnect flush. */
    taskENTER_CRITICAL();
    if (s_log_accepting) {
        queued = xQueueSend(p_log_queue, p_record, 0U);
        if (pdPASS != queued) {
            ++g_wifi_app_debug.log_queue_drops;
        }
    } else {
        ++g_wifi_app_debug.log_offline_drops;
    }
    taskEXIT_CRITICAL();
    if (pdPASS == queued) {
        xTaskNotifyGive(p_rx_task);
    }
}

static void wifi_app_log_session(bool connected) {
    if (NULL == p_log_queue) {
        return;
    }

    taskENTER_CRITICAL();
    s_log_accepting = connected;
    if (!connected) {
        g_wifi_app_debug.log_offline_drops += (uint32_t)uxQueueMessagesWaiting(p_log_queue);
        /* FreeRTOS resets queue indices without waiting or walking the records. */
        (void)xQueueReset(p_log_queue);
    }
    taskEXIT_CRITICAL();

    if (connected) {
        s_last_log_ticks = xTaskGetTickCount() - pdMS_TO_TICKS(WIFI_APP_LOG_INTERVAL_MS);
        plat_log_i("LOG wifi_connected");
    }
}

static bool wifi_app_log_start(void) {
    p_log_queue = xQueueCreateStatic(WIFI_APP_LOG_QUEUE_DEPTH, sizeof(logger_record_t),
                                     s_log_queue_storage, &s_log_queue);
    if (NULL == p_log_queue) {
        return false;
    }
    logger_set_clock(plat_tick_get_ms);
    if (!logger_bind(wifi_app_log_submit)) {
        return false;
    }
    s_link.pf_log_session = wifi_app_log_session;
    return true;
}

static bool wifi_app_log_poll(TickType_t now, TickType_t *p_wait_ticks) {
    if (!s_link.log_connected || NULL == s_link.pf_log_session ||
        WIFI_LINK_PROBE_PENDING == s_link.probe || wifi_link_service_config_pending(&s_link) ||
        wifi_link_service_frame_pending(&s_link) || 0U == uxQueueMessagesWaiting(p_log_queue)) {
        return false;
    }

    const TickType_t interval = pdMS_TO_TICKS(WIFI_APP_LOG_INTERVAL_MS);
    const TickType_t elapsed  = now - s_last_log_ticks;
    TickType_t       wait     = (elapsed < interval) ? interval - elapsed : 0U;
    if (0U != comm_protocol_service_partial_size(&s_protocol)) {
        const TickType_t business_elapsed = now - s_last_business_ticks;
        const TickType_t business_budget  = pdMS_TO_TICKS(WIFI_APP_BUSINESS_TIMEOUT_MS);
        if (business_elapsed < business_budget && business_budget - business_elapsed > wait) {
            wait = business_budget - business_elapsed;
        }
    }
    if (0U != wait) {
        if (wait < *p_wait_ticks) {
            *p_wait_ticks = wait;
        }
        return false;
    }

    logger_record_t record = {0};
    if (pdPASS != xQueueReceive(p_log_queue, &record, 0U)) {
        return false;
    }
    s_last_log_ticks = now;
    if (PLATFORM_ERR_OK == wifi_link_service_send_log(&s_link, record.data, record.size)) {
        ++g_wifi_app_debug.log_sent;
    } else {
        ++g_wifi_app_debug.log_tx_failures;
    }
    return true; /* Recheck UART RX and service business before sending another line. */
}
#endif

static wifi_app_state_t wifi_app_state(TickType_t ready_elapsed) {
    if (!s_link.ready) {
        if (0U != s_link.esp_error_count) {
            return WIFI_APP_ESP_ERROR;
        }
        return ready_elapsed >= pdMS_TO_TICKS(WIFI_APP_READY_TIMEOUT_MS) ? WIFI_APP_READY_TIMEOUT
                                                                         : WIFI_APP_WAIT_READY;
    }
    switch (s_link.probe) {
        case WIFI_LINK_PROBE_PASSED:
        case WIFI_LINK_PROBE_VERSION_IDLE:
        case WIFI_LINK_PROBE_VERSION_PENDING:
            return WIFI_APP_PASSED;
        case WIFI_LINK_PROBE_REJECTED:
            return WIFI_APP_ESP_ERROR;
        case WIFI_LINK_PROBE_TX_FAILED:
            return WIFI_APP_TX_FAILED;
        case WIFI_LINK_PROBE_TIMEOUT:
            return WIFI_APP_REPLY_TIMEOUT;
        default:
            return WIFI_APP_WAIT_REPLY;
    }
}

static void wifi_app_refresh_debug(wifi_app_state_t state) {
    g_wifi_app_debug.log_connected    = s_link.log_connected;
    g_wifi_app_debug.apcfg_valid      = s_link.apcfg_valid;
    g_wifi_app_debug.frame_losses     = s_link.rx_loss_count;
    g_wifi_app_debug.esp_error_count  = s_link.esp_error_count;
    g_wifi_app_debug.stack_free_words = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    g_wifi_app_debug.state            = state;
}

static platform_err_t wifi_app_protocol_init(void) {
    comm_protocol_actions_t actions = {
        .pf_checkpoint    = checkpoint_runtime_request,
        .pf_checkpoint_id = checkpoint_runtime_device_id,
        .pf_file_receive  = wifi_app_file_receive,
        .recovery         = PROTO_RX_RECOVER_IN_STREAM,
    };
    comm_app_bind_board_actions(&actions);
    return comm_protocol_service_init(&s_protocol, &actions, wifi_app_reply_send,
                                      s_protocol_storage,
                                      sizeof(s_protocol_storage) / sizeof(s_protocol_storage[0U]));
}

static void wifi_app_task(void *p_arg) {
    (void)p_arg;
    p_rx_task                = xTaskGetCurrentTaskHandle();
    s_link.pf_business       = wifi_app_business_data;
    s_link.pf_reset_business = wifi_app_business_reset;
    platform_err_t start_ret = wifi_app_protocol_init();
    if (PLATFORM_ERR_OK == start_ret) {
#ifdef USE_DEBUG_LOG
        g_wifi_app_debug.log_ready = wifi_app_log_start();
#endif
        start_ret = wifi_link_service_start(wifi_app_rx_isr);
    }
    g_wifi_app_debug.last_io_ret = start_ret;
    if (PLATFORM_ERR_OK != start_ret) {
        taskENTER_CRITICAL();
        s_config_read_result = PLATFORM_ERR_HW;
        taskEXIT_CRITICAL();
        wifi_app_refresh_debug(WIFI_APP_START_FAILED);
        for (;;) {
            vTaskSuspend(NULL);
        }
    }

    const TickType_t ready_start_ticks = xTaskGetTickCount();
    TickType_t       reply_start_ticks = ready_start_ticks;
    TickType_t       last_rx_ticks     = ready_start_ticks;
    for (;;) {
        bool more = false;
        do {
            uint16_t             size = 0U;
            const platform_err_t ret  = wifi_link_service_poll(&s_link, &size, &more);
            if (PLATFORM_ERR_OK != ret) {
                g_wifi_app_debug.last_io_ret = ret;
                ++g_wifi_app_debug.rx_errors;
            }
            if (0U != size) {
                last_rx_ticks = xTaskGetTickCount();
            }
        } while (more);

        if (wifi_link_service_frame_pending(&s_link) &&
            xTaskGetTickCount() - last_rx_ticks >= pdMS_TO_TICKS(WIFI_APP_FRAME_TIMEOUT_MS)) {
            wifi_link_service_frame_timeout(&s_link);
        }
        if (s_link.ready && (WIFI_LINK_PROBE_IDLE == s_link.probe ||
                             WIFI_LINK_PROBE_VERSION_IDLE == s_link.probe)) {
            g_wifi_app_debug.last_io_ret = wifi_link_service_probe(&s_link);
            reply_start_ticks            = xTaskGetTickCount();
        }

        const TickType_t now           = xTaskGetTickCount();
        const TickType_t reply_elapsed = now - reply_start_ticks;
        const TickType_t ready_elapsed = now - ready_start_ticks;
        if (reply_elapsed >= pdMS_TO_TICKS(WIFI_APP_REPLY_TIMEOUT_MS)) {
            wifi_link_service_probe_timeout(&s_link);
        }

        const wifi_app_state_t state = wifi_app_state(ready_elapsed);
        wifi_app_refresh_debug(state);
        TickType_t wait_ticks = portMAX_DELAY;
        if (WIFI_APP_WAIT_READY == state) {
            wait_ticks = pdMS_TO_TICKS(WIFI_APP_READY_TIMEOUT_MS) - ready_elapsed;
        } else if (WIFI_APP_WAIT_REPLY == state ||
                   WIFI_LINK_PROBE_VERSION_PENDING == s_link.probe) {
            wait_ticks = pdMS_TO_TICKS(WIFI_APP_REPLY_TIMEOUT_MS) - reply_elapsed;
        }
        if (wifi_link_service_frame_pending(&s_link)) {
            const TickType_t budget  = pdMS_TO_TICKS(WIFI_APP_FRAME_TIMEOUT_MS);
            const TickType_t elapsed = now - last_rx_ticks;
            const TickType_t remain  = (elapsed >= budget) ? 0U : budget - elapsed;
            if (remain < wait_ticks) {
                wait_ticks = remain;
            }
        }
        wifi_app_config_poll(now, &wait_ticks, state);
        if (wifi_app_file_poll()) {
            continue;
        }
#ifdef USE_DEBUG_LOG
        if (wifi_app_log_poll(now, &wait_ticks)) {
            continue;
        }
#endif
        (void)ulTaskNotifyTake(pdTRUE, wait_ticks);
    }
}

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t wifi_app_start(void) {
    if (s_task_created) {
        return PLATFORM_ERR_BUSY;
    }
    p_file_queue = xQueueCreateStatic(1U, sizeof(wifi_app_file_reply_t), s_file_queue_storage,
                                      &s_file_queue);
    if (NULL == p_file_queue) {
        return PLATFORM_ERR_HW;
    }
    taskENTER_CRITICAL();
    s_config_read_result = PLATFORM_ERR_BUSY;
    taskEXIT_CRITICAL();
    if (NULL == xTaskCreateStatic(wifi_app_task, "wifi_app", WIFI_APP_STACK_WORDS, NULL,
                                  tskIDLE_PRIORITY + 1U, s_task_stack, &s_task_tcb)) {
        g_wifi_app_debug.state       = WIFI_APP_START_FAILED;
        g_wifi_app_debug.last_io_ret = PLATFORM_ERR_HW;
        taskENTER_CRITICAL();
        s_config_read_result = PLATFORM_ERR_HW;
        taskEXIT_CRITICAL();
        return PLATFORM_ERR_HW;
    }

    s_task_created = true;
    return PLATFORM_ERR_OK;
}

platform_err_t wifi_app_file_send(uint32_t              connection,
                                  const uint8_t        *p_data,
                                  uint16_t              size,
                                  remote_file_tx_done_t pf_done) {
    if (0U == connection || NULL == p_data || 0U == size || WIFI_APP_FILE_REPLY_BYTES < size) {
        return PLATFORM_ERR_PARAM;
    }
    if (NULL == p_rx_task || NULL == p_file_queue) {
        return PLATFORM_ERR_HW;
    }
    wifi_app_file_reply_t reply = {.pf_done = pf_done, .connection = connection, .size = size};
    memcpy(reply.data, p_data, size);
    if (pdPASS != xQueueSend(p_file_queue, &reply, 0U)) {
        return PLATFORM_ERR_BUSY;
    }
    xTaskNotifyGive(p_rx_task);
    return PLATFORM_ERR_OK;
}

platform_err_t wifi_app_config_set_request(const char *p_ssid, const char *p_password) {
    wifi_app_config_request_t request = {0};
    const platform_err_t      ret     = wifi_link_apcfg_prepare(&request.apcfg, p_ssid, p_password);
    return (PLATFORM_ERR_OK == ret) ? wifi_app_config_submit(&request) : ret;
}

platform_err_t wifi_app_factory_reset_request(void) {
    const wifi_app_config_request_t request = {.factory_reset = true};
    return wifi_app_config_submit(&request);
}

platform_err_t wifi_app_config_get(wifi_link_info_t *p_config) {
    if (NULL == p_config) {
        return PLATFORM_ERR_PARAM;
    }
    taskENTER_CRITICAL();
    const platform_err_t ret = s_config_queued ? PLATFORM_ERR_BUSY : s_config_read_result;
    if (PLATFORM_ERR_OK == ret) {
        *p_config = s_read_config;
    }
    taskEXIT_CRITICAL();
    return ret;
}

/* end of file ----------------------------------------------------------------------------------*/
