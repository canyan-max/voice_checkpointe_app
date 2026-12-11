/**
 **************************************************************************************************
 *@file               :   proto_modbus.h
 *@brief              :   Modbus RTU holding-register request and reply codec.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef PROTO_MODBUS_H
#define PROTO_MODBUS_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/
#define PROTO_MODBUS_READ_HOLDING       (0x03U)
#define PROTO_MODBUS_READ_REQUEST_SIZE  (8U)
#define PROTO_MODBUS_EXCEPTION_SIZE     (5U)
#define PROTO_MODBUS_READ_MAX_REGISTERS (125U)
#define PROTO_MODBUS_READ_MAX_REPLY     (255U)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum PROTO_MODBUS_READ_RESULT_T {
    PROTO_MODBUS_READ_OK          = 0U,
    PROTO_MODBUS_READ_BAD_ADDRESS = 0x02U,
    PROTO_MODBUS_READ_UNAVAILABLE = 0x04U,
} proto_modbus_read_result_t;

typedef struct PROTO_MODBUS_REQUEST_T {
    uint16_t first_register;
    uint16_t count;
    uint8_t  unit;
} proto_modbus_request_t;

typedef enum PROTO_MODBUS_RESPONSE_T {
    PROTO_MODBUS_RESPONSE_INVALID = 0U,
    PROTO_MODBUS_RESPONSE_OK,
    PROTO_MODBUS_RESPONSE_EXCEPTION,
    PROTO_MODBUS_RESPONSE_BAD_LENGTH,
    PROTO_MODBUS_RESPONSE_BAD_HEADER,
    PROTO_MODBUS_RESPONSE_BAD_CRC,
} proto_modbus_response_t;

/* Called once per request. Supply all count values from the same sample if they must agree. */
typedef proto_modbus_read_result_t (*proto_modbus_read_fn_t)(
    void *p_context, uint8_t unit, uint16_t first_register, uint16_t count, uint16_t *p_values);

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* CRC-16/MODBUS, returned as a value; wire order is low byte first. */
uint16_t proto_modbus_crc16(const uint8_t *p_data, size_t size);

/* Decodes a complete, CRC-checked 0x03 request. Quantity errors are handled in the reply. */
uint8_t
proto_modbus_read_decode(const uint8_t *p_data, size_t size, proto_modbus_request_t *p_request);

/* Encode a unicast 0x03 request. Returns the wire length, or zero on invalid input. */
size_t
proto_modbus_read_encode(const proto_modbus_request_t *p_request, uint8_t *p_data, size_t capacity);

/* Decode a complete reply for one outstanding request. Values remain unchanged on failure.
 * p_values may share the same starting address as p_data when backed by aligned uint16_t storage.
 * A valid exception writes its code to p_exception when provided. */
proto_modbus_response_t proto_modbus_read_response(const proto_modbus_request_t *p_request,
                                                   const uint8_t                *p_data,
                                                   size_t                        size,
                                                   uint16_t                     *p_values,
                                                   size_t                        value_capacity,
                                                   uint8_t                      *p_exception);

/* Use the supplied aligned storage for both callback values and encoded wire bytes.
 * Returns wire size in bytes, or zero when the arguments or storage are invalid. */
size_t proto_modbus_read_reply(const proto_modbus_request_t *p_request,
                               proto_modbus_read_fn_t        pf_read,
                               void                         *p_context,
                               uint16_t                     *p_storage,
                               size_t                        storage_words);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* PROTO_MODBUS_H */
/* end of file ----------------------------------------------------------------------------------*/
