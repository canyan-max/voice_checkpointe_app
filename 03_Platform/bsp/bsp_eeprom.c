/**
 **************************************************************************************************
 *@file               :   bsp_eeprom.c
 *@brief              :   Bind the board EEPROM to the shared I2C bus.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "bsp_eeprom.h"
#include "board_eeprom_layout.h"
#include "board_resources.h"
#include "ht24c256.h"
#include "plat_i2c.h"
/* define   -------------------------------------------------------------------------------------*/
#define BSP_EEPROM_ADDRESS_7BIT (0x50U) /* Board U8: A0/A1/A2 grounded. */

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
_Static_assert(BOARD_EEPROM_CAPACITY_BYTES == HT24C256_CAPACITY_BYTES,
               "Board EEPROM capacity must match the chip");

/* private  functions  --------------------------------------------------------------------------*/
static ht24c256_ret_t bsp_eeprom_from_platform(platform_err_t ret) {
    switch (ret) {
        case PLATFORM_ERR_OK:
            return HT24C256_RET_OK;
        case PLATFORM_ERR_PARAM:
            return HT24C256_RET_PARAM;
        case PLATFORM_ERR_BUSY:
            return HT24C256_RET_BUSY;
        case PLATFORM_ERR_TIMEOUT:
            return HT24C256_RET_TIMEOUT;
        default:
            return HT24C256_RET_IO;
    }
}

static platform_err_t bsp_eeprom_to_platform(ht24c256_ret_t ret) {
    switch (ret) {
        case HT24C256_RET_OK:
            return PLATFORM_ERR_OK;
        case HT24C256_RET_PARAM:
            return PLATFORM_ERR_PARAM;
        case HT24C256_RET_BUSY:
            return PLATFORM_ERR_BUSY;
        case HT24C256_RET_TIMEOUT:
            return PLATFORM_ERR_TIMEOUT;
        default:
            return PLATFORM_ERR_HW;
    }
}

static ht24c256_ret_t
bsp_eeprom_i2c_write(void *p_context, const uint8_t *p_data, uint16_t size, uint32_t timeout_ms) {
    (void)p_context;
    return bsp_eeprom_from_platform(
        plat_i2c_write(BOARD_I2C_SHARED, BSP_EEPROM_ADDRESS_7BIT, p_data, size, timeout_ms));
}

static ht24c256_ret_t bsp_eeprom_i2c_write_read(void          *p_context,
                                                const uint8_t *p_prefix,
                                                uint16_t       prefix_size,
                                                uint8_t       *p_data,
                                                uint16_t       size,
                                                uint32_t       timeout_ms) {
    (void)p_context;
    return bsp_eeprom_from_platform(plat_i2c_write_read(BOARD_I2C_SHARED, BSP_EEPROM_ADDRESS_7BIT,
                                                        p_prefix, prefix_size, p_data, size,
                                                        timeout_ms));
}

static const ht24c256_io_t s_eeprom_io = {
    .pf_write      = bsp_eeprom_i2c_write,
    .pf_write_read = bsp_eeprom_i2c_write_read,
};

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t
bsp_eeprom_read(uint16_t address, uint8_t *p_data, uint16_t size, uint32_t timeout_ms) {
    return bsp_eeprom_to_platform(ht24c256_read(&s_eeprom_io, address, p_data, size, timeout_ms));
}

platform_err_t bsp_eeprom_write(uint16_t       address,
                                const uint8_t *p_data,
                                uint16_t       size,
                                uint32_t       timeout_ms,
                                void (*pf_wait_ready)(uint32_t delay_ms)) {
    return bsp_eeprom_to_platform(
        ht24c256_write(&s_eeprom_io, address, p_data, size, timeout_ms, pf_wait_ready));
}

/* end of file ----------------------------------------------------------------------------------*/
