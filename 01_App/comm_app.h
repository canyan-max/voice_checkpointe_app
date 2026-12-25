/**
 ******************************************************************************
 *@file               :   comm_app.h
 *@brief              :   Declare the communication task and its injected transport.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 ******************************************************************************
 */

/* define to prevent recursive inclusion ------------------------------------*/
#ifndef COMM_APP_H
#define COMM_APP_H

/* includes -----------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "comm_protocol_service.h"
#include "energy_register_service.h"
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif

/* define -------------------------------------------------------------------*/

/* typedef ------------------------------------------------------------------*/
typedef struct COMM_APP_IO_T {
    platform_err_t (*pf_init)(void);
    platform_err_t (*pf_receive)(uint8_t *p_data, uint16_t capacity, uint16_t *p_size);
    /* Opaque progress token including bytes not yet returned by pf_receive. */
    platform_err_t (*pf_get_rx_progress)(uint16_t *p_progress);
    /* Each transport borrows the buffer until its ISR callback or abort. */
    platform_err_t (*pf_send_start)(const uint8_t *p_data,
                                    uint16_t       size,
                                    void (*pf_done)(platform_err_t result));
    platform_err_t (*pf_send_abort)(void);
} comm_app_io_t;

/* variables ----------------------------------------------------------------*/

/* function -----------------------------------------------------------------*/

/* Copies both tables. Any referenced context must outlive the task.
 * The App binds its own Modbus register reader.
 * Optional periodic work runs after the receive step. */
platform_err_t comm_app_init(const comm_app_io_t           *p_io,
                             const comm_protocol_actions_t *p_actions,
                             void (*pf_periodic)(void));

/* Bind shared board actions without accessing a port or starting the COMM task. */
void comm_app_bind_board_actions(comm_protocol_actions_t *p_actions);

/* Publish one complete sample from task context after a successful acquisition. */
void comm_app_pv_publish(const energy_pv_sample_t *p_sample);
void comm_app_bms_publish(const energy_bms_sample_t *p_sample);
/* Read one consistent snapshot without accessing either RS485 transport. */
proto_modbus_read_result_t comm_app_energy_read(
    void *p_context, uint8_t unit, uint16_t first_register, uint16_t count, uint16_t *p_values);

/* Bind the optional second transport before starting the existing COMM task. */
platform_err_t comm_app_master_init(const comm_app_io_t *p_io);

#ifdef __cplusplus
}
#endif

#endif /* COMM_APP_H */

/* end of file --------------------------------------------------------------*/
