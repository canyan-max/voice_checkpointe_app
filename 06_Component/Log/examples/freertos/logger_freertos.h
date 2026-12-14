/**
 **************************************************************************************************
 *@file               :   logger_freertos.h
 *@brief              :   Start the bounded FreeRTOS log sender.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef LOGGER_FREERTOS_H
#define LOGGER_FREERTOS_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "logger.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
#if LOGGER_USE_OS
/* Call once from startup before starting tasks that produce logs. */
bool logger_freertos_start(logger_send_fn pf_send, void *p_context);
#endif

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* LOGGER_FREERTOS_H */
/* end of file ----------------------------------------------------------------------------------*/
