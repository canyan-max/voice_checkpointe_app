/**
 **************************************************************************************************
 *@file               :   alarm_output_service.h
 *@brief              :   Pulse the alarm output once per accepted input edge.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef ALARM_OUTPUT_SERVICE_H
#define ALARM_OUTPUT_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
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
/* Initialize then poll from the same board task. Pass a millisecond clock. */
platform_err_t alarm_output_service_init(void);
platform_err_t alarm_output_service_poll(uint32_t now_ms);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* ALARM_OUTPUT_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
