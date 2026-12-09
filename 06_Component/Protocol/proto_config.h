/**
 **************************************************************************************************
 *@file               :   proto_config.h
 *@brief              :   Declare the standalone CFG maintenance protocol.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef PROTO_CONFIG_H
#define PROTO_CONFIG_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus

/* define ---------------------------------------------------------------------------------------*/
#define PROTO_CONFIG_PAYLOAD_BYTES (16U)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum PROTO_CONFIG_RESULT_T {
    PROTO_CONFIG_MORE = 0U,
    PROTO_CONFIG_NO_MATCH,
    PROTO_CONFIG_FRAME,
    PROTO_CONFIG_INVALID,
} proto_config_result_t;

typedef enum PROTO_CONFIG_REPLY_T {
    PROTO_CONFIG_REPLY_ERROR = 0U,
    PROTO_CONFIG_REPLY_ACCEPTED,
    PROTO_CONFIG_REPLY_BUSY,
} proto_config_reply_t;

typedef struct PROTO_CONFIG_PARSER_T {
    uint8_t *p_data; /* Caller storage for the payload plus CR. */
    uint8_t  prefix_size;
    uint8_t  data_size;
} proto_config_parser_t;

typedef struct PROTO_CONFIG_BYTES_T {
    const uint8_t *p_data;
    uint16_t       size;
} proto_config_bytes_t;

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* Supply at least PROTO_CONFIG_PAYLOAD_BYTES + 1 bytes for the parser's lifetime. */
uint8_t proto_config_init(proto_config_parser_t *p_parser, uint8_t *p_storage, uint16_t capacity);
/* Reset after an RX gap/error without changing the storage. */
void     proto_config_reset(proto_config_parser_t *p_parser);
uint16_t proto_config_partial_size(const proto_config_parser_t *p_parser);

/* Only probe at frame boundaries. FRAME yields borrowed payload (until the next feed).
 * NO_MATCH yields prefix bytes to replay before the current byte to a different parser.
 * INVALID means a CFG: line was consumed but failed its length or CRLF check. */
proto_config_result_t
proto_config_feed(proto_config_parser_t *p_parser, uint8_t byte, proto_config_bytes_t *p_bytes);

/* Return a static reply including CRLF, without the C terminator. */
proto_config_bytes_t proto_config_reply_bytes(proto_config_reply_t reply);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* PROTO_CONFIG_H */
/* end of file ----------------------------------------------------------------------------------*/
