/**
 **************************************************************************************************
 *@file               :   bsp_analog_input.c
 *@brief              :   Bind board analog inputs to ADC resources.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "bsp_analog_input.h"
#include "board_resources.h"
#include "plat_adc.h"

/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private functions    --------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t bsp_analog_input_init(void) {
    return plat_adc_single_init();
}

platform_err_t bsp_analog_input_start(bsp_analog_input_t input) {
    switch (input) {
        case BSP_ANALOG_INPUT_VOLTAGE:
            return plat_adc_single_start(BOARD_ADC_INPUT_VOLTAGE);
        case BSP_ANALOG_INPUT_AUDIO:
            return plat_adc_single_start(BOARD_ADC_AUDIO_SENSE);
        default:
            return PLATFORM_ERR_PARAM;
    }
}

platform_err_t bsp_analog_input_finish(uint16_t *p_raw) {
    return plat_adc_single_finish(p_raw);
}

/* end of file ----------------------------------------------------------------------------------*/
