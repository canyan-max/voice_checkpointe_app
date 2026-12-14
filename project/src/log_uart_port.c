/**
 **************************************************************************************************
 *@file               :   log_uart_port.c
 *@brief              :   Send one log line over UART5 and wait for the TX interrupt.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "log_uart_port.h"
#include "FreeRTOS.h"
#include "task.h"
#include "board_at32f435_binding.h"
#include "board_resources.h"
#include "logger_freertos.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "plat_uart.h"
/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
#ifdef USE_DEBUG_LOG
/* One sending task owns this port; only its UART IRQ signals completion. */
static TaskHandle_t  p_sender;
static bool          s_need_line_end;
static const uint8_t s_line_end[] = {'\r', '\n'};

/* private  functions  --------------------------------------------------------------------------*/
static void log_uart_tx_done(plat_uart_id_t id) {
    (void)id;
    BaseType_t wake = pdFALSE;
    vTaskNotifyGiveFromISR(p_sender, &wake);
    portYIELD_FROM_ISR(wake);
}

static bool
log_uart_send(void *p_context, const uint8_t *p_data, uint16_t size, uint32_t timeout_ms) {
    (void)p_context;
    if ((NULL == p_data) || (0U == size) || (0U == timeout_ms)) {
        return false;
    }

    p_sender = xTaskGetCurrentTaskHandle();
    /* Clear a completion that may have raced the previous timeout. */
    (void)ulTaskNotifyTake(pdTRUE, 0U);
    const platform_err_t ret = s_need_line_end ? plat_uart_send_parts_it(BOARD_UART_LOG, s_line_end,
                                                                         sizeof(s_line_end), p_data,
                                                                         size, log_uart_tx_done)
                                               : plat_uart_send_it(BOARD_UART_LOG, p_data, size,
                                                                   log_uart_tx_done);
    if (PLATFORM_ERR_OK != ret) {
        return false;
    }

    if (0U == ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms))) {
        /* Abort before returning the record buffer to the caller. */
        (void)plat_uart_send_it_abort(BOARD_UART_LOG);
        s_need_line_end = true;
        return false;
    }

    s_need_line_end = false;
    return true;
}

#endif

/* exported functions ---------------------------------------------------------------------------*/
bool board_log_start(void) {
#ifdef USE_DEBUG_LOG
    /* GPIO and baud rate are configured by wk_uart5_init() before the scheduler. */
    nvic_irq_enable(BOARD_UART_LOG_IRQ, configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY + 1U, 0U);
    logger_set_clock(plat_tick_get_ms);
    if (!logger_freertos_start(log_uart_send, NULL)) {
        return false;
    }

    plat_log_i("LOG ready");
    return true;
#else
    return false;
#endif
}

/* Strong definition for the UART5 vector in the existing startup file. */
void UART5_IRQHandler(void) {
    plat_uart_tx_irq_handler(BOARD_UART_LOG);
}

/* end of file ----------------------------------------------------------------------------------*/
