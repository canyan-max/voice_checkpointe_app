/**
 **************************************************************************************************
 *@file               :   bsp_eeprom.h
 *@brief              :   Expose the board EEPROM as bounded byte storage.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BSP_EEPROM_H
#define BSP_EEPROM_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* timeout_ms applies to each bus transaction. Caller serializes access to the EEPROM.
 * When shared by multiple tasks, the platform must already have the bus lock bound. */
platform_err_t
bsp_eeprom_read(uint16_t address, uint8_t *p_data, uint16_t size, uint32_t timeout_ms);

/* pf_wait_ready must honor the requested delay after each write. A failure can
 * leave a partial write. Keep the EEPROM reserved until this call returns. */
platform_err_t bsp_eeprom_write(uint16_t       address,
                                const uint8_t *p_data,
                                uint16_t       size,
                                uint32_t       timeout_ms,
                                void (*pf_wait_ready)(uint32_t delay_ms));

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BSP_EEPROM_H */
/* end of file ----------------------------------------------------------------------------------*/
