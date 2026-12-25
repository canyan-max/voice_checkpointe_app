/**
 ******************************************************************************
 *@file               :   comm_app.c
 *@brief              :   Own the communication task and serial transport.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 ******************************************************************************
 */

/* includes -----------------------------------------------------------------*/
#include <stdbool.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "comm_app.h"
#include "audio_import_app.h"
#include "audio_playback_app.h"
#include "board_media_app.h"
#include "board_poll_app.h"
#include "checkpoint_config.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "remote_modem_app.h"
#include "rtc_service.h"
#include "wifi_app.h"

/* define -------------------------------------------------------------------*/
#define COMM_STACK_WORDS           (768U)
#define COMM_POLL_MS               (5U)
#define COMM_RX_CHUNK              (64U)
#define COMM_PAYLOAD_BYTES         (512U)
#define COMM_SLAVE_RX_QUIET_MS     (5U)   /* Confirm a gap using unchanged DMA progress. */
#define COMM_CFG_BITS_PER_BYTE     (10U)  /* 8N1 */
#define COMM_CFG_SLAVE_BAUD        (9600U)
#define COMM_CFG_TX_MARGIN_MS      (25U)
#define COMM_TX_TIMEOUT_MS         (50U)
#define COMM_MP3_TX_TIMEOUT_MS     (100U) /* Up to 48 bytes, 50 ms on the wire at 9600 8N1. */
#define COMM_MODBUS_TX_TIMEOUT_MS  (350U) /* Up to 255 bytes at 9600 baud. */
#define COMM_MODBUS_TURNAROUND_MS  (5U)   /* More than 3.5 characters at 9600 baud. */
#define COMM_MASTER_SLOT_MS        (500U) /* Alternate stations; ~1 s per station. */
#define COMM_MASTER_RESPONSE_MS    (350U)
#define COMM_MASTER_TX_MS          (25U)  /* Eight characters at 9600 baud. */
#define COMM_MASTER_REPLY_BYTES    (5U + 2U * ENERGY_BMS_POLL_REGISTER_COUNT)

_Static_assert(PROTO_CONFIG_ACCESS_ID_BYTES == REMOTE_MODEM_ID_SIZE, "4G ID length mismatch");
_Static_assert(PROTO_CONFIG_HOST_MAX == REMOTE_MODEM_HOST_MAX, "4G host length mismatch");
_Static_assert(PROTO_CONFIG_RTC_ALARM_SLOTS == RTC_ALARM_SLOT_COUNT, "RTC alarm slot mismatch");
_Static_assert(PROTO_CONFIG_IMEI_BYTES == REMOTE_MODEM_IMEI_SIZE &&
                   PROTO_CONFIG_ICCID_BYTES == REMOTE_MODEM_ICCID_SIZE &&
                   PROTO_CONFIG_IMSI_BYTES == REMOTE_MODEM_IMSI_SIZE,
               "4G identity length mismatch");

/* typedef ------------------------------------------------------------------*/
typedef struct COMM_MASTER_T {
    proto_modbus_request_t request;
    energy_poll_target_t   target;
    uint32_t               request_ms;
    uint32_t               last_rx_ms;
    uint16_t               rx_progress;
    uint16_t               reply_size;
    uint8_t                waiting;
    /* Zero before the first result; log only transitions per station. */
    uint8_t report[ENERGY_POLL_TARGET_COUNT];
} comm_master_t;

typedef enum COMM_MASTER_RESULT_T {
    COMM_MASTER_RESULT_OK = 1U,
    COMM_MASTER_RESULT_TIMEOUT,
    COMM_MASTER_RESULT_LOCAL,
    COMM_MASTER_RESULT_BAD_LENGTH,
    COMM_MASTER_RESULT_BAD_HEADER,
    COMM_MASTER_RESULT_BAD_CRC,
    COMM_MASTER_RESULT_TX,
    COMM_MASTER_RESULT_RX,
    COMM_MASTER_RESULT_RX_PROGRESS,
    COMM_MASTER_RESULT_EXCEPTION,
} comm_master_result_t;

/* variables ----------------------------------------------------------------*/
static comm_app_io_t           s_comm_io;
static TaskHandle_t            s_comm_task;
static TaskHandle_t            p_comm_tx_task;
static StaticTask_t            s_comm_task_control;
static StackType_t             s_comm_stack[COMM_STACK_WORDS];
static comm_protocol_service_t s_protocol;
static void (*pf_periodic_work)(void);
/* Shared by all protocol decoders and synchronous replies. */
static uint16_t      s_comm_storage[COMM_PAYLOAD_BYTES / sizeof(uint16_t)];
static comm_app_io_t s_master_io;
static comm_master_t s_master;
/* Second port only: collect the longest reply and decode it into the same aligned storage. */
static uint16_t          s_master_words[(COMM_MASTER_REPLY_BYTES + 1U) / sizeof(uint16_t)];
static const char *const s_master_result_names[] = {
    [COMM_MASTER_RESULT_TIMEOUT]     = "timeout",
    [COMM_MASTER_RESULT_LOCAL]       = "local encode/decode",
    [COMM_MASTER_RESULT_BAD_LENGTH]  = "frame length",
    [COMM_MASTER_RESULT_BAD_HEADER]  = "frame header",
    [COMM_MASTER_RESULT_BAD_CRC]     = "frame CRC",
    [COMM_MASTER_RESULT_TX]          = "TX",
    [COMM_MASTER_RESULT_RX]          = "RX read",
    [COMM_MASTER_RESULT_RX_PROGRESS] = "RX DMA progress",
    [COMM_MASTER_RESULT_EXCEPTION]   = "slave exception",
};

/* Read-only access shared by the physical slave port and the 4G responder. */
proto_modbus_read_result_t comm_app_energy_read(
    void *p_context, uint8_t unit, uint16_t first_register, uint16_t count, uint16_t *p_values) {
    /* Protect the sample read. Reply encoding and sending happen after this callback. */
    taskENTER_CRITICAL();
    const proto_modbus_read_result_t result = energy_register_service_read(p_context, unit,
                                                                           first_register, count,
                                                                           p_values);
    taskEXIT_CRITICAL();
    return result;
}

/* private functions --------------------------------------------------------*/
static void comm_tx_done(platform_err_t result) {
    BaseType_t wake = pdFALSE;
    (void)xTaskNotifyFromISR(p_comm_tx_task, (uint32_t)result, eSetValueWithOverwrite, &wake);
    portYIELD_FROM_ISR(wake);
}

static platform_err_t comm_send_wait(const comm_app_io_t *p_io,
                                     const uint8_t       *p_data,
                                     uint16_t             size,
                                     uint32_t             timeout_ms) {
    /* Only COMM sends, one port at a time, so both ports share its notification slot. */
    const platform_err_t ret = p_io->pf_send_start(p_data, size, comm_tx_done);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }

    uint32_t result = 0U;
    if (pdTRUE == xTaskNotifyWait(0U, 0U, &result, pdMS_TO_TICKS(timeout_ms))) {
        return (platform_err_t)result;
    }

    /* Stop the driver before the caller can reuse the buffer. */
    const platform_err_t abort_ret = p_io->pf_send_abort();
    /* Completion may have arrived between the wait expiring and the abort. */
    const BaseType_t completed = xTaskNotifyWait(0U, 0U, &result, 0U);
    if (PLATFORM_ERR_OK != abort_ret) {
        return abort_ret;
    }
    return (pdTRUE == completed) ? (platform_err_t)result : PLATFORM_ERR_TIMEOUT;
}

static platform_err_t
comm_send_reply(comm_protocol_reply_kind_t kind, const uint8_t *p_data, uint16_t size) {
    uint32_t timeout_ms = COMM_TX_TIMEOUT_MS;
    if (COMM_PROTOCOL_REPLY_MODBUS == kind || COMM_PROTOCOL_REPLY_MP3 == kind) {
        /* The received chunk has no wire timestamp. Wait before driving RS485. */
        vTaskDelay(pdMS_TO_TICKS(COMM_MODBUS_TURNAROUND_MS) + 1U);
        timeout_ms = (COMM_PROTOCOL_REPLY_MODBUS == kind) ? COMM_MODBUS_TX_TIMEOUT_MS
                                                          : COMM_MP3_TX_TIMEOUT_MS;
    }
    if (COMM_PROTOCOL_REPLY_CONFIG == kind) {
        const uint32_t wire_ms = ((uint32_t)size * COMM_CFG_BITS_PER_BYTE * 1000U +
                                  COMM_CFG_SLAVE_BAUD - 1U) /
                                 COMM_CFG_SLAVE_BAUD;
        if (wire_ms + COMM_CFG_TX_MARGIN_MS > timeout_ms) {
            timeout_ms = wire_ms + COMM_CFG_TX_MARGIN_MS;
        }
    }
    return comm_send_wait(&s_comm_io, p_data, size, timeout_ms);
}

static platform_err_t comm_modem_config_get(proto_config_modem_t *p_config) {
    if (NULL == p_config) {
        return PLATFORM_ERR_PARAM;
    }
    remote_modem_config_t config = {0};
    const platform_err_t  ret    = remote_modem_app_config_get(&config);
    if (PLATFORM_ERR_OK == ret) {
        if (0U == config.host_size || config.host_size >= sizeof(p_config->host)) {
            return PLATFORM_ERR_HW;
        }
        memcpy(p_config->access_id, config.id, sizeof(config.id));
        p_config->access_id[sizeof(config.id)] = '\0';
        memcpy(p_config->host, config.host, config.host_size);
        p_config->host[config.host_size] = '\0';
        p_config->port                   = config.port;
    }
    return ret;
}

static platform_err_t comm_modem_identity_get(proto_config_modem_identity_t *p_identity) {
    if (NULL == p_identity) {
        return PLATFORM_ERR_PARAM;
    }
    remote_modem_identity_t identity = {0};
    const platform_err_t    ret      = remote_modem_app_identity_get(&identity);
    if (PLATFORM_ERR_OK == ret) {
        memcpy(p_identity->imei, identity.imei, sizeof(identity.imei));
        memcpy(p_identity->iccid, identity.iccid, sizeof(identity.iccid));
        memcpy(p_identity->imsi, identity.imsi, sizeof(identity.imsi));
        p_identity->signal_present = (0U != (identity.valid_mask & REMOTE_MODEM_IDENTITY_SIGNAL));
        p_identity->signal_rssi    = identity.signal_rssi;
        p_identity->signal_ber     = identity.signal_ber;
    }
    return ret;
}

static platform_err_t comm_wifi_config_get(proto_config_wifi_t *p_config) {
    if (NULL == p_config) {
        return PLATFORM_ERR_PARAM;
    }
    wifi_link_info_t     config = {0};
    const platform_err_t ret    = wifi_app_config_get(&config);
    if (PLATFORM_ERR_OK == ret) {
        memcpy(p_config->ssid, config.apcfg.ssid, sizeof(config.apcfg.ssid));
        memcpy(p_config->password, config.apcfg.password, sizeof(config.apcfg.password));
        memcpy(p_config->version, config.version, sizeof(config.version));
    }
    return ret;
}

/* RS485 and Wi-Fi share one calendar. Only the ownership flag is in the critical section. */
static platform_err_t comm_rtc_time_set(const proto_config_rtc_t *p_time) {
    if (NULL == p_time) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == board_poll_app_rtc_try_acquire()) {
        return PLATFORM_ERR_BUSY;
    }

    const rtc_time_t time = {
        .year   = p_time->year,
        .month  = p_time->month,
        .day    = p_time->day,
        .hour   = p_time->hour,
        .minute = p_time->minute,
        .second = p_time->second,
    };
    const rtc_service_result_t ret = rtc_service_set(&time);
    board_poll_app_rtc_release();
    if (RTC_SERVICE_OK == ret) {
        return PLATFORM_ERR_OK;
    }
    return (RTC_SERVICE_INVALID_TIME == ret) ? PLATFORM_ERR_PARAM : PLATFORM_ERR_HW;
}

static platform_err_t comm_rtc_time_get(proto_config_rtc_t *p_time) {
    if (NULL == p_time) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == board_poll_app_rtc_try_acquire()) {
        return PLATFORM_ERR_BUSY;
    }

    rtc_time_t                 time = {0};
    const rtc_service_result_t ret  = rtc_service_read(&time);
    board_poll_app_rtc_release();
    if (RTC_SERVICE_OK != ret) {
        return PLATFORM_ERR_HW;
    }
    *p_time = (proto_config_rtc_t){
        .year   = time.year,
        .month  = time.month,
        .day    = time.day,
        .hour   = time.hour,
        .minute = time.minute,
        .second = time.second,
    };
    return PLATFORM_ERR_OK;
}

static platform_err_t comm_rtc_alarm_set(const proto_config_alarm_t *p_alarm) {
    if (NULL == p_alarm ||
        (PROTO_CONFIG_ALARM_TTS == p_alarm->type && p_alarm->id > CHECKPOINT_CONFIG_ITEM_COUNT)) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == board_poll_app_rtc_try_acquire()) {
        return PLATFORM_ERR_BUSY;
    }
    const rtc_alarm_t alarm = {
        .id      = p_alarm->id,
        .time_s  = p_alarm->time_s,
        .action  = (PROTO_CONFIG_ALARM_TTS == p_alarm->type) ? RTC_ALARM_ACTION_TTS
                                                             : RTC_ALARM_ACTION_MP3,
        .enabled = 0U != p_alarm->enabled,
    };
    const platform_err_t ret = rtc_service_alarm_set(p_alarm->slot, &alarm);
    board_poll_app_rtc_release();
    return ret;
}

static platform_err_t comm_rtc_alarms_get(proto_config_alarm_t *p_alarms, size_t capacity) {
    if (NULL == p_alarms || capacity < RTC_ALARM_SLOT_COUNT) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == board_poll_app_rtc_try_acquire()) {
        return PLATFORM_ERR_BUSY;
    }
    rtc_alarm_t          alarms[RTC_ALARM_SLOT_COUNT] = {0};
    const platform_err_t ret = rtc_service_alarm_read(alarms, RTC_ALARM_SLOT_COUNT);
    board_poll_app_rtc_release();
    if (PLATFORM_ERR_OK == ret) {
        for (size_t i = 0U; i < RTC_ALARM_SLOT_COUNT; ++i) {
            p_alarms[i] = (proto_config_alarm_t){
                .id      = alarms[i].id,
                .time_s  = alarms[i].time_s,
                .type    = (RTC_ALARM_ACTION_TTS == alarms[i].action) ? PROTO_CONFIG_ALARM_TTS
                                                                      : PROTO_CONFIG_ALARM_MP3,
                .slot    = (uint8_t)(i + 1U),
                .enabled = alarms[i].enabled ? 1U : 0U,
            };
        }
    }
    return ret;
}

static platform_err_t comm_mp3_stop(void) {
    return audio_playback_app_stop();
}

static proto_mp3_result_t comm_mp3_result(platform_err_t ret) {
    switch (ret) {
        case PLATFORM_ERR_OK:
            return PROTO_MP3_OK;
        case PLATFORM_ERR_PARAM:
            return PROTO_MP3_INVALID;
        case PLATFORM_ERR_BUSY:
            return PROTO_MP3_BUSY;
        default:
            return PROTO_MP3_FAILED;
    }
}

static proto_mp3_result_t comm_mp3_list(uint8_t               offset,
                                        uint8_t               budget,
                                        uint8_t               entry_overhead,
                                        audio_catalog_page_t *p_page) {
    if (0U != board_media_app_mp3_delete_active()) {
        return PROTO_MP3_BUSY;
    }
    return comm_mp3_result(audio_import_app_catalog_page(offset, budget, entry_overhead, p_page));
}

static proto_mp3_result_t comm_mp3_delete(uint32_t id) {
    const platform_err_t ret = board_media_app_mp3_delete_request(id);
    return (PLATFORM_ERR_PARAM == ret) ? PROTO_MP3_NOT_FOUND : comm_mp3_result(ret);
}

static comm_protocol_mp3_status_t comm_mp3_status(void) {
    static const proto_mp3_state_t s_states[] = {
        [AUDIO_PLAYBACK_IDLE]        = PROTO_MP3_IDLE,
        [AUDIO_PLAYBACK_PREPARING]   = PROTO_MP3_PREPARING,
        [AUDIO_PLAYBACK_PLAYING]     = PROTO_MP3_PLAYING,
        [AUDIO_PLAYBACK_STOPPING]    = PROTO_MP3_STOPPING,
        [AUDIO_PLAYBACK_UNAVAILABLE] = PROTO_MP3_UNAVAILABLE,
    };
    static const proto_mp3_mode_t s_modes[] = {
        [AUDIO_PLAYBACK_MODE_NONE]     = PROTO_MP3_MODE_NONE,
        [AUDIO_PLAYBACK_MODE_SINGLE]   = PROTO_MP3_MODE_SINGLE,
        [AUDIO_PLAYBACK_MODE_LOOP]     = PROTO_MP3_MODE_LOOP,
        [AUDIO_PLAYBACK_MODE_SEQUENCE] = PROTO_MP3_MODE_SEQUENCE,
    };
    const audio_playback_status_t status = audio_playback_app_status_get();
    return (comm_protocol_mp3_status_t){
        .track_id = status.track_id,
        .state    = ((size_t)status.state < sizeof(s_states) / sizeof(s_states[0U]))
                        ? s_states[status.state]
                        : PROTO_MP3_UNAVAILABLE,
        .mode = ((size_t)status.mode < sizeof(s_modes) / sizeof(s_modes[0U])) ? s_modes[status.mode]
                                                                              : PROTO_MP3_MODE_NONE,
    };
}

static proto_mp3_result_t comm_mp3_play(proto_mp3_mode_t mode, uint32_t id) {
    audio_playback_mode_t player_mode = AUDIO_PLAYBACK_MODE_NONE;
    switch (mode) {
        case PROTO_MP3_MODE_SINGLE:
            player_mode = AUDIO_PLAYBACK_MODE_SINGLE;
            break;
        case PROTO_MP3_MODE_LOOP:
            player_mode = AUDIO_PLAYBACK_MODE_LOOP;
            break;
        case PROTO_MP3_MODE_SEQUENCE:
            player_mode = AUDIO_PLAYBACK_MODE_SEQUENCE;
            break;
        default:
            return PROTO_MP3_INVALID;
    }
    const platform_err_t ret = audio_import_app_catalog_check(id);
    if (PLATFORM_ERR_PARAM == ret) {
        return PROTO_MP3_NOT_FOUND;
    }
    if (PLATFORM_ERR_OK != ret) {
        return comm_mp3_result(ret);
    }
    return comm_mp3_result(
        audio_playback_app_play_control(player_mode, id, AUDIO_PLAYBACK_ORIGIN_COMM));
}

static void comm_master_finish(comm_master_result_t result, int detail, uint32_t now_ms) {
    if (result != s_master.report[s_master.target]) {
        s_master.report[s_master.target] = (uint8_t)result;
        if (COMM_MASTER_RESULT_OK == result) {
            plat_log_i("RS485 master id=%02X sample OK: registers=%u bytes=%u stack_free=%lu words",
                       (unsigned int)s_master.request.unit, (unsigned int)s_master.request.count,
                       (unsigned int)s_master.reply_size,
                       (unsigned long)uxTaskGetStackHighWaterMark(NULL));
        } else {
            plat_log_w("RS485 master id=%02X sample skipped: %s detail=%d bytes=%u/%u "
                       "age=%lu ms quiet=%lu ms dma_pos=%u",
                       (unsigned int)s_master.request.unit, s_master_result_names[result], detail,
                       (unsigned int)s_master.reply_size,
                       (unsigned int)(5U + 2U * s_master.request.count),
                       (unsigned long)(now_ms - s_master.request_ms),
                       (unsigned long)(now_ms - s_master.last_rx_ms),
                       (unsigned int)s_master.rx_progress);
        }
    }
    s_master.reply_size = 0U;
    s_master.waiting    = 0U;
    s_master.target     = (ENERGY_POLL_PV == s_master.target) ? ENERGY_POLL_BMS : ENERGY_POLL_PV;
}

static comm_master_result_t comm_master_publish(void) {
    if (ENERGY_POLL_PV == s_master.target) {
        energy_pv_sample_t sample = {0};
        if (0U ==
            energy_register_service_pv_decode(s_master_words, s_master.request.count, &sample)) {
            return COMM_MASTER_RESULT_LOCAL;
        }
        comm_app_pv_publish(&sample);
    } else {
        energy_bms_sample_t sample = {0};
        if (0U ==
            energy_register_service_bms_decode(s_master_words, s_master.request.count, &sample)) {
            return COMM_MASTER_RESULT_LOCAL;
        }
        comm_app_bms_publish(&sample);
    }
    return COMM_MASTER_RESULT_OK;
}

static void comm_master_start_request(void) {
    uint8_t frame[PROTO_MODBUS_READ_REQUEST_SIZE];
    if (0U == energy_register_service_poll_request(s_master.target, &s_master.request) ||
        0U == proto_modbus_read_encode(&s_master.request, frame, sizeof(frame))) {
        s_master.request_ms = plat_tick_get_ms();
        s_master.last_rx_ms = s_master.request_ms;
        comm_master_finish(COMM_MASTER_RESULT_LOCAL, 0, s_master.request_ms);
        return;
    }
    const platform_err_t ret = comm_send_wait(&s_master_io, frame, sizeof(frame),
                                              COMM_MASTER_TX_MS);
    s_master.request_ms      = plat_tick_get_ms();
    s_master.last_rx_ms      = s_master.request_ms;
    if (PLATFORM_ERR_OK == ret) {
        s_master.waiting = 1U;
    } else {
        comm_master_finish(COMM_MASTER_RESULT_TX, (int)ret, s_master.request_ms);
    }
}

static void comm_master_poll(void) {
    if (NULL == s_master_io.pf_receive) {
        return;
    }
    uint8_t             *p_wire   = (uint8_t *)s_master_words;
    const uint16_t       capacity = (uint16_t)(sizeof(s_master_words) - s_master.reply_size);
    uint16_t             size     = 0U;
    uint16_t             progress = 0U;
    const platform_err_t rx_ret   = s_master_io.pf_receive(&p_wire[s_master.reply_size], capacity,
                                                           &size);
    const platform_err_t progress_ret = (PLATFORM_ERR_OK == rx_ret)
                                            ? s_master_io.pf_get_rx_progress(&progress)
                                            : PLATFORM_ERR_OK;
    const uint32_t       now_ms       = plat_tick_get_ms();
    if (PLATFORM_ERR_OK != rx_ret || PLATFORM_ERR_OK != progress_ret || size > capacity) {
        if (0U != s_master.waiting) {
            if (PLATFORM_ERR_OK != rx_ret || size > capacity) {
                comm_master_finish(COMM_MASTER_RESULT_RX, (int)rx_ret, now_ms);
            } else {
                comm_master_finish(COMM_MASTER_RESULT_RX_PROGRESS, (int)progress_ret, now_ms);
            }
        }
        s_master.last_rx_ms = now_ms;
        return;
    }
    if (0U != size || progress != s_master.rx_progress) {
        s_master.last_rx_ms  = now_ms;
        s_master.rx_progress = progress;
    }
    const uint32_t quiet_ms = now_ms - s_master.last_rx_ms;
    if (0U == s_master.waiting) {
        /* Discard unsolicited or late bytes, then wait for bus silence before transmitting. */
        if (COMM_MASTER_SLOT_MS <= now_ms - s_master.request_ms &&
            COMM_MODBUS_TURNAROUND_MS <= quiet_ms) {
            comm_master_start_request();
        }
        return;
    }

    s_master.reply_size += size;
    if (COMM_MASTER_REPLY_BYTES < s_master.reply_size) {
        comm_master_finish(COMM_MASTER_RESULT_BAD_LENGTH, 0, now_ms);
    } else if (0U != s_master.reply_size && COMM_MODBUS_TURNAROUND_MS <= quiet_ms) {
        uint8_t exception = 0U;
        const proto_modbus_response_t
            response = proto_modbus_read_response(&s_master.request, p_wire, s_master.reply_size,
                                                  s_master_words,
                                                  sizeof(s_master_words) /
                                                      sizeof(s_master_words[0U]),
                                                  &exception);
        switch (response) {
            case PROTO_MODBUS_RESPONSE_OK:
                comm_master_finish(comm_master_publish(), 0, now_ms);
                break;
            case PROTO_MODBUS_RESPONSE_EXCEPTION:
                comm_master_finish(COMM_MASTER_RESULT_EXCEPTION, (int)exception, now_ms);
                break;
            case PROTO_MODBUS_RESPONSE_BAD_LENGTH:
                comm_master_finish(COMM_MASTER_RESULT_BAD_LENGTH, 0, now_ms);
                break;
            case PROTO_MODBUS_RESPONSE_BAD_HEADER:
                comm_master_finish(COMM_MASTER_RESULT_BAD_HEADER, 0, now_ms);
                break;
            case PROTO_MODBUS_RESPONSE_BAD_CRC:
                comm_master_finish(COMM_MASTER_RESULT_BAD_CRC, 0, now_ms);
                break;
            default:
                comm_master_finish(COMM_MASTER_RESULT_LOCAL, 0, now_ms);
                break;
        }
    } else if (COMM_MASTER_RESPONSE_MS <= now_ms - s_master.request_ms) {
        comm_master_finish(COMM_MASTER_RESULT_TIMEOUT, 0, now_ms);
    }
}

static void comm_task(void *p_parameter) {
    uint8_t rx[COMM_RX_CHUNK];
    (void)p_parameter;

    p_comm_tx_task = xTaskGetCurrentTaskHandle();
    plat_log_i("COMM ready: id=%02X",
               (unsigned int)comm_protocol_service_checkpoint_id(&s_protocol));
    uint32_t    last_activity_ms = plat_tick_get_ms();
    uint16_t    last_progress    = 0U;
    uint8_t     gap_handled      = 1U;
    UBaseType_t stack_min_words  = COMM_STACK_WORDS;
    for (;;) {
        uint16_t       size     = 0U;
        uint16_t       progress = 0U;
        platform_err_t ret      = s_comm_io.pf_receive(rx, sizeof(rx), &size);
        if (PLATFORM_ERR_OK == ret) {
            ret = s_comm_io.pf_get_rx_progress(&progress);
        }
        const uint32_t now_ms = plat_tick_get_ms();

        if (PLATFORM_ERR_OK != ret) {
            comm_protocol_service_reset(&s_protocol);
            plat_log_w("COMM RX discarded: ret=%d", (int)ret);
        } else {
            const uint32_t gap_ms = (uint32_t)(now_ms - last_activity_ms);
            if (0U != size || last_progress != progress) {
                last_activity_ms = now_ms;
                gap_handled      = 0U;
            } else if (0U == gap_handled && COMM_SLAVE_RX_QUIET_MS <= gap_ms) {
                const uint32_t partial_bytes = comm_protocol_service_partial_size(&s_protocol);
                comm_protocol_service_reset(&s_protocol);
                gap_handled = 1U;
                if (0U != partial_bytes) {
                    plat_log_w("COMM RX partial timeout: bytes=%lu gap=%lu ms",
                               (unsigned long)partial_bytes, (unsigned long)gap_ms);
                }
            }
            last_progress = progress;
            if (0U != size) {
                comm_protocol_service_feed(&s_protocol, rx, size);
                const UBaseType_t stack_free_words = uxTaskGetStackHighWaterMark(NULL);
                if (stack_free_words < stack_min_words) {
                    stack_min_words = stack_free_words;
                    plat_log_i("COMM stack min free=%lu words", (unsigned long)stack_min_words);
                }
            }
        }
        comm_master_poll();
        if (NULL != pf_periodic_work) {
            pf_periodic_work();
        }
        vTaskDelay(pdMS_TO_TICKS(COMM_POLL_MS));
    }
}

static bool comm_io_valid(const comm_app_io_t *p_io) {
    return NULL != p_io && NULL != p_io->pf_init && NULL != p_io->pf_receive &&
           NULL != p_io->pf_get_rx_progress && NULL != p_io->pf_send_start &&
           NULL != p_io->pf_send_abort;
}

/* exported functions -------------------------------------------------------*/
platform_err_t comm_app_master_init(const comm_app_io_t *p_io) {
    if (!comm_io_valid(p_io)) {
        return PLATFORM_ERR_PARAM;
    }
    if (NULL != s_comm_task) {
        return PLATFORM_ERR_BUSY;
    }
    const platform_err_t ret = p_io->pf_init();
    if (PLATFORM_ERR_OK == ret) {
        s_master.last_rx_ms = plat_tick_get_ms();
        s_master.request_ms = s_master.last_rx_ms - COMM_MASTER_SLOT_MS;
        s_master_io         = *p_io;
        plat_log_i("RS485 master ready: poll PV/BMS");
    }
    return ret;
}

void comm_app_bind_board_actions(comm_protocol_actions_t *p_actions) {
    if (NULL == p_actions) {
        return;
    }
    p_actions->pf_modbus_read          = comm_app_energy_read;
    p_actions->pf_modem_config_request = remote_modem_app_config_request;
    p_actions->pf_modem_config_get     = comm_modem_config_get;
    p_actions->pf_modem_identity_get   = comm_modem_identity_get;
    p_actions->pf_wifi_config_get      = comm_wifi_config_get;
    p_actions->pf_wifi_config_set      = wifi_app_config_set_request;
    p_actions->pf_wifi_factory_reset   = wifi_app_factory_reset_request;
    p_actions->pf_rtc_time_set         = comm_rtc_time_set;
    p_actions->pf_rtc_time_get         = comm_rtc_time_get;
    p_actions->pf_rtc_alarm_set        = comm_rtc_alarm_set;
    p_actions->pf_rtc_alarms_get       = comm_rtc_alarms_get;
    p_actions->pf_mp3_list             = comm_mp3_list;
    p_actions->pf_mp3_status           = comm_mp3_status;
    p_actions->pf_mp3_play             = comm_mp3_play;
    p_actions->pf_mp3_stop             = comm_mp3_stop;
    p_actions->pf_mp3_delete           = comm_mp3_delete;
}

platform_err_t comm_app_init(const comm_app_io_t           *p_io,
                             const comm_protocol_actions_t *p_actions,
                             void (*pf_periodic)(void)) {
    if (NULL == p_actions || !comm_io_valid(p_io)) {
        return PLATFORM_ERR_PARAM;
    }
    if (NULL != s_comm_task) {
        return PLATFORM_ERR_OK;
    }

    comm_protocol_actions_t actions = *p_actions;
    comm_app_bind_board_actions(&actions);
    platform_err_t ret = comm_protocol_service_init(&s_protocol, &actions, comm_send_reply,
                                                    s_comm_storage,
                                                    sizeof(s_comm_storage) /
                                                        sizeof(s_comm_storage[0U]));
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    ret = p_io->pf_init();
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    s_comm_io        = *p_io;
    pf_periodic_work = pf_periodic;
    s_comm_task = xTaskCreateStatic(comm_task, "COMM", COMM_STACK_WORDS, NULL, tskIDLE_PRIORITY,
                                    s_comm_stack, &s_comm_task_control);
    return (NULL != s_comm_task) ? PLATFORM_ERR_OK : PLATFORM_ERR_HW;
}

void comm_app_pv_publish(const energy_pv_sample_t *p_sample) {
    if (NULL == p_sample) {
        return;
    }
    taskENTER_CRITICAL();
    energy_register_service_pv_publish(p_sample);
    taskEXIT_CRITICAL();
}

void comm_app_bms_publish(const energy_bms_sample_t *p_sample) {
    if (NULL == p_sample) {
        return;
    }
    taskENTER_CRITICAL();
    energy_register_service_bms_publish(p_sample);
    taskEXIT_CRITICAL();
}

/* end of file --------------------------------------------------------------*/
