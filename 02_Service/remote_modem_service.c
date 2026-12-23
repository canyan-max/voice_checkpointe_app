/** One bounded state machine for startup reads, configuration and recovery. */
#include <stddef.h>
#include <string.h>
#include "remote_modem_service.h"
#include "bsp_remote_modem.h"
#define REMOTE_SEND_TIMEOUT_MS 500U
#define REMOTE_REPLY_TIMEOUT_MS 3000U
#define REMOTE_BOOT_SETTLE_MS 2000U
#define REMOTE_RESTART_TIMEOUT_MS 30000U
#define REMOTE_QUIET_MS 100U
#define REMOTE_RECOVERY_QUIET_MS 3000U
#define REMOTE_QUIET_TIMEOUT_MS 6000U
#define REMOTE_RECOVERY_TIMEOUT_MS 30000U
#define REMOTE_FLOW_TIMEOUT_MS 120000U
#define REMOTE_RETRY_DELAY_MS (10000U)
#define REMOTE_SIM_RETRY_DELAY_MS (60000U)
#define REMOTE_SIM_RETRY_COUNT (2U)
#define REMOTE_QUIET_READ 0U
#define REMOTE_QUIET_WRITE 1U
#define REMOTE_QUIET_RECOVER 2U
#define REMOTE_DEFAULT_PORT (15000U)
#define REMOTE_HOST_LABEL_MAX (63U)
static const uint8_t remote_heartbeat[] = "www.usr.cn";
static const char    s_remote_default_host[] = "62195.cnsh.iot-tcp.com";
/* Workflow order belongs here; chip command strings remain below BSP. */
static const bsp_remote_modem_operation_t remote_modem_commands[] =
    {BSP_REMOTE_MODEM_CONFIG_ENTER,
     BSP_REMOTE_MODEM_TRANSPARENT_ENABLE,
     BSP_REMOTE_MODEM_FRAME_CONVERSION_DISABLE,
     BSP_REMOTE_MODEM_DATA_ENCODING_DISABLE,
     BSP_REMOTE_MODEM_HEARTBEAT_SET,
     BSP_REMOTE_MODEM_REGISTRATION_SET,
     BSP_REMOTE_MODEM_SERVER_SET,
     BSP_REMOTE_MODEM_SECONDARY_DISABLE,
     BSP_REMOTE_MODEM_SECURITY_DISABLE,
     BSP_REMOTE_MODEM_STATUS_ENABLE,
     BSP_REMOTE_MODEM_CONFIG_SAVE,
     BSP_REMOTE_MODEM_RESTART};
static const bsp_remote_modem_operation_t remote_modem_runtime_commands[] =
    {BSP_REMOTE_MODEM_CONFIG_ENTER,        BSP_REMOTE_MODEM_SIM_QUERY,
     BSP_REMOTE_MODEM_DEVICE_ID_QUERY,     BSP_REMOTE_MODEM_SIM_ID_QUERY,
     BSP_REMOTE_MODEM_SUBSCRIBER_ID_QUERY, BSP_REMOTE_MODEM_REGISTRATION_QUERY,
     BSP_REMOTE_MODEM_CONNECTION_QUERY,    BSP_REMOTE_MODEM_SERVER_QUERY,
     BSP_REMOTE_MODEM_SIGNAL_QUERY,        BSP_REMOTE_MODEM_CONFIG_EXIT};
#define REMOTE_CONFIG_COUNT (sizeof(remote_modem_commands) / sizeof(remote_modem_commands[0]))
#define REMOTE_CONFIG_FIRST_WRITE_STEP (1U) /* Step zero enters AT mode. */
#define REMOTE_READ_COUNT (sizeof(remote_modem_runtime_commands) / sizeof(remote_modem_runtime_commands[0]))
#define REMOTE_READ_EXIT_STEP (REMOTE_READ_COUNT - 1U)
_Static_assert(BSP_REMOTE_MODEM_HOST_MAX == REMOTE_MODEM_HOST_MAX, "4G host length mismatch");
_Static_assert(REMOTE_CONFIG_COUNT <= 255U && REMOTE_READ_COUNT <= 255U,
               "Modem step counters must hold command counts");

uint8_t remote_modem_service_id_is_valid(const uint8_t *p_id, uint16_t size)
{
    uint16_t index;
    if((NULL == p_id) || (REMOTE_MODEM_ID_SIZE != size))
    {
        return 0U;
    }
    for(index = 0U; index < size; ++index)
    {
        uint8_t c = p_id[index];
        if(!(((c >= '0') && (c <= '9')) || ((c >= 'a') && (c <= 'z')) ||
             ((c >= 'A') && (c <= 'Z'))))
        {
            return 0U;
        }
    }
    return 1U;
}

static uint8_t remote_host_is_valid(const uint8_t *p_host, uint16_t size) {
    if (0U == size || size > REMOTE_MODEM_HOST_MAX) {
        return 0U;
    }
    uint16_t label_size = 0U;
    for (uint16_t i = 0U; i < size; ++i) {
        const uint8_t byte = p_host[i];
        if ('.' == byte) {
            if (0U == label_size || '-' == p_host[i - 1U]) {
                return 0U;
            }
            label_size = 0U;
        } else {
            const uint8_t alnum = (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'z') ||
                                  (byte >= 'A' && byte <= 'Z');
            if ((!alnum && ('-' != byte || 0U == label_size)) ||
                ++label_size > REMOTE_HOST_LABEL_MAX) {
                return 0U;
            }
        }
    }
    return ('-' != p_host[size - 1U]);
}

platform_err_t remote_modem_service_config_prepare(remote_modem_config_t *p_config,
                                                   const uint8_t        *p_id,
                                                   uint16_t              id_size,
                                                   const char           *p_host,
                                                   uint16_t              port) {
    if (NULL == p_config || 0U == remote_modem_service_id_is_valid(p_id, id_size)) {
        return PLATFORM_ERR_PARAM;
    }
    if (NULL == p_host || '\0' == p_host[0U]) {
        p_host = s_remote_default_host;
    }
    uint16_t host_size = 0U;
    while (host_size <= REMOTE_MODEM_HOST_MAX && '\0' != p_host[host_size]) {
        ++host_size;
    }
    if (0U == remote_host_is_valid((const uint8_t *)p_host, host_size)) {
        return PLATFORM_ERR_PARAM;
    }
    memcpy(p_config->id, p_id, id_size);
    memcpy(p_config->host, p_host, host_size);
    p_config->host_size = host_size;
    p_config->port      = (0U == port) ? REMOTE_DEFAULT_PORT : port;
    return PLATFORM_ERR_OK;
}

uint8_t remote_modem_service_data_ready(const remote_modem_status_t *p_status) {
    return (NULL != p_status && REMOTE_MODEM_STAGE_NORMAL == p_status->stage &&
            0U != (p_status->identity.valid_mask & REMOTE_MODEM_IDENTITY_ID));
}

static uint8_t remote_stage_is_faulted(remote_modem_stage_t stage) {
    return (REMOTE_MODEM_STAGE_RETRY_WAIT == stage || REMOTE_MODEM_STAGE_FAULT == stage);
}

uint8_t remote_modem_service_config_ready(const remote_modem_status_t *p_status) {
    if (NULL == p_status || REMOTE_MODEM_CONFIG_RUNNING == p_status->config_result) {
        return 0U;
    }
    return (REMOTE_MODEM_STAGE_BOOT_WAIT == p_status->stage ||
            REMOTE_MODEM_STAGE_STARTUP_READ == p_status->stage ||
            REMOTE_MODEM_STAGE_NORMAL == p_status->stage ||
            0U != remote_stage_is_faulted(p_status->stage));
}

static void
remote_quiet_start(remote_modem_service_t *s, uint8_t target, uint32_t now_ms)
{
    s->status.mode      = REMOTE_MODEM_MODE_CONFIGURATION;
    s->status.stage     = REMOTE_MODEM_STAGE_QUIET;
    s->quiet_target     = target;
    s->stage_start_ms   = now_ms;
    s->last_rx_ms       = now_ms;
    s->pending          = 0U;
    s->status.connected = 0U;
    (void)bsp_remote_modem_session_reset();
}
static void remote_record_failure(remote_modem_service_t *s, platform_err_t error) {
    s->status.last_error   = error;
    s->status.failed_stage = s->status.stage;
    s->status.failed_step  = s->status.step;
    s->status.mode         = REMOTE_MODEM_MODE_CONFIGURATION;
    s->status.connected    = 0U;
    s->pending             = 0U;
    s->config_takeover     = 0U;
    s->read_config.port    = 0U;
    memset(&s->status.identity, 0, sizeof(s->status.identity));
    if (REMOTE_MODEM_CONFIG_RUNNING == s->status.config_result) {
        s->status.config_result = REMOTE_MODEM_CONFIG_FAILED;
    }
}

static void remote_retry_wait(remote_modem_service_t *s, uint32_t now_ms) {
    if (0U != s->status.sim_unavailable) {
        if (0U == s->status.sim_retries_left) {
            s->status.stage = REMOTE_MODEM_STAGE_FAULT;
            return;
        }
        s->retry_delay_ms = REMOTE_SIM_RETRY_DELAY_MS;
        s->retry_target   = (REMOTE_MODEM_MODE_NORMAL == s->status.mode)
                               ? REMOTE_QUIET_READ
                               : REMOTE_QUIET_RECOVER;
    } else {
        s->retry_delay_ms = REMOTE_RETRY_DELAY_MS;
        s->retry_target   = REMOTE_QUIET_RECOVER;
    }
    s->status.stage   = REMOTE_MODEM_STAGE_RETRY_WAIT;
    s->stage_start_ms = now_ms;
}

static void remote_retry_start(remote_modem_service_t *s, uint32_t now_ms) {
    /* Leaving the wait for CFG does not spend a SIM retry. */
    if (0U != s->status.sim_unavailable) {
        --s->status.sim_retries_left;
    }
    /* Keep the silence already observed during the retry delay. */
    const uint32_t last_rx_ms = s->last_rx_ms;
    s->flow_start_ms          = now_ms;
    s->recovery_attempted     = 1U;
    remote_quiet_start(s, s->retry_target, now_ms);
    s->last_rx_ms = last_rx_ms;
}

static void remote_fail(remote_modem_service_t *s, platform_err_t error, uint32_t now_ms) {
    const uint8_t startup_read_failed = (REMOTE_MODEM_STAGE_STARTUP_READ == s->status.stage &&
                                         REMOTE_MODEM_CONFIG_RUNNING != s->status.config_result);
    remote_record_failure(s, error);
    if (0U == s->status.sim_unavailable && 0U == startup_read_failed &&
        0U == s->recovery_attempted) {
        s->recovery_attempted = 1U;
        s->flow_start_ms      = now_ms;
        remote_quiet_start(s, REMOTE_QUIET_RECOVER, now_ms);
    } else {
        remote_retry_wait(s, now_ms);
        (void)bsp_remote_modem_session_reset();
    }
}
static platform_err_t remote_step_send(remote_modem_service_t *s,
                                       uint32_t                now_ms)
{
    bsp_remote_modem_request_t request = {0};
    platform_err_t             result;
    if(REMOTE_MODEM_STAGE_WRITE_CONFIG == s->status.stage)
    {
        if(s->status.step >= REMOTE_CONFIG_COUNT)
        {
            return PLATFORM_ERR_PARAM;
        }
        request.operation = remote_modem_commands[s->status.step];
    }
    else if(REMOTE_MODEM_STAGE_STARTUP_READ == s->status.stage)
    {
        if(s->status.step >= REMOTE_READ_COUNT)
        {
            return PLATFORM_ERR_PARAM;
        }
        request.operation = remote_modem_runtime_commands[s->status.step];
        if (BSP_REMOTE_MODEM_SIGNAL_QUERY == request.operation && 0U != s->skip_signal_query) {
            s->status.step    = REMOTE_READ_EXIT_STEP;
            request.operation = BSP_REMOTE_MODEM_CONFIG_EXIT;
        }
    }
    else if(REMOTE_MODEM_STAGE_RECOVER_ENTER == s->status.stage)
    {
        request.operation = BSP_REMOTE_MODEM_CONFIG_ENTER;
    }
    else if(REMOTE_MODEM_STAGE_RECOVER_EXIT == s->status.stage)
    {
        request.operation = BSP_REMOTE_MODEM_CONFIG_EXIT;
    }
    else
    {
        return PLATFORM_ERR_PARAM;
    }
    switch(request.operation)
    {
        case BSP_REMOTE_MODEM_HEARTBEAT_SET:
            request.p_text           = remote_heartbeat;
            request.size             = sizeof(remote_heartbeat) - 1U;
            request.interval_seconds = 60U;
            break;
        case BSP_REMOTE_MODEM_REGISTRATION_SET:
            request.p_text = s->requested_config.id;
            request.size   = REMOTE_MODEM_ID_SIZE;
            break;
        case BSP_REMOTE_MODEM_SERVER_SET:
            request.p_text = s->requested_config.host;
            request.size   = s->requested_config.host_size;
            request.port   = s->requested_config.port;
            break;
        default:
            break;
    }
    result = bsp_remote_modem_command_start(&request, now_ms,
                                            REMOTE_SEND_TIMEOUT_MS,
                                            REMOTE_REPLY_TIMEOUT_MS);
    if(PLATFORM_ERR_OK == result)
    {
        s->pending = 1U;
    }
    return result;
}
static platform_err_t remote_query_commit(remote_modem_service_t          *s,
                                          const bsp_remote_modem_report_t *r)
{
    remote_modem_identity_t     *identity = &s->status.identity;
    bsp_remote_modem_operation_t operation;
    if(s->status.step >= REMOTE_READ_COUNT)
    {
        return PLATFORM_ERR_PARAM;
    }
    operation = remote_modem_runtime_commands[s->status.step];
    switch(operation)
    {
        case BSP_REMOTE_MODEM_DEVICE_ID_QUERY:
            if(0U == (r->identity.valid_mask & BSP_REMOTE_MODEM_ID_DEVICE))
            {
                return PLATFORM_ERR_HW;
            }
            memcpy(identity->imei, r->identity.device_id,
                   sizeof(identity->imei));
            identity->valid_mask |= REMOTE_MODEM_IDENTITY_IMEI;
            break;
        case BSP_REMOTE_MODEM_SIM_ID_QUERY:
            if(0U == (r->identity.valid_mask & BSP_REMOTE_MODEM_ID_SIM))
            {
                return PLATFORM_ERR_HW;
            }
            memcpy(identity->iccid, r->identity.sim_id,
                   sizeof(identity->iccid));
            identity->valid_mask |= REMOTE_MODEM_IDENTITY_ICCID;
            break;
        case BSP_REMOTE_MODEM_SUBSCRIBER_ID_QUERY:
            if(0U == (r->identity.valid_mask & BSP_REMOTE_MODEM_ID_SUBSCRIBER))
            {
                return PLATFORM_ERR_HW;
            }
            memcpy(identity->imsi, r->identity.subscriber_id,
                   sizeof(identity->imsi));
            identity->valid_mask |= REMOTE_MODEM_IDENTITY_IMSI;
            break;
        case BSP_REMOTE_MODEM_REGISTRATION_QUERY:
            /* Unconfigured factory registration is allowed during startup.
             * A successful configuration must read back exactly our new ID. */
            if((0U !=
                (r->identity.valid_mask & BSP_REMOTE_MODEM_ID_REGISTRATION)) &&
               (strlen(r->identity.registration) == REMOTE_MODEM_ID_SIZE) &&
               (0U !=
                remote_modem_service_id_is_valid((const uint8_t *)
                                                     r->identity.registration,
                                                 REMOTE_MODEM_ID_SIZE)))
            {
                memcpy(identity->id, r->identity.registration,
                       sizeof(identity->id));
                identity->valid_mask |= REMOTE_MODEM_IDENTITY_ID;
            }
            if((REMOTE_MODEM_CONFIG_RUNNING == s->status.config_result) &&
               ((0U == (identity->valid_mask & REMOTE_MODEM_IDENTITY_ID)) ||
                (0 !=
                 memcmp(identity->id, s->requested_config.id, REMOTE_MODEM_ID_SIZE))))
            {
                return PLATFORM_ERR_HW;
            }
            break;
        case BSP_REMOTE_MODEM_SERVER_QUERY:
            s->read_config.port = 0U;
            if (PLATFORM_ERR_OK == r->command_result && 0U != r->port &&
                0U != (identity->valid_mask & REMOTE_MODEM_IDENTITY_ID) &&
                0U != remote_host_is_valid((const uint8_t *)r->host, r->host_size)) {
                memcpy(s->read_config.id, identity->id, sizeof(s->read_config.id));
                memcpy(s->read_config.host, r->host, r->host_size);
                s->read_config.host_size = r->host_size;
                s->read_config.port      = r->port;
            }
            break;
        case BSP_REMOTE_MODEM_CONNECTION_QUERY:
            if(0U == r->connection_present)
            {
                return PLATFORM_ERR_HW;
            }
            s->status.connected = r->connected;
            break;
        case BSP_REMOTE_MODEM_SIGNAL_QUERY:
            if (PLATFORM_ERR_OK == r->command_result && 0U != r->signal_present) {
                identity->signal_rssi = r->signal_rssi;
                identity->signal_ber  = r->signal_ber;
                identity->valid_mask |= REMOTE_MODEM_IDENTITY_SIGNAL;
            }
            break;
        default:
            break;
    }
    return PLATFORM_ERR_OK;
}
static void remote_boot_wait(remote_modem_service_t *s,
                             uint32_t                now_ms,
                             uint8_t                 confirmed_ready)
{
    s->status.mode       = REMOTE_MODEM_MODE_CONFIGURATION;
    s->status.stage      = REMOTE_MODEM_STAGE_BOOT_WAIT;
    s->boot_ready        = confirmed_ready;
    s->stage_start_ms    = now_ms;
    s->status.step       = 0U;
    s->status.connected  = 0U;
    s->pending           = 0U;
    s->skip_signal_query = 0U;
    s->read_config.port  = 0U;
    memset(&s->status.identity, 0, sizeof(s->status.identity));
    (void)bsp_remote_modem_session_reset();
}
static platform_err_t remote_completion(remote_modem_service_t          *s,
                                        const bsp_remote_modem_report_t *r,
                                        uint32_t                         now_ms)
{
    platform_err_t result = r->command_result;
    s->pending            = 0U;
    if (REMOTE_MODEM_STAGE_STARTUP_READ == s->status.stage && s->status.step < REMOTE_READ_COUNT) {
        const bsp_remote_modem_operation_t
                      operation   = remote_modem_runtime_commands[s->status.step];
        /* These optional readbacks can be skipped after a terminal ERROR. */
        if ((BSP_REMOTE_MODEM_SERVER_QUERY == operation ||
             BSP_REMOTE_MODEM_SIGNAL_QUERY == operation) &&
            0U != (r->events & BSP_REMOTE_MODEM_EVENT_COMMAND_REJECTED)) {
            result = PLATFORM_ERR_OK;
        }
        if (BSP_REMOTE_MODEM_SIGNAL_QUERY == operation && PLATFORM_ERR_TIMEOUT == result) {
            /* Drain any late CSQ reply before sending another AT command.
             * Retry startup reads without CSQ and preserve any running CFG request. */
            s->skip_signal_query = 1U;
            s->flow_start_ms     = now_ms;
            remote_quiet_start(s, REMOTE_QUIET_RECOVER, now_ms);
            return PLATFORM_ERR_OK;
        }
        const uint8_t sim_missing = (BSP_REMOTE_MODEM_SIM_QUERY == operation &&
                                     (0U != (r->events & BSP_REMOTE_MODEM_EVENT_SIM_NOT_READY) ||
                                      (PLATFORM_ERR_OK == result && 0U == r->sim_ready)));
        if (BSP_REMOTE_MODEM_SIM_QUERY == operation && PLATFORM_ERR_OK == result &&
            0U == sim_missing) {
            s->status.sim_unavailable  = 0U;
            s->status.sim_retries_left = 0U;
        }
        if (0U != s->config_takeover && (PLATFORM_ERR_OK == result || 0U != sim_missing) &&
            0U == (r->events & BSP_REMOTE_MODEM_EVENT_READY)) {
            s->config_takeover = 0U;
            if (BSP_REMOTE_MODEM_CONFIG_EXIT == operation) {
                remote_quiet_start(s, REMOTE_QUIET_WRITE, now_ms);
            } else {
                /* The current AT command is complete and the module is already in AT mode. */
                s->status.stage = REMOTE_MODEM_STAGE_WRITE_CONFIG;
                s->status.step  = REMOTE_CONFIG_FIRST_WRITE_STEP;
            }
            return PLATFORM_ERR_OK;
        }
        if (0U != sim_missing) {
            if (0U == s->status.sim_unavailable) {
                s->status.sim_unavailable  = 1U;
                s->status.sim_retries_left = REMOTE_SIM_RETRY_COUNT;
            }
            remote_record_failure(s, PLATFORM_ERR_HW);
            /* Do not query SIM-dependent values. Use the normal AT exit step. */
            s->status.step = REMOTE_READ_EXIT_STEP;
            if (0U != (r->events & BSP_REMOTE_MODEM_EVENT_READY)) {
                remote_retry_wait(s, now_ms);
            }
            return PLATFORM_ERR_OK;
        }
        if (BSP_REMOTE_MODEM_CONFIG_EXIT == operation && 0U != s->status.sim_unavailable &&
            PLATFORM_ERR_OK == result) {
            s->status.mode = REMOTE_MODEM_MODE_NORMAL;
            remote_retry_wait(s, now_ms);
            return PLATFORM_ERR_OK;
        }
    }
    if (PLATFORM_ERR_OK != result) {
        return result;
    }
    switch(s->status.stage)
    {
        case REMOTE_MODEM_STAGE_STARTUP_READ:
            result = remote_query_commit(s, r);
            if(PLATFORM_ERR_OK != result)
            {
                return result;
            }
            ++s->status.step;
            if(s->status.step == REMOTE_READ_COUNT)
            {
                /* Last command is EXIT; its OK is mandatory for normal mode. */
                s->status.mode        = REMOTE_MODEM_MODE_NORMAL;
                s->status.stage       = REMOTE_MODEM_STAGE_NORMAL;
                s->recovery_attempted = 0U;
                s->skip_signal_query  = 0U;
                if(REMOTE_MODEM_CONFIG_RUNNING == s->status.config_result)
                {
                    s->status.config_result = REMOTE_MODEM_CONFIG_SUCCEEDED;
                }
            }
            break;
        case REMOTE_MODEM_STAGE_WRITE_CONFIG:
            ++s->status.step;
            if(s->status.step == REMOTE_CONFIG_COUNT)
            {
                s->status.stage   = REMOTE_MODEM_STAGE_RESTART_WAIT;
                s->stage_start_ms = now_ms;
                if(0U != (r->events & BSP_REMOTE_MODEM_EVENT_READY))
                {
                    remote_boot_wait(s, now_ms, 1U);
                }
            }
            break;
        case REMOTE_MODEM_STAGE_RECOVER_ENTER:
            s->status.stage = REMOTE_MODEM_STAGE_RECOVER_EXIT;
            break;
        case REMOTE_MODEM_STAGE_RECOVER_EXIT:
            /* Recovery never changes a failed configuration into success. */
            memset(&s->status.identity, 0, sizeof(s->status.identity));
            remote_quiet_start(s, REMOTE_QUIET_READ, now_ms);
            break;
        default:
            return PLATFORM_ERR_HW;
    }
    return PLATFORM_ERR_OK;
}
platform_err_t remote_modem_service_init(remote_modem_service_t *s,
                                         uint32_t                now_ms)
{
    platform_err_t result;
    if(NULL == s)
    {
        return PLATFORM_ERR_PARAM;
    }
    if(0U != s->initialized)
    {
        return PLATFORM_ERR_BUSY;
    }
    memset(s, 0, sizeof(*s));
    result = bsp_remote_modem_init();
    if(PLATFORM_ERR_OK != result)
    {
        s->status.stage      = REMOTE_MODEM_STAGE_FAULT;
        s->status.last_error = result;
        return result;
    }
    s->initialized   = 1U;
    s->flow_start_ms = now_ms;
    remote_boot_wait(s, now_ms, 0U);
    return PLATFORM_ERR_OK;
}
platform_err_t remote_modem_service_config_start(remote_modem_service_t *p_service,
                                                 const remote_modem_config_t *p_config,
                                                 uint32_t now_ms) {
    if (NULL == p_service || NULL == p_config || 0U == p_config->port ||
        0U == remote_modem_service_id_is_valid(p_config->id, sizeof(p_config->id)) ||
        0U == remote_host_is_valid(p_config->host, p_config->host_size)) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == p_service->initialized) {
        return PLATFORM_ERR_HW;
    }
    if (0U == remote_modem_service_config_ready(&p_service->status)) {
        return PLATFORM_ERR_BUSY;
    }
    p_service->requested_config     = *p_config;
    p_service->read_config.port     = 0U;
    p_service->status.config_result = REMOTE_MODEM_CONFIG_RUNNING;
    p_service->status.last_error    = PLATFORM_ERR_OK;
    p_service->recovery_attempted   = 0U;
    p_service->flow_start_ms        = now_ms;
    if (REMOTE_MODEM_STAGE_BOOT_WAIT == p_service->status.stage ||
        REMOTE_MODEM_STAGE_STARTUP_READ == p_service->status.stage) {
        p_service->config_takeover = 1U;
    } else {
        remote_quiet_start(p_service, REMOTE_QUIET_WRITE, now_ms);
    }
    return PLATFORM_ERR_OK;
}
platform_err_t remote_modem_service_poll(remote_modem_service_t *s,
                                         uint32_t                now_ms,
                                         uint8_t                *p_data,
                                         uint16_t                capacity,
                                         uint16_t               *p_size)
{
    bsp_remote_modem_report_t report   = {0};
    uint16_t                  received = 0U;
    uint8_t                   was_normal;
    platform_err_t            result;
    if((NULL == s) || (NULL == p_data) || (0U == capacity) || (NULL == p_size))
    {
        return PLATFORM_ERR_PARAM;
    }
    *p_size = 0U;
    if(0U == s->initialized)
    {
        return PLATFORM_ERR_HW;
    }
    was_normal = (uint8_t)(REMOTE_MODEM_STAGE_NORMAL == s->status.stage);
    result     = bsp_remote_modem_poll(now_ms, p_data, capacity, &received,
                                       &report);
    if(0U != received)
    {
        s->last_rx_ms = now_ms;
    }
    if(PLATFORM_ERR_OK != result)
    {
        if(0U == remote_stage_is_faulted(s->status.stage))
        {
            remote_fail(s, result, now_ms);
        }
        return result;
    }
    if((0U != s->pending) &&
       (0U != (report.events & BSP_REMOTE_MODEM_EVENT_COMMAND_DONE)))
    {
        result = remote_completion(s, &report, now_ms);
        if(PLATFORM_ERR_OK != result)
        {
            remote_fail(s, result, now_ms);
            /* A fresh boot is a known synchronization boundary. Never lose
             * READY just because it also invalidated the pending command. */
            if (0U != (report.events & BSP_REMOTE_MODEM_EVENT_READY) &&
                0U == s->status.sim_unavailable)
            {
                remote_boot_wait(s, now_ms, 1U);
            }
            return result;
        }
    }
    if (0U != (report.events & BSP_REMOTE_MODEM_EVENT_READY) &&
        (0U == remote_stage_is_faulted(s->status.stage) || 0U == s->status.sim_unavailable))
    {
        if((REMOTE_MODEM_STAGE_NORMAL == s->status.stage) ||
           (0U != remote_stage_is_faulted(s->status.stage)))
        {
            s->flow_start_ms      = now_ms;
            s->recovery_attempted = 0U;
            remote_boot_wait(s, now_ms, 1U);
        }
        else if((REMOTE_MODEM_STAGE_RESTART_WAIT == s->status.stage) ||
                (REMOTE_MODEM_STAGE_BOOT_WAIT == s->status.stage))
        {
            remote_boot_wait(s, now_ms, 1U);
        }
        else if((REMOTE_MODEM_STAGE_QUIET == s->status.stage) &&
                (REMOTE_QUIET_READ == s->quiet_target))
        {
            remote_boot_wait(s, now_ms, 1U);
        }
        else if((REMOTE_MODEM_STAGE_QUIET == s->status.stage) &&
                (REMOTE_QUIET_WRITE == s->quiet_target))
        {
            remote_fail(s, PLATFORM_ERR_HW, now_ms);
            return PLATFORM_ERR_HW;
        }
        else if((REMOTE_MODEM_STAGE_QUIET != s->status.stage) &&
                (REMOTE_MODEM_STAGE_RECOVER_ENTER != s->status.stage) &&
                (REMOTE_MODEM_STAGE_RECOVER_EXIT != s->status.stage))
        {
            remote_fail(s, PLATFORM_ERR_HW, now_ms);
            return PLATFORM_ERR_HW;
        }
    }
    if(0U != (report.events & (BSP_REMOTE_MODEM_EVENT_LINK |
                               BSP_REMOTE_MODEM_EVENT_UNREGISTERED)))
    {
        s->status.connected = report.connected;
    }
    if(REMOTE_MODEM_STAGE_NORMAL == s->status.stage)
    {
        if (0U != was_normal && 0U != remote_modem_service_data_ready(&s->status))
        {
            *p_size = received;
        }
        return PLATFORM_ERR_OK;
    }
    if (REMOTE_MODEM_STAGE_FAULT == s->status.stage) {
        return PLATFORM_ERR_OK;
    }
    if (REMOTE_MODEM_STAGE_RETRY_WAIT == s->status.stage) {
        if ((now_ms - s->stage_start_ms) < s->retry_delay_ms) {
            return PLATFORM_ERR_OK;
        }
        remote_retry_start(s, now_ms);
    }
    if((now_ms - s->flow_start_ms) >= REMOTE_FLOW_TIMEOUT_MS)
    {
        remote_fail(s, PLATFORM_ERR_TIMEOUT, now_ms);
        return PLATFORM_ERR_TIMEOUT;
    }
    if(REMOTE_MODEM_STAGE_BOOT_WAIT == s->status.stage)
    {
        if(((0U != s->boot_ready) &&
            ((now_ms - s->stage_start_ms) >= REMOTE_BOOT_SETTLE_MS)) ||
           ((0U == s->boot_ready) &&
            ((now_ms - s->stage_start_ms) >= REMOTE_RESTART_TIMEOUT_MS)))
        {
            const uint8_t target = (0U != s->config_takeover) ? REMOTE_QUIET_WRITE : REMOTE_QUIET_READ;
            s->config_takeover = 0U;
            remote_quiet_start(s, target, now_ms);
        }
    }
    else if(REMOTE_MODEM_STAGE_QUIET == s->status.stage)
    {
        uint32_t quiet_ms = (REMOTE_QUIET_RECOVER == s->quiet_target)
                                ? REMOTE_RECOVERY_QUIET_MS
                                : REMOTE_QUIET_MS;
        /* Normal business RX must not postpone an accepted configuration.

         * * Only recovery of an ambiguous old AT reply needs RX silence. */
        if(((REMOTE_QUIET_RECOVER == s->quiet_target) &&
            ((now_ms - s->last_rx_ms) >= quiet_ms)) ||
           ((REMOTE_QUIET_RECOVER != s->quiet_target) &&
            ((now_ms - s->stage_start_ms) >= quiet_ms)))
        {
            /* All stale bytes observed during quieting have been consumed. */
            (void)bsp_remote_modem_session_reset();
            s->status.step  = 0U;
            s->status.stage = (REMOTE_QUIET_WRITE == s->quiet_target)
                                  ? REMOTE_MODEM_STAGE_WRITE_CONFIG
                                  : ((REMOTE_QUIET_READ == s->quiet_target)
                                         ? REMOTE_MODEM_STAGE_STARTUP_READ
                                         : REMOTE_MODEM_STAGE_RECOVER_ENTER);
        }
        else if((now_ms - s->stage_start_ms) >=
                ((REMOTE_QUIET_RECOVER == s->quiet_target)
                     ? REMOTE_RECOVERY_TIMEOUT_MS
                     : REMOTE_QUIET_TIMEOUT_MS))
        {
            remote_fail(s, PLATFORM_ERR_TIMEOUT, now_ms);
            return PLATFORM_ERR_TIMEOUT;
        }
    }
    else if(REMOTE_MODEM_STAGE_RESTART_WAIT == s->status.stage)
    {
        if((now_ms - s->stage_start_ms) >= REMOTE_RESTART_TIMEOUT_MS)
        {
            remote_fail(s, PLATFORM_ERR_TIMEOUT, now_ms);
            return PLATFORM_ERR_TIMEOUT;
        }
    }
    if((0U == s->pending) &&
       ((REMOTE_MODEM_STAGE_STARTUP_READ == s->status.stage) ||
        (REMOTE_MODEM_STAGE_WRITE_CONFIG == s->status.stage) ||
        (REMOTE_MODEM_STAGE_RECOVER_ENTER == s->status.stage) ||
        (REMOTE_MODEM_STAGE_RECOVER_EXIT == s->status.stage)))
    {
        result = remote_step_send(s, now_ms);
        if(PLATFORM_ERR_OK != result)
        {
            remote_fail(s, result, now_ms);
        }
    }
    return result;
}
platform_err_t remote_modem_service_data_send(remote_modem_service_t *s,
                                              const uint8_t          *p_data,
                                              uint16_t                size,
                                              uint32_t                now_ms)
{
    platform_err_t result;
    if((NULL == s) || (NULL == p_data) || (0U == size))
    {
        return PLATFORM_ERR_PARAM;
    }
    if(0U == s->initialized)
    {
        return PLATFORM_ERR_HW;
    }
    if (0U == remote_modem_service_data_ready(&s->status))
    {
        return PLATFORM_ERR_BUSY;
    }
    result = bsp_remote_modem_data_send(p_data, size, REMOTE_SEND_TIMEOUT_MS);
    if(PLATFORM_ERR_OK != result)
    {
        remote_fail(s, result, now_ms);
    }
    return result;
}

size_t remote_modem_service_rtu_feed(remote_modem_rtu_rx_t *p_rx,
                                     uint8_t               byte,
                                     proto_modbus_read_fn_t pf_read,
                                     void                  *p_context,
                                     uint16_t              *p_storage,
                                     size_t                 storage_words) {
    if (NULL == p_rx || NULL == pf_read || NULL == p_storage ||
        storage_words < (PROTO_MODBUS_READ_MAX_REPLY + 1U) / 2U ||
        p_rx->used >= sizeof(p_rx->data)) {
        return 0U;
    }
    p_rx->data[p_rx->used++] = byte;
    if (p_rx->used < sizeof(p_rx->data)) {
        return 0U;
    }

    proto_modbus_request_t request = {0};
    if ((REMOTE_MODEM_RTU_PV_UNIT == p_rx->data[0U] ||
         REMOTE_MODEM_RTU_BMS_UNIT == p_rx->data[0U]) &&
        0U != proto_modbus_read_decode(p_rx->data, sizeof(p_rx->data), &request)) {
        p_rx->used = 0U;
        return proto_modbus_read_reply(&request, pf_read, p_context, p_storage, storage_words);
    }

    /* The modem can split/coalesce frames or put status text on the same UART. */
    --p_rx->used;
    memmove(p_rx->data, &p_rx->data[1U], p_rx->used);
    return 0U;
}
