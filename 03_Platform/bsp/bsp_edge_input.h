/**
 **************************************************************************************************
 *@file               :   bsp_edge_input.h
 *@brief              :   Expose the board PIR and alarm input edge counters.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BSP_EDGE_INPUT_H
#define BSP_EDGE_INPUT_H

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
/* Initialize either input after the board EXINT configuration is ready. */
platform_err_t bsp_edge_input_pir_init(void);
platform_err_t bsp_edge_input_alarm_init(void);

/* Return the cumulative serviced edge count without clearing it. */
uint32_t bsp_edge_input_pir_count(void);
uint32_t bsp_edge_input_alarm_count(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BSP_EDGE_INPUT_H */
/* end of file ----------------------------------------------------------------------------------*/
