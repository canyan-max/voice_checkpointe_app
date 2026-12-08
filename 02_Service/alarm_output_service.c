/**
 **************************************************************************************************
 *@file               :   alarm_output_service.c
 *@brief              :   Pulse the alarm output once per accepted input edge.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stdbool.h>
#include "alarm_output_service.h"
#include "bsp_alarm_output.h"
#include "bsp_edge_input.h"

/* define   -------------------------------------------------------------------------------------*/
#define ALARM_OUTPUT_PULSE_MS (1000U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static uint32_t s_edge_count;
static uint32_t s_pulse_started_ms;
static bool     s_pulse_active;

/* private functions -----------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t alarm_output_service_init(void) {
    const platform_err_t ret = bsp_alarm_output_set_active(false);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }

    s_pulse_active = false;
    s_edge_count   = bsp_edge_input_alarm_count();
    return bsp_edge_input_alarm_init();
}

platform_err_t alarm_output_service_poll(uint32_t now_ms) {
    const uint32_t edge_count   = bsp_edge_input_alarm_count();
    const bool     edge_pending = (s_edge_count != edge_count);
    s_edge_count                = edge_count;

    if (s_pulse_active) {
        /* Absorb edges during the pulse without extending or queuing it. */
        if ((now_ms - s_pulse_started_ms) < ALARM_OUTPUT_PULSE_MS) {
            return PLATFORM_ERR_OK;
        }

        const platform_err_t ret = bsp_alarm_output_set_active(false);
        if (PLATFORM_ERR_OK == ret) {
            s_pulse_active = false;
        }
        /* Keep the active state if restoring idle fails; retry next poll. */
        return ret;
    }

    if (!edge_pending) {
        return PLATFORM_ERR_OK;
    }

    const platform_err_t ret = bsp_alarm_output_set_active(true);
    if (PLATFORM_ERR_OK == ret) {
        s_pulse_started_ms = now_ms;
        s_pulse_active     = true;
    }
    return ret;
}
/* end of file ----------------------------------------------------------------------------------*/
