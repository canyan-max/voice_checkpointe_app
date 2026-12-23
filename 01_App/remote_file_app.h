/**
 **************************************************************************************************
 *@file               :   remote_file_app.h
 *@brief              :   Media worker entry points for the remote file transport.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef REMOTE_FILE_APP_H
#define REMOTE_FILE_APP_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"
#include "proto_file_transfer.h"
#include "qspi_access_port.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus

/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef void (*remote_file_tx_done_t)(platform_err_t result);
typedef platform_err_t (*remote_file_send_t)(const uint8_t        *p_data,
                                             uint16_t              size,
                                             remote_file_tx_done_t pf_done);
typedef platform_err_t (*remote_file_wifi_send_t)(uint32_t              connection,
                                                  const uint8_t        *p_data,
                                                  uint16_t              size,
                                                  remote_file_tx_done_t pf_done);

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* Init once; poll only in the media task that owns firmware_upgrade_app. */
uint8_t remote_file_app_init(remote_file_send_t      pf_modem_send,
                             remote_file_wifi_send_t pf_wifi_send,
                             const qspi_access_t    *p_mp3_lock);
void    remote_file_app_poll(uint8_t local_busy, uint8_t storage_ready);
/* Called in the link owner's task. The bounded handoff copies frame data. */
void    remote_file_app_receive(const proto_file_frame_t *p_frame);
void    remote_file_app_wifi_receive(uint32_t connection, const proto_file_frame_t *p_frame);
uint8_t remote_file_app_is_active(void);
uint8_t remote_file_app_modem_is_active(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* REMOTE_FILE_APP_H */

/* end of file ----------------------------------------------------------------------------------*/
