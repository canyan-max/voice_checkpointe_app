/**
 **************************************************************************************************
 *@file               :   bsp_edge_input.c
 *@brief              :   Bind board input interrupts and count edges.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "bsp_edge_input.h"
#include "board_resources.h"
#include "plat_gpio.h"

/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
/* Each counter is written only by its own interrupt path. */
static volatile uint32_t s_pir_edge_count;
static volatile uint32_t s_alarm_edge_count;

/* private functions -----------------------------------------------------------------------------*/
static void edge_input_irq_callback(plat_gpio_id_t id) {
    if (BOARD_GPIO_PIR_IN == id) {
        s_pir_edge_count++;
    } else if (BOARD_GPIO_ALARM_IN == id) {
        s_alarm_edge_count++;
    }
}

static platform_err_t edge_input_init(plat_gpio_id_t id) {
    platform_err_t ret = plat_gpio_irq_disable(id);
    if (PLATFORM_ERR_OK == ret) {
        ret = plat_gpio_set_irq_callback(id, edge_input_irq_callback);
    }
    if (PLATFORM_ERR_OK == ret) {
        ret = plat_gpio_irq_enable(id);
    }
    return ret;
}

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t bsp_edge_input_pir_init(void) {
    return edge_input_init(BOARD_GPIO_PIR_IN);
}

platform_err_t bsp_edge_input_alarm_init(void) {
    return edge_input_init(BOARD_GPIO_ALARM_IN);
}

uint32_t bsp_edge_input_pir_count(void) {
    return s_pir_edge_count;
}

uint32_t bsp_edge_input_alarm_count(void) {
    return s_alarm_edge_count;
}

/* end of file ----------------------------------------------------------------------------------*/
