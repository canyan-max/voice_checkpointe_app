/**
 **************************************************************************************************
 *@file               :   checkpoint_runtime.h
 *@brief              :   Bind checkpoint settings and playback to the existing tasks.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef CHECKPOINT_RUNTIME_H
#define CHECKPOINT_RUNTIME_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "comm_app.h"
#include "qspi_access_port.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Load settings before starting filesystem consumers. Returns 1 if storage is mounted.
 * A supplied access interface must outlive the COMM task. */
uint8_t checkpoint_runtime_init(const qspi_access_t *p_access);

/* Apply loaded settings (or defaults) before starting the player and COMM. */
void checkpoint_runtime_apply_startup_settings(void);

/* Bind actions and start the existing COMM task; no separate runtime task. */
platform_err_t checkpoint_runtime_comm_start(const comm_app_io_t *p_io);

/* Bind the ISR counter before starting COMM and board polling. */
platform_err_t checkpoint_runtime_pir_init(uint32_t (*pf_edge_count)(void));
/* Called only by the board poll task. */
void checkpoint_runtime_pir_poll(uint32_t now_ms);

/* Called by the media worker with the shared QSPI mutex held. */
uint8_t checkpoint_runtime_import(const uint8_t *p_data, uint32_t size);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* CHECKPOINT_RUNTIME_H */
/* end of file ----------------------------------------------------------------------------------*/
