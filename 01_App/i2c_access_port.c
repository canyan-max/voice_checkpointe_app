/**
 **************************************************************************************************
 *@file               :   i2c_access_port.c
 *@brief              :   Provide the task mutex for the shared I2C bus.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "FreeRTOS.h"
#include "semphr.h"
#include "i2c_access_port.h"
#include "board_resources.h"
#include "plat_i2c.h"
/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static StaticSemaphore_t s_bus_mutex_storage;
static SemaphoreHandle_t p_bus_mutex;

/* private  functions  --------------------------------------------------------------------------*/
static uint8_t i2c_access_take(void *p_context, uint32_t timeout_ms) {
    const SemaphoreHandle_t p_mutex = p_context;
    return (pdTRUE == xSemaphoreTake(p_mutex, pdMS_TO_TICKS(timeout_ms))) ? 1U : 0U;
}

static void i2c_access_give(void *p_context) {
    const SemaphoreHandle_t p_mutex = p_context;
    /* The platform calls give only after take succeeded for this task. */
    (void)xSemaphoreGive(p_mutex);
}

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t i2c_access_port_init(void) {
    p_bus_mutex = xSemaphoreCreateMutexStatic(&s_bus_mutex_storage);
    if (NULL == p_bus_mutex) {
        return PLATFORM_ERR_HW;
    }
    const plat_i2c_lock_t lock = {
        .pf_take   = i2c_access_take,
        .pf_give   = i2c_access_give,
        .p_context = p_bus_mutex,
    };
    return plat_i2c_bind_lock(BOARD_I2C_SHARED, &lock);
}

/* end of file ----------------------------------------------------------------------------------*/
