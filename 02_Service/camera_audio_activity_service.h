/**
 **************************************************************************************************
 *@file               :   camera_audio_activity_service.h
 *@brief              :   Report activity changes on the camera audio input.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef CAMERA_AUDIO_ACTIVITY_SERVICE_H
#define CAMERA_AUDIO_ACTIVITY_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "analog_input_service.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef enum CAMERA_AUDIO_ACTIVITY_EVENT_T {
    CAMERA_AUDIO_ACTIVITY_EVENT_NONE = 0U,
    CAMERA_AUDIO_ACTIVITY_EVENT_ACTIVE,
    CAMERA_AUDIO_ACTIVITY_EVENT_QUIET,
} camera_audio_activity_event_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Call from the board poll task. A missing, invalid or stale sample does not count as quiet. */
camera_audio_activity_event_t
camera_audio_activity_service_poll(uint32_t now_ms, const analog_input_sample_t *p_sample);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* CAMERA_AUDIO_ACTIVITY_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
