/**
 ******************************************************************************
 *@file               :   at32f435_sys.c
 *@brief              :   Provide the HAL APIs of description.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!  2026
 ******************************************************************************
 */

/* Includes -----------------------------------------------------------------*/
#include <stdint.h> /* stdint lib header file. */
#include "plat_sys.h"
#include "wk_system.h"
/* define   -----------------------------------------------------------------*/

/* typedef ------------------------------------------------------------------*/

/* variables ----------------------------------------------------------------*/

/* private  functions  ------------------------------------------------------*/

/* exported functions -------------------------------------------------------*/
uint32_t plat_tick_get_ms(void)
{
    return (uint32_t)(wk_timebase_get());
}

void plat_delay_ms(uint32_t ms)
{
    if(0U == ms)
        return;

    wk_delay_ms(ms);
}

void plat_system_reset(void) {
    NVIC_SystemReset();
}
/* end of  file -------------------------------------------------------------*/
