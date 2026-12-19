/** One low-priority task owns the complete modem transport and Service. */
#include <stddef.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "plat_sys.h"
#include "plat_log.h"
#include "remote_modem_app.h"
#define REMOTE_TASK_STACK_WORDS 1024U
#define REMOTE_TASK_POLL_MS 10U
#define REMOTE_RX_CHUNK_SIZE 256U
#define REMOTE_FRAME_RX_TIMEOUT_MS (1000U)
#define REMOTE_COMMAND_CONFIG 0U
#define REMOTE_COMMAND_SEND 1U
#define REMOTE_CHECKPOINT_PAYLOAD_BYTES (400U)
typedef struct
{
    uint8_t  type;
    uint16_t size;
    union {
        uint8_t               data[REMOTE_MODEM_APP_SEND_MAX_SIZE];
        remote_modem_config_t config;
    } payload;
    remote_modem_tx_done_t pf_done;
} remote_command_t;
_Static_assert(sizeof(remote_modem_config_t) <= REMOTE_MODEM_APP_SEND_MAX_SIZE,
               "4G configuration must fit in the existing command slot");
typedef enum REMOTE_RX_KIND_T {
    REMOTE_RX_IDLE = 0U,
    REMOTE_RX_PREFIX,
    REMOTE_RX_MODBUS,
    REMOTE_RX_FILE,
    REMOTE_RX_CHECKPOINT,
} remote_rx_kind_t;
/* One fixed slot rejects competing requests. No accumulated configuration
 * queue. Stack: 4 KiB initial budget for nested parser, framing and logging
 * calls; check stack high water via the status snapshot under configuration
 * and RX load on board. */
static StaticTask_t              remote_task_control;
static StackType_t               remote_task_stack[REMOTE_TASK_STACK_WORDS];
static TaskHandle_t              remote_task_handle;
static StaticQueue_t             remote_queue_control;
static uint8_t                   remote_queue_storage[sizeof(remote_command_t)];
static QueueHandle_t             remote_queue;
static remote_modem_service_t    remote_service;
static remote_modem_app_io_t     remote_io;
static remote_modem_app_status_t remote_snapshot;
static remote_modem_config_t     s_read_config;
static uint8_t                   s_config_reserved;
static uint8_t                   remote_request_reserved;
static uint8_t                   remote_backend_ready;
static uint8_t                   remote_rx_data[REMOTE_RX_CHUNK_SIZE];
static remote_command_t          remote_active_command; /* owner-only dequeue/TX storage */
static uint8_t                   s_remote_link_connected = 0xFFU;
static remote_modem_rtu_rx_t     s_remote_rtu_rx;
static uint16_t                  s_remote_rtu_tx[(PROTO_MODBUS_READ_MAX_REPLY + 1U) / 2U];
static uint32_t                  s_remote_last_rx_ms;
static platform_err_t            remote_last_request_error;
static proto_file_rx_t           s_remote_file_rx;
/* A port owns its parser and borrows the shared configuration only after a complete frame. */
_Static_assert(REMOTE_CHECKPOINT_PAYLOAD_BYTES >= PROTO_CHECKPOINT_VOICE_TEXT_MAX_BYTES &&
                   REMOTE_CHECKPOINT_PAYLOAD_BYTES >= PROTO_CHECKPOINT_DISPLAY_TEXT_MAX_BYTES,
               "4G must fit the longest checkpoint payload");
static uint8_t                   s_remote_checkpoint_payload[REMOTE_CHECKPOINT_PAYLOAD_BYTES];
static proto_checkpoint_parser_t s_remote_checkpoint_rx;
static remote_rx_kind_t          s_remote_rx_kind;
static uint8_t                   s_remote_rx_prefix;

static void remote_publish(uint8_t release_request)
{
    remote_modem_app_status_t snapshot;
    snapshot.modem              = remote_service.status;
    snapshot.last_request_error = remote_last_request_error;
    snapshot.stack_free_words   = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    snapshot.busy               = (0U == remote_modem_service_config_ready(&snapshot.modem));
    taskENTER_CRITICAL();
    if(0U != release_request)
    {
        remote_request_reserved = 0U;
        s_config_reserved = 0U;
    }
    if (REMOTE_MODEM_STAGE_NORMAL == snapshot.modem.stage && 0U != remote_service.read_config.port) {
        s_read_config = remote_service.read_config;
    } else {
        s_read_config.port = 0U;
    }
    snapshot.busy |= remote_request_reserved;
    remote_snapshot      = snapshot;
    remote_backend_ready = remote_service.initialized;
    taskEXIT_CRITICAL();
}
static void remote_link_update(void)
{
    const uint8_t connected = (0U != remote_modem_service_data_ready(&remote_service.status) &&
                               0U != remote_service.status.connected);
    if (connected != s_remote_link_connected)
    {
        s_remote_link_connected = connected;
        plat_log_i("4G platform link %s", (0U != connected) ? "connected" : "disconnected");
    }
}
static void remote_command_handle(uint32_t now_ms)
{
    platform_err_t result;
    if(pdPASS != xQueueReceive(remote_queue, &remote_active_command, 0U))
    {
        return;
    }
    if(REMOTE_COMMAND_CONFIG == remote_active_command.type)
    {
        result = remote_modem_service_config_start(&remote_service,
                                                   &remote_active_command.payload.config, now_ms);
        if(PLATFORM_ERR_OK == result)
        {
            plat_log_i("4G configuration execution started");
        }
        else
        {
            plat_log_e("4G accepted configuration could not start, ret=%d",
                       (int32_t)result);
        }
    }
    else if(REMOTE_COMMAND_SEND == remote_active_command.type)
    {
        result = remote_modem_service_data_send(&remote_service,
                                                remote_active_command.payload.data,
                                                remote_active_command.size,
                                                now_ms);
        if(PLATFORM_ERR_OK != result)
        {
            plat_log_e("4G accepted data send failed, ret=%d", (int32_t)result);
        }
    }
    else
    {
        result = PLATFORM_ERR_PARAM;
        plat_log_e("4G invalid App command");
    }
    remote_last_request_error = result;
    remote_publish(1U);
    if (NULL != remote_active_command.pf_done) {
        remote_active_command.pf_done(result);
    }
}
static uint8_t remote_file_active(void) {
    return NULL != remote_io.pf_file_active && 0U != remote_io.pf_file_active();
}

static void remote_data_reset(void) {
    s_remote_rx_kind      = REMOTE_RX_IDLE;
    s_remote_rtu_rx.used  = 0U;
    s_remote_file_rx.used = 0U;
    proto_checkpoint_reset(&s_remote_checkpoint_rx);
}

static uint8_t remote_modbus_unit(uint8_t byte) {
    return (REMOTE_MODEM_RTU_PV_UNIT == byte || REMOTE_MODEM_RTU_BMS_UNIT == byte);
}

static uint8_t remote_checkpoint_available(void) {
    return (NULL != remote_io.pf_checkpoint && NULL != remote_io.pf_checkpoint_id);
}

static void remote_rx_prefix(uint8_t byte, uint8_t file_active) {
    const uint8_t file_prefix = (NULL != remote_io.pf_file_receive && PROTO_FILE_MAGIC_0 == byte);
    const uint8_t checkpoint_prefix = (0U == file_active && 0U != remote_checkpoint_available() &&
                                       (PROTO_CHECKPOINT_DISCOVERY_ID == byte ||
                                        remote_io.pf_checkpoint_id() == byte));
    if (0U != file_prefix ||
        (0U == file_active && (0U != remote_modbus_unit(byte) || 0U != checkpoint_prefix))) {
        s_remote_rx_kind   = REMOTE_RX_PREFIX;
        s_remote_rx_prefix = byte;
    } else {
        s_remote_rx_kind = REMOTE_RX_IDLE;
    }
}

/* The first two bytes select the parser. Bytes inside a frame cannot start another protocol. */
static void remote_rx_select(uint8_t byte, uint8_t file_active) {
    const uint8_t first = s_remote_rx_prefix;
    if (NULL != remote_io.pf_file_receive && PROTO_FILE_MAGIC_0 == first &&
        PROTO_FILE_MAGIC_1 == byte) {
        proto_file_frame_t frame = {0};
        (void)proto_file_rx_feed(&s_remote_file_rx, first, &frame);
        s_remote_rx_kind = REMOTE_RX_FILE;
        return;
    }
    if (0U == file_active) {
        if (NULL != remote_io.pf_modbus_read && 0U != remote_modbus_unit(first) &&
            PROTO_MODBUS_READ_HOLDING == byte) {
            s_remote_rtu_rx.data[0U] = first;
            s_remote_rtu_rx.used     = 1U;
            s_remote_rx_kind         = REMOTE_RX_MODBUS;
            return;
        }
        if (0U != remote_checkpoint_available() && byte >= PROTO_CHECKPOINT_VOICE_1 &&
            byte <= PROTO_CHECKPOINT_FEATURES) {
            const uint8_t id = remote_io.pf_checkpoint_id();
            if (first == id ||
                (PROTO_CHECKPOINT_DISCOVERY_ID == first && PROTO_CHECKPOINT_DEVICE_ID == byte)) {
                proto_checkpoint_request_t request = {0};
                s_remote_checkpoint_rx.device_id   = id;
                (void)proto_checkpoint_feed(&s_remote_checkpoint_rx, first, &request);
                s_remote_rx_kind = REMOTE_RX_CHECKPOINT;
                return;
            }
        }
    }
    /* A rejected prefix may be followed directly by the next frame's first byte. */
    remote_rx_prefix(byte, file_active);
}

static platform_err_t
remote_checkpoint_send(void *p_context, const uint8_t *p_data, uint16_t size) {
    remote_last_request_error = remote_modem_service_data_send(p_context, p_data, size,
                                                               plat_tick_get_ms());
    return remote_last_request_error;
}

static void remote_data_receive(const uint8_t *p_data, uint16_t size, uint32_t now_ms) {
    if (0U == remote_modem_service_data_ready(&remote_service.status) ||
        0U == remote_service.status.connected) {
        remote_data_reset();
        return;
    }
    if (NULL == p_data || 0U == size) {
        return;
    }
    if (now_ms - s_remote_last_rx_ms >= REMOTE_FRAME_RX_TIMEOUT_MS ||
        0U == s_remote_link_connected) {
        remote_data_reset();
    }
    s_remote_last_rx_ms = now_ms;

    uint8_t file_active = remote_file_active();
    for (uint16_t i = 0U; i < size; ++i) {
        const uint8_t byte = p_data[i];
        if (REMOTE_RX_IDLE == s_remote_rx_kind) {
            remote_rx_prefix(byte, file_active);
            continue;
        }
        if (REMOTE_RX_PREFIX == s_remote_rx_kind) {
            remote_rx_select(byte, file_active);
        }

        switch (s_remote_rx_kind) {
            case REMOTE_RX_FILE: {
                proto_file_frame_t frame = {0};
                if (0U != proto_file_rx_feed(&s_remote_file_rx, byte, &frame)) {
                    remote_io.pf_file_receive(&frame);
                    file_active      = remote_file_active();
                    s_remote_rx_kind = REMOTE_RX_IDLE;
                } else if (s_remote_file_rx.used <= 1U) {
                    s_remote_rx_kind = REMOTE_RX_IDLE;
                    if (1U == s_remote_file_rx.used) {
                        remote_rx_prefix(byte, file_active);
                    }
                    s_remote_file_rx.used = 0U;
                }
                break;
            }
            case REMOTE_RX_MODBUS: {
                const uint8_t previous = s_remote_rtu_rx.used;
                const size_t
                    reply_size = remote_modem_service_rtu_feed(&s_remote_rtu_rx, byte,
                                                               remote_io.pf_modbus_read,
                                                               remote_io.p_context, s_remote_rtu_tx,
                                                               sizeof(s_remote_rtu_tx) /
                                                                   sizeof(s_remote_rtu_tx[0U]));
                if (previous + 1U == PROTO_MODBUS_READ_REQUEST_SIZE) {
                    s_remote_rx_kind     = REMOTE_RX_IDLE;
                    s_remote_rtu_rx.used = 0U;
                }
                if (0U != reply_size) {
                    const platform_err_t tx   = remote_modem_service_data_send(&remote_service,
                                                                               (const uint8_t *)
                                                                                   s_remote_rtu_tx,
                                                                               (uint16_t)reply_size,
                                                                               plat_tick_get_ms());
                    remote_last_request_error = tx;
                    if (PLATFORM_ERR_OK != tx) {
                        plat_log_w("4G Modbus reply failed, ret=%d", (int)tx);
                        remote_data_reset();
                        return;
                    }
                }
                break;
            }
            case REMOTE_RX_CHECKPOINT: {
                proto_checkpoint_request_t request = {0};
                const proto_checkpoint_result_t
                    result = proto_checkpoint_feed(&s_remote_checkpoint_rx, byte, &request);
                if (PROTO_CHECKPOINT_MORE != result) {
                    s_remote_rx_kind = REMOTE_RX_IDLE;
                }
                if (PROTO_CHECKPOINT_FRAME == result || PROTO_CHECKPOINT_BAD_CHECKSUM == result) {
                    remote_io.pf_checkpoint(&request, PROTO_CHECKPOINT_FRAME == result,
                                            remote_checkpoint_send, &remote_service);
                    if (0U == remote_modem_service_data_ready(&remote_service.status)) {
                        remote_data_reset();
                        return;
                    }
                }
                break;
            }
            default:
                break;
        }
    }
}

static void remote_receive_handle(uint32_t now_ms)
{
    uint16_t       size   = 0U;
    platform_err_t result = remote_modem_service_poll(&remote_service, now_ms,
                                                      remote_rx_data,
                                                      sizeof(remote_rx_data),
                                                      &size);
    if(PLATFORM_ERR_OK != result)
    {
        /* Suppress repeated UART errors while waiting or after retries stop. */
        if(REMOTE_MODEM_STAGE_RETRY_WAIT != remote_snapshot.modem.stage &&
           REMOTE_MODEM_STAGE_FAULT != remote_snapshot.modem.stage)
        {
            plat_log_e("4G flow failed, stage=%u step=%u ret=%d",
                       (unsigned int)remote_service.status.failed_stage,
                       (unsigned int)remote_service.status.failed_step,
                       (int32_t)result);
        }
    }
    remote_data_receive(remote_rx_data, size, now_ms);
    remote_publish(0U);
}
static void remote_progress_report(remote_modem_stage_t         *p_stage,
                                   remote_modem_config_result_t *p_config_result) {
    if(*p_stage != remote_service.status.stage)
    {
        *p_stage = remote_service.status.stage;
        if (0U != remote_service.status.sim_unavailable) {
            if (REMOTE_MODEM_STAGE_RETRY_WAIT == *p_stage) {
                plat_log_w("4G SIM not ready: retry in 60 s, attempts left=%u",
                           (unsigned int)remote_service.status.sim_retries_left);
            } else if (REMOTE_MODEM_STAGE_FAULT == *p_stage) {
                plat_log_w("4G SIM not ready: automatic retries exhausted");
            }
        }
        if(REMOTE_MODEM_STAGE_NORMAL == *p_stage)
        {
            const uint8_t valid_mask = remote_service.status.identity.valid_mask;
            const uint8_t data_ready = remote_modem_service_data_ready(&remote_service.status);
            plat_log_i("4G startup_read_complete state=%s imei_read=%u iccid_read=%u "
                       "imsi_read=%u access_id_read=%u",
                       (0U != data_ready) ? "data_ready" : "awaiting_rs485_cfg",
                       (unsigned int)(0U != (valid_mask & REMOTE_MODEM_IDENTITY_IMEI)),
                       (unsigned int)(0U != (valid_mask & REMOTE_MODEM_IDENTITY_ICCID)),
                       (unsigned int)(0U != (valid_mask & REMOTE_MODEM_IDENTITY_IMSI)),
                       (unsigned int)(0U != (valid_mask & REMOTE_MODEM_IDENTITY_ID)));
        }
    }
    if(*p_config_result != remote_service.status.config_result)
    {
        *p_config_result = remote_service.status.config_result;
        if(REMOTE_MODEM_CONFIG_SUCCEEDED == *p_config_result)
        {
            plat_log_i("4G configuration complete; ID verified and normal mode "
                       "restored");
        }
        else if(REMOTE_MODEM_CONFIG_FAILED == *p_config_result)
        {
            plat_log_e("4G configuration failed, ret=%d",
                       (int32_t)remote_service.status.last_error);
        }
    }
}
static void remote_task(void *p_parameter)
{
    uint32_t                     now_ms          = plat_tick_get_ms();
    TickType_t                   last_wake       = xTaskGetTickCount();
    remote_modem_stage_t         previous_stage  = REMOTE_MODEM_STAGE_FAULT;
    remote_modem_config_result_t previous_config = REMOTE_MODEM_CONFIG_NONE;
    platform_err_t               result;
    (void)p_parameter;
    result = remote_modem_service_init(&remote_service, now_ms);
    plat_log_i("4G owner task started, service_init=%d", (int32_t)result);
    remote_publish(0U);
    for(;;)
    {
        now_ms = plat_tick_get_ms();
        remote_command_handle(now_ms);
        remote_receive_handle(plat_tick_get_ms());
        remote_link_update();
        remote_progress_report(&previous_stage, &previous_config);
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(REMOTE_TASK_POLL_MS));
    }
}
platform_err_t remote_modem_app_init(const remote_modem_app_io_t *p_io)
{
    if(NULL != remote_task_handle)
    {
        return PLATFORM_ERR_OK;
    }
    if(NULL != p_io)
    {
        remote_io = *p_io;
    }
    if (0U != remote_checkpoint_available() &&
        0U == proto_checkpoint_init(&s_remote_checkpoint_rx, remote_io.pf_checkpoint_id(),
                                    s_remote_checkpoint_payload,
                                    sizeof(s_remote_checkpoint_payload))) {
        return PLATFORM_ERR_PARAM;
    }
    remote_snapshot.modem.mode  = REMOTE_MODEM_MODE_CONFIGURATION;
    remote_snapshot.modem.stage = REMOTE_MODEM_STAGE_BOOT_WAIT;
    remote_snapshot.busy        = 1U;
    remote_queue = xQueueCreateStatic(1U, sizeof(remote_command_t),
                                      remote_queue_storage,
                                      &remote_queue_control);
    if(NULL == remote_queue)
    {
        return PLATFORM_ERR_HW;
    }
    /* Same low priority as the existing test task: timeout TX spins cannot
     * starve its button polling; audio and timer tasks remain higher priority.
     */
    remote_task_handle = xTaskCreateStatic(remote_task, "remote_modem",
                                           REMOTE_TASK_STACK_WORDS, NULL,
                                           tskIDLE_PRIORITY, remote_task_stack,
                                           &remote_task_control);
    return (NULL != remote_task_handle) ? PLATFORM_ERR_OK : PLATFORM_ERR_HW;
}
static platform_err_t remote_request_submit(const remote_command_t *p_command)
{
    platform_err_t result = PLATFORM_ERR_OK;
    taskENTER_CRITICAL();
    if(0U == remote_backend_ready)
    {
        result = PLATFORM_ERR_HW;
    }
    else if ((0U != remote_request_reserved) ||
             ((REMOTE_COMMAND_CONFIG == p_command->type)
                  ? (0U == remote_modem_service_config_ready(&remote_snapshot.modem))
                  : (0U == remote_modem_service_data_ready(&remote_snapshot.modem))))
    {
        result = PLATFORM_ERR_BUSY;
    }
    else
    {
        remote_request_reserved = 1U;
        s_config_reserved = (REMOTE_COMMAND_CONFIG == p_command->type);
        remote_snapshot.busy    = 1U;
    }
    taskEXIT_CRITICAL();
    if(PLATFORM_ERR_OK != result)
    {
        return result;
    }
    if(pdPASS != xQueueSend(remote_queue, p_command, 0U))
    {
        taskENTER_CRITICAL();
        remote_request_reserved = 0U;
        s_config_reserved = 0U;
        remote_snapshot.busy    = (0U == remote_modem_service_config_ready(&remote_snapshot.modem));
        taskEXIT_CRITICAL();
        return PLATFORM_ERR_BUSY;
    }
    return PLATFORM_ERR_OK;
}
platform_err_t remote_modem_app_config_request(const uint8_t *p_id,
                                               uint16_t       size,
                                               const char    *p_host,
                                               uint16_t       port) {
    remote_command_t     command = {.type = REMOTE_COMMAND_CONFIG};
    const platform_err_t ret     = remote_modem_service_config_prepare(&command.payload.config,
                                                                        p_id, size, p_host, port);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    if (0U != remote_file_active()) {
        return PLATFORM_ERR_BUSY;
    }
    return remote_request_submit(&command);
}
platform_err_t remote_modem_app_send_request(const uint8_t *p_data,
                                             uint16_t       size)
{
    return remote_modem_app_send_notify(p_data, size, NULL);
}

platform_err_t remote_modem_app_send_notify(const uint8_t *p_data, uint16_t size,
                                            remote_modem_tx_done_t pf_done)
{
    remote_command_t command = {0};
    if((NULL == p_data) || (0U == size) || (size > sizeof(command.payload.data)))
    {
        return PLATFORM_ERR_PARAM;
    }
    command.type = REMOTE_COMMAND_SEND;
    command.size = size;
    command.pf_done = pf_done;
    memcpy(command.payload.data, p_data, size);
    return remote_request_submit(&command);
}
platform_err_t remote_modem_app_status_get(remote_modem_app_status_t *p_status)
{
    if(NULL == p_status)
    {
        return PLATFORM_ERR_PARAM;
    }
    taskENTER_CRITICAL();
    *p_status = remote_snapshot;
    taskEXIT_CRITICAL();
    return (NULL != remote_task_handle) ? PLATFORM_ERR_OK : PLATFORM_ERR_HW;
}
/* Caller holds the same critical section as remote_publish(). */
static platform_err_t remote_read_state_locked(void) {
    if (0U == remote_backend_ready) {
        return PLATFORM_ERR_HW;
    }
    if (0U != s_config_reserved) {
        return PLATFORM_ERR_BUSY;
    }
    switch (remote_snapshot.modem.stage) {
        case REMOTE_MODEM_STAGE_NORMAL:
            return PLATFORM_ERR_OK;
        case REMOTE_MODEM_STAGE_RETRY_WAIT:
        case REMOTE_MODEM_STAGE_FAULT:
            return PLATFORM_ERR_HW;
        default:
            return PLATFORM_ERR_BUSY;
    }
}

platform_err_t remote_modem_app_identity_get(remote_modem_identity_t *p_identity) {
    if (NULL == p_identity) {
        return PLATFORM_ERR_PARAM;
    }
    const uint8_t required = REMOTE_MODEM_IDENTITY_IMEI | REMOTE_MODEM_IDENTITY_ICCID |
                             REMOTE_MODEM_IDENTITY_IMSI;
    taskENTER_CRITICAL();
    platform_err_t ret = remote_read_state_locked();
    if (PLATFORM_ERR_OK == ret) {
        if (required == (remote_snapshot.modem.identity.valid_mask & required)) {
            *p_identity = remote_snapshot.modem.identity;
        } else {
            ret = PLATFORM_ERR_HW;
        }
    }
    taskEXIT_CRITICAL();
    return ret;
}

platform_err_t remote_modem_app_config_get(remote_modem_config_t *p_config) {
    if (NULL == p_config) {
        return PLATFORM_ERR_PARAM;
    }
    taskENTER_CRITICAL();
    platform_err_t ret = remote_read_state_locked();
    if (PLATFORM_ERR_OK == ret) {
        if (0U != s_read_config.port) {
            *p_config = s_read_config;
        } else {
            ret = PLATFORM_ERR_HW;
        }
    }
    taskEXIT_CRITICAL();
    return ret;
}
