/**
 **************************************************************************************************
 *@file               :   proto_mp3.c
 *@brief              :   Encode and decode the MP3 control wire format.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "proto_mp3.h"
#include "proto_modbus.h"
/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
const uint8_t g_proto_mp3_prefix[PROTO_MP3_PREFIX_SIZE] = {0x4DU, 0x50U, 0x33U};

/* private functions ----------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/
size_t proto_mp3_frame_size(const uint8_t *p_wire, size_t size) {
    if (NULL == p_wire || size < PROTO_MP3_HEADER_SIZE ||
        0 != memcmp(p_wire, g_proto_mp3_prefix, PROTO_MP3_PREFIX_SIZE) ||
        PROTO_MP3_MAX_PAYLOAD < p_wire[5U]) {
        return 0U;
    }
    return PROTO_MP3_FRAME_OVERHEAD + p_wire[5U];
}

uint8_t proto_mp3_decode(const uint8_t *p_wire, size_t size, proto_mp3_frame_t *p_frame) {
    if (NULL == p_frame || size < PROTO_MP3_FRAME_OVERHEAD ||
        size != proto_mp3_frame_size(p_wire, size)) {
        return 0U;
    }
    const size_t   tail     = size - 2U;
    const uint16_t expected = (uint16_t)(p_wire[tail] | ((uint16_t)p_wire[tail + 1U] << 8U));
    if (expected != proto_modbus_crc16(&p_wire[3U], tail - 3U)) {
        return 0U;
    }
    *p_frame = (proto_mp3_frame_t){
        .p_payload = &p_wire[PROTO_MP3_HEADER_SIZE],
        .id        = p_wire[3U],
        .command   = p_wire[4U],
        .size      = p_wire[5U],
    };
    return 1U;
}

size_t proto_mp3_encode(const proto_mp3_frame_t *p_frame, uint8_t *p_wire, size_t capacity) {
    if (NULL == p_frame || NULL == p_wire || PROTO_MP3_MAX_PAYLOAD < p_frame->size ||
        (0U != p_frame->size && NULL == p_frame->p_payload) ||
        capacity < PROTO_MP3_FRAME_OVERHEAD + p_frame->size) {
        return 0U;
    }
    memcpy(p_wire, g_proto_mp3_prefix, PROTO_MP3_PREFIX_SIZE);
    p_wire[3U] = p_frame->id;
    p_wire[4U] = p_frame->command;
    p_wire[5U] = p_frame->size;
    if (0U != p_frame->size) {
        memcpy(&p_wire[PROTO_MP3_HEADER_SIZE], p_frame->p_payload, p_frame->size);
    }
    const size_t   tail = PROTO_MP3_HEADER_SIZE + p_frame->size;
    const uint16_t crc  = proto_modbus_crc16(&p_wire[3U], tail - 3U);
    p_wire[tail]        = (uint8_t)crc;
    p_wire[tail + 1U]   = (uint8_t)(crc >> 8U);
    return tail + 2U;
}

/* end of file ----------------------------------------------------------------------------------*/
