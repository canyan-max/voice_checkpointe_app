/**
 **************************************************************************************************
 *@file               :   proto_file_transfer.h
 *@brief              :   File transfer wire format and receive parser.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef PROTO_FILE_TRANSFER_H
#define PROTO_FILE_TRANSFER_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus

/* define ---------------------------------------------------------------------------------------*/
#define PROTO_FILE_BLOCK_BYTES (512U)
#define PROTO_FILE_MAX_PAYLOAD (4U + PROTO_FILE_BLOCK_BYTES)
#define PROTO_FILE_HEADER (10U)
#define PROTO_FILE_OVERHEAD (12U)
#define PROTO_FILE_MAX_FRAME (PROTO_FILE_MAX_PAYLOAD + PROTO_FILE_OVERHEAD)
#define PROTO_FILE_MAGIC_0 (0xA5U)
#define PROTO_FILE_MAGIC_1 (0x5AU)
#define PROTO_FILE_TYPE_FIRMWARE (0x01U)
#define PROTO_FILE_TYPE_MP3_IMPORT (0x03U)
#define PROTO_FILE_START_FIRMWARE_BYTES (5U)
#define PROTO_FILE_START_MP3_IMPORT_PREFIX (13U)
#define PROTO_FILE_MP3_TITLE_MAX_BYTES (32U)
#define PROTO_FILE_START_MAX_BYTES (PROTO_FILE_START_MP3_IMPORT_PREFIX + PROTO_FILE_MP3_TITLE_MAX_BYTES)
#define PROTO_FILE_WAIT_AUDIO (0x01U)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum PROTO_FILE_COMMAND_T {
    PROTO_FILE_START  = 0x01U,
    PROTO_FILE_READ   = 0x02U,
    PROTO_FILE_DATA   = 0x03U,
    PROTO_FILE_RESULT = 0x04U,
    PROTO_FILE_WAIT   = 0x05U,
} proto_file_command_t;

typedef enum PROTO_FILE_RESULT_T {
    PROTO_FILE_OK = 0U,
    PROTO_FILE_BUSY,
    PROTO_FILE_UNSUPPORTED,
    PROTO_FILE_TIMEOUT,
    PROTO_FILE_INVALID,
    PROTO_FILE_STORAGE_ERROR,
    PROTO_FILE_NO_SPACE = 0x06U,
} proto_file_result_t;

typedef struct PROTO_FILE_RX_T {
    uint8_t  data[PROTO_FILE_MAX_FRAME];
    uint16_t used;
} proto_file_rx_t;

typedef struct PROTO_FILE_FRAME_T {
    const uint8_t *p_payload;
    uint32_t       session;
    uint16_t       size;
    uint8_t        command;
} proto_file_frame_t;

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* Feed controller-to-device frames only. Payload borrows p_rx until the next feed. */
uint8_t proto_file_rx_feed(proto_file_rx_t *p_rx, uint8_t byte, proto_file_frame_t *p_frame);
/* Validate an inbound header or complete frame for callers with shared stream storage. */
uint16_t proto_file_request_size(const uint8_t *p_data, size_t size);
uint8_t  proto_file_request_decode(const uint8_t *p_data, size_t size, proto_file_frame_t *p_frame);
size_t   proto_file_encode(uint8_t        command,
                           uint32_t       session,
                           const uint8_t *p_payload,
                           uint16_t       size,
                           uint8_t       *p_data,
                           size_t         capacity);
/* Callers must provide at least the corresponding number of accessible bytes. */
uint32_t proto_file_get_u32(const uint8_t *p_data);
uint16_t proto_file_get_u16(const uint8_t *p_data);
void     proto_file_put_u32(uint8_t *p_data, uint32_t value);
void     proto_file_put_u16(uint8_t *p_data, uint16_t value);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* PROTO_FILE_TRANSFER_H */

/* end of file ----------------------------------------------------------------------------------*/
