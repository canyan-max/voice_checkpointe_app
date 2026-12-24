/**
 **************************************************************************************************
 *@file               :   proto_config.c
 *@brief              :   Parse CFG maintenance requests and encode replies.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include <stdio.h>
#include "proto_config.h"

/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef struct CONFIG_CURSOR_T {
    const uint8_t *p_next;
    const uint8_t *p_end;
} config_cursor_t;

/* variables ------------------------------------------------------------------------------------*/
static const uint8_t s_prefix[]   = {'C', 'F', 'G', ':'};
static const uint8_t s_accepted[] = "CFG:ACCEPTED\r\n";
static const uint8_t s_busy[]     = "CFG:BUSY\r\n";
static const uint8_t s_error[]    = "CFG:ERR\r\n";

/* private functions ----------------------------------------------------------------------------*/
static uint8_t config_take(config_cursor_t *p_cursor, const char *p_token) {
    const size_t size = strlen(p_token);
    if ((size_t)(p_cursor->p_end - p_cursor->p_next) < size ||
        0 != memcmp(p_cursor->p_next, p_token, size)) {
        return 0U;
    }
    p_cursor->p_next += size;
    return 1U;
}

static void config_skip_space(config_cursor_t *p_cursor) {
    while (p_cursor->p_next < p_cursor->p_end &&
           (' ' == *p_cursor->p_next || '\t' == *p_cursor->p_next)) {
        ++p_cursor->p_next;
    }
}

/* UTF-8 in strings is sent directly, without Unicode escapes. */
static uint8_t config_string(config_cursor_t *p_cursor, char *p_text, size_t capacity) {
    size_t size = 0U;
    config_skip_space(p_cursor);
    if (0U == config_take(p_cursor, "\"")) {
        return 0U;
    }
    while (p_cursor->p_next < p_cursor->p_end) {
        uint8_t byte = *p_cursor->p_next++;
        if ('"' == byte) {
            p_text[size] = '\0';
            return 1U;
        }
        if ('\\' == byte) {
            if (p_cursor->p_next == p_cursor->p_end) {
                return 0U;
            }
            byte = *p_cursor->p_next++;
            if ('\\' != byte && '/' != byte && '"' != byte) {
                return 0U;
            }
        }
        if (byte < 0x20U || size >= capacity - 1U) {
            return 0U;
        }
        p_text[size++] = (char)byte;
    }
    return 0U;
}

static uint8_t config_port(config_cursor_t *p_cursor, uint16_t *p_port) {
    config_skip_space(p_cursor);
    if (config_take(p_cursor, "\"\"")) {
        *p_port = 0U;
        return 1U;
    }
    if (p_cursor->p_next == p_cursor->p_end || *p_cursor->p_next < '1' || *p_cursor->p_next > '9') {
        return 0U;
    }
    uint32_t value = 0U;
    while (p_cursor->p_next < p_cursor->p_end && *p_cursor->p_next >= '0' &&
           *p_cursor->p_next <= '9') {
        value = value * 10U + (*p_cursor->p_next++ - '0');
        if (value > UINT16_MAX) {
            return 0U;
        }
    }
    *p_port = (uint16_t)value;
    return 1U;
}

static uint8_t config_decode_object(config_cursor_t *p_cursor, proto_config_request_t *p_request) {
    const uint8_t wifi = (PROTO_CONFIG_WIFI_SET == p_request->command);
    uint8_t       seen = 0U;
    config_skip_space(p_cursor);
    if (0U == config_take(p_cursor, "{")) {
        return 0U;
    }
    for (;;) {
        config_skip_space(p_cursor);
        char   *p_value  = NULL;
        size_t  capacity = 0U;
        uint8_t key      = 0U;
        if (wifi && config_take(p_cursor, "\"ssid\"")) {
            key      = 1U;
            p_value  = p_request->value.wifi.ssid;
            capacity = sizeof(p_request->value.wifi.ssid);
        } else if (wifi && config_take(p_cursor, "\"password\"")) {
            key      = 2U;
            p_value  = p_request->value.wifi.password;
            capacity = sizeof(p_request->value.wifi.password);
        } else if (!wifi && config_take(p_cursor, "\"access_id\"")) {
            key      = 1U;
            p_value  = p_request->value.modem.access_id;
            capacity = sizeof(p_request->value.modem.access_id);
        } else if (!wifi && config_take(p_cursor, "\"host\"")) {
            key      = 2U;
            p_value  = p_request->value.modem.host;
            capacity = sizeof(p_request->value.modem.host);
        } else if (!wifi && config_take(p_cursor, "\"port\"")) {
            key = 4U;
        } else {
            return 0U;
        }
        config_skip_space(p_cursor);
        if (0U != (seen & key) || 0U == config_take(p_cursor, ":")) {
            return 0U;
        }
        if (4U == key) {
            if (0U == config_port(p_cursor, &p_request->value.modem.port)) {
                return 0U;
            }
        } else {
            if (0U == config_string(p_cursor, p_value, capacity) ||
                (!wifi && 1U == key && PROTO_CONFIG_ACCESS_ID_BYTES != strlen(p_value))) {
                return 0U;
            }
        }
        seen |= key;
        config_skip_space(p_cursor);
        if (config_take(p_cursor, "}")) {
            config_skip_space(p_cursor);
            return (p_cursor->p_next == p_cursor->p_end && (wifi ? 3U == seen : 0U != (seen & 1U)));
        }
        if (0U == config_take(p_cursor, ",")) {
            return 0U;
        }
    }
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t proto_config_init(proto_config_parser_t *p_parser, uint8_t *p_storage, uint16_t capacity) {
    if (NULL == p_parser || NULL == p_storage || capacity < PROTO_CONFIG_LINE_MAX + 1U) {
        return 0U;
    }
    p_parser->p_data = p_storage;
    proto_config_reset(p_parser);
    return 1U;
}

void proto_config_reset(proto_config_parser_t *p_parser) {
    if (NULL != p_parser) {
        p_parser->prefix_size = 0U;
        p_parser->data_size   = 0U;
    }
}

uint16_t proto_config_partial_size(const proto_config_parser_t *p_parser) {
    return (NULL != p_parser) ? (p_parser->prefix_size + p_parser->data_size) : 0U;
}

proto_config_result_t
proto_config_feed(proto_config_parser_t *p_parser, uint8_t byte, proto_config_bytes_t *p_bytes) {
    if (NULL == p_parser || NULL == p_parser->p_data || NULL == p_bytes) {
        return PROTO_CONFIG_INVALID;
    }
    *p_bytes = (proto_config_bytes_t){0};
    if (p_parser->prefix_size < sizeof(s_prefix)) {
        if (s_prefix[p_parser->prefix_size] == byte) {
            ++p_parser->prefix_size;
            return PROTO_CONFIG_MORE;
        }
        p_bytes->p_data = s_prefix;
        p_bytes->size   = p_parser->prefix_size;
        proto_config_reset(p_parser);
        return PROTO_CONFIG_NO_MATCH;
    }

    if ('\n' == byte) {
        const uint16_t size = p_parser->data_size;
        proto_config_reset(p_parser);
        if (size < 2U || size > PROTO_CONFIG_LINE_MAX + 1U || '\r' != p_parser->p_data[size - 1U]) {
            return PROTO_CONFIG_INVALID;
        }
        p_bytes->p_data = p_parser->p_data;
        p_bytes->size   = size - 1U;
        return PROTO_CONFIG_FRAME;
    }
    if (p_parser->data_size < PROTO_CONFIG_LINE_MAX + 1U) {
        p_parser->p_data[p_parser->data_size++] = byte;
    } else {
        /* Saturate at an invalid length until LF or a receive gap. */
        p_parser->data_size = PROTO_CONFIG_LINE_MAX + 2U;
    }
    return PROTO_CONFIG_MORE;
}

uint8_t proto_config_decode(const proto_config_bytes_t *p_bytes,
                            proto_config_request_t     *p_request) {
    if (NULL == p_bytes || NULL == p_request || NULL == p_bytes->p_data || 0U == p_bytes->size ||
        p_bytes->size > PROTO_CONFIG_LINE_MAX) {
        return 0U;
    }
    config_cursor_t cursor = {p_bytes->p_data, p_bytes->p_data + p_bytes->size};
    if (config_take(&cursor, "WIFI,SET,")) {
        p_request->command = PROTO_CONFIG_WIFI_SET;
    } else if (config_take(&cursor, "4G,SET,")) {
        p_request->command              = PROTO_CONFIG_4G_SET;
        p_request->value.modem.host[0U] = '\0';
        p_request->value.modem.port     = 0U;
    } else if (p_bytes->size == sizeof("4G,READ,CONFIG") - 1U &&
               config_take(&cursor, "4G,READ,CONFIG")) {
        p_request->command = PROTO_CONFIG_4G_READ_CONFIG;
        return 1U;
    } else if (p_bytes->size == sizeof("4G,READ,IDENTITY") - 1U &&
               config_take(&cursor, "4G,READ,IDENTITY")) {
        p_request->command = PROTO_CONFIG_4G_READ_IDENTITY;
        return 1U;
    } else if (p_bytes->size == sizeof("WIFI,READ,CONFIG") - 1U &&
               config_take(&cursor, "WIFI,READ,CONFIG")) {
        p_request->command = PROTO_CONFIG_WIFI_READ_CONFIG;
        return 1U;
    } else if (config_take(&cursor, "WIFI,FACTORY_RESET") && cursor.p_next == cursor.p_end) {
        p_request->command = PROTO_CONFIG_WIFI_FACTORY_RESET;
        return 1U;
    } else {
        return 0U;
    }
    return config_decode_object(&cursor, p_request);
}

typedef struct CONFIG_WRITER_T {
    uint8_t *p_next;
    size_t   remaining;
} config_writer_t;

static uint8_t config_put(config_writer_t *p_writer, const char *p_text, size_t size) {
    if (size > p_writer->remaining) {
        return 0U;
    }
    memcpy(p_writer->p_next, p_text, size);
    p_writer->p_next += size;
    p_writer->remaining -= size;
    return 1U;
}

static uint8_t config_put_string(config_writer_t *p_writer, const char *p_text, size_t capacity) {
    for (size_t i = 0U; i < capacity; ++i) {
        const uint8_t byte = (uint8_t)p_text[i];
        if (0U == byte) {
            return 1U;
        }
        if (byte < 0x20U) {
            return 0U;
        }
        if (('"' == byte || '\\' == byte) && 0U == config_put(p_writer, "\\", 1U)) {
            return 0U;
        }
        if (0U == config_put(p_writer, &p_text[i], 1U)) {
            return 0U;
        }
    }
    return 0U;
}

uint16_t proto_config_encode_read(const proto_config_request_t *p_config,
                                  uint8_t                      *p_data,
                                  uint16_t                      capacity) {
    static const char s_wifi_prefix[]   = "CFG:WIFI,DATA,CONFIG,{\"ssid\":\"";
    static const char s_wifi_password[] = "\",\"password\":\"";
    static const char s_wifi_version[]  = "\",\"version\":\"";
    static const char s_object_end[]    = "\"}\r\n";
    static const char s_modem_prefix[]  = "CFG:4G,DATA,CONFIG,{\"access_id\":\"";
    static const char s_modem_host[]    = "\",\"host\":\"";

    static const char s_identity_prefix[] = "CFG:4G,DATA,IDENTITY,{\"imei\":\"";
    static const char s_identity_iccid[]  = "\",\"iccid\":\"";
    static const char s_identity_imsi[]   = "\",\"imsi\":\"";
    static const char s_identity_csq[]    = "\",\"csq\":\"";

    if (NULL == p_config || NULL == p_data || 0U == capacity) {
        return 0U;
    }
    config_writer_t writer = {p_data, capacity};
    if (PROTO_CONFIG_WIFI_READ_CONFIG == p_config->command) {
        const proto_config_wifi_t *p_wifi = &p_config->value.wifi;
        if (0U == config_put(&writer, s_wifi_prefix, sizeof(s_wifi_prefix) - 1U) ||
            0U == config_put_string(&writer, p_wifi->ssid, sizeof(p_wifi->ssid)) ||
            0U == config_put(&writer, s_wifi_password, sizeof(s_wifi_password) - 1U) ||
            0U == config_put_string(&writer, p_wifi->password, sizeof(p_wifi->password)) ||
            0U == config_put(&writer, s_wifi_version, sizeof(s_wifi_version) - 1U) ||
            0U == config_put_string(&writer, p_wifi->version, sizeof(p_wifi->version)) ||
            0U == config_put(&writer, s_object_end, sizeof(s_object_end) - 1U)) {
            return 0U;
        }
    } else if (PROTO_CONFIG_4G_READ_CONFIG == p_config->command) {
        const proto_config_modem_t *p_modem = &p_config->value.modem;
        char                        end[sizeof("\",\"port\":65535}\r\n")];
        const int                   size = snprintf(end, sizeof(end), "\",\"port\":%u}\r\n",
                                                    (unsigned int)p_modem->port);
        if (0U == p_modem->port || size <= 0 || (size_t)size >= sizeof(end) ||
            0U == config_put(&writer, s_modem_prefix, sizeof(s_modem_prefix) - 1U) ||
            0U == config_put_string(&writer, p_modem->access_id, sizeof(p_modem->access_id)) ||
            0U == config_put(&writer, s_modem_host, sizeof(s_modem_host) - 1U) ||
            0U == config_put_string(&writer, p_modem->host, sizeof(p_modem->host)) ||
            0U == config_put(&writer, end, (size_t)size)) {
            return 0U;
        }
    } else if (PROTO_CONFIG_4G_READ_IDENTITY == p_config->command) {
        const proto_config_modem_identity_t *p_identity             = &p_config->value.identity;
        char                                 csq[sizeof("255,255")] = {0};
        if (0U != p_identity->signal_present) {
            const int size = snprintf(csq, sizeof(csq), "%u,%u",
                                      (unsigned int)p_identity->signal_rssi,
                                      (unsigned int)p_identity->signal_ber);
            if (size <= 0 || (size_t)size >= sizeof(csq)) {
                return 0U;
            }
        }
        if (0U == config_put(&writer, s_identity_prefix, sizeof(s_identity_prefix) - 1U) ||
            0U == config_put_string(&writer, p_identity->imei, sizeof(p_identity->imei)) ||
            0U == config_put(&writer, s_identity_iccid, sizeof(s_identity_iccid) - 1U) ||
            0U == config_put_string(&writer, p_identity->iccid, sizeof(p_identity->iccid)) ||
            0U == config_put(&writer, s_identity_imsi, sizeof(s_identity_imsi) - 1U) ||
            0U == config_put_string(&writer, p_identity->imsi, sizeof(p_identity->imsi)) ||
            0U == config_put(&writer, s_identity_csq, sizeof(s_identity_csq) - 1U) ||
            0U == config_put_string(&writer, csq, sizeof(csq)) ||
            0U == config_put(&writer, s_object_end, sizeof(s_object_end) - 1U)) {
            return 0U;
        }
    } else {
        return 0U;
    }
    return (uint16_t)(capacity - writer.remaining);
}

proto_config_bytes_t proto_config_reply_bytes(proto_config_reply_t reply) {
    switch (reply) {
        case PROTO_CONFIG_REPLY_ACCEPTED:
            return (proto_config_bytes_t){s_accepted, sizeof(s_accepted) - 1U};
        case PROTO_CONFIG_REPLY_BUSY:
            return (proto_config_bytes_t){s_busy, sizeof(s_busy) - 1U};
        default:
            return (proto_config_bytes_t){s_error, sizeof(s_error) - 1U};
    }
}

/* end of file ----------------------------------------------------------------------------------*/
