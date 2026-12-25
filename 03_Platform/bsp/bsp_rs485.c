/** Bind both board RS485 transceivers to their UART and direction pin. */
#include <stddef.h>
#include "board_resources.h"
#include "bsp_rs485.h"
#include "plat_gpio.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "plat_uart.h"

#define BSP_RS485_MASTER_FAULT_LOG_MS (1000U)

typedef struct BSP_RS485_PORT_T {
    plat_uart_id_t    uart;
    plat_gpio_id_t    direction;
    volatile uint32_t error_sequence;
    uint32_t          error_handled;
    uint8_t           initialized;
    bsp_rs485_tx_done_fn_t volatile pf_tx_done;
} bsp_rs485_port_t;

static bsp_rs485_port_t s_slave_port  = {.uart      = BOARD_UART_RS485,
                                         .direction = BOARD_GPIO_RS485_DIR};
static bsp_rs485_port_t s_master_port = {.uart      = BOARD_UART_RS485_MASTER,
                                         .direction = BOARD_GPIO_RS485_MASTER_DIR};
/* One aligned ISR snapshot: event bits above the 16-bit byte count. */
static volatile uint32_t s_master_rx_fault;
static uint32_t          s_master_last_fault_log_ms;
static uint8_t           s_master_fault_logged;

static void bsp_rs485_rx_callback(plat_uart_id_t id, plat_uart_rx_event_t event, uint16_t size) {
    if (0U == ((uint32_t)event &
               ((uint32_t)PLAT_UART_RX_EVENT_OVERFLOW | (uint32_t)PLAT_UART_RX_EVENT_ERROR))) {
        return;
    }
    if (s_slave_port.uart == id) {
        s_slave_port.error_sequence++;
    } else if (s_master_port.uart == id) {
        s_master_rx_fault = ((uint32_t)event << 16U) | size;
        s_master_port.error_sequence++;
    }
}

static platform_err_t bsp_rs485_port_init(bsp_rs485_port_t *p_port) {
    platform_err_t ret;

    if (0U != p_port->initialized) {
        return PLATFORM_ERR_OK;
    }
    ret = plat_gpio_write(p_port->direction, PLAT_GPIO_RESET);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    ret = plat_uart_set_rx_callback(p_port->uart, bsp_rs485_rx_callback);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    ret = plat_uart_receive_start(p_port->uart);
    if (PLATFORM_ERR_OK != ret) {
        (void)plat_uart_set_rx_callback(p_port->uart, NULL);
        return ret;
    }
    p_port->error_handled = p_port->error_sequence;
    p_port->initialized   = 1U;
    return PLATFORM_ERR_OK;
}

static platform_err_t bsp_rs485_port_poll(bsp_rs485_port_t *p_port,
                                          uint8_t          *p_data,
                                          uint16_t          capacity,
                                          uint16_t         *p_size) {
    if ((NULL == p_data) || (0U == capacity) || (NULL == p_size)) {
        return PLATFORM_ERR_PARAM;
    }
    *p_size = 0U;
    if (0U == p_port->initialized) {
        return PLATFORM_ERR_HW;
    }
    const uint32_t error_sequence = p_port->error_sequence;
    if (p_port->error_handled != error_sequence) {
        uint16_t       available = 0U;
        platform_err_t ret       = plat_uart_get_rx_size(p_port->uart, &available);
        if (PLATFORM_ERR_OK != ret) {
            return ret;
        }
        while (0U < available) {
            uint16_t chunk     = (available > capacity) ? capacity : available;
            uint16_t discarded = 0U;
            ret                = plat_uart_read(p_port->uart, p_data, chunk, &discarded);
            if ((PLATFORM_ERR_OK != ret) || (0U == discarded)) {
                return PLATFORM_ERR_HW;
            }
            available = (uint16_t)(available - discarded);
        }
        p_port->error_handled = error_sequence;
        return PLATFORM_ERR_HW;
    }
    platform_err_t ret = plat_uart_read(p_port->uart, p_data, capacity, p_size);
    if (error_sequence != p_port->error_sequence) {
        *p_size = 0U;
        return PLATFORM_ERR_HW;
    }
    return ret;
}

static void bsp_rs485_tx_done(plat_uart_id_t id) {
    bsp_rs485_port_t *p_port = NULL;
    if (s_slave_port.uart == id) {
        p_port = &s_slave_port;
    } else if (s_master_port.uart == id) {
        p_port = &s_master_port;
    } else {
        return;
    }
    const platform_err_t         ret     = plat_gpio_write(p_port->direction, PLAT_GPIO_RESET);
    const bsp_rs485_tx_done_fn_t pf_done = p_port->pf_tx_done;
    p_port->pf_tx_done                   = NULL;
    if (NULL != pf_done) {
        pf_done(ret);
    }
}

static platform_err_t bsp_rs485_port_send_it(bsp_rs485_port_t      *p_port,
                                             const uint8_t         *p_data,
                                             uint16_t               size,
                                             bsp_rs485_tx_done_fn_t pf_done) {
    if (NULL == p_data || 0U == size || NULL == pf_done) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == p_port->initialized) {
        return PLATFORM_ERR_HW;
    }
    if (NULL != p_port->pf_tx_done) {
        return PLATFORM_ERR_BUSY;
    }

    platform_err_t ret = plat_gpio_write(p_port->direction, PLAT_GPIO_SET);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    p_port->pf_tx_done = pf_done;
    ret                = plat_uart_send_it(p_port->uart, p_data, size, bsp_rs485_tx_done);
    if (PLATFORM_ERR_OK != ret) {
        p_port->pf_tx_done                 = NULL;
        const platform_err_t direction_ret = plat_gpio_write(p_port->direction, PLAT_GPIO_RESET);
        if (PLATFORM_ERR_OK != direction_ret) {
            return direction_ret;
        }
    }
    return ret;
}

static platform_err_t bsp_rs485_port_send_it_abort(bsp_rs485_port_t *p_port) {
    const platform_err_t ret = plat_uart_send_it_abort(p_port->uart);
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    p_port->pf_tx_done = NULL;
    return plat_gpio_write(p_port->direction, PLAT_GPIO_RESET);
}

platform_err_t bsp_rs485_init(void) {
    return bsp_rs485_port_init(&s_slave_port);
}

platform_err_t bsp_rs485_poll(uint8_t *p_data, uint16_t capacity, uint16_t *p_size) {
    return bsp_rs485_port_poll(&s_slave_port, p_data, capacity, p_size);
}

platform_err_t bsp_rs485_get_rx_progress(uint16_t *p_progress) {
    return plat_uart_get_rx_progress(s_slave_port.uart, p_progress);
}

platform_err_t
bsp_rs485_send_it(const uint8_t *p_data, uint16_t size, bsp_rs485_tx_done_fn_t pf_done) {
    return bsp_rs485_port_send_it(&s_slave_port, p_data, size, pf_done);
}

platform_err_t bsp_rs485_send_it_abort(void) {
    return bsp_rs485_port_send_it_abort(&s_slave_port);
}

platform_err_t bsp_rs485_master_init(void) {
    return bsp_rs485_port_init(&s_master_port);
}

platform_err_t bsp_rs485_master_poll(uint8_t *p_data, uint16_t capacity, uint16_t *p_size) {
    const uint32_t       sequence = s_master_port.error_handled;
    const platform_err_t ret      = bsp_rs485_port_poll(&s_master_port, p_data, capacity, p_size);
    if (PLATFORM_ERR_OK != ret && sequence != s_master_port.error_handled) {
        const uint32_t now_ms = plat_tick_get_ms();
        if (0U == s_master_fault_logged ||
            BSP_RS485_MASTER_FAULT_LOG_MS <= now_ms - s_master_last_fault_log_ms) {
            const uint32_t fault       = s_master_rx_fault;
            const uint32_t event       = fault >> 16U;
            s_master_fault_logged      = 1U;
            s_master_last_fault_log_ms = now_ms;
            plat_log_w("RS485 master RX fault: uart=%u dma=%u overflow=%u idle=%u irq_bytes=%u",
                       (unsigned int)(0U != (event & PLAT_UART_RX_EVENT_LINE_ERROR)),
                       (unsigned int)(0U != (event & PLAT_UART_RX_EVENT_DMA_ERROR)),
                       (unsigned int)(0U != (event & PLAT_UART_RX_EVENT_OVERFLOW)),
                       (unsigned int)(0U != (event & PLAT_UART_RX_EVENT_IDLE)),
                       (unsigned int)(fault & 0xFFFFU));
        }
    }
    return ret;
}

platform_err_t bsp_rs485_master_get_rx_progress(uint16_t *p_progress) {
    return plat_uart_get_rx_progress(s_master_port.uart, p_progress);
}

platform_err_t
bsp_rs485_master_send_it(const uint8_t *p_data, uint16_t size, bsp_rs485_tx_done_fn_t pf_done) {
    return bsp_rs485_port_send_it(&s_master_port, p_data, size, pf_done);
}

platform_err_t bsp_rs485_master_send_it_abort(void) {
    return bsp_rs485_port_send_it_abort(&s_master_port);
}
