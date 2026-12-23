/**
 **************************************************************************************************
 *@file               :   proto_wifi_link.h
 *@brief              :   Encode and decode the MCU to Wi-Fi bridge frames.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef PROTO_WIFI_LINK_H
#define PROTO_WIFI_LINK_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
/* define ---------------------------------------------------------------------------------------*/
#define PROTO_WIFI_LINK_PAYLOAD_MAX (528U) /* One 512-byte file DATA frame, with its 16-byte overhead. */
#define PROTO_WIFI_LINK_HEADER_BYTES (5U)
#define PROTO_WIFI_LINK_CRC_BYTES (2U)
#define PROTO_WIFI_LINK_FRAME_MAX \
    (PROTO_WIFI_LINK_HEADER_BYTES + PROTO_WIFI_LINK_PAYLOAD_MAX + PROTO_WIFI_LINK_CRC_BYTES)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum PROTO_WIFI_LINK_TYPE_T {
    PROTO_WIFI_LINK_BUSINESS = 0x01U,
    PROTO_WIFI_LINK_LOG      = 0x02U,
    PROTO_WIFI_LINK_CONTROL  = 0x03U,
} proto_wifi_link_type_t;

typedef struct PROTO_WIFI_LINK_RX_T {
    uint8_t bytes[PROTO_WIFI_LINK_FRAME_MAX];
    size_t  used;
} proto_wifi_link_rx_t;

typedef void (*proto_wifi_link_frame_fn_t)(void          *p_context,
                                           uint8_t        type,
                                           const uint8_t *p_data,
                                           size_t         size);
typedef void (*proto_wifi_link_loss_fn_t)(void *p_context);

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
size_t proto_wifi_link_encode(proto_wifi_link_type_t type,
                              const uint8_t         *p_data,
                              size_t                 size,
                              uint8_t               *p_frame,
                              size_t                 capacity);
/* The borrowed payload is valid only during pf_frame. A loss is reported before any later frame. */
void proto_wifi_link_feed(proto_wifi_link_rx_t      *p_rx,
                          const uint8_t             *p_data,
                          size_t                     size,
                          proto_wifi_link_frame_fn_t pf_frame,
                          proto_wifi_link_loss_fn_t  pf_loss,
                          void                      *p_context);
/* Drop a stalled candidate at an idle gap and look for complete frames already behind it. */
void proto_wifi_link_expire(proto_wifi_link_rx_t      *p_rx,
                            proto_wifi_link_frame_fn_t pf_frame,
                            proto_wifi_link_loss_fn_t  pf_loss,
                            void                      *p_context);

#ifdef __cplusplus
}
#endif

#endif /* PROTO_WIFI_LINK_H */
/* end of file ----------------------------------------------------------------------------------*/
