/**
 **************************************************************************************************
 *@file               :   at32f435_adc.c
 *@brief              :   Run nonblocking single conversions on the initialized ADC1.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include <stddef.h>
#include "at32f435_437_adc.h"
#include "plat_adc.h"
#include "board_at32f435_binding.h"
#include "board_resources.h"

/* define   -------------------------------------------------------------------------------------*/
#define ADC_SINGLE_RESULT_FLAGS (ADC_OCCE_FLAG | ADC_OCCO_FLAG)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static const adc_channel_select_type s_channels[] = {
    [BOARD_ADC_AUDIO_SENSE]   = BOARD_ADC_AUDIO_SENSE_CHANNEL,
    [BOARD_ADC_INPUT_VOLTAGE] = BOARD_ADC_INPUT_VOLTAGE_CHANNEL,
};
static bool s_initialized;
static bool s_conversion_pending;

/* private functions    --------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t plat_adc_single_init(void) {
    if (RESET == adc_flag_get(BOARD_ADC_UNIT, ADC_RDY_FLAG)) {
        return PLATFORM_ERR_HW;
    }
    if (s_conversion_pending || (SET == adc_conversion_stop_status_get(BOARD_ADC_UNIT))) {
        return PLATFORM_ERR_BUSY;
    }

    /* Override the generated scan at runtime; reuse its clock, pins and calibration. */
    adc_base_config_type single = {0};
    adc_base_default_para_init(&single);
    single.sequence_mode           = FALSE;
    single.repeat_mode             = FALSE;
    single.data_align              = ADC_RIGHT_ALIGNMENT;
    single.ordinary_channel_length = 1U;
    adc_base_config(BOARD_ADC_UNIT, &single);
    s_initialized = true;
    return PLATFORM_ERR_OK;
}

platform_err_t plat_adc_single_start(plat_adc_id_t id) {
    if ((id >= BOARD_ADC_RESOURCE_NUM) || (id >= sizeof(s_channels) / sizeof(s_channels[0U]))) {
        return PLATFORM_ERR_PARAM;
    }
    if (!s_initialized) {
        return PLATFORM_ERR_HW;
    }
    if (s_conversion_pending || (SET == adc_conversion_stop_status_get(BOARD_ADC_UNIT))) {
        return PLATFORM_ERR_BUSY;
    }

    adc_flag_clear(BOARD_ADC_UNIT, ADC_SINGLE_RESULT_FLAGS);
    adc_ordinary_channel_set(BOARD_ADC_UNIT, s_channels[id], 1U, ADC_SAMPLETIME_47_5);
    adc_ordinary_software_trigger_enable(BOARD_ADC_UNIT, TRUE);
    s_conversion_pending = true;
    return PLATFORM_ERR_OK;
}

platform_err_t plat_adc_single_finish(uint16_t *p_raw) {
    if (NULL == p_raw) {
        return PLATFORM_ERR_PARAM;
    }
    if (!s_conversion_pending) {
        return PLATFORM_ERR_HW;
    }
    s_conversion_pending = false;

    if (SET == adc_flag_get(BOARD_ADC_UNIT, ADC_OCCO_FLAG)) {
        adc_conversion_stop(BOARD_ADC_UNIT);
        return PLATFORM_ERR_HW;
    }
    if (RESET == adc_flag_get(BOARD_ADC_UNIT, ADC_OCCE_FLAG)) {
        adc_conversion_stop(BOARD_ADC_UNIT);
        return PLATFORM_ERR_TIMEOUT;
    }

    *p_raw = adc_ordinary_conversion_data_get(BOARD_ADC_UNIT);
    return PLATFORM_ERR_OK;
}

/* end of file ----------------------------------------------------------------------------------*/
