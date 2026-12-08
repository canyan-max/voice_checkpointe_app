/**
 **************************************************************************************************
 *@file               :   bsp_alarm_output.h
 *@brief              :   Drive the active-low alarm output.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BSP_ALARM_OUTPUT_H
#define BSP_ALARM_OUTPUT_H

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
platform_err_t bsp_alarm_output_set_active(bool active);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BSP_ALARM_OUTPUT_H */
/* end of file ----------------------------------------------------------------------------------*/
