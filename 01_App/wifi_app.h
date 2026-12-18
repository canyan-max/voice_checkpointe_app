/**
 **************************************************************************************************
 *@file               :   wifi_app.h
 *@brief              :   Start the task that owns the board's Wi-Fi link.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef WIFI_APP_H
#define WIFI_APP_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"
#include "wifi_link_service.h"

#ifdef __cplusplus
extern "C" {
#endif
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* Starts the task once. UART5 must be reserved for Wi-Fi before calling. */
platform_err_t wifi_app_start(void);
/* Success means accepted by the Wi-Fi task, not saved yet. */
platform_err_t wifi_app_config_set_request(const char *p_ssid, const char *p_password);
platform_err_t wifi_app_factory_reset_request(void);
/* Read the confirmed ESP settings without sending AT commands. */
platform_err_t wifi_app_config_get(wifi_link_apcfg_t *p_config);

#ifdef __cplusplus
}
#endif

#endif /* WIFI_APP_H */

/* end of file ----------------------------------------------------------------------------------*/
