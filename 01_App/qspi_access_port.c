/**
 **************************************************************************************************
 *@file               :   qspi_access_port.c
 *@brief              :   Serialize task access to the shared QSPI flash.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stddef.h>
#include "FreeRTOS.h"
#include "semphr.h"
#include "qspi_access_port.h"

/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static StaticSemaphore_t s_qspi_mutex_storage;
static SemaphoreHandle_t p_qspi_mutex;

/* private functions  --------------------------------------------------------------------------*/
static uint8_t qspi_access_lock(uint32_t timeout_ms) {
    if (NULL == p_qspi_mutex) {
        return 0U;
    }
    const TickType_t wait_ticks = (QSPI_ACCESS_WAIT_FOREVER == timeout_ms)
                                      ? portMAX_DELAY
                                      : pdMS_TO_TICKS(timeout_ms);
    return (pdTRUE == xSemaphoreTake(p_qspi_mutex, wait_ticks)) ? 1U : 0U;
}

static void qspi_access_unlock(void) {
    /* A successful acquisition is required; the mutex lives until reset. */
    (void)xSemaphoreGive(p_qspi_mutex);
}

/* exported functions ---------------------------------------------------------------------------*/
const qspi_access_t *qspi_access_port_init(void) {
    static const qspi_access_t s_access = {
        .pf_lock   = qspi_access_lock,
        .pf_unlock = qspi_access_unlock,
    };
    if (NULL == p_qspi_mutex) {
        p_qspi_mutex = xSemaphoreCreateMutexStatic(&s_qspi_mutex_storage);
    }
    return (NULL != p_qspi_mutex) ? &s_access : NULL;
}

/* end of file ----------------------------------------------------------------------------------*/
