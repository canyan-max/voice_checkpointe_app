/**
 **************************************************************************************************
 *@file               :   bsp_key.c
 *@brief              :   Map logical keys to their board GPIO inputs.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stddef.h>
#include "bsp_key.h"
#include "board_resources.h"
#include "plat_gpio.h"
/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static const plat_gpio_id_t s_key_gpio[BSP_KEY_NUM] = {
    [BSP_KEY_SW3] = BOARD_GPIO_KEY2,
    [BSP_KEY_SW4] = BOARD_GPIO_KEY3,
};

/* private functions ----------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t bsp_key_read(bsp_key_id_t id, uint8_t *p_pressed) {
    if (NULL == p_pressed || (unsigned int)id >= BSP_KEY_NUM) {
        return PLATFORM_ERR_PARAM;
    }
    plat_gpio_state_t    state = PLAT_GPIO_SET;
    const platform_err_t ret   = plat_gpio_read(s_key_gpio[id], &state);
    if (PLATFORM_ERR_OK == ret) {
        *p_pressed = (uint8_t)(PLAT_GPIO_RESET == state);
    }
    return ret;
}

/* end of file ----------------------------------------------------------------------------------*/
