/**
 **************************************************************************************************
 *@file               :   key_input_service.h
 *@brief              :   Detect board key events from periodic samples.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef KEY_INPUT_SERVICE_H
#define KEY_INPUT_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "button.h"
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef enum KEY_INPUT_ID_T {
    KEY_INPUT_SW3 = 0U,
    KEY_INPUT_SW4,
    KEY_INPUT_NUM,
} key_input_id_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* One caller owns initialization and polling. Pass the current time in milliseconds. */
platform_err_t key_input_service_init(key_input_id_t id, uint32_t now_ms);
/* A key that did not initialize produces no events. A failed sample does not update the detector.
 */
platform_err_t key_input_service_poll(key_input_id_t id, uint32_t now_ms, button_event_t *p_event);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* KEY_INPUT_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
