/**
 **************************************************************************************************
 *@file               :   camera_power_service.h
 *@brief              :   Control camera power from the measured input voltage.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef CAMERA_POWER_SERVICE_H
#define CAMERA_POWER_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "analog_input_service.h"
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef enum CAMERA_POWER_EVENT_T {
    CAMERA_POWER_EVENT_NONE = 0U,
    CAMERA_POWER_EVENT_ENABLED,
    CAMERA_POWER_EVENT_UNDERVOLTAGE,
    CAMERA_POWER_EVENT_ADC_STALE,
} camera_power_event_t;

typedef struct CAMERA_POWER_CHANGE_T {
    camera_power_event_t event;
    uint32_t             filtered_input_mv;
} camera_power_change_t;

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* Call from the board poll task after GPIO initialization. */
platform_err_t camera_power_service_init(void);
platform_err_t camera_power_service_poll(uint32_t                     now_ms,
                                         const analog_input_sample_t *p_sample,
                                         camera_power_change_t       *p_change);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* CAMERA_POWER_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
