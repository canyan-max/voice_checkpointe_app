/**
 **************************************************************************************************
 *@file               :   bsp_wifi_link.c
 *@brief              :   Connect the Wi-Fi link to UART RX and power enable.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stddef.h>
#include "bsp_wifi_link.h"
#include "board_resources.h"
#include "plat_gpio.h"
#include "plat_uart.h"
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static bsp_wifi_link_rx_fn_t pf_rx_ready;
/* UART/DMA interrupts publish faults; only the link task acknowledges them. */
static volatile uint32_t s_rx_fault_generation;
static uint32_t          s_rx_fault_seen;

/* private functions ----------------------------------------------------------------------------*/
static void bsp_wifi_link_rx_irq(plat_uart_id_t id, plat_uart_rx_event_t event, uint16_t size) {
    (void)id;
    (void)size;
    if (0U != (event & (PLAT_UART_RX_EVENT_ERROR | PLAT_UART_RX_EVENT_OVERFLOW))) {
        ++s_rx_fault_generation;
    }
    if (NULL != pf_rx_ready) {
        pf_rx_ready();
    }
}

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t bsp_wifi_link_start(bsp_wifi_link_rx_fn_t pf_rx_notify) {
    if (NULL == pf_rx_notify) {
        return PLATFORM_ERR_PARAM;
    }
    if (NULL != pf_rx_ready) {
        return PLATFORM_ERR_BUSY;
    }

    pf_rx_ready        = pf_rx_notify;
    platform_err_t ret = plat_uart_set_rx_callback(BOARD_UART_LOG, bsp_wifi_link_rx_irq);
    if (PLATFORM_ERR_OK == ret) {
        ret = plat_uart_receive_start(BOARD_UART_LOG);
    }
    if (PLATFORM_ERR_OK != ret) {
        (void)plat_uart_set_rx_callback(BOARD_UART_LOG, NULL);
        pf_rx_ready = NULL;
        return ret;
    }

    return plat_gpio_write(BOARD_GPIO_WIFI_POWER_EN, PLAT_GPIO_SET);
}

platform_err_t bsp_wifi_link_read(uint8_t *p_data, uint16_t capacity, uint16_t *p_size) {
    if (NULL == p_data || NULL == p_size || 0U == capacity) {
        return PLATFORM_ERR_PARAM;
    }
    const uint32_t before = s_rx_fault_generation;
    if (before != s_rx_fault_seen) {
        s_rx_fault_seen = before;
        *p_size         = 0U;
        return PLATFORM_ERR_HW;
    }

    const platform_err_t ret   = plat_uart_read(BOARD_UART_LOG, p_data, capacity, p_size);
    const uint32_t       after = s_rx_fault_generation;
    if (before != after) {
        s_rx_fault_seen = after;
        *p_size         = 0U;
        return PLATFORM_ERR_HW;
    }
    return ret;
}

platform_err_t bsp_wifi_link_send(const uint8_t *p_data, uint16_t size, uint32_t timeout_ms) {
    return plat_uart_send(BOARD_UART_LOG, p_data, size, timeout_ms);
}

/* end of file ----------------------------------------------------------------------------------*/
