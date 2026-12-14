/**
 **************************************************************************************************
 *@file               :   audio_volume_app.h
 *@brief              :   Coordinate volume requests from keys and communications.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef AUDIO_VOLUME_APP_H
#define AUDIO_VOLUME_APP_H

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

/* function  ------------------------------------------------------------------------------------*/
/* Call once during startup, before communications and key polling start. */
void audio_volume_app_prepare(uint8_t level);
/* Set and get the shared volume without waiting for the volume mutex. */
platform_err_t audio_volume_app_set(uint8_t level);
platform_err_t audio_volume_app_get(uint8_t *p_level);
/* Queue a key step (-1 or +1) without waiting. A full queue rejects the step. */
platform_err_t audio_volume_app_request_step(int8_t step);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* AUDIO_VOLUME_APP_H */
/* end of file ----------------------------------------------------------------------------------*/
