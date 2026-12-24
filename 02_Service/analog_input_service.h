/**
 **************************************************************************************************
 *@file               :   analog_input_service.h
 *@brief              :   Expose the latest input voltage and raw audio samples.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef ANALOG_INPUT_SERVICE_H
#define ANALOG_INPUT_SERVICE_H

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
typedef struct ANALOG_INPUT_SAMPLE_T {
    uint32_t input_mv;
    uint32_t input_sample_ms;
    uint32_t audio_sample_ms;
    uint16_t input_raw;
    uint16_t audio_raw;
    uint16_t audio_mv; /* Voltage at the ADC pin. */
    bool     input_valid;
    bool     audio_valid;
} analog_input_sample_t;

/* variables ------------------------------------------------------------------------------------*/

/* function   ------------------------------------------------------------------------------------*/
/* Call init, poll and the snapshot getter from the board poll task. */
platform_err_t analog_input_service_init(void);
/* Run once per board poll; start the next conversion without waiting. */
platform_err_t analog_input_service_poll(uint32_t now_ms);
platform_err_t analog_input_service_get_latest(analog_input_sample_t *p_sample);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* ANALOG_INPUT_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
