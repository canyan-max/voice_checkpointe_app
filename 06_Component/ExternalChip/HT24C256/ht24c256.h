/**
 **************************************************************************************************
 *@file               :   ht24c256.h
 *@brief              :   HT24C256 random read and conservative write primitives.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef HT24C256_H
#define HT24C256_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/
#define HT24C256_CAPACITY_BYTES (32768U)
#define HT24C256_WRITE_WINDOW_BYTES (8U) /* Conservative aligned window for initial bring-up. */
#define HT24C256_READ_MAX_BYTES (64U) /* Limit shared-bus occupancy per read. */

/* typedef --------------------------------------------------------------------------------------*/
typedef enum HT24C256_RET_T {
    HT24C256_RET_OK = 0U,
    HT24C256_RET_PARAM,
    HT24C256_RET_BUSY,
    HT24C256_RET_TIMEOUT,
    HT24C256_RET_IO,
} ht24c256_ret_t;

typedef struct HT24C256_IO_T {
    ht24c256_ret_t (*pf_write)(void          *p_context,
                               const uint8_t *p_data,
                               uint16_t       size,
                               uint32_t       timeout_ms);
    ht24c256_ret_t (*pf_write_read)(void          *p_context,
                                    const uint8_t *p_prefix,
                                    uint16_t       prefix_size,
                                    uint8_t       *p_data,
                                    uint16_t       size,
                                    uint32_t       timeout_ms);
    void *p_context;
} ht24c256_io_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* timeout_ms applies to each bus transaction. Reads exceeding the bus limit are split. */
ht24c256_ret_t ht24c256_read(const ht24c256_io_t *p_io,
                             uint16_t             address,
                             uint8_t             *p_data,
                             uint16_t             size,
                             uint32_t             timeout_ms);

/* Split writes at aligned boundaries. Call pf_wait_ready after each transaction, including
 * the last and on failure, with the bus released. A failure may leave a partial write. */
ht24c256_ret_t ht24c256_write(const ht24c256_io_t *p_io,
                              uint16_t             address,
                              const uint8_t       *p_data,
                              uint16_t             size,
                              uint32_t             timeout_ms,
                              void (*pf_wait_ready)(uint32_t delay_ms));

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* HT24C256_H */
/* end of file ----------------------------------------------------------------------------------*/
