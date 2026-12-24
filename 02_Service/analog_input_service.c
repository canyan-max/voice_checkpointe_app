/**
 **************************************************************************************************
 *@file               :   analog_input_service.c
 *@brief              :   Alternate board analog samples and convert supply voltage to mV.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "analog_input_service.h"
#include "bsp_analog_input.h"

/* define   -------------------------------------------------------------------------------------*/
#define ANALOG_INPUT_ADC_MAX_RAW (4095U)
#define ANALOG_INPUT_ADC_REF_MV (3300U) /* Nominal board VREF+. */
#define ANALOG_INPUT_DIVIDER_GAIN (11U) /* 100 kOhm high side, 10 kOhm low side. */

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static analog_input_sample_t s_latest;
static bsp_analog_input_t    s_input;
static uint32_t              s_conversion_started_ms;
static bool                  s_conversion_pending;

/* private functions    --------------------------------------------------------------------------*/
static void analog_input_invalidate(bsp_analog_input_t input) {
    if (BSP_ANALOG_INPUT_VOLTAGE == input) {
        s_latest.input_valid = false;
    } else {
        s_latest.audio_valid = false;
    }
}

static void analog_input_publish(bsp_analog_input_t input, uint16_t raw, uint32_t now_ms) {
    if (BSP_ANALOG_INPUT_VOLTAGE == input) {
        const uint32_t scaled_mv = raw * ANALOG_INPUT_ADC_REF_MV * ANALOG_INPUT_DIVIDER_GAIN;
        s_latest.input_mv  = (scaled_mv + ANALOG_INPUT_ADC_MAX_RAW / 2U) / ANALOG_INPUT_ADC_MAX_RAW;
        s_latest.input_raw = raw;
        s_latest.input_sample_ms = now_ms;
        s_latest.input_valid     = true;
    } else {
        const uint32_t scaled_mv = (uint32_t)raw * ANALOG_INPUT_ADC_REF_MV;
        s_latest.audio_raw       = raw;
        s_latest.audio_mv        = (uint16_t)((scaled_mv + ANALOG_INPUT_ADC_MAX_RAW / 2U) /
                                              ANALOG_INPUT_ADC_MAX_RAW);
        s_latest.audio_sample_ms = now_ms;
        s_latest.audio_valid     = true;
    }
}

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t analog_input_service_init(void) {
    const platform_err_t ret = bsp_analog_input_init();
    if (PLATFORM_ERR_OK == ret) {
        const analog_input_sample_t empty = {0};
        s_latest                          = empty;
        s_input                           = BSP_ANALOG_INPUT_VOLTAGE;
        s_conversion_pending              = false;
    }
    return ret;
}

platform_err_t analog_input_service_poll(uint32_t now_ms) {
    if (s_conversion_pending) {
        uint16_t                 raw             = 0U;
        const bsp_analog_input_t completed_input = s_input;
        const platform_err_t     ret             = bsp_analog_input_finish(&raw);
        s_conversion_pending                     = false;
        s_input = (BSP_ANALOG_INPUT_VOLTAGE == completed_input) ? BSP_ANALOG_INPUT_AUDIO
                                                                : BSP_ANALOG_INPUT_VOLTAGE;
        if ((PLATFORM_ERR_OK != ret) || (raw > ANALOG_INPUT_ADC_MAX_RAW)) {
            analog_input_invalidate(completed_input);
            return (PLATFORM_ERR_OK != ret) ? ret : PLATFORM_ERR_HW;
        }
        analog_input_publish(completed_input, raw, s_conversion_started_ms);
    }

    const platform_err_t ret = bsp_analog_input_start(s_input);
    if (PLATFORM_ERR_OK == ret) {
        s_conversion_started_ms = now_ms;
        s_conversion_pending    = true;
    } else {
        analog_input_invalidate(s_input);
    }
    return ret;
}

platform_err_t analog_input_service_get_latest(analog_input_sample_t *p_sample) {
    if (NULL == p_sample) {
        return PLATFORM_ERR_PARAM;
    }
    *p_sample = s_latest;
    return PLATFORM_ERR_OK;
}

/* end of file ----------------------------------------------------------------------------------*/
