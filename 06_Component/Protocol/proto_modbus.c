/**
 **************************************************************************************************
 *@file               :   proto_modbus.c
 *@brief              :   Decode Modbus RTU reads and encode replies using a data callback.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "proto_modbus.h"
/* define ---------------------------------------------------------------------------------------*/
#define MODBUS_UNIT_MAX                (247U)
#define MODBUS_EXCEPTION_FLAG          (0x80U)
#define MODBUS_EXCEPTION_ILLEGAL_VALUE (0x03U)
#define MODBUS_REGISTER_SPACE          (65536U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private functions ----------------------------------------------------------------------------*/
uint16_t proto_modbus_crc16(const uint8_t *p_data, size_t size) {
    if (NULL == p_data) {
        return 0U;
    }
    uint16_t crc = 0xFFFFU;
    for (size_t i = 0U; i < size; ++i) {
        crc ^= p_data[i];
        for (uint8_t bit = 0U; bit < 8U; ++bit) {
            crc = (uint16_t)((crc >> 1U) ^ ((0U != (crc & 1U)) ? 0xA001U : 0U));
        }
    }
    return crc;
}

static uint8_t unit_valid(uint8_t unit) {
    return (uint8_t)((0U != unit) && (unit <= MODBUS_UNIT_MAX));
}

static uint8_t request_valid(const proto_modbus_request_t *p_request) {
    return (
        uint8_t)(NULL != p_request && 0U != unit_valid(p_request->unit) && 0U != p_request->count &&
                 PROTO_MODBUS_READ_MAX_REGISTERS >= p_request->count &&
                 MODBUS_REGISTER_SPACE >= (uint32_t)p_request->first_register + p_request->count);
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t
proto_modbus_read_decode(const uint8_t *p_data, size_t size, proto_modbus_request_t *p_request) {
    if (NULL == p_data || PROTO_MODBUS_READ_REQUEST_SIZE != size || NULL == p_request ||
        0U == unit_valid(p_data[0U]) || PROTO_MODBUS_READ_HOLDING != p_data[1U]) {
        return 0U;
    }
    const uint16_t wire_crc = (uint16_t)(p_data[6U] | ((uint16_t)p_data[7U] << 8U));
    if (proto_modbus_crc16(p_data, 6U) != wire_crc) {
        return 0U;
    }
    *p_request = (proto_modbus_request_t){
        .first_register = (uint16_t)(((uint16_t)p_data[2U] << 8U) | p_data[3U]),
        .count          = (uint16_t)(((uint16_t)p_data[4U] << 8U) | p_data[5U]),
        .unit           = p_data[0U],
    };
    return 1U;
}

size_t proto_modbus_read_encode(const proto_modbus_request_t *p_request,
                                uint8_t                      *p_data,
                                size_t                        capacity) {
    if (0U == request_valid(p_request) || NULL == p_data ||
        PROTO_MODBUS_READ_REQUEST_SIZE > capacity) {
        return 0U;
    }

    p_data[0U]         = p_request->unit;
    p_data[1U]         = PROTO_MODBUS_READ_HOLDING;
    p_data[2U]         = (uint8_t)(p_request->first_register >> 8U);
    p_data[3U]         = (uint8_t)p_request->first_register;
    p_data[4U]         = (uint8_t)(p_request->count >> 8U);
    p_data[5U]         = (uint8_t)p_request->count;
    const uint16_t crc = proto_modbus_crc16(p_data, 6U);
    p_data[6U]         = (uint8_t)crc;
    p_data[7U]         = (uint8_t)(crc >> 8U);
    return PROTO_MODBUS_READ_REQUEST_SIZE;
}

proto_modbus_response_t proto_modbus_read_response(const proto_modbus_request_t *p_request,
                                                   const uint8_t                *p_data,
                                                   size_t                        size,
                                                   uint16_t                     *p_values,
                                                   size_t                        value_capacity,
                                                   uint8_t                      *p_exception) {
    if (0U == request_valid(p_request) || NULL == p_data) {
        return PROTO_MODBUS_RESPONSE_INVALID;
    }
    if (PROTO_MODBUS_EXCEPTION_SIZE > size || PROTO_MODBUS_READ_MAX_REPLY < size) {
        return PROTO_MODBUS_RESPONSE_BAD_LENGTH;
    }
    if (p_request->unit != p_data[0U]) {
        return PROTO_MODBUS_RESPONSE_BAD_HEADER;
    }
    const uint16_t wire_crc = (uint16_t)(p_data[size - 2U] | ((uint16_t)p_data[size - 1U] << 8U));
    if (proto_modbus_crc16(p_data, size - 2U) != wire_crc) {
        return PROTO_MODBUS_RESPONSE_BAD_CRC;
    }
    if ((PROTO_MODBUS_READ_HOLDING | MODBUS_EXCEPTION_FLAG) == p_data[1U] &&
        PROTO_MODBUS_EXCEPTION_SIZE == size && 0U != p_data[2U]) {
        if (NULL != p_exception) {
            *p_exception = p_data[2U];
        }
        return PROTO_MODBUS_RESPONSE_EXCEPTION;
    }

    const size_t data_size = 2U * p_request->count;
    if (PROTO_MODBUS_READ_HOLDING != p_data[1U] || data_size != p_data[2U]) {
        return PROTO_MODBUS_RESPONSE_BAD_HEADER;
    }
    if (size != data_size + 5U) {
        return PROTO_MODBUS_RESPONSE_BAD_LENGTH;
    }
    if (NULL == p_values || p_request->count > value_capacity) {
        return PROTO_MODBUS_RESPONSE_INVALID;
    }
    for (size_t i = 0U; i < p_request->count; ++i) {
        /* Moving towards the end keeps unread wire bytes ahead of in-place output. */
        p_values[i] = (uint16_t)(((uint16_t)p_data[3U + 2U * i] << 8U) | p_data[4U + 2U * i]);
    }
    return PROTO_MODBUS_RESPONSE_OK;
}

size_t proto_modbus_read_reply(const proto_modbus_request_t *p_request,
                               proto_modbus_read_fn_t        pf_read,
                               void                         *p_context,
                               uint16_t                     *p_storage,
                               size_t                        storage_words) {
    if (NULL == p_request || NULL == pf_read || NULL == p_storage ||
        storage_words < (PROTO_MODBUS_EXCEPTION_SIZE + 1U) / 2U ||
        0U == unit_valid(p_request->unit)) {
        return 0U;
    }

    unsigned char *p_wire    = (unsigned char *)p_storage;
    const uint16_t count     = p_request->count;
    uint8_t        unit      = p_request->unit;
    uint8_t        exception = MODBUS_EXCEPTION_ILLEGAL_VALUE;
    size_t         body_size = 3U;
    if (0U != count && count <= PROTO_MODBUS_READ_MAX_REGISTERS) {
        if ((uint32_t)p_request->first_register + count > MODBUS_REGISTER_SPACE) {
            exception = PROTO_MODBUS_READ_BAD_ADDRESS;
        } else {
            const size_t wire_size = 5U + 2U * count;
            if (storage_words < (wire_size + 1U) / 2U) {
                return 0U;
            }
            const proto_modbus_read_result_t result = pf_read(p_context, unit,
                                                              p_request->first_register, count,
                                                              p_storage);
            if (PROTO_MODBUS_READ_OK == result) {
                exception = 0U;
                /* Expand backwards: each big-endian pair moves three bytes to the right. */
                for (size_t i = count; 0U < i; --i) {
                    const uint16_t value = p_storage[i - 1U];
                    p_wire[2U * i + 1U]  = (uint8_t)(value >> 8U);
                    p_wire[2U * i + 2U]  = (uint8_t)value;
                }
                p_wire[2U] = (uint8_t)(2U * count);
                body_size += 2U * count;
            } else {
                exception = (PROTO_MODBUS_READ_BAD_ADDRESS == result)
                                ? PROTO_MODBUS_READ_BAD_ADDRESS
                                : PROTO_MODBUS_READ_UNAVAILABLE;
            }
        }
    }

    p_wire[0U] = unit;
    p_wire[1U] = PROTO_MODBUS_READ_HOLDING;
    if (0U != exception) {
        p_wire[1U] |= MODBUS_EXCEPTION_FLAG;
        p_wire[2U] = exception;
    }
    const uint16_t crc     = proto_modbus_crc16(p_wire, body_size);
    p_wire[body_size]      = (uint8_t)crc;
    p_wire[body_size + 1U] = (uint8_t)(crc >> 8U);
    return body_size + 2U;
}

/* end of file ----------------------------------------------------------------------------------*/
