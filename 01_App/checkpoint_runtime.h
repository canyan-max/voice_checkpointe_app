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

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Load settings before starting consumers. Returns 1 if QSPI is mounted for MP3. */
uint8_t checkpoint_runtime_init(uint8_t eeprom_ready);

/* Apply loaded settings (or defaults) before starting the player and COMM. */
void checkpoint_runtime_apply_startup_settings(void);

/* Bind actions and start the existing COMM task; no separate runtime task. */
platform_err_t checkpoint_runtime_comm_start(const comm_app_io_t *p_io);

/* Per-port parsers borrow the current board address. Call from task context. */
uint8_t checkpoint_runtime_device_id(void);
/* Execute a decoded request synchronously and reply through its original transport. */
void checkpoint_runtime_request(const proto_checkpoint_request_t *p_request,
                                uint8_t                           checksum_ok,
                                comm_checkpoint_send_fn_t        pf_send,
                                void                             *p_send_context);

/* Bind the ISR counter before starting COMM and board polling. */
platform_err_t checkpoint_runtime_pir_init(uint32_t (*pf_edge_count)(void));
/* Called only by the board poll task. */
void checkpoint_runtime_pir_poll(uint32_t now_ms);

/* Copy an existing TTS item into the player queue without waiting. */
platform_err_t checkpoint_runtime_play_rtc_item(uint32_t id);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* CHECKPOINT_RUNTIME_H */
/* end of file ----------------------------------------------------------------------------------*/
