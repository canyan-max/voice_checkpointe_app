/**
 **************************************************************************************************
 *@file               :   plat_adc.h
 *@brief              :   Expose nonblocking single-channel ADC conversion.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef PLAT_ADC_H
#define PLAT_ADC_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"
#include "plat_resource.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function   ------------------------------------------------------------------------------------*/
/* Single startup/task owner, after generated ADC initialization. */
platform_err_t plat_adc_single_init(void);

/* Start a single conversion and return without waiting. */
platform_err_t plat_adc_single_start(plat_adc_id_t id);

/* Read once after a scheduling interval. An unfinished conversion is
 * aborted and returns PLATFORM_ERR_TIMEOUT; output changes only on success. */
platform_err_t plat_adc_single_finish(uint16_t *p_raw);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* PLAT_ADC_H */
/* end of file ----------------------------------------------------------------------------------*/
