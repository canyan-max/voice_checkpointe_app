/**
 **************************************************************************************************
 *@file               :   checkpoint_persist_app.h
 *@brief              :   Own checkpoint configuration startup, save scheduling and media import.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef CHECKPOINT_PERSIST_APP_H
#define CHECKPOINT_PERSIST_APP_H

/* includes -------------------------------------------------------------------------------------*/
#include "checkpoint_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Startup owns p_config until the COMM task starts. Loads and starts the save worker. */
uint8_t checkpoint_persist_app_start(checkpoint_config_t *p_config,
                                     uint8_t              eeprom_ready,
                                     uint8_t              qspi_mounted);
/* Nonblocking handoff: a busy writer leaves the request with the caller. */
uint8_t checkpoint_persist_app_submit(const checkpoint_config_t *p_config);
/* Media task; waits for confirmed commit before returning success. */
uint8_t checkpoint_persist_app_import(const uint8_t *p_data, uint32_t size);

#ifdef __cplusplus
}
#endif

#endif /* CHECKPOINT_PERSIST_APP_H */
/* end of file ----------------------------------------------------------------------------------*/
