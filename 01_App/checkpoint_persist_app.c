/**
 **************************************************************************************************
 *@file               :   checkpoint_persist_app.c
 *@brief              :   Own checkpoint configuration startup, save scheduling and media import.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "checkpoint_persist_app.h"
#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
#include "checkpoint_config_storage.h"
#include "plat_log.h"
#include "plat_sys.h"

/* define   -------------------------------------------------------------------------------------*/
#define PERSIST_EEPROM_BASE (0x0000U)
#define PERSIST_STACK_WORDS (512U)
#define PERSIST_RETRY_MS (1000U)
#define PERSIST_IMPORT_WAIT_MS (8000U)

/* variables ------------------------------------------------------------------------------------*/
static StaticSemaphore_t s_mutex_storage;
static SemaphoreHandle_t p_mutex;
static StaticTask_t      s_task_tcb;
static StackType_t       s_task_stack[PERSIST_STACK_WORDS];
static TaskHandle_t      p_task;
/* Access under the config mutex; COMM may replace a queued snapshot with a newer one. */
static checkpoint_config_t s_snapshot;
static uint8_t             s_pending;

static void                      persist_wait(uint32_t delay_ms);
static const eeprom_slot_store_t s_store = {
    .base          = PERSIST_EEPROM_BASE,
    .pf_wait_ready = persist_wait,
};

/* private functions ----------------------------------------------------------------------------*/
static void persist_wait(uint32_t delay_ms) {
    vTaskDelay(pdMS_TO_TICKS(delay_ms) + 1U);
}

static void persist_task(void *p_context) {
    (void)p_context;
    TickType_t wait = portMAX_DELAY;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, wait);
        (void)xSemaphoreTake(p_mutex, portMAX_DELAY);
        wait = portMAX_DELAY;
        if (0U != s_pending) {
            const uint32_t          start_ms = plat_tick_get_ms();
            uint8_t                 saved    = 0U;
            const eeprom_slot_ret_t ret      = checkpoint_config_storage_save(&s_store, &s_snapshot,
                                                                              &saved);
            const unsigned          id       = s_snapshot.device_id;
            if (EEPROM_SLOT_OK == ret) {
                s_pending = 0U;
            } else {
                wait = pdMS_TO_TICKS(PERSIST_RETRY_MS);
            }
            (void)xSemaphoreGive(p_mutex);
            if (EEPROM_SLOT_OK != ret) {
                plat_log_w("Checkpoint EEPROM save failed: ret=%u, retry scheduled", (unsigned)ret);
            } else if (0U != saved) {
                plat_log_i("Checkpoint EEPROM saved: id=%02X took=%lu ms stack_free=%lu words", id,
                           (unsigned long)(plat_tick_get_ms() - start_ms),
                           (unsigned long)uxTaskGetStackHighWaterMark(NULL));
            } else {
                plat_log_i("Checkpoint save deferred: reboot to apply imported configuration");
            }
        } else {
            (void)xSemaphoreGive(p_mutex);
        }
    }
}

static uint8_t
persist_load(checkpoint_config_t *p_config, uint8_t eeprom_ready, uint8_t qspi_mounted) {
    eeprom_slot_record_t    record = {0};
    const eeprom_slot_ret_t eeprom = (0U != eeprom_ready)
                                         ? checkpoint_config_storage_load(&s_store, p_config,
                                                                          &record)
                                         : EEPROM_SLOT_IO;
    if (EEPROM_SLOT_OK == eeprom) {
        plat_log_i("Checkpoint EEPROM loaded: id=%02X slot=%u seq=%lu bytes=%u",
                   (unsigned)p_config->device_id, (unsigned)record.slot,
                   (unsigned long)record.sequence, (unsigned)record.size);
        return 1U;
    }

    const storage_filesystem_service_ret_t legacy = (0U != qspi_mounted)
                                                        ? checkpoint_config_storage_load_legacy(
                                                              p_config)
                                                        : STORAGE_FILESYSTEM_SERVICE_RET_HW;
    if (EEPROM_SLOT_EMPTY != eeprom) {
        plat_log_w("Checkpoint EEPROM unavailable: ret=%u legacy=%u id=%02X, save disabled",
                   (unsigned)eeprom, (unsigned)legacy, (unsigned)p_config->device_id);
        return 0U;
    }
    if (STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND == legacy ||
        STORAGE_FILESYSTEM_SERVICE_RET_CORRUPT == legacy) {
        plat_log_i("Checkpoint EEPROM unconfigured: legacy=%u id=%02X", (unsigned)legacy,
                   (unsigned)p_config->device_id);
        return 1U;
    }
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != legacy) {
        plat_log_w("Checkpoint legacy read failed: ret=%u, save disabled", (unsigned)legacy);
        return 0U;
    }

    uint8_t           saved = 0U;
    eeprom_slot_ret_t ret   = checkpoint_config_storage_save(&s_store, p_config, &saved);
    if (EEPROM_SLOT_OK == ret && 0U != saved) {
        ret = checkpoint_config_storage_load(&s_store, p_config, &record);
        if (EEPROM_SLOT_OK == ret) {
            plat_log_i("Checkpoint EEPROM migrated: id=%02X slot=%u seq=%lu bytes=%u",
                       (unsigned)p_config->device_id, (unsigned)record.slot,
                       (unsigned long)record.sequence, (unsigned)record.size);
            return 1U;
        }
    }
    plat_log_w("Checkpoint EEPROM migration failed: ret=%u, save disabled", (unsigned)ret);
    return 0U;
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t checkpoint_persist_app_start(checkpoint_config_t *p_config,
                                     uint8_t              eeprom_ready,
                                     uint8_t              qspi_mounted) {
    if (NULL == p_config || NULL != p_task ||
        0U == persist_load(p_config, eeprom_ready, qspi_mounted)) {
        return 0U;
    }
    p_mutex = xSemaphoreCreateMutexStatic(&s_mutex_storage);
    if (NULL == p_mutex) {
        return 0U;
    }
    p_task = xTaskCreateStatic(persist_task, "checkpoint_save", PERSIST_STACK_WORDS, NULL,
                               tskIDLE_PRIORITY + 1U, s_task_stack, &s_task_tcb);
    return (NULL != p_task) ? 1U : 0U;
}

uint8_t checkpoint_persist_app_submit(const checkpoint_config_t *p_config) {
    if (NULL == p_config || NULL == p_task || pdTRUE != xSemaphoreTake(p_mutex, 0U)) {
        return 0U;
    }
    s_snapshot = *p_config;
    s_pending  = 1U;
    (void)xSemaphoreGive(p_mutex);
    (void)xTaskNotifyGive(p_task);
    return 1U;
}

uint8_t checkpoint_persist_app_import(const uint8_t *p_data, uint32_t size) {
    if (NULL == p_task ||
        pdTRUE != xSemaphoreTake(p_mutex, pdMS_TO_TICKS(PERSIST_IMPORT_WAIT_MS))) {
        plat_log_w("CONFIG_IMPORT EEPROM unavailable or busy");
        return 0U;
    }
    const eeprom_slot_ret_t ret = checkpoint_config_storage_import(&s_store, p_data, size);
    (void)xSemaphoreGive(p_mutex);
    if (EEPROM_SLOT_OK != ret) {
        plat_log_w("CONFIG_IMPORT EEPROM failed: ret=%u, previous configuration kept",
                   (unsigned)ret);
        return 0U;
    }
    plat_log_i("CONFIG_IMPORT EEPROM saved: reboot to apply");
    return 1U;
}
/* end of file ----------------------------------------------------------------------------------*/
