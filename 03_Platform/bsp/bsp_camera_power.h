/**
 **************************************************************************************************
 *@file               :   bsp_camera_power.h
 *@brief              :   Expose the camera power enable output.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BSP_CAMERA_POWER_H
#define BSP_CAMERA_POWER_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
platform_err_t bsp_camera_power_set_enabled(bool enabled);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BSP_CAMERA_POWER_H */
/* end of file ----------------------------------------------------------------------------------*/
