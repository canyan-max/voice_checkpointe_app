/**
 **************************************************************************************************
 *@file               :   board_eeprom_layout.h
 *@brief              :   Assign the board EEPROM address ranges.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BOARD_EEPROM_LAYOUT_H
#define BOARD_EEPROM_LAYOUT_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/
/* Byte offsets within the EEPROM. Each range is [BASE_ADDRESS, BASE_ADDRESS + SIZE_BYTES). */
#define BOARD_EEPROM_CAPACITY_BYTES            (0x8000U)
#define BOARD_EEPROM_CONFIG_BASE_ADDRESS       (0x0000U)
#define BOARD_EEPROM_CONFIG_SIZE_BYTES         (0x2000U)
#define BOARD_EEPROM_SLOT_BENCH_BASE_ADDRESS   (0x4000U)
#define BOARD_EEPROM_SLOT_BENCH_SIZE_BYTES     (0x2000U)

#if (BOARD_EEPROM_CONFIG_BASE_ADDRESS + BOARD_EEPROM_CONFIG_SIZE_BYTES) >                          \
    BOARD_EEPROM_SLOT_BENCH_BASE_ADDRESS
#error "EEPROM configuration overlaps the A/B bench area"
#endif
#if (BOARD_EEPROM_SLOT_BENCH_BASE_ADDRESS + BOARD_EEPROM_SLOT_BENCH_SIZE_BYTES) >                  \
    BOARD_EEPROM_CAPACITY_BYTES
#error "EEPROM layout exceeds the device capacity"
#endif

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BOARD_EEPROM_LAYOUT_H */
/* end of file ----------------------------------------------------------------------------------*/
