/**
 **************************************************************************************************
 *@file               :   checkpoint_config_storage.h
 *@brief              :   Persist checkpoint settings in EEPROM and read legacy QSPI settings.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef CHECKPOINT_CONFIG_STORAGE_H
#define CHECKPOINT_CONFIG_STORAGE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "checkpoint_config.h"
#include "eeprom_slot_service.h"
#include "storage_filesystem_service.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* V2 header and CRC (17 bytes), two lengths per item, plus text. */
#define CHECKPOINT_CONFIG_FILE_MAX_BYTES \
    (17U + CHECKPOINT_CONFIG_ITEM_COUNT * (4U + CHECKPOINT_CONFIG_VOICE_TEXT_MAX_BYTES + \
                                           CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES))

/* typedef --------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Caller serializes access. EEPROM load only applies a committed active record. */
eeprom_slot_ret_t checkpoint_config_storage_load(const eeprom_slot_store_t *p_store,
                                                 checkpoint_config_t *p_config,
                                                 eeprom_slot_record_t *p_record);

/* Startup only, before other filesystem users. Leaves p_config unchanged on failure. */
storage_filesystem_service_ret_t
checkpoint_config_storage_load_legacy(checkpoint_config_t *p_config);

/* On OK, p_saved is 1 if written; 0 if an imported configuration is awaiting reboot. */
eeprom_slot_ret_t checkpoint_config_storage_save(const eeprom_slot_store_t *p_store,
                                                 const checkpoint_config_t *p_config,
                                                 uint8_t *p_saved);

/* A valid active config retains its ID; a blank EEPROM adopts the external ID. */
eeprom_slot_ret_t checkpoint_config_storage_import(const eeprom_slot_store_t *p_store,
                                                   const uint8_t *p_data,
                                                   uint32_t size);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* CHECKPOINT_CONFIG_STORAGE_H */
/* end of file ----------------------------------------------------------------------------------*/
