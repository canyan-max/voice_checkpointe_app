/**
 **************************************************************************************************
 *@file               :   key_input_service.c
 *@brief              :   Debounce and classify presses on the board keys.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stddef.h>
#include "key_input_service.h"
#include "bsp_key.h"
/* define   -------------------------------------------------------------------------------------*/
#define KEY_INPUT_DEBOUNCE_MS (30U)
#define KEY_INPUT_LONG_PRESS_MS (1000U)
#define KEY_INPUT_DOUBLE_CLICK_MS (300U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static const bsp_key_id_t s_board_keys[KEY_INPUT_NUM] = {
    [KEY_INPUT_SW3] = BSP_KEY_SW3,
    [KEY_INPUT_SW4] = BSP_KEY_SW4,
};
static const button_timing_t s_timing = {
    .debounce_ms     = KEY_INPUT_DEBOUNCE_MS,
    .long_press_ms   = KEY_INPUT_LONG_PRESS_MS,
    .double_click_ms = KEY_INPUT_DOUBLE_CLICK_MS,
};
static button_t s_buttons[KEY_INPUT_NUM];
static uint8_t  s_ready[KEY_INPUT_NUM];

/* private functions ----------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t key_input_service_init(key_input_id_t id, uint32_t now_ms) {
    if ((unsigned int)id >= KEY_INPUT_NUM) {
        return PLATFORM_ERR_PARAM;
    }
    s_ready[id]                  = 0U;
    uint8_t              pressed = 0U;
    const platform_err_t ret     = bsp_key_read(s_board_keys[id], &pressed);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    if (BUTTON_STATUS_OK != button_init(&s_buttons[id], &s_timing, pressed, now_ms)) {
        return PLATFORM_ERR_HW;
    }
    s_ready[id] = 1U;
    return PLATFORM_ERR_OK;
}

platform_err_t key_input_service_poll(key_input_id_t id, uint32_t now_ms, button_event_t *p_event) {
    if (NULL == p_event || (unsigned int)id >= KEY_INPUT_NUM) {
        return PLATFORM_ERR_PARAM;
    }
    *p_event = BUTTON_EVENT_NONE;
    if (0U == s_ready[id]) {
        return PLATFORM_ERR_OK;
    }

    uint8_t              pressed = 0U;
    const platform_err_t ret     = bsp_key_read(s_board_keys[id], &pressed);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    if (BUTTON_STATUS_OK != button_update(&s_buttons[id], pressed, now_ms, p_event)) {
        s_ready[id] = 0U;
        return PLATFORM_ERR_HW;
    }
    return PLATFORM_ERR_OK;
}

/* end of file ----------------------------------------------------------------------------------*/
