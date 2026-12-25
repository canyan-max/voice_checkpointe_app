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

typedef void (*bsp_rs485_tx_done_fn_t)(platform_err_t result);

/* One task owns start and abort. The buffer is borrowed until completion or abort.
 * The ISR restores RX after the last stop bit before calling pf_done. */
platform_err_t
bsp_rs485_send_it(const uint8_t *p_data, uint16_t size, bsp_rs485_tx_done_fn_t pf_done);

/* Cancel TX and restore RX before the owning task can reuse the buffer. */
platform_err_t bsp_rs485_send_it_abort(void);

/* Independent transport on the second transceiver. */
platform_err_t bsp_rs485_master_init(void);
platform_err_t bsp_rs485_master_poll(uint8_t *p_data, uint16_t capacity, uint16_t *p_size);
platform_err_t bsp_rs485_master_get_rx_progress(uint16_t *p_progress);
platform_err_t
bsp_rs485_master_send_it(const uint8_t *p_data, uint16_t size, bsp_rs485_tx_done_fn_t pf_done);
platform_err_t bsp_rs485_master_send_it_abort(void);

#endif /* BSP_RS485_H */
