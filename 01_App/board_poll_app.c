/**
 **************************************************************************************************
 *@file               :   board_poll_app.c
 *@brief              :   Run the periodic board input and media feedback checks.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
#include "board_poll_app.h"
#include "audio_playback_app.h"
#include "audio_volume_service.h"
#include "board_media_app.h"
#include "board_resources.h"
#include "button.h"
#include "plat_gpio.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "sd_card_presence_app.h"

/* define   -------------------------------------------------------------------------------------*/
#define BOARD_POLL_PERIOD_MS            (10U)
#define BOARD_POLL_STACK_WORDS          (1536U)
#define BOARD_POLL_KEY_DEBOUNCE_MS      (30U)
#define BOARD_POLL_KEY_LONG_PRESS_MS    (1000U)
#define BOARD_POLL_KEY_DOUBLE_CLICK_MS  (300U)
#define BOARD_POLL_FIRST_SW             (3U)
#define BOARD_POLL_FIRST_KEY            (2U)
#define BOARD_POLL_VOLUME_STEP          (1U)
#define BOARD_POLL_I2C_TIMEOUT_MS       (100U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static const plat_gpio_id_t  s_key_gpio[] = {BOARD_GPIO_KEY2, BOARD_GPIO_KEY3};
static const button_timing_t s_key_timing = {
    BOARD_POLL_KEY_DEBOUNCE_MS,
    BOARD_POLL_KEY_LONG_PRESS_MS,
    BOARD_POLL_KEY_DOUBLE_CLICK_MS,
};
#define BOARD_POLL_KEY_COUNT (sizeof(s_key_gpio) / sizeof(s_key_gpio[0U]))

static board_poll_hook_t      pf_irq_poll;
static StaticTask_t           s_task_tcb;
static StackType_t            s_task_stack[BOARD_POLL_STACK_WORDS];
static TaskHandle_t           p_poll_task;
static button_t               s_buttons[BOARD_POLL_KEY_COUNT];
static uint8_t                s_button_ready[BOARD_POLL_KEY_COUNT];
static uint8_t                s_gpio_error_logged[BOARD_POLL_KEY_COUNT];
static audio_volume_service_t s_volume_service;
static StaticSemaphore_t      s_volume_lock_storage;
static SemaphoreHandle_t      s_volume_lock;
static uint8_t                s_volume_ready;
static uint8_t                s_volume_level = AUDIO_VOLUME_SERVICE_LEVEL_DEFAULT;

/* private  functions  --------------------------------------------------------------------------*/
static platform_err_t board_poll_volume_init(void) {
    platform_err_t ret = audio_volume_service_init(&s_volume_service, BOARD_POLL_I2C_TIMEOUT_MS);
    if (PLATFORM_ERR_OK == ret) {
        ret = audio_volume_service_level_set(&s_volume_service, s_volume_level,
                                             BOARD_POLL_I2C_TIMEOUT_MS);
    }
    s_volume_ready = (PLATFORM_ERR_OK == ret);
    return ret;
}

static void board_poll_volume_announce(uint8_t level) {
    /* GBK for 零 through 九; construct ordinary Chinese numbers (e.g. 三十一). */
    static const uint8_t digits[][2] = {
        {0xC1U, 0xE3U}, {0xD2U, 0xBBU}, {0xB6U, 0xFEU}, {0xC8U, 0xFDU}, {0xCBU, 0xC4U},
        {0xCEU, 0xE5U}, {0xC1U, 0xF9U}, {0xC6U, 0xDFU}, {0xB0U, 0xCBU}, {0xBEU, 0xC5U},
    };
    uint8_t  text[10U] = {0xD2U, 0xF4U, 0xC1U, 0xBFU}; /* 音量 */
    uint16_t size      = 4U;

    if (level > AUDIO_VOLUME_SERVICE_LEVEL_MAX) {
        return;
    }
    const uint8_t tens = level / 10U;
    const uint8_t ones = level % 10U;
    if (tens > 1U) {
        text[size++] = digits[tens][0U];
        text[size++] = digits[tens][1U];
    }
    if (0U != tens) {
        text[size++] = 0xCAU; /* 十 */
        text[size++] = 0xAEU;
    }
    if ((0U == tens) || (0U != ones)) {
        text[size++] = digits[ones][0U];
        text[size++] = digits[ones][1U];
    }

    const platform_err_t ret = audio_playback_app_voice_speak(BSP_VOICE_SYNTHESIS_ENCODING_GBK,
                                                              text, size);
    if ((PLATFORM_ERR_OK != ret) && (PLATFORM_ERR_BUSY != ret)) {
        plat_log_w("Audio volume prompt not queued: ret=%d", (int)ret);
    }
}

static void board_poll_volume_step(uint8_t index) {
    if ((NULL == s_volume_lock) || (pdTRUE != xSemaphoreTake(s_volume_lock, 0U))) {
        return;
    }
    if (0U == s_volume_ready) {
        const platform_err_t ret = board_poll_volume_init();
        plat_log_i("SW%u audio volume retry init ret=%d, volume level=%u",
                   (unsigned int)(index + BOARD_POLL_FIRST_SW), (int)ret,
                   (unsigned int)s_volume_level);
        if (PLATFORM_ERR_OK != ret) {
            (void)xSemaphoreGive(s_volume_lock);
            return;
        }
    }

    const int8_t         step = (BOARD_MEDIA_SW3_INDEX == index) ? -(int8_t)BOARD_POLL_VOLUME_STEP
                                                                 : (int8_t)BOARD_POLL_VOLUME_STEP;
    const platform_err_t ret  = audio_volume_service_step(&s_volume_service, step,
                                                          BOARD_POLL_I2C_TIMEOUT_MS,
                                                          &s_volume_level);
    if (PLATFORM_ERR_OK != ret) {
        s_volume_ready = 0U;
    }
    const uint8_t level = s_volume_level;
    (void)xSemaphoreGive(s_volume_lock);
    plat_log_i("SW%u audio volume step=%d ret=%d, volume level=%u",
               (unsigned int)(index + BOARD_POLL_FIRST_SW), (int)step, (int)ret,
               (unsigned int)level);
    if (PLATFORM_ERR_OK == ret) {
        board_poll_volume_announce(level);
    }
}

static void board_poll_dispatch_key(uint8_t index, button_event_t event, uint32_t now_ms) {
    if (BUTTON_EVENT_NONE == event || 0U != board_media_app_handle_key(index, event, now_ms)) {
        return;
    }
    if (BUTTON_EVENT_DOUBLE_CLICK == event) {
        const uint32_t       track_id = (BOARD_MEDIA_SW3_INDEX == index) ? 1U : 2U;
        const platform_err_t ret      = audio_playback_app_play_stored(track_id);
        if (PLATFORM_ERR_OK == ret) {
            plat_log_i("Audio QSPI playback queued: id=%lu", (unsigned long)track_id);
        } else {
            plat_log_w("Audio QSPI playback not queued: id=%lu ret=%d", (unsigned long)track_id,
                       (int)ret);
        }
    } else if (BUTTON_EVENT_CLICK == event) {
        board_poll_volume_step(index);
    }
}

static void board_poll_keys_init(uint32_t now_ms) {
    for (uint8_t index = 0U; index < BOARD_POLL_KEY_COUNT; ++index) {
        plat_gpio_state_t    sample = PLAT_GPIO_SET;
        const platform_err_t ret    = plat_gpio_read(s_key_gpio[index], &sample);
        if (PLATFORM_ERR_OK == ret &&
            BUTTON_STATUS_OK == button_init(&s_buttons[index], &s_key_timing,
                                            (uint8_t)(PLAT_GPIO_RESET == sample), now_ms)) {
            s_button_ready[index] = 1U;
        } else {
            plat_log_e("SW%u (KEY%u) init failed", (unsigned int)(index + BOARD_POLL_FIRST_SW),
                       (unsigned int)(index + BOARD_POLL_FIRST_KEY));
        }
    }
}

static void board_poll_keys(uint32_t now_ms) {
    for (uint8_t index = 0U; index < BOARD_POLL_KEY_COUNT; ++index) {
        if (0U == s_button_ready[index]) {
            continue;
        }
        plat_gpio_state_t    sample   = PLAT_GPIO_SET;
        const platform_err_t gpio_ret = plat_gpio_read(s_key_gpio[index], &sample);
        if (PLATFORM_ERR_OK != gpio_ret) {
            if (0U == s_gpio_error_logged[index]) {
                plat_log_e("SW%u (KEY%u) read failed, ret=%d",
                           (unsigned int)(index + BOARD_POLL_FIRST_SW),
                           (unsigned int)(index + BOARD_POLL_FIRST_KEY), (int)gpio_ret);
                s_gpio_error_logged[index] = 1U;
            }
            continue;
        }
        s_gpio_error_logged[index] = 0U;

        button_event_t        event = BUTTON_EVENT_NONE;
        const button_status_t ret   = button_update(&s_buttons[index],
                                                    (uint8_t)(PLAT_GPIO_RESET == sample), now_ms,
                                                    &event);
        if (BUTTON_STATUS_OK != ret) {
            plat_log_e("SW%u (KEY%u) update failed, ret=%d",
                       (unsigned int)(index + BOARD_POLL_FIRST_SW),
                       (unsigned int)(index + BOARD_POLL_FIRST_KEY), (int)ret);
            s_button_ready[index] = 0U;
            continue;
        }
        board_poll_dispatch_key(index, event, now_ms);
    }
}

static void board_poll_task(void *p_context) {
    (void)p_context;
    board_poll_keys_init(plat_tick_get_ms());

    for (;;) {
        /* Keep board sampling short. Slower checks can gate on elapsed time;
         * long operations belong in their own worker. */
        if (NULL != pf_irq_poll) {
            pf_irq_poll();
        }
        sd_card_presence_app_poll();

        const uint32_t now_ms       = plat_tick_get_ms();
        uint32_t       media_events = 0U;
        if (pdTRUE != xTaskNotifyWait(0U, UINT32_MAX, &media_events, 0U)) {
            media_events = 0U;
        }
        board_media_app_poll(media_events, now_ms);
        board_poll_keys(now_ms);

        vTaskDelay(pdMS_TO_TICKS(BOARD_POLL_PERIOD_MS));
    }
}

/* exported functions ---------------------------------------------------------------------------*/
void board_poll_app_prepare(uint8_t volume_level) {
    plat_log_i("Board keys: SW3/SW4 click=volume, "
               "hold SW3=media import selection, hold SW4=OTA selection");
    plat_log_i("Board keys: double-click SW3=QSPI MP3 id 1, SW4=id 2");
    s_volume_level           = volume_level;
    s_volume_lock            = xSemaphoreCreateMutexStatic(&s_volume_lock_storage);
    const platform_err_t ret = (NULL != s_volume_lock) ? board_poll_volume_init() : PLATFORM_ERR_HW;
    plat_log_i("Audio volume service init ret=%d, volume level=%u", (int)ret,
               (unsigned int)s_volume_level);
}

platform_err_t board_poll_app_volume_set(uint8_t level) {
    if (level > AUDIO_VOLUME_SERVICE_LEVEL_MAX) {
        return PLATFORM_ERR_PARAM;
    }
    if ((NULL == s_volume_lock) || (pdTRUE != xSemaphoreTake(s_volume_lock, 0U))) {
        return PLATFORM_ERR_BUSY;
    }
    platform_err_t ret = (0U != s_volume_ready) ? PLATFORM_ERR_OK : board_poll_volume_init();
    if (PLATFORM_ERR_OK == ret) {
        ret = audio_volume_service_level_set(&s_volume_service, level, BOARD_POLL_I2C_TIMEOUT_MS);
        if (PLATFORM_ERR_OK == ret) {
            s_volume_level = level;
        } else {
            s_volume_ready = 0U;
        }
    }
    (void)xSemaphoreGive(s_volume_lock);
    return ret;
}

platform_err_t board_poll_app_volume_get(uint8_t *p_level) {
    if (NULL == p_level) {
        return PLATFORM_ERR_PARAM;
    }
    if ((NULL == s_volume_lock) || (pdTRUE != xSemaphoreTake(s_volume_lock, 0U))) {
        return PLATFORM_ERR_BUSY;
    }
    const platform_err_t ret = audio_volume_service_level_get(&s_volume_service, p_level);
    (void)xSemaphoreGive(s_volume_lock);
    return ret;
}

uint8_t board_poll_app_start(board_poll_hook_t pf_gpio_poll) {
    if (NULL == p_poll_task) {
        pf_irq_poll = pf_gpio_poll;
        p_poll_task = xTaskCreateStatic(board_poll_task, "board_poll", BOARD_POLL_STACK_WORDS, NULL,
                                        tskIDLE_PRIORITY, s_task_stack, &s_task_tcb);
    }
    return NULL != p_poll_task;
}

void board_poll_app_post_media_events(uint32_t events) {
    if (NULL != p_poll_task) {
        /* eSetBits merges pending results; it does not wait for the poll task. */
        (void)xTaskNotify(p_poll_task, events, eSetBits);
    }
}

/* end of file ----------------------------------------------------------------------------------*/
