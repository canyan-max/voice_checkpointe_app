/** Board half-duplex RS485 capability. */
#ifndef BSP_RS485_H
#define BSP_RS485_H

#include <stdint.h>
#include "plat_error.h"

platform_err_t bsp_rs485_init(void);

/* Read up to capacity bytes. Unread bytes stay in the UART ring. */
platform_err_t bsp_rs485_poll(uint8_t *p_data, uint16_t capacity, uint16_t *p_size);

/* Snapshot incoming byte progress, including bytes not yet readable by poll. */
platform_err_t bsp_rs485_get_rx_progress(uint16_t *p_progress);

/* Switch to TX, send through UART completion, then restore RX even on error. */
platform_err_t bsp_rs485_send(const uint8_t *p_data, uint16_t size, uint32_t timeout_ms);

/* Independent transport on the second transceiver. */
platform_err_t bsp_rs485_master_init(void);
platform_err_t bsp_rs485_master_poll(uint8_t *p_data, uint16_t capacity, uint16_t *p_size);
platform_err_t bsp_rs485_master_get_rx_progress(uint16_t *p_progress);
platform_err_t bsp_rs485_master_send(const uint8_t *p_data, uint16_t size, uint32_t timeout_ms);

#endif /* BSP_RS485_H */
