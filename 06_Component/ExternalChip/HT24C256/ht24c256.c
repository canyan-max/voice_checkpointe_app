/**
 **************************************************************************************************
 *@file               :   ht24c256.c
 *@brief              :   Encode HT24C256 memory addresses and bound individual transfers.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "ht24c256.h"
/* define   -------------------------------------------------------------------------------------*/
#define HT24C256_ADDRESS_BYTES (2U)
#define HT24C256_WRITE_GUARD_MS (10U) /* Conservative write-cycle settling time. */

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private  functions  --------------------------------------------------------------------------*/
static uint8_t ht24c256_range_valid(uint16_t address, uint16_t size) {
    return (0U != size) && (address < HT24C256_CAPACITY_BYTES) &&
           (size <= (HT24C256_CAPACITY_BYTES - address));
}

static void ht24c256_encode_address(uint16_t address, uint8_t *p_data) {
    p_data[0U] = (uint8_t)(address >> 8U);
    p_data[1U] = (uint8_t)address;
}

/* exported functions ---------------------------------------------------------------------------*/
ht24c256_ret_t ht24c256_read(const ht24c256_io_t *p_io,
                             uint16_t             address,
                             uint8_t             *p_data,
                             uint16_t             size,
                             uint32_t             timeout_ms) {
    if (NULL == p_io || NULL == p_io->pf_write_read || NULL == p_data ||
        0U == ht24c256_range_valid(address, size) || 0U == timeout_ms) {
        return HT24C256_RET_PARAM;
    }

    uint16_t offset = 0U;
    while (offset < size) {
        const uint16_t remaining = size - offset;
        const uint16_t chunk     = (remaining > HT24C256_READ_MAX_BYTES) ? HT24C256_READ_MAX_BYTES
                                                                         : remaining;
        uint8_t        prefix[HT24C256_ADDRESS_BYTES] = {0};
        ht24c256_encode_address(address + offset, prefix);
        const ht24c256_ret_t ret = p_io->pf_write_read(p_io->p_context, prefix, sizeof(prefix),
                                                       &p_data[offset], chunk, timeout_ms);
        if (HT24C256_RET_OK != ret) {
            return ret;
        }
        offset += chunk;
    }
    return HT24C256_RET_OK;
}

ht24c256_ret_t ht24c256_write(const ht24c256_io_t *p_io,
                              uint16_t             address,
                              const uint8_t       *p_data,
                              uint16_t             size,
                              uint32_t             timeout_ms,
                              void (*pf_wait_ready)(uint32_t delay_ms)) {
    if (NULL == p_io || NULL == p_io->pf_write || NULL == p_data || NULL == pf_wait_ready ||
        0U == ht24c256_range_valid(address, size) || 0U == timeout_ms) {
        return HT24C256_RET_PARAM;
    }

    uint8_t  frame[HT24C256_ADDRESS_BYTES + HT24C256_WRITE_WINDOW_BYTES] = {0};
    uint16_t offset                                                      = 0U;
    while (offset < size) {
        const uint16_t current   = address + offset;
        const uint16_t window    = HT24C256_WRITE_WINDOW_BYTES -
                                   (current % HT24C256_WRITE_WINDOW_BYTES);
        const uint16_t remaining = size - offset;
        const uint16_t chunk     = (remaining > window) ? window : remaining;
        ht24c256_encode_address(current, frame);
        memcpy(&frame[HT24C256_ADDRESS_BYTES], &p_data[offset], chunk);
        const ht24c256_ret_t ret = p_io->pf_write(p_io->p_context, frame,
                                                  HT24C256_ADDRESS_BYTES + chunk, timeout_ms);
        /* A failed transaction may still have written bytes before STOP. */
        pf_wait_ready(HT24C256_WRITE_GUARD_MS);
        if (HT24C256_RET_OK != ret) {
            return ret;
        }
        offset += chunk;
    }
    return HT24C256_RET_OK;
}

/* end of file ----------------------------------------------------------------------------------*/
