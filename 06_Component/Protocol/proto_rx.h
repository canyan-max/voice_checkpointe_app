/**
 **************************************************************************************************
 *@file               :   proto_rx.h
 *@brief              :   Route a shared receive stream to its protocol parsers.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef PROTO_RX_H
#define PROTO_RX_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "proto_checkpoint.h"
#include "proto_config.h"
#include "proto_modbus.h"
#include "proto_mp3.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus

/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef enum PROTO_RX_RESULT_T {
    PROTO_RX_MORE = 0U,
    PROTO_RX_INVALID,
    PROTO_RX_CHECKPOINT_FRAME,
    PROTO_RX_CHECKPOINT_BAD_CHECKSUM,
    PROTO_RX_CONFIG_FRAME,
    PROTO_RX_CONFIG_INVALID,
    PROTO_RX_MODBUS_READ_FRAME,
    PROTO_RX_MP3_FRAME,
} proto_rx_result_t;

typedef struct PROTO_RX_PARSER_T {
    proto_checkpoint_parser_t checkpoint;
    proto_config_parser_t     config;
    const uint8_t            *p_modbus_units;
    uint8_t                   modbus_unit_count;
    uint8_t                   modbus_size;
    uint8_t                   mp3_size;
    uint8_t                   mp3_total;
    uint8_t                   discarding;
} proto_rx_parser_t;

typedef union PROTO_RX_FRAME_T {
    proto_checkpoint_request_t checkpoint;
    proto_config_bytes_t       config;
    proto_modbus_request_t     modbus;
    proto_mp3_frame_t          mp3;
} proto_rx_frame_t;

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* One caller-owned buffer shared by all parsers. MP3 requires PROTO_MP3_FRAME_MAX bytes. */
uint8_t proto_rx_init(proto_rx_parser_t *p_parser,
                      uint8_t            checkpoint_id,
                      uint8_t           *p_storage,
                      uint16_t           capacity);
/* Optional Modbus unit list, set while idle. The list must outlive the instance. */
void proto_rx_set_modbus_units(proto_rx_parser_t *p_parser, const uint8_t *p_units, uint8_t count);
/* Report a receive error or a confirmed idle gap before feeding the next frame. */
void     proto_rx_reset(proto_rx_parser_t *p_parser);
uint32_t proto_rx_partial_size(const proto_rx_parser_t *p_parser);
uint8_t  proto_rx_checkpoint_id_get(const proto_rx_parser_t *p_parser);
void     proto_rx_checkpoint_id_set(proto_rx_parser_t *p_parser, uint8_t checkpoint_id);

/* Only frame results expose a payload, borrowed until the next feed. A checkpoint checksum error
 * exposes the frame address and command for an error reply, but no validated payload. */
proto_rx_result_t
proto_rx_feed(proto_rx_parser_t *p_parser, uint8_t byte, proto_rx_frame_t *p_frame);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* PROTO_RX_H */
/* end of file ----------------------------------------------------------------------------------*/
