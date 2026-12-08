/**
 **************************************************************************************************
 *@file               :   checkpoint_config_storage.h
 *@brief              :   Load and save checkpoint configuration through LittleFS.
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

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Caller serializes access and mounts storage before loading or saving. */
/* On load failure the caller's configuration is unchanged. */
storage_filesystem_service_ret_t checkpoint_config_storage_load(checkpoint_config_t *p_config);

/* On OK, p_saved is 1 if written; 0 if an imported configuration is awaiting reboot. */
/* BUSY while the streaming reader is open; retry once it has closed. */
storage_filesystem_service_ret_t checkpoint_config_storage_save(const checkpoint_config_t *p_config,
                                                                uint8_t                   *p_saved);

/* Caller holds the storage lock. Valid saved config retains its ID; absent or
 * malformed config adopts the external ID. Storage I/O errors abort the import. */
storage_filesystem_service_ret_t checkpoint_config_storage_import(const uint8_t *p_data,
                                                                  uint32_t       size);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* CHECKPOINT_CONFIG_STORAGE_H */
/* end of file ----------------------------------------------------------------------------------*/
