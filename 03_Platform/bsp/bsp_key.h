/**
 **************************************************************************************************
 *@file               :   bsp_key.h
 *@brief              :   Read the board keys as pressed or released.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BSP_KEY_H
#define BSP_KEY_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef enum BSP_KEY_ID_T {
    BSP_KEY_SW3 = 0U,
    BSP_KEY_SW4,
    BSP_KEY_NUM,
} bsp_key_id_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Writes 1 when pressed and 0 when released, only on success. */
platform_err_t bsp_key_read(bsp_key_id_t id, uint8_t *p_pressed);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BSP_KEY_H */
/* end of file ----------------------------------------------------------------------------------*/
