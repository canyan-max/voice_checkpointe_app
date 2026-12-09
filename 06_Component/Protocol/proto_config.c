/**
 **************************************************************************************************
 *@file               :   proto_config.c
 *@brief              :   Parse CFG maintenance requests and encode replies.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "proto_config.h"

/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static const uint8_t s_prefix[]   = {'C', 'F', 'G', ':'};
static const uint8_t s_accepted[] = "CFG:ACCEPTED\r\n";
static const uint8_t s_busy[]     = "CFG:BUSY\r\n";
static const uint8_t s_error[]    = "CFG:ERR\r\n";

/* private functions ----------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/
uint8_t proto_config_init(proto_config_parser_t *p_parser, uint8_t *p_storage, uint16_t capacity) {
    if (NULL == p_parser || NULL == p_storage || capacity < PROTO_CONFIG_PAYLOAD_BYTES + 1U) {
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
        const uint8_t valid = (PROTO_CONFIG_PAYLOAD_BYTES + 1U == p_parser->data_size &&
                               '\r' == p_parser->p_data[PROTO_CONFIG_PAYLOAD_BYTES]);
        proto_config_reset(p_parser);
        if (0U == valid) {
            return PROTO_CONFIG_INVALID;
        }
        p_bytes->p_data = p_parser->p_data;
        p_bytes->size   = PROTO_CONFIG_PAYLOAD_BYTES;
        return PROTO_CONFIG_FRAME;
    }
    if (p_parser->data_size < PROTO_CONFIG_PAYLOAD_BYTES + 1U) {
        p_parser->p_data[p_parser->data_size++] = byte;
    } else {
        /* Saturate at an invalid length until LF or a receive gap. */
        p_parser->data_size = PROTO_CONFIG_PAYLOAD_BYTES + 2U;
    }
    return PROTO_CONFIG_MORE;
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
