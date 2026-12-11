/**
 **************************************************************************************************
 *@file               :   eeprom_slot_service.h
 *@brief              :   Validate and publish two alternating EEPROM configuration records.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef EEPROM_SLOT_SERVICE_H
#define EEPROM_SLOT_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

#define EEPROM_SLOT_REGION_BYTES (4096U)
#define EEPROM_SLOT_DATA_MAX (EEPROM_SLOT_REGION_BYTES - 32U)

/* typedef --------------------------------------------------------------------------------------*/

typedef enum EEPROM_SLOT_RET_T {
    EEPROM_SLOT_OK = 0U,
    EEPROM_SLOT_EMPTY,
    EEPROM_SLOT_CORRUPT,
    EEPROM_SLOT_IO,
    EEPROM_SLOT_PARAM,
} eeprom_slot_ret_t;

typedef struct EEPROM_SLOT_STORE_T {
    uint16_t base;
    void (*pf_wait_ready)(uint32_t delay_ms);
} eeprom_slot_store_t;

typedef struct EEPROM_SLOT_RECORD_T {
    uint32_t sequence;
    uint16_t size;
    uint8_t  slot;
} eeprom_slot_record_t;

typedef struct EEPROM_SLOT_WRITE_T {
    eeprom_slot_store_t  store;
    eeprom_slot_record_t record;
    uint32_t             data_crc;
    uint16_t             written;
    uint8_t              active;
} eeprom_slot_write_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

/* Each store owns two consecutive aligned 4 KiB slots. One caller owns the store
 * throughout load or begin/append/commit. IO errors never count as empty. */
eeprom_slot_ret_t eeprom_slot_load(const eeprom_slot_store_t *p_store,
                                   uint8_t                   *p_data,
                                   uint16_t                   capacity,
                                   eeprom_slot_record_t      *p_record);

/* Prepare the inactive slot. append may be called repeatedly; commit checks what
 * was actually stored before publishing. Drop the handle to abandon a write. */
eeprom_slot_ret_t
eeprom_slot_begin(const eeprom_slot_store_t *p_store, uint16_t size, eeprom_slot_write_t *p_write);
eeprom_slot_ret_t
eeprom_slot_append(eeprom_slot_write_t *p_write, const uint8_t *p_data, uint16_t size);
eeprom_slot_ret_t eeprom_slot_commit(eeprom_slot_write_t *p_write);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* EEPROM_SLOT_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
