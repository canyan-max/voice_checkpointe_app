/**
 **************************************************************************************************
 *@file               :   bsp_wifi_link.h
 *@brief              :   Bind the Wi-Fi link to the board's power and serial resources.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BSP_WIFI_LINK_H
#define BSP_WIFI_LINK_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
/* Called from the UART/DMA interrupt when receive work is pending. */
typedef void (*bsp_wifi_link_rx_fn_t)(void);

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* Sets up RX before enabling power. Call once from the link owner task. */
platform_err_t bsp_wifi_link_start(bsp_wifi_link_rx_fn_t pf_rx_notify);
platform_err_t bsp_wifi_link_read(uint8_t *p_data, uint16_t capacity, uint16_t *p_size);
platform_err_t bsp_wifi_link_send(const uint8_t *p_data, uint16_t size, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* BSP_WIFI_LINK_H */

/* end of file ----------------------------------------------------------------------------------*/
