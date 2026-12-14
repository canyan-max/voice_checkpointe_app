/**
 **************************************************************************************************
 *@file               :   logger_freertos.c
 *@brief              :   Queue complete log records and send them from one background task.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "logger_freertos.h"
#if LOGGER_USE_OS
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
/* define   -------------------------------------------------------------------------------------*/
#ifndef LOGGER_FREERTOS_QUEUE_DEPTH
#define LOGGER_FREERTOS_QUEUE_DEPTH (8U)
#endif
#ifndef LOGGER_FREERTOS_STACK_WORDS
#define LOGGER_FREERTOS_STACK_WORDS (512U)
#endif
#ifndef LOGGER_FREERTOS_TASK_PRIORITY
#define LOGGER_FREERTOS_TASK_PRIORITY (tskIDLE_PRIORITY)
#endif
#define LOGGER_FREERTOS_REPORT_INTERVAL_MS (1000U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static uint8_t        s_queue_storage[LOGGER_FREERTOS_QUEUE_DEPTH * sizeof(logger_record_t)];
static StaticQueue_t  s_queue;
static QueueHandle_t  p_queue;
static StaticTask_t   s_task_tcb;
static StackType_t    s_task_stack[LOGGER_FREERTOS_STACK_WORDS];
static TaskHandle_t   p_log_task;
static logger_send_fn pf_transport_send;
static void          *p_transport_context;
static uint32_t       s_queue_drops;
static uint32_t       s_send_failures;

_Static_assert(LOGGER_FREERTOS_QUEUE_DEPTH > 0U, "Log queue cannot be empty");
_Static_assert(LOGGER_FREERTOS_STACK_WORDS > 0U, "Log stack cannot be empty");
_Static_assert(pdMS_TO_TICKS(LOGGER_FREERTOS_REPORT_INTERVAL_MS) > 0U, "Log interval too short");

/* private  functions  --------------------------------------------------------------------------*/
static void logger_freertos_submit(const logger_record_t *p_record) {
    if (pdPASS != xQueueSend(p_queue, p_record, 0U)) {
        taskENTER_CRITICAL();
        if (UINT32_MAX != s_queue_drops) {
            s_queue_drops++;
        }
        taskEXIT_CRITICAL();
    }
}

static bool logger_freertos_send(const logger_record_t *p_record) {
    if (pf_transport_send(p_transport_context, p_record->data, p_record->size,
                          LOGGER_SEND_TIMEOUT_MS)) {
        return true;
    }

    if (UINT32_MAX != s_send_failures) {
        s_send_failures++;
    }
    return false;
}

static void logger_freertos_task(void *p_context) {
    (void)p_context;
    logger_record_t record;
    uint32_t        reported_drops    = 0U;
    uint32_t        reported_failures = 0U;
    bool            report_started    = false;
    TickType_t      last_report       = xTaskGetTickCount();

    for (;;) {
        const TickType_t interval = pdMS_TO_TICKS(LOGGER_FREERTOS_REPORT_INTERVAL_MS);
        /* Check the counters even if the queue stays empty or continuously busy. */
        const TickType_t elapsed = xTaskGetTickCount() - last_report;
        const TickType_t wait    = (elapsed < interval) ? interval - elapsed : 0U;
        if (pdPASS == xQueueReceive(p_queue, &record, wait)) {
            (void)logger_freertos_send(&record);
        }

        const TickType_t now = xTaskGetTickCount();
        if ((now - last_report) >= interval) {
            last_report = now;
            taskENTER_CRITICAL();
            const uint32_t drops = s_queue_drops;
            taskEXIT_CRITICAL();
            const uint32_t failures = s_send_failures;

            if (!report_started || (drops != reported_drops) || (failures != reported_failures)) {
                const logger_level_t level = (0U == drops && 0U == failures) ? LOGGER_LEVEL_INFO
                                                                             : LOGGER_LEVEL_WARN;
                record.size                = (uint16_t)
                    logger_format(record.data, sizeof(record.data), level,
                                  "LOG queue_drops=%lu send_failures=%lu stack_free_words=%lu",
                                  (unsigned long)drops, (unsigned long)failures,
                                  (unsigned long)uxTaskGetStackHighWaterMark(NULL));
                if ((0U != record.size) && logger_freertos_send(&record)) {
                    report_started    = true;
                    reported_drops    = drops;
                    reported_failures = failures;
                }
            }
        }
    }
}

/* exported functions ---------------------------------------------------------------------------*/
bool logger_freertos_start(logger_send_fn pf_send, void *p_context) {
    if ((NULL == pf_send) || (NULL != p_log_task)) {
        return false;
    }

    p_queue = xQueueCreateStatic(LOGGER_FREERTOS_QUEUE_DEPTH, sizeof(logger_record_t),
                                 s_queue_storage, &s_queue);
    if (NULL == p_queue) {
        return false;
    }

    pf_transport_send   = pf_send;
    p_transport_context = p_context;
    p_log_task = xTaskCreateStatic(logger_freertos_task, "LOG", LOGGER_FREERTOS_STACK_WORDS, NULL,
                                   LOGGER_FREERTOS_TASK_PRIORITY, s_task_stack, &s_task_tcb);
    if (NULL == p_log_task) {
        return false;
    }

    if (!logger_bind(logger_freertos_submit)) {
        vTaskDelete(p_log_task);
        p_log_task = NULL;
        return false;
    }

    return true;
}

#endif /* LOGGER_USE_OS */
/* end of file ----------------------------------------------------------------------------------*/
