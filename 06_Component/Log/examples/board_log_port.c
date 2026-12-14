/**
 **************************************************************************************************
 *@file               :   board_log_port.c
 *@brief              :   Show how to connect the logger to a board UART.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "logger.h"
#if LOGGER_USE_OS
#include "logger_freertos.h"
#endif
/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private  functions  --------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/
/*
 * Copy this file to the board's startup/port directory. The logger core does
 * not compile it. Implement board_uart_send() using the board's UART driver.
 */
bool board_uart_send(void *p_context, const uint8_t *p_data, uint16_t size, uint32_t timeout_ms);

bool board_log_start(void) {
#if LOGGER_USE_OS
    if (!logger_freertos_start(board_uart_send, NULL)) {
        return false;
    }
#else
    if (!logger_init(board_uart_send, NULL)) {
        return false;
    }
#endif

    logger_i("LOG ready");
    return true;
}

/* end of file ----------------------------------------------------------------------------------*/
