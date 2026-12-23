/**
 **************************************************************************************************
 *@file               :   proto_file_transfer.c
 *@brief              :   Encode and check bounded file transfer frames.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "proto_file_transfer.h"
#include "proto_modbus.h"

/* define ---------------------------------------------------------------------------------------*/
#define PROTO_FILE_VERSION (1U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private functions ----------------------------------------------------------------------------*/
static uint8_t proto_file_size_valid(uint8_t command, uint16_t size) {
    switch (command) {
        case PROTO_FILE_START:
            return size >= PROTO_FILE_START_FIRMWARE_BYTES && size <= PROTO_FILE_START_MAX_BYTES;
        case PROTO_FILE_READ:
            return 6U == size;
        case PROTO_FILE_DATA:
            return size > 4U && size <= PROTO_FILE_MAX_PAYLOAD;
        case PROTO_FILE_RESULT:
            return 1U == size;
        case PROTO_FILE_WAIT:
            return 1U == size;
        default:
            return 0U;
    }
}

/* exported functions ---------------------------------------------------------------------------*/
uint32_t proto_file_get_u32(const uint8_t *p_data) {
    return (uint32_t)p_data[0U] | ((uint32_t)p_data[1U] << 8U) | ((uint32_t)p_data[2U] << 16U) |
           ((uint32_t)p_data[3U] << 24U);
}

uint16_t proto_file_get_u16(const uint8_t *p_data) {
    return (uint16_t)((uint16_t)p_data[0U] | ((uint16_t)p_data[1U] << 8U));
}

void proto_file_put_u32(uint8_t *p_data, uint32_t value) {
    proto_file_put_u16(p_data, (uint16_t)value);
    proto_file_put_u16(&p_data[2U], (uint16_t)(value >> 16U));
}

void proto_file_put_u16(uint8_t *p_data, uint16_t value) {
    p_data[0U] = (uint8_t)value;
    p_data[1U] = (uint8_t)(value >> 8U);
}

uint8_t proto_file_rx_feed(proto_file_rx_t *p_rx, uint8_t byte, proto_file_frame_t *p_frame) {
    if (NULL == p_rx || NULL == p_frame || p_rx->used >= sizeof(p_rx->data)) {
        return 0U;
    }
    if ((0U == p_rx->used && PROTO_FILE_MAGIC_0 != byte) ||
        (1U == p_rx->used && PROTO_FILE_MAGIC_1 != byte) ||
        (2U == p_rx->used && PROTO_FILE_VERSION != byte) ||
        (3U == p_rx->used && PROTO_FILE_START != byte && PROTO_FILE_DATA != byte)) {
        p_rx->used = 0U;
        if (PROTO_FILE_MAGIC_0 == byte) {
            p_rx->data[p_rx->used++] = byte;
        }
        return 0U;
    }

    p_rx->data[p_rx->used++] = byte;
    if (p_rx->used < PROTO_FILE_HEADER) {
        return 0U;
    }
    const uint16_t total = proto_file_request_size(p_rx->data, p_rx->used);
    if (0U == total) {
        p_rx->used = 0U;
        return 0U;
    }
    if (p_rx->used != total) {
        return 0U;
    }
    p_rx->used = 0U;
    return proto_file_request_decode(p_rx->data, total, p_frame);
}

uint16_t proto_file_request_size(const uint8_t *p_data, size_t size) {
    if (NULL == p_data || size < PROTO_FILE_HEADER || PROTO_FILE_MAGIC_0 != p_data[0U] ||
        PROTO_FILE_MAGIC_1 != p_data[1U] || PROTO_FILE_VERSION != p_data[2U] ||
        (PROTO_FILE_START != p_data[3U] && PROTO_FILE_DATA != p_data[3U]) ||
        0U == proto_file_get_u32(&p_data[4U])) {
        return 0U;
    }
    const uint16_t payload = proto_file_get_u16(&p_data[8U]);
    return (0U != proto_file_size_valid(p_data[3U], payload)) ? payload + PROTO_FILE_OVERHEAD : 0U;
}

uint8_t proto_file_request_decode(const uint8_t *p_data, size_t size, proto_file_frame_t *p_frame) {
    const uint16_t total = proto_file_request_size(p_data, size);
    if (NULL == p_frame || 0U == total || size != total ||
        proto_modbus_crc16(&p_data[2U], total - 4U) != proto_file_get_u16(&p_data[total - 2U])) {
        return 0U;
    }
    *p_frame = (proto_file_frame_t){&p_data[PROTO_FILE_HEADER], proto_file_get_u32(&p_data[4U]),
                                    proto_file_get_u16(&p_data[8U]), p_data[3U]};
    return 1U;
}

size_t proto_file_encode(uint8_t        command,
                         uint32_t       session,
                         const uint8_t *p_payload,
                         uint16_t       size,
                         uint8_t       *p_data,
                         size_t         capacity) {
    const size_t total = size + PROTO_FILE_OVERHEAD;
    if (NULL == p_data || NULL == p_payload || 0U == session || total > capacity ||
        0U == proto_file_size_valid(command, size)) {
        return 0U;
    }
    p_data[0U] = PROTO_FILE_MAGIC_0;
    p_data[1U] = PROTO_FILE_MAGIC_1;
    p_data[2U] = PROTO_FILE_VERSION;
    p_data[3U] = command;
    proto_file_put_u32(&p_data[4U], session);
    proto_file_put_u16(&p_data[8U], size);
    memcpy(&p_data[PROTO_FILE_HEADER], p_payload, size);
    proto_file_put_u16(&p_data[total - 2U], proto_modbus_crc16(&p_data[2U], total - 4U));
    return total;
}

/* end of file ----------------------------------`  ------------------------------------------------*/
