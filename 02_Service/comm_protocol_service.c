/**
 **************************************************************************************************
 *@file               :   comm_protocol_service.c
 *@brief              :   Validate requests, dispatch project actions, and build replies.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "comm_protocol_service.h"
#include "plat_log.h"
/* define ---------------------------------------------------------------------------------------*/
#define COMM_RESERVED_ID_1 (0x01U)
#define COMM_RESERVED_ID_8 (0x08U)

#define COMM_MP3_LIST_HEADER_BYTES (3U)
#define COMM_MP3_LIST_ENTRY_BYTES  (5U)
#define COMM_MP3_LIST_ENTRY_BUDGET (PROTO_MP3_MAX_PAYLOAD - COMM_MP3_LIST_HEADER_BYTES)

_Static_assert(COMM_MP3_LIST_ENTRY_BYTES + AUDIO_CATALOG_TITLE_MAX_BYTES <=
                   COMM_MP3_LIST_ENTRY_BUDGET,
               "MP3 title must fit on an empty page");

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static const uint8_t s_modbus_units[] = {COMM_RESERVED_ID_1, COMM_RESERVED_ID_8};

/* private functions ----------------------------------------------------------------------------*/

uint8_t comm_protocol_service_checkpoint_status(const comm_checkpoint_actions_t  *p_actions,
                                                const proto_checkpoint_request_t *p_request) {
    if (NULL == p_actions || 0U == proto_checkpoint_payload_valid(p_request) ||
        NULL == p_actions->pf_voice_set || NULL == p_actions->pf_display_set ||
        NULL == p_actions->pf_voice_repeat_set || NULL == p_actions->pf_display_repeat_set ||
        NULL == p_actions->pf_play || NULL == p_actions->pf_stop ||
        NULL == p_actions->pf_pir_enable_set || NULL == p_actions->pf_pir_item_set) {
        return PROTO_CHECKPOINT_ACK_FAILED;
    }
    uint8_t       item_number  = 1U;
    uint8_t       display_text = 0U;
    const uint8_t command      = p_request->command;
    if (1U == p_request->length) {
        const uint8_t value = p_request->p_payload[0U];
        const uint8_t query = ((PROTO_CHECKPOINT_PIR_ENABLE == command) &&
                               (PROTO_CHECKPOINT_PIR_QUERY == value)) ||
                              ((PROTO_CHECKPOINT_QUERY == value) &&
                               ((PROTO_CHECKPOINT_VOICE_REPEAT == command) ||
                                (PROTO_CHECKPOINT_DISPLAY_REPEAT == command) ||
                                (PROTO_CHECKPOINT_PLAY == command) ||
                                (command >= PROTO_CHECKPOINT_PIR_ITEM)));
        if (0U != query) {
            uint8_t result = 0U;
            return ((NULL != p_actions->pf_setting_get) &&
                    (PLATFORM_ERR_OK ==
                     p_actions->pf_setting_get(p_actions->p_context, command, &result)))
                       ? result
                       : PROTO_CHECKPOINT_ACK_FAILED;
        }
    }

    switch (p_request->command) {
        case PROTO_CHECKPOINT_VOICE_1:
            break;
        case PROTO_CHECKPOINT_VOICE_2:
            item_number = 2U;
            break;
        case PROTO_CHECKPOINT_VOICE_3:
            item_number = 3U;
            break;
        case PROTO_CHECKPOINT_DISPLAY_1:
        case PROTO_CHECKPOINT_DISPLAY_2:
        case PROTO_CHECKPOINT_DISPLAY_3:
            display_text = 1U;
            if (PROTO_CHECKPOINT_DISPLAY_2 == p_request->command) {
                item_number = 2U;
            } else if (PROTO_CHECKPOINT_DISPLAY_3 == p_request->command) {
                item_number = 3U;
            }
            break;
        case PROTO_CHECKPOINT_VOICE_REPEAT: {
            platform_err_t ret = p_actions->pf_voice_repeat_set(p_actions->p_context,
                                                                p_request->p_payload[0U]);
            return (PLATFORM_ERR_OK == ret) ? PROTO_CHECKPOINT_ACK_OK : PROTO_CHECKPOINT_ACK_FAILED;
        }
        case PROTO_CHECKPOINT_DISPLAY_REPEAT: {
            platform_err_t ret = p_actions->pf_display_repeat_set(p_actions->p_context,
                                                                  p_request->p_payload[0U]);
            return (PLATFORM_ERR_OK == ret) ? PROTO_CHECKPOINT_ACK_OK : PROTO_CHECKPOINT_ACK_FAILED;
        }
        case PROTO_CHECKPOINT_PIR_ENABLE: {
            const uint8_t        enabled = (0U != p_request->p_payload[0U]) ? 1U : 0U;
            const platform_err_t ret = p_actions->pf_pir_enable_set(p_actions->p_context, enabled);
            return (PLATFORM_ERR_OK == ret) ? PROTO_CHECKPOINT_ACK_OK : PROTO_CHECKPOINT_ACK_FAILED;
        }
        case PROTO_CHECKPOINT_PIR_ITEM: {
            const platform_err_t ret = p_actions->pf_pir_item_set(p_actions->p_context,
                                                                  p_request->p_payload[0U]);
            return (PLATFORM_ERR_OK == ret) ? PROTO_CHECKPOINT_ACK_OK : PROTO_CHECKPOINT_ACK_FAILED;
        }
        case PROTO_CHECKPOINT_LED_MODE:
        case PROTO_CHECKPOINT_VOLUME:
        case PROTO_CHECKPOINT_FEATURES:
            return ((NULL != p_actions->pf_output_setting_set) &&
                    (PLATFORM_ERR_OK == p_actions->pf_output_setting_set(p_actions->p_context,
                                                                         command,
                                                                         p_request->p_payload[0U])))
                       ? PROTO_CHECKPOINT_ACK_OK
                       : PROTO_CHECKPOINT_ACK_FAILED;
        case PROTO_CHECKPOINT_PLAY: {
            item_number        = p_request->p_payload[0U];
            platform_err_t ret = (0U == item_number)
                                     ? p_actions->pf_stop(p_actions->p_context)
                                     : p_actions->pf_play(p_actions->p_context, item_number);
            return (PLATFORM_ERR_OK == ret) ? PROTO_CHECKPOINT_ACK_OK : PROTO_CHECKPOINT_ACK_FAILED;
        }
        default:
            return PROTO_CHECKPOINT_ACK_FAILED;
    }

    platform_err_t ret = (0U != display_text)
                             ? p_actions->pf_display_set(p_actions->p_context, item_number,
                                                         p_request->p_payload, p_request->length)
                             : p_actions->pf_voice_set(p_actions->p_context, item_number,
                                                       p_request->p_payload, p_request->length);
    return (PLATFORM_ERR_OK == ret) ? PROTO_CHECKPOINT_ACK_OK : PROTO_CHECKPOINT_ACK_FAILED;
}

static platform_err_t comm_checkpoint_send(void *p_context, const uint8_t *p_data, uint16_t size) {
    const comm_protocol_service_t *p_service = p_context;
    return p_service->pf_send(COMM_PROTOCOL_REPLY_CHECKPOINT, p_data, size);
}

static void comm_config_handle(comm_protocol_service_t    *p_service,
                               const proto_config_bytes_t *p_request) {
    const comm_protocol_actions_t *p_actions = &p_service->actions;
    proto_config_request_t         command   = {0};
    platform_err_t                 result    = PLATFORM_ERR_PARAM;
    uint8_t                        readback  = 0U;
    if (0U != proto_config_decode(p_request, &command)) {
        switch (command.command) {
            case PROTO_CONFIG_4G_SET:
                if (NULL != p_actions->pf_modem_config_request) {
                    result = p_actions->pf_modem_config_request((const uint8_t *)
                                                                    command.value.modem.access_id,
                                                                PROTO_CONFIG_ACCESS_ID_BYTES,
                                                                command.value.modem.host,
                                                                command.value.modem.port);
                }
                break;
            case PROTO_CONFIG_WIFI_SET:
                if (NULL != p_actions->pf_wifi_config_set) {
                    result = p_actions->pf_wifi_config_set(command.value.wifi.ssid,
                                                           command.value.wifi.password);
                }
                break;
            case PROTO_CONFIG_WIFI_FACTORY_RESET:
                if (NULL != p_actions->pf_wifi_factory_reset) {
                    result = p_actions->pf_wifi_factory_reset();
                }
                break;
            case PROTO_CONFIG_4G_READ_CONFIG:
                readback = 1U;
                if (NULL != p_actions->pf_modem_config_get) {
                    result = p_actions->pf_modem_config_get(&command.value.modem);
                }
                break;
            case PROTO_CONFIG_4G_READ_IDENTITY:
                readback = 1U;
                if (NULL != p_actions->pf_modem_identity_get) {
                    result = p_actions->pf_modem_identity_get(&command.value.identity);
                }
                break;
            case PROTO_CONFIG_WIFI_READ_CONFIG:
                readback = 1U;
                if (NULL != p_actions->pf_wifi_config_get) {
                    result = p_actions->pf_wifi_config_get(&command.value.wifi);
                }
                break;
            case PROTO_CONFIG_RTC_SET:
                if (NULL != p_actions->pf_rtc_time_set) {
                    result = p_actions->pf_rtc_time_set(&command.value.rtc);
                }
                break;
            case PROTO_CONFIG_RTC_READ_TIME:
                readback = 1U;
                if (NULL != p_actions->pf_rtc_time_get) {
                    result = p_actions->pf_rtc_time_get(&command.value.rtc);
                }
                break;
            case PROTO_CONFIG_RTC_ALARM_SET:
                if (NULL != p_actions->pf_rtc_alarm_set) {
                    result = p_actions->pf_rtc_alarm_set(&command.value.alarm);
                }
                break;
            case PROTO_CONFIG_RTC_READ_ALARM:
                readback = 1U;
                if (NULL != p_actions->pf_rtc_alarms_get) {
                    result = p_actions->pf_rtc_alarms_get(command.value.alarms,
                                                          PROTO_CONFIG_RTC_ALARM_SLOTS);
                }
                break;
        }
    }
    proto_config_bytes_t reply = {0};
    if (0U != readback && PLATFORM_ERR_OK == result) {
        uint8_t *p_output = (uint8_t *)p_service->p_storage;
        reply.size        = proto_config_encode_read(&command, p_output,
                                                     p_service->storage_words * sizeof(uint16_t));
        reply.p_data      = p_output;
        if (0U == reply.size) {
            result = PLATFORM_ERR_HW;
        }
    }
    if (0U == reply.size) {
        proto_config_reply_t status = PROTO_CONFIG_REPLY_ERROR;
        if (PLATFORM_ERR_OK == result) {
            status = (PROTO_CONFIG_RTC_SET == command.command ||
                      PROTO_CONFIG_RTC_ALARM_SET == command.command)
                         ? PROTO_CONFIG_REPLY_OK
                         : PROTO_CONFIG_REPLY_ACCEPTED;
        } else if (PLATFORM_ERR_BUSY == result) {
            status = PROTO_CONFIG_REPLY_BUSY;
        }
        reply = proto_config_reply_bytes(status);
    }
    const platform_err_t send_ret = p_service->pf_send(COMM_PROTOCOL_REPLY_CONFIG, reply.p_data,
                                                       reply.size);
    if (PLATFORM_ERR_OK != send_ret) {
        plat_log_w("COMM CFG reply send failed: ret=%d bytes=%u", (int)send_ret,
                   (unsigned int)reply.size);
    }
}

static void comm_modbus_handle(comm_protocol_service_t      *p_service,
                               const proto_modbus_request_t *p_request) {
    const size_t size = proto_modbus_read_reply(p_request, p_service->actions.pf_modbus_read,
                                                p_service->actions.p_modbus_context,
                                                p_service->p_storage, p_service->storage_words);
    if (0U == size) {
        return;
    }
    const platform_err_t ret = p_service->pf_send(COMM_PROTOCOL_REPLY_MODBUS,
                                                  (const uint8_t *)p_service->p_storage,
                                                  (uint16_t)size);
    if (PLATFORM_ERR_OK != ret) {
        plat_log_w("COMM Modbus reply send failed: id=%02X ret=%d", (unsigned int)p_request->unit,
                   (int)ret);
    }
}

static uint32_t comm_mp3_get_id(const uint8_t *p_data) {
    return (uint32_t)p_data[0U] | ((uint32_t)p_data[1U] << 8U) | ((uint32_t)p_data[2U] << 16U) |
           ((uint32_t)p_data[3U] << 24U);
}

static void comm_mp3_put_id(uint8_t *p_data, uint32_t id) {
    for (uint8_t i = 0U; i < 4U; ++i) {
        p_data[i] = (uint8_t)(id >> (8U * i));
    }
}

static proto_mp3_result_t comm_mp3_list_reply(const comm_protocol_actions_t *p_actions,
                                              uint8_t                        offset,
                                              uint8_t                       *p_payload,
                                              uint8_t                       *p_size) {
    audio_catalog_page_t     page   = {0};
    const proto_mp3_result_t result = p_actions->pf_mp3_list(offset, COMM_MP3_LIST_ENTRY_BUDGET,
                                                             COMM_MP3_LIST_ENTRY_BYTES, &page);
    if (PROTO_MP3_OK != result) {
        return result;
    }
    if (page.count > AUDIO_CATALOG_PAGE_MAX_TRACKS || offset > page.total ||
        page.count > page.total - offset || (0U == page.count && offset != page.total)) {
        return PROTO_MP3_FAILED;
    }

    size_t size         = COMM_MP3_LIST_HEADER_BYTES;
    size_t title_offset = 0U;
    for (uint8_t i = 0U; i < page.count; ++i) {
        const uint8_t title_size = page.title_sizes[i];
        if (title_size > sizeof(page.titles) - title_offset ||
            COMM_MP3_LIST_ENTRY_BYTES + title_size > PROTO_MP3_MAX_PAYLOAD - size) {
            return PROTO_MP3_FAILED;
        }
        comm_mp3_put_id(&p_payload[size], page.ids[i]);
        p_payload[size + 4U] = title_size;
        size += COMM_MP3_LIST_ENTRY_BYTES;
        memcpy(&p_payload[size], &page.titles[title_offset], title_size);
        size += title_size;
        title_offset += title_size;
    }
    p_payload[1U] = page.total;
    p_payload[2U] = page.count;
    *p_size       = (uint8_t)size;
    return PROTO_MP3_OK;
}

static void comm_mp3_handle(comm_protocol_service_t *p_service,
                            const proto_mp3_frame_t *p_request) {
    if (p_request->id != p_service->actions.pf_checkpoint_id() ||
        0U != (PROTO_MP3_RESPONSE_BIT & p_request->command) ||
        NULL == p_service->actions.pf_mp3_status) {
        return;
    }
    uint8_t            payload[PROTO_MP3_MAX_PAYLOAD] = {0};
    uint8_t            size                           = 1U;
    proto_mp3_result_t result                         = PROTO_MP3_INVALID;
    switch (p_request->command) {
        case PROTO_MP3_LIST:
            if (1U == p_request->size && NULL != p_service->actions.pf_mp3_list) {
                result = comm_mp3_list_reply(&p_service->actions, p_request->p_payload[0U], payload,
                                             &size);
            }
            break;
        case PROTO_MP3_STATUS:
            if (0U == p_request->size) {
                const comm_protocol_mp3_status_t status = p_service->actions.pf_mp3_status();
                payload[1U]                             = (uint8_t)status.state;
                payload[2U]                             = (uint8_t)status.mode;
                comm_mp3_put_id(&payload[3U], status.track_id);
                size   = 7U;
                result = PROTO_MP3_OK;
            }
            break;
        case PROTO_MP3_PLAY:
            if (5U == p_request->size && NULL != p_service->actions.pf_mp3_play) {
                const uint8_t *p_data = p_request->p_payload;
                const uint32_t id     = comm_mp3_get_id(&p_data[1U]);
                const uint8_t  mode   = p_data[0U];
                if (mode >= PROTO_MP3_MODE_SINGLE && mode <= PROTO_MP3_MODE_SEQUENCE &&
                    ((PROTO_MP3_MODE_SEQUENCE == mode) == (0U == id))) {
                    result = p_service->actions.pf_mp3_play((proto_mp3_mode_t)mode, id);
                }
            }
            break;
        case PROTO_MP3_STOP:
            if (0U == p_request->size && NULL != p_service->actions.pf_mp3_stop) {
                const platform_err_t ret = p_service->actions.pf_mp3_stop();
                result                   = (PLATFORM_ERR_OK == ret)     ? PROTO_MP3_OK
                                           : (PLATFORM_ERR_BUSY == ret) ? PROTO_MP3_BUSY
                                                                        : PROTO_MP3_FAILED;
            }
            break;
        case PROTO_MP3_DELETE:
            if (4U == p_request->size && NULL != p_service->actions.pf_mp3_delete) {
                const uint32_t id = comm_mp3_get_id(p_request->p_payload);
                if (0U != id) {
                    result = p_service->actions.pf_mp3_delete(id);
                }
            }
            break;
        case PROTO_MP3_DELETE_ALL:
            if (0U == p_request->size && NULL != p_service->actions.pf_mp3_delete) {
                result = p_service->actions.pf_mp3_delete(0U);
            }
            break;
        default:
            break;
    }
    payload[0U]                      = (uint8_t)result;
    const proto_mp3_frame_t response = {
        .p_payload = payload,
        .id        = p_request->id,
        .command   = (uint8_t)(p_request->command | PROTO_MP3_RESPONSE_BIT),
        .size      = size,
    };
    /* Parsing is complete. The RX buffer can now be reused for the synchronous reply. */
    uint8_t     *p_wire = (uint8_t *)p_service->p_storage;
    const size_t bytes  = proto_mp3_encode(&response, p_wire,
                                           p_service->storage_words *
                                               sizeof(p_service->p_storage[0U]));
    if (0U == bytes ||
        PLATFORM_ERR_OK != p_service->pf_send(COMM_PROTOCOL_REPLY_MP3, p_wire, (uint16_t)bytes)) {
        plat_log_w("MP3_PROTO reply_failed cmd=%02X", (unsigned int)p_request->command);
    }
}

/* exported functions ---------------------------------------------------------------------------*/
void comm_protocol_service_feed(comm_protocol_service_t *p_service,
                                const uint8_t           *p_data,
                                uint16_t                 size) {
    if (NULL == p_service || NULL == p_data || NULL == p_service->pf_send) {
        return;
    }
    proto_rx_frame_t frame   = {0};
    uint8_t          invalid = 0U;
    for (uint16_t i = 0U; i < size; i++) {
        if (0U == proto_rx_partial_size(&p_service->rx)) {
            proto_rx_checkpoint_id_set(&p_service->rx, p_service->actions.pf_checkpoint_id());
        }
        switch (proto_rx_feed(&p_service->rx, p_data[i], &frame)) {
            case PROTO_RX_CHECKPOINT_FRAME:
                p_service->actions.pf_checkpoint(&frame.checkpoint, 1U, comm_checkpoint_send,
                                                 p_service);
                plat_log_d("COMM RX valid: id=%02X cmd=%02X len=%u checksum=OK",
                           (unsigned int)frame.checkpoint.id,
                           (unsigned int)frame.checkpoint.command,
                           (unsigned int)frame.checkpoint.length);
                break;
            case PROTO_RX_CHECKPOINT_BAD_CHECKSUM:
                p_service->actions.pf_checkpoint(&frame.checkpoint, 0U, comm_checkpoint_send,
                                                 p_service);
                plat_log_w("COMM RX bad checksum: id=%02X cmd=%02X",
                           (unsigned int)frame.checkpoint.id,
                           (unsigned int)frame.checkpoint.command);
                break;
            case PROTO_RX_CONFIG_FRAME:
                comm_config_handle(p_service, &frame.config);
                break;
            case PROTO_RX_CONFIG_INVALID:
                comm_config_handle(p_service, NULL);
                break;
            case PROTO_RX_MODBUS_READ_FRAME:
                comm_modbus_handle(p_service, &frame.modbus);
                break;
            case PROTO_RX_MP3_FRAME:
                comm_mp3_handle(p_service, &frame.mp3);
                break;
            case PROTO_RX_FILE_FRAME:
                p_service->actions.pf_file_receive(&frame.file);
                break;
            case PROTO_RX_INVALID:
                invalid = 1U;
                break;
            default:
                break;
        }
    }
    if (0U != invalid) {
        plat_log_w("COMM invalid request");
    }
}

platform_err_t comm_protocol_service_init(comm_protocol_service_t       *p_service,
                                          const comm_protocol_actions_t *p_actions,
                                          comm_protocol_send_fn_t        pf_send,
                                          uint16_t                      *p_storage,
                                          uint16_t                       storage_words) {
    if (NULL == p_service || NULL == p_actions || NULL == pf_send || NULL == p_storage ||
        storage_words > UINT16_MAX / sizeof(p_storage[0U]) || NULL == p_actions->pf_checkpoint ||
        NULL == p_actions->pf_checkpoint_id) {
        return PLATFORM_ERR_PARAM;
    }
    const uint16_t           storage_bytes = (uint16_t)(storage_words * sizeof(p_storage[0U]));
    const proto_rx_options_t options       = {
        .recovery       = p_actions->recovery,
        .config_enabled = NULL != p_actions->pf_modem_config_request ||
                          NULL != p_actions->pf_wifi_config_set ||
                          NULL != p_actions->pf_wifi_factory_reset ||
                          NULL != p_actions->pf_modem_config_get ||
                          NULL != p_actions->pf_modem_identity_get ||
                          NULL != p_actions->pf_wifi_config_get ||
                          NULL != p_actions->pf_rtc_time_set ||
                          NULL != p_actions->pf_rtc_time_get ||
                          NULL != p_actions->pf_rtc_alarm_set ||
                          NULL != p_actions->pf_rtc_alarms_get,
        .mp3_enabled    = NULL != p_actions->pf_mp3_status,
        .file_enabled   = NULL != p_actions->pf_file_receive,
    };
    if ((NULL != p_actions->pf_modbus_read && storage_bytes < PROTO_MODBUS_READ_MAX_REPLY) ||
        0U == proto_rx_init(&p_service->rx, p_actions->pf_checkpoint_id(), (uint8_t *)p_storage,
                            storage_bytes, options)) {
        return PLATFORM_ERR_PARAM;
    }

    if (NULL != p_actions->pf_modbus_read) {
        proto_rx_set_modbus_units(&p_service->rx, s_modbus_units,
                                  sizeof(s_modbus_units) / sizeof(s_modbus_units[0U]));
    }
    p_service->actions       = *p_actions;
    p_service->pf_send       = pf_send;
    p_service->p_storage     = p_storage;
    p_service->storage_words = storage_words;
    return PLATFORM_ERR_OK;
}

void comm_protocol_service_reset(comm_protocol_service_t *p_service) {
    if (NULL != p_service) {
        proto_rx_reset(&p_service->rx);
    }
}

uint32_t comm_protocol_service_partial_size(const comm_protocol_service_t *p_service) {
    return (NULL != p_service) ? proto_rx_partial_size(&p_service->rx) : 0U;
}

uint8_t comm_protocol_service_checkpoint_id(const comm_protocol_service_t *p_service) {
    return (NULL != p_service && NULL != p_service->actions.pf_checkpoint_id)
               ? p_service->actions.pf_checkpoint_id()
               : 0U;
}

/* end of file ----------------------------------------------------------------------------------*/
