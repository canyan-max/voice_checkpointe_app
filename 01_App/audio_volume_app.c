/**
 **************************************************************************************************
 *@file               :   audio_volume_app.c
 *@brief              :   Serialize volume changes and request key feedback from the player.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "audio_volume_app.h"
#include "audio_playback_app.h"
#include "audio_volume_service.h"
#include "plat_log.h"

/* define   -------------------------------------------------------------------------------------*/
#define AUDIO_VOLUME_APP_IO_TIMEOUT_MS (100U)
#define AUDIO_VOLUME_APP_STEP_QUEUE_DEPTH (8U)
#define AUDIO_VOLUME_APP_STACK_WORDS (512U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static audio_volume_service_t s_volume;
static StaticSemaphore_t      s_volume_lock_storage;
static SemaphoreHandle_t      p_volume_lock;
static uint8_t                s_volume_ready;
/* Last requested startup level or confirmed change, used to restore volume after an I/O error. */
static uint8_t s_volume_level = AUDIO_VOLUME_SERVICE_LEVEL_DEFAULT;
/* Buffer short bursts of key presses while I2C is busy. Each entry is a signed unit step. */
static uint8_t       s_step_queue_storage[AUDIO_VOLUME_APP_STEP_QUEUE_DEPTH * sizeof(int8_t)];
static StaticQueue_t s_step_queue;
static QueueHandle_t p_step_queue;
static StaticTask_t  s_task_tcb;
/* The worker takes the I2C and prompt submission paths; log its stack high-water mark on board. */
static StackType_t  s_task_stack[AUDIO_VOLUME_APP_STACK_WORDS];
static TaskHandle_t p_volume_task;

/* private functions ----------------------------------------------------------------------------*/
static uint8_t volume_try_lock(void) {
    return (uint8_t)(NULL != p_volume_lock && pdTRUE == xSemaphoreTake(p_volume_lock, 0U));
}

static platform_err_t volume_init(void) {
    platform_err_t ret = audio_volume_service_init(&s_volume, AUDIO_VOLUME_APP_IO_TIMEOUT_MS);
    if (PLATFORM_ERR_OK == ret) {
        ret = audio_volume_service_level_set(&s_volume, s_volume_level,
                                             AUDIO_VOLUME_APP_IO_TIMEOUT_MS);
    }
    s_volume_ready = (uint8_t)(PLATFORM_ERR_OK == ret);
    return ret;
}

static void volume_announce(uint8_t level) {
    uint8_t        text[AUDIO_VOLUME_SERVICE_PROMPT_MAX_BYTES] = {0};
    const uint16_t size = audio_volume_service_prompt_gbk(level, text, sizeof(text));
    if (0U == size) {
        return;
    }
    const platform_err_t ret = audio_playback_app_voice_speak(BSP_VOICE_SYNTHESIS_ENCODING_GBK,
                                                              text, size);
    if (PLATFORM_ERR_OK != ret && PLATFORM_ERR_BUSY != ret) {
        plat_log_w("Audio volume prompt not queued: ret=%d", (int)ret);
    }
}

static void volume_apply_step(int8_t step) {
    /* The worker can wait for a concurrent COMM write without dropping a queued key step. */
    if (pdTRUE != xSemaphoreTake(p_volume_lock, portMAX_DELAY)) {
        plat_log_w("Audio volume step not applied: lock unavailable");
        return;
    }
    platform_err_t ret = (0U != s_volume_ready) ? PLATFORM_ERR_OK : volume_init();
    if (PLATFORM_ERR_OK == ret) {
        ret = audio_volume_service_step(&s_volume, step, AUDIO_VOLUME_APP_IO_TIMEOUT_MS,
                                        &s_volume_level);
        if (PLATFORM_ERR_OK != ret) {
            s_volume_ready = 0U;
        }
    }
    const uint8_t level = s_volume_level;
    (void)xSemaphoreGive(p_volume_lock);
    plat_log_i("Audio volume step=%d ret=%d, volume level=%u stack_free=%lu words", (int)step,
               (int)ret, (unsigned int)level, (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    if (PLATFORM_ERR_OK == ret) {
        volume_announce(level);
    }
}

static void volume_task(void *p_context) {
    (void)p_context;
    for (;;) {
        int8_t step = 0;
        if (pdPASS == xQueueReceive(p_step_queue, &step, portMAX_DELAY)) {
            volume_apply_step(step);
        }
    }
}

/* exported functions ---------------------------------------------------------------------------*/
void audio_volume_app_prepare(uint8_t level) {
    if (NULL != p_volume_lock) {
        return;
    }
    s_volume_level           = level;
    p_volume_lock            = xSemaphoreCreateMutexStatic(&s_volume_lock_storage);
    const platform_err_t ret = (NULL != p_volume_lock) ? volume_init() : PLATFORM_ERR_HW;
    plat_log_i("Audio volume service init ret=%d, volume level=%u", (int)ret,
               (unsigned int)s_volume_level);
    if (NULL != p_volume_lock) {
        p_step_queue = xQueueCreateStatic(AUDIO_VOLUME_APP_STEP_QUEUE_DEPTH, sizeof(int8_t),
                                          s_step_queue_storage, &s_step_queue);
        if (NULL != p_step_queue) {
            p_volume_task = xTaskCreateStatic(volume_task, "audio_volume",
                                              AUDIO_VOLUME_APP_STACK_WORDS, NULL, tskIDLE_PRIORITY,
                                              s_task_stack, &s_task_tcb);
        }
    }
    if (NULL == p_volume_task) {
        plat_log_e("Audio volume key worker unavailable");
    }
}

platform_err_t audio_volume_app_set(uint8_t level) {
    if (level > AUDIO_VOLUME_SERVICE_LEVEL_MAX) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == volume_try_lock()) {
        return PLATFORM_ERR_BUSY;
    }
    platform_err_t ret = (0U != s_volume_ready) ? PLATFORM_ERR_OK : volume_init();
    if (PLATFORM_ERR_OK == ret) {
        ret = audio_volume_service_level_set(&s_volume, level, AUDIO_VOLUME_APP_IO_TIMEOUT_MS);
        if (PLATFORM_ERR_OK == ret) {
            s_volume_level = level;
        } else {
            s_volume_ready = 0U;
        }
    }
    (void)xSemaphoreGive(p_volume_lock);
    return ret;
}

platform_err_t audio_volume_app_get(uint8_t *p_level) {
    if (NULL == p_level) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == volume_try_lock()) {
        return PLATFORM_ERR_BUSY;
    }
    const platform_err_t ret = audio_volume_service_level_get(&s_volume, p_level);
    (void)xSemaphoreGive(p_volume_lock);
    return ret;
}

platform_err_t audio_volume_app_request_step(int8_t step) {
    if (-1 != step && 1 != step) {
        return PLATFORM_ERR_PARAM;
    }
    if (NULL == p_volume_task) {
        return PLATFORM_ERR_HW;
    }
    return (pdPASS == xQueueSend(p_step_queue, &step, 0U)) ? PLATFORM_ERR_OK : PLATFORM_ERR_BUSY;
}

/* end of file ----------------------------------------------------------------------------------*/
