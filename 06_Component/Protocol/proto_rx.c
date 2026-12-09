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

/* exported functions ---------------------------------------------------------------------------*/
uint8_t proto_rx_init(proto_rx_parser_t *p_parser,
                      uint8_t            checkpoint_id,
                      uint8_t           *p_storage,
                      uint16_t           capacity) {
    if (NULL == p_parser || 0U == proto_config_init(&p_parser->config, p_storage, capacity)) {
        return 0U;
    }
    p_parser->p_modbus_units    = NULL;
    p_parser->modbus_unit_count = 0U;
    p_parser->modbus_size       = 0U;
    return proto_checkpoint_init(&p_parser->checkpoint, checkpoint_id, p_storage, capacity);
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
        p_parser->modbus_size = 0U;
    }
}

uint32_t proto_rx_partial_size(const proto_rx_parser_t *p_parser) {
    if (NULL == p_parser) {
        return 0U;
    }
    return proto_checkpoint_partial_size(&p_parser->checkpoint) +
           proto_config_partial_size(&p_parser->config) + p_parser->modbus_size;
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

    uint8_t prefix_invalid = 0U;
    if (0U != p_parser->modbus_size) {
        uint8_t *p_storage = p_parser->checkpoint.p_payload;
        if (1U == p_parser->modbus_size && PROTO_MODBUS_READ_HOLDING != byte) {
            /* A reserved address can still occur in a foreign checkpoint frame. */
            p_parser->modbus_size = 0U;
            if (PROTO_CHECKPOINT_MORE !=
                proto_checkpoint_feed(&p_parser->checkpoint, p_storage[0U], &p_frame->checkpoint)) {
                proto_rx_reset(p_parser);
                return PROTO_RX_INVALID;
            }
        } else {
            p_storage[p_parser->modbus_size++] = byte;
            if (PROTO_MODBUS_READ_REQUEST_SIZE != p_parser->modbus_size) {
                return PROTO_RX_MORE;
            }
            p_parser->modbus_size = 0U;
            return (0U != proto_modbus_read_decode(p_storage, PROTO_MODBUS_READ_REQUEST_SIZE,
                                                   &p_frame->modbus))
                       ? PROTO_RX_MODBUS_READ_FRAME
                       : PROTO_RX_INVALID;
        }
    }

    /* Once a binary frame starts, its data cannot start a different protocol. */
    if (0U == proto_checkpoint_partial_size(&p_parser->checkpoint)) {
        if (0U == proto_config_partial_size(&p_parser->config) &&
            0U != modbus_unit_matches(p_parser, byte)) {
            modbus_start(p_parser, byte);
            return PROTO_RX_MORE;
        }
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

        /* A candidate prefix can contain a binary address (e.g. 'C' is 0x43). Replay it before
         * the current byte. The ASCII prefix alone cannot complete a binary frame. */
        const proto_config_bytes_t prefix = p_frame->config;
        for (uint16_t i = 0U; i < prefix.size; ++i) {
            const proto_checkpoint_result_t replay = proto_checkpoint_feed(&p_parser->checkpoint,
                                                                           prefix.p_data[i],
                                                                           &p_frame->checkpoint);
            prefix_invalid |= (PROTO_CHECKPOINT_INVALID == replay);
        }
    }

    const uint32_t checkpoint_partial      = proto_checkpoint_partial_size(&p_parser->checkpoint);
    const proto_checkpoint_result_t result = proto_checkpoint_feed(&p_parser->checkpoint, byte,
                                                                   &p_frame->checkpoint);
    switch (result) {
        case PROTO_CHECKPOINT_FRAME:
            return PROTO_RX_CHECKPOINT_FRAME;
        case PROTO_CHECKPOINT_BAD_CHECKSUM:
            return PROTO_RX_CHECKPOINT_BAD_CHECKSUM;
        case PROTO_CHECKPOINT_INVALID:
            if (1U == checkpoint_partial && 0U != modbus_unit_matches(p_parser, byte)) {
                /* The byte was not a checkpoint command; it can start a Modbus frame. */
                proto_checkpoint_reset(&p_parser->checkpoint);
                modbus_start(p_parser, byte);
                return PROTO_RX_MORE;
            }
            return PROTO_RX_INVALID;
        default:
            return (0U != prefix_invalid) ? PROTO_RX_INVALID : PROTO_RX_MORE;
    }
}

/* end of file ----------------------------------------------------------------------------------*/
