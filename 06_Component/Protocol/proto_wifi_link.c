/**
 **************************************************************************************************
 *@file               :   proto_wifi_link.c
 *@brief              :   Validate Wi-Fi bridge framing and recover after serial data loss.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include <string.h>
#include "proto_wifi_link.h"
#include "proto_modbus.h"
/* define ---------------------------------------------------------------------------------------*/
#define WIFI_SYNC_FIRST    (0x57U)
#define WIFI_SYNC_SECOND   (0x46U)
#define WIFI_TYPE_OFFSET   (2U)
#define WIFI_LENGTH_OFFSET (3U)
#define WIFI_CRC_HEADER    (PROTO_WIFI_LINK_HEADER_BYTES - WIFI_TYPE_OFFSET)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private functions ----------------------------------------------------------------------------*/
static uint16_t wifi_get_le16(const uint8_t *p_data) {
    return (uint16_t)((uint16_t)p_data[0U] | ((uint16_t)p_data[1U] << 8U));
}

static void wifi_set_le16(uint8_t *p_data, uint16_t value) {
    p_data[0U] = (uint8_t)value;
    p_data[1U] = (uint8_t)(value >> 8U);
}

static void wifi_scan(proto_wifi_link_rx_t      *p_rx,
                      proto_wifi_link_frame_fn_t pf_frame,
                      proto_wifi_link_loss_fn_t  pf_loss,
                      void                      *p_context,
                      bool                       expired) {
    size_t consumed = 0U;
    bool   lost     = false;
    while (consumed < p_rx->used) {
        const uint8_t *p_frame   = &p_rx->bytes[consumed];
        const size_t   remaining = p_rx->used - consumed;
        if (WIFI_SYNC_FIRST == p_frame[0U] &&
            (1U == remaining || WIFI_SYNC_SECOND == p_frame[1U])) {
            if (remaining < PROTO_WIFI_LINK_HEADER_BYTES) {
                if (!expired) {
                    break;
                }
            } else {
                const size_t size = wifi_get_le16(&p_frame[WIFI_LENGTH_OFFSET]);
                if (size <= PROTO_WIFI_LINK_PAYLOAD_MAX) {
                    const size_t crc_offset = PROTO_WIFI_LINK_HEADER_BYTES + size;
                    const size_t total      = crc_offset + PROTO_WIFI_LINK_CRC_BYTES;
                    if (remaining < total) {
                        if (!expired) {
                            break;
                        }
                    } else if (wifi_get_le16(&p_frame[crc_offset]) ==
                               proto_modbus_crc16(&p_frame[WIFI_TYPE_OFFSET],
                                                  WIFI_CRC_HEADER + size)) {
                        if (lost) {
                            pf_loss(p_context);
                            lost = false;
                        }
                        pf_frame(p_context, p_frame[WIFI_TYPE_OFFSET],
                                 &p_frame[PROTO_WIFI_LINK_HEADER_BYTES], size);
                        consumed += total;
                        continue;
                    }
                }
            }
        }
        /* A rejected length may have covered another frame. Search from the next byte. */
        ++consumed;
        lost = true;
    }
    if (lost) {
        pf_loss(p_context);
    }
    p_rx->used -= consumed;
    if (0U != consumed && 0U != p_rx->used) {
        memmove(p_rx->bytes, &p_rx->bytes[consumed], p_rx->used);
    }
}

/* exported functions ---------------------------------------------------------------------------*/
size_t proto_wifi_link_encode(proto_wifi_link_type_t type,
                              const uint8_t         *p_data,
                              size_t                 size,
                              uint8_t               *p_frame,
                              size_t                 capacity) {
    if (NULL == p_frame || (0U != size && NULL == p_data) || size > PROTO_WIFI_LINK_PAYLOAD_MAX ||
        capacity < PROTO_WIFI_LINK_HEADER_BYTES + size + PROTO_WIFI_LINK_CRC_BYTES ||
        (PROTO_WIFI_LINK_BUSINESS != type && PROTO_WIFI_LINK_CONTROL != type &&
         PROTO_WIFI_LINK_LOG != type)) {
        return 0U;
    }

    p_frame[0U]               = WIFI_SYNC_FIRST;
    p_frame[1U]               = WIFI_SYNC_SECOND;
    p_frame[WIFI_TYPE_OFFSET] = (uint8_t)type;
    wifi_set_le16(&p_frame[WIFI_LENGTH_OFFSET], (uint16_t)size);
    if (0U != size) {
        memcpy(&p_frame[PROTO_WIFI_LINK_HEADER_BYTES], p_data, size);
    }
    const size_t crc_offset = PROTO_WIFI_LINK_HEADER_BYTES + size;
    wifi_set_le16(&p_frame[crc_offset],
                  proto_modbus_crc16(&p_frame[WIFI_TYPE_OFFSET], WIFI_CRC_HEADER + size));
    return crc_offset + PROTO_WIFI_LINK_CRC_BYTES;
}

void proto_wifi_link_feed(proto_wifi_link_rx_t      *p_rx,
                          const uint8_t             *p_data,
                          size_t                     size,
                          proto_wifi_link_frame_fn_t pf_frame,
                          proto_wifi_link_loss_fn_t  pf_loss,
                          void                      *p_context) {
    if (NULL == p_rx || NULL == p_data || NULL == pf_frame || NULL == pf_loss ||
        p_rx->used >= sizeof(p_rx->bytes)) {
        return;
    }

    while (0U != size) {
        const size_t space = sizeof(p_rx->bytes) - p_rx->used;
        const size_t count = (size < space) ? size : space;
        memcpy(&p_rx->bytes[p_rx->used], p_data, count);
        p_rx->used += count;
        p_data += count;
        size -= count;
        wifi_scan(p_rx, pf_frame, pf_loss, p_context, false);
    }
}

void proto_wifi_link_expire(proto_wifi_link_rx_t      *p_rx,
                            proto_wifi_link_frame_fn_t pf_frame,
                            proto_wifi_link_loss_fn_t  pf_loss,
                            void                      *p_context) {
    if (NULL != p_rx && NULL != pf_frame && NULL != pf_loss && p_rx->used <= sizeof(p_rx->bytes)) {
        wifi_scan(p_rx, pf_frame, pf_loss, p_context, true);
    }
}

/* end of file ----------------------------------------------------------------------------------*/
