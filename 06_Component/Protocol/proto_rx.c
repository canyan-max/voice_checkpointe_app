/**
 **************************************************************************************************
 *@file               :   proto_rx.c
 *@brief              :   Route a shared receive stream to its protocol parsers.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "proto_rx.h"

/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private functions ----------------------------------------------------------------------------*/
static uint8_t modbus_unit_matches(const proto_rx_parser_t *p_parser, uint8_t byte) {
    for (uint8_t i = 0U; i < p_parser->modbus_unit_count; ++i) {
        if (p_parser->p_modbus_units[i] == byte) {
            return 1U;
        }
    }
    return 0U;
}

static void modbus_start(proto_rx_parser_t *p_parser, uint8_t unit) {
    p_parser->checkpoint.p_payload[0U] = unit;
    p_parser->modbus_size              = 1U;
}

static proto_rx_result_t reject_frame(proto_rx_parser_t *p_parser, proto_rx_result_t result) {
    proto_rx_reset(p_parser);
    p_parser->discarding = (PROTO_RX_RECOVER_AT_GAP == p_parser->options.recovery);
    return result;
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t proto_rx_init(proto_rx_parser_t *p_parser,
                      uint8_t            checkpoint_id,
                      uint8_t           *p_storage,
                      uint16_t           capacity,
                      proto_rx_options_t options) {
    if (NULL == p_parser ||
        (PROTO_RX_RECOVER_AT_GAP != options.recovery &&
         PROTO_RX_RECOVER_IN_STREAM != options.recovery) ||
        (options.mp3_enabled && capacity < PROTO_MP3_FRAME_MAX) ||
        (options.file_enabled && capacity < PROTO_FILE_MAX_FRAME) ||
        0U == proto_checkpoint_init(&p_parser->checkpoint, checkpoint_id, p_storage, capacity)) {
        return 0U;
    }
    p_parser->config = (proto_config_parser_t){0};
    if (options.config_enabled && 0U == proto_config_init(&p_parser->config, p_storage, capacity)) {
        return 0U;
    }
    p_parser->p_modbus_units    = NULL;
    p_parser->modbus_unit_count = 0U;
    p_parser->mp3_size          = 0U;
    p_parser->mp3_total         = 0U;
    p_parser->modbus_size       = 0U;
    p_parser->discarding        = 0U;
    p_parser->options           = options;
    p_parser->file_size         = 0U;
    p_parser->file_total        = 0U;
    return 1U;
}

void proto_rx_set_modbus_units(proto_rx_parser_t *p_parser, const uint8_t *p_units, uint8_t count) {
    if (NULL != p_parser && 0U == proto_rx_partial_size(p_parser) &&
        PROTO_MODBUS_READ_REQUEST_SIZE <= p_parser->checkpoint.capacity) {
        p_parser->p_modbus_units    = p_units;
        p_parser->modbus_unit_count = (NULL == p_units) ? 0U : count;
    }
}

void proto_rx_reset(proto_rx_parser_t *p_parser) {
    if (NULL != p_parser) {
        proto_checkpoint_reset(&p_parser->checkpoint);
        proto_config_reset(&p_parser->config);
        p_parser->mp3_size    = 0U;
        p_parser->mp3_total   = 0U;
        p_parser->modbus_size = 0U;
        p_parser->file_size   = 0U;
        p_parser->file_total  = 0U;
        p_parser->discarding  = 0U;
    }
}

uint32_t proto_rx_partial_size(const proto_rx_parser_t *p_parser) {
    if (NULL == p_parser) {
        return 0U;
    }
    return proto_checkpoint_partial_size(&p_parser->checkpoint) +
           proto_config_partial_size(&p_parser->config) + p_parser->modbus_size +
           p_parser->mp3_size + p_parser->file_size;
}

uint8_t proto_rx_checkpoint_id_get(const proto_rx_parser_t *p_parser) {
    return (NULL != p_parser) ? p_parser->checkpoint.device_id : 0U;
}

void proto_rx_checkpoint_id_set(proto_rx_parser_t *p_parser, uint8_t checkpoint_id) {
    if (NULL != p_parser) {
        p_parser->checkpoint.device_id = checkpoint_id;
    }
}

proto_rx_result_t
proto_rx_feed(proto_rx_parser_t *p_parser, uint8_t byte, proto_rx_frame_t *p_frame) {
    if (NULL == p_parser || NULL == p_frame) {
        return PROTO_RX_INVALID;
    }

    if (0U != p_parser->discarding) {
        return PROTO_RX_MORE;
    }
    if (0U != p_parser->file_size ||
        (p_parser->options.file_enabled && PROTO_FILE_MAGIC_0 == byte &&
         0U == proto_rx_partial_size(p_parser))) {
        uint8_t *p_wire = p_parser->checkpoint.p_payload;
        if (1U == p_parser->file_size && PROTO_FILE_MAGIC_1 != byte) {
            if (PROTO_FILE_MAGIC_0 == byte) {
                return PROTO_RX_MORE; /* The newest A5 can start a file frame. */
            }
            p_parser->file_size = 0U;
            /* A5 can also be the local checkpoint ID. */
            if (PROTO_FILE_MAGIC_0 == p_parser->checkpoint.device_id) {
                if (PROTO_CHECKPOINT_MORE != proto_checkpoint_feed(&p_parser->checkpoint,
                                                                   PROTO_FILE_MAGIC_0,
                                                                   &p_frame->checkpoint)) {
                    return reject_frame(p_parser, PROTO_RX_MORE);
                }
            }
        } else {
            if (p_parser->file_size >= PROTO_FILE_MAX_FRAME) {
                return reject_frame(p_parser, PROTO_RX_INVALID);
            }
            p_wire[p_parser->file_size++] = byte;
            if (PROTO_FILE_HEADER == p_parser->file_size) {
                p_parser->file_total = proto_file_request_size(p_wire, p_parser->file_size);
                if (0U == p_parser->file_total) {
                    return reject_frame(p_parser, PROTO_RX_INVALID);
                }
            }
            if (p_parser->file_total != p_parser->file_size) {
                return PROTO_RX_MORE;
            }
            const uint16_t total = p_parser->file_total;
            p_parser->file_size  = 0U;
            p_parser->file_total = 0U;
            return (0U != proto_file_request_decode(p_wire, total, &p_frame->file))
                       ? PROTO_RX_FILE_FRAME
                       : reject_frame(p_parser, PROTO_RX_INVALID);
        }
    }
    if (0U != p_parser->mp3_size ||
        (p_parser->options.mp3_enabled && g_proto_mp3_prefix[0U] == byte &&
         0U == proto_rx_partial_size(p_parser))) {
        uint8_t      *p_wire = p_parser->checkpoint.p_payload;
        const uint8_t size   = p_parser->mp3_size;
        if (size < PROTO_MP3_PREFIX_SIZE && byte != g_proto_mp3_prefix[size]) {
            /* 'M' is also a legal checkpoint address. Replay it for M + legacy command. */
            p_parser->mp3_size = 0U;
            if (1U != size || p_parser->checkpoint.device_id != g_proto_mp3_prefix[0U] ||
                PROTO_CHECKPOINT_MORE != proto_checkpoint_feed(&p_parser->checkpoint,
                                                               g_proto_mp3_prefix[0U],
                                                               &p_frame->checkpoint)) {
                return reject_frame(p_parser, PROTO_RX_MORE);
            }
        } else {
            if (size >= PROTO_MP3_FRAME_MAX) {
                return reject_frame(p_parser, PROTO_RX_INVALID);
            }
            p_wire[size] = byte;
            p_parser->mp3_size++;
            if (PROTO_MP3_HEADER_SIZE == p_parser->mp3_size) {
                p_parser->mp3_total = (uint8_t)proto_mp3_frame_size(p_wire, p_parser->mp3_size);
                if (0U == p_parser->mp3_total) {
                    return reject_frame(p_parser, PROTO_RX_INVALID);
                }
            }
            if (p_parser->mp3_total != p_parser->mp3_size) {
                return PROTO_RX_MORE;
            }
            const uint8_t total = p_parser->mp3_total;
            p_parser->mp3_size  = 0U;
            p_parser->mp3_total = 0U;
            return (0U != proto_mp3_decode(p_wire, total, &p_frame->mp3)) ? PROTO_RX_MP3_FRAME
                                                                          : PROTO_RX_INVALID;
        }
    }
    if (0U != p_parser->modbus_size) {
        uint8_t *p_storage = p_parser->checkpoint.p_payload;
        if (1U == p_parser->modbus_size && PROTO_MODBUS_READ_HOLDING != byte) {
            /* Support a previously configured local checkpoint ID of 01 or 08. */
            p_parser->modbus_size = 0U;
            if (p_parser->checkpoint.device_id != p_storage[0U] ||
                PROTO_CHECKPOINT_MORE != proto_checkpoint_feed(&p_parser->checkpoint, p_storage[0U],
                                                               &p_frame->checkpoint)) {
                return reject_frame(p_parser, PROTO_RX_MORE);
            }
        } else {
            p_storage[p_parser->modbus_size++] = byte;
            if (PROTO_MODBUS_READ_REQUEST_SIZE != p_parser->modbus_size) {
                return PROTO_RX_MORE;
            }
            p_parser->modbus_size = 0U;
            if (0U == proto_modbus_read_decode(p_storage, PROTO_MODBUS_READ_REQUEST_SIZE,
                                               &p_frame->modbus)) {
                return reject_frame(p_parser, PROTO_RX_INVALID);
            }
            return PROTO_RX_MODBUS_READ_FRAME;
        }
    }

    /* Once a binary frame starts, its data cannot start a different protocol. */
    if (0U == proto_checkpoint_partial_size(&p_parser->checkpoint)) {
        if (0U == proto_config_partial_size(&p_parser->config) &&
            0U != modbus_unit_matches(p_parser, byte)) {
            modbus_start(p_parser, byte);
            return PROTO_RX_MORE;
        }
    }
    if (p_parser->options.config_enabled &&
        0U == proto_checkpoint_partial_size(&p_parser->checkpoint)) {
        const proto_config_result_t result = proto_config_feed(&p_parser->config, byte,
                                                               &p_frame->config);
        if (PROTO_CONFIG_FRAME == result) {
            return PROTO_RX_CONFIG_FRAME;
        }
        if (PROTO_CONFIG_INVALID == result) {
            return PROTO_RX_CONFIG_INVALID;
        }
        if (PROTO_CONFIG_MORE == result) {
            return PROTO_RX_MORE;
        }

        /* A local ID of 0x43 shares the first byte of CFG, but no checkpoint command is 'F'. */
        const proto_config_bytes_t prefix = p_frame->config;
        if (0U != prefix.size) {
            if (1U != prefix.size || p_parser->checkpoint.device_id != prefix.p_data[0U] ||
                PROTO_CHECKPOINT_MORE != proto_checkpoint_feed(&p_parser->checkpoint,
                                                               prefix.p_data[0U],
                                                               &p_frame->checkpoint)) {
                return reject_frame(p_parser, PROTO_RX_MORE);
            }
        }
    }

    const proto_checkpoint_result_t result = proto_checkpoint_feed(&p_parser->checkpoint, byte,
                                                                   &p_frame->checkpoint);
    switch (result) {
        case PROTO_CHECKPOINT_FRAME:
            return PROTO_RX_CHECKPOINT_FRAME;
        case PROTO_CHECKPOINT_BAD_CHECKSUM:
            return PROTO_RX_CHECKPOINT_BAD_CHECKSUM;
        case PROTO_CHECKPOINT_IGNORED:
            return reject_frame(p_parser, PROTO_RX_MORE);
        case PROTO_CHECKPOINT_INVALID:
            return reject_frame(p_parser, PROTO_RX_INVALID);
        default:
            return PROTO_RX_MORE;
    }
}

/* end of file ----------------------------------------------------------------------------------*/
