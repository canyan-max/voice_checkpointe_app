/**
 **************************************************************************************************
 *@file               :   eeprom_self_test_service.c
 *@brief              :   Verify split EEPROM transfers and restore the original bytes.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "eeprom_self_test_service.h"
#include "bsp_eeprom.h"
/* define   -------------------------------------------------------------------------------------*/
#define EEPROM_TEST_ADDRESS (0x7EE0U) /* Reserved window at the end of EEPROM. */
#define EEPROM_TEST_WINDOW_SIZE (288U)
#define EEPROM_TEST_WRITE_OFFSET (3U)
#define EEPROM_TEST_WRITE_SIZE (280U)
#define EEPROM_TEST_TRANSFER_MS (50U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private  functions  --------------------------------------------------------------------------*/
static platform_err_t eeprom_test_check(const uint8_t *p_expected) {
    uint8_t              actual[EEPROM_TEST_WINDOW_SIZE] = {0};
    const platform_err_t ret = bsp_eeprom_read(EEPROM_TEST_ADDRESS, actual, sizeof(actual),
                                               EEPROM_TEST_TRANSFER_MS);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    return (0 == memcmp(p_expected, actual, sizeof(actual))) ? PLATFORM_ERR_OK : PLATFORM_ERR_HW;
}

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t eeprom_self_test_service_run(void (*pf_wait_ready)(uint32_t delay_ms),
                                            eeprom_self_test_step_t *p_step,
                                            platform_err_t          *p_restore_ret) {
    if (NULL == pf_wait_ready || NULL == p_step || NULL == p_restore_ret) {
        return PLATFORM_ERR_PARAM;
    }
    *p_step                                          = EEPROM_SELF_TEST_BACKUP;
    *p_restore_ret                                   = PLATFORM_ERR_OK;
    uint8_t        original[EEPROM_TEST_WINDOW_SIZE] = {0};
    platform_err_t ret = bsp_eeprom_read(EEPROM_TEST_ADDRESS, original, sizeof(original),
                                         EEPROM_TEST_TRANSFER_MS);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }

    uint8_t expected[EEPROM_TEST_WINDOW_SIZE] = {0};
    memcpy(expected, original, sizeof(expected));
    for (uint16_t index = 0U; index < EEPROM_TEST_WRITE_SIZE; index++) {
        expected[EEPROM_TEST_WRITE_OFFSET + index] ^= (uint8_t)(1U + (index % 255U));
    }

    const uint16_t write_address = EEPROM_TEST_ADDRESS + EEPROM_TEST_WRITE_OFFSET;
    *p_step                      = EEPROM_SELF_TEST_WRITE;
    ret = bsp_eeprom_write(write_address, &expected[EEPROM_TEST_WRITE_OFFSET],
                           EEPROM_TEST_WRITE_SIZE, EEPROM_TEST_TRANSFER_MS, pf_wait_ready);
    if (PLATFORM_ERR_OK == ret) {
        *p_step = EEPROM_SELF_TEST_READBACK;
        ret     = eeprom_test_check(expected);
    }

    *p_restore_ret = bsp_eeprom_write(write_address, &original[EEPROM_TEST_WRITE_OFFSET],
                                      EEPROM_TEST_WRITE_SIZE, EEPROM_TEST_TRANSFER_MS,
                                      pf_wait_ready);
    if (PLATFORM_ERR_OK == *p_restore_ret) {
        *p_restore_ret = eeprom_test_check(original);
    }
    if (PLATFORM_ERR_OK == ret && PLATFORM_ERR_OK == *p_restore_ret) {
        *p_step = EEPROM_SELF_TEST_DONE;
    }
    return ret;
}

/* end of file ----------------------------------------------------------------------------------*/
