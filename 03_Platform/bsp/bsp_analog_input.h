/**
 **************************************************************************************************
 *@file               :   bsp_analog_input.h
 *@brief              :   Expose board voltage and audio analog inputs.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BSP_ANALOG_INPUT_H
#define BSP_ANALOG_INPUT_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef enum BSP_ANALOG_INPUT_T {
    BSP_ANALOG_INPUT_VOLTAGE = 0U,
    BSP_ANALOG_INPUT_AUDIO,
} bsp_analog_input_t;

/* variables ------------------------------------------------------------------------------------*/

/* function   ------------------------------------------------------------------------------------*/
platform_err_t bsp_analog_input_init(void);
platform_err_t bsp_analog_input_start(bsp_analog_input_t input);
platform_err_t bsp_analog_input_finish(uint16_t *p_raw);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BSP_ANALOG_INPUT_H */
/* end of file ----------------------------------------------------------------------------------*/
