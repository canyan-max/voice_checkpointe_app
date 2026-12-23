/**
 **************************************************************************************************
 *@file               :   proto_mp3.h
 *@brief              :   Encode and decode the MP3 control wire format.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef PROTO_MP3_H
#define PROTO_MP3_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/
#define PROTO_MP3_PREFIX_SIZE (3U)
#define PROTO_MP3_HEADER_SIZE (6U)
#define PROTO_MP3_FRAME_OVERHEAD (PROTO_MP3_HEADER_SIZE + 2U)
#define PROTO_MP3_MAX_PAYLOAD (40U)
#define PROTO_MP3_FRAME_MAX (PROTO_MP3_FRAME_OVERHEAD + PROTO_MP3_MAX_PAYLOAD)
#define PROTO_MP3_RESPONSE_BIT (0x80U)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum PROTO_MP3_COMMAND_T {
    PROTO_MP3_LIST = 1U,
    PROTO_MP3_STATUS,
    PROTO_MP3_PLAY,
    PROTO_MP3_STOP,
    PROTO_MP3_DELETE,
    PROTO_MP3_DELETE_ALL,
} proto_mp3_command_t;

typedef enum PROTO_MP3_MODE_T {
    PROTO_MP3_MODE_NONE = 0U,
    PROTO_MP3_MODE_SINGLE,
    PROTO_MP3_MODE_LOOP,
    PROTO_MP3_MODE_SEQUENCE,
} proto_mp3_mode_t;

typedef enum PROTO_MP3_STATE_T {
    PROTO_MP3_IDLE = 0U,
    PROTO_MP3_PREPARING,
    PROTO_MP3_PLAYING,
    PROTO_MP3_STOPPING,
    PROTO_MP3_UNAVAILABLE,
} proto_mp3_state_t;

typedef enum PROTO_MP3_RESULT_T {
    PROTO_MP3_OK = 0U,
    PROTO_MP3_INVALID,
    PROTO_MP3_BUSY,
    PROTO_MP3_NOT_FOUND,
    PROTO_MP3_FAILED,
} proto_mp3_result_t;

typedef struct PROTO_MP3_FRAME_T {
    const uint8_t *p_payload;
    uint8_t        id;
    uint8_t        command;
    uint8_t        size;
} proto_mp3_frame_t;

/* variables ------------------------------------------------------------------------------------*/
extern const uint8_t g_proto_mp3_prefix[PROTO_MP3_PREFIX_SIZE];

/* function  ------------------------------------------------------------------------------------*/
/* Returns zero if the header is incomplete or invalid. */
size_t proto_mp3_frame_size(const uint8_t *p_wire, size_t size);
/* Payload is borrowed from p_wire. */
uint8_t proto_mp3_decode(const uint8_t *p_wire, size_t size, proto_mp3_frame_t *p_frame);
size_t  proto_mp3_encode(const proto_mp3_frame_t *p_frame, uint8_t *p_wire, size_t capacity);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* PROTO_MP3_H */
/* end of file ----------------------------------------------------------------------------------*/
