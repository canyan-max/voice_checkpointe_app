/* add user code begin Header */
/**
  ******************************************************************************
  * File Name          : freertos_app.c
  * Description        : Code for freertos applications
  */
/* add user code end Header */

/* Includes ------------------------------------------------------------------*/
#include "freertos_app.h"
#include "usb_app.h"

/* private includes ----------------------------------------------------------*/
/* add user code begin private includes */
#include "plat_log.h"
#include "plat_gpio.h"
#include "plat_sys.h"
#include "board_resources.h"
#include "board_media_app.h"
#include "board_poll_app.h"
#include "tf_upgrade_port.h"
#include "usb_upgrade_port.h"
#include "audio_import_app.h"
#include "audio_playback_app.h"
#include "voice_presentation_app.h"
#include "remote_modem_app.h"
#include "sd_card_presence_app.h"
#include "bsp_rs485.h"
#include "comm_app.h"
#include "checkpoint_config.h"
#include "checkpoint_config_storage.h"
#include "proto_checkpoint.h"
#include "semphr.h"
#include "firmware_upgrade_app.h"
/* add user code end private includes */

/* private typedef -----------------------------------------------------------*/
/* add user code begin private typedef */
/* add user code end private typedef */

/* private define ------------------------------------------------------------*/
/* add user code begin private define */
#define START_TEST_4G_ENABLED               (0U)
#define CHECKPOINT_FLASH_TIMEOUT_MS         (100U)
#define CHECKPOINT_SAVE_QUIET_MS            (250U)
#define CHECKPOINT_SAVE_RETRY_MS           (1000U)
#define CHECKPOINT_PIR_MIN_INTERVAL_MS       (2000U)

/* add user code end private define */

/* private macro -------------------------------------------------------------*/
/* add user code begin private macro */

/* add user code end private macro */

/* private variables ---------------------------------------------------------*/
/* add user code begin private variables */

/* Bound to the COMM task at startup; callbacks are its only runtime callers. */
static checkpoint_config_t s_checkpoint_config;
static uint8_t s_checkpoint_storage_ready;
static StaticSemaphore_t s_qspi_lock_storage;
static SemaphoreHandle_t p_qspi_lock;
static uint8_t s_checkpoint_save_pending;
/* Protected by the QSPI mutex; the imported file is loaded on reboot. */
static uint8_t s_checkpoint_imported;
static uint32_t s_checkpoint_save_since_ms;
static uint32_t s_checkpoint_save_wait_ms;

/* add user code end private variables */

/* private function prototypes --------------------------------------------*/
/* add user code begin function prototypes */

/* add user code end function prototypes */

/* private user code ---------------------------------------------------------*/
/* add user code begin 0 */
_Static_assert(PROTO_CHECKPOINT_DISPLAY_TEXT_MAX_BYTES == CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES,
               "Protocol and configuration caption limits must match");
_Static_assert(AUDIO_PLAYBACK_APP_CAPTION_MAX_BYTES >= CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES,
               "Playback caption capacity is too small");
_Static_assert(PROTO_CHECKPOINT_VOLUME_MAX == CHECKPOINT_CONFIG_VOLUME_MAX,
               "Protocol and configuration volume limits must match");

static uint8_t checkpoint_qspi_try_lock(void);
static void checkpoint_qspi_unlock(void);

/* Called by the media worker with the QSPI mutex held. */
static uint8_t checkpoint_import_save(const uint8_t *p_data, uint32_t size) {
    const storage_filesystem_service_ret_t ret =
        checkpoint_config_storage_import(p_data, size);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        plat_log_w("CONFIG_IMPORT failed: ret=%d, previous configuration kept", (int)ret);
        return 0U;
    }
    s_checkpoint_imported = 1U;
    plat_log_i("CONFIG_IMPORT saved: reboot to apply");
    return 1U;
}

static void checkpoint_storage_init(void)
{
  s_checkpoint_config.device_id = PROTO_CHECKPOINT_DEFAULT_ID;
  s_checkpoint_config.voice_repeat = CHECKPOINT_CONFIG_VOICE_REPEAT_DEFAULT;
  s_checkpoint_config.display_repeat = CHECKPOINT_CONFIG_DISPLAY_REPEAT_DEFAULT;
  s_checkpoint_config.pir_enabled = CHECKPOINT_CONFIG_PIR_ENABLED_DEFAULT;
  s_checkpoint_config.pir_item_number = CHECKPOINT_CONFIG_PIR_ITEM_DEFAULT;
  s_checkpoint_config.led_mode = CHECKPOINT_CONFIG_LED_MODE_DEFAULT;
  s_checkpoint_config.volume_level = CHECKPOINT_CONFIG_VOLUME_DEFAULT;
  s_checkpoint_config.features = CHECKPOINT_CONFIG_FEATURE_DEFAULT;
  uint8_t formatted = 0U;
  storage_filesystem_service_ret_t ret =
      storage_filesystem_service_init(CHECKPOINT_FLASH_TIMEOUT_MS, &formatted);
  if(STORAGE_FILESYSTEM_SERVICE_RET_OK != ret)
  {
    plat_log_w("Checkpoint QSPI mount failed: ret=%d, defaults active", (int)ret);
    return;
  }
  s_checkpoint_storage_ready = 1U;
  ret = checkpoint_config_storage_load(&s_checkpoint_config);
  if(STORAGE_FILESYSTEM_SERVICE_RET_OK == ret)
  {
    plat_log_i("Checkpoint QSPI loaded: id=%02X stack_free=%lu words",
               (unsigned int)s_checkpoint_config.device_id,
               (unsigned long)uxTaskGetStackHighWaterMark(NULL));
  }
  else if(STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND == ret)
  {
    plat_log_i("Checkpoint QSPI no config: defaults active, formatted=%u stack_free=%lu words",
               (unsigned int)formatted, (unsigned long)uxTaskGetStackHighWaterMark(NULL));
  }
  else
  {
    plat_log_w("Checkpoint QSPI load failed: ret=%d, defaults active", (int)ret);
  }
}

static platform_err_t checkpoint_config_mark_changed(platform_err_t ret)
{
  if((PLATFORM_ERR_OK == ret) && (0U != s_checkpoint_storage_ready))
  {
    s_checkpoint_save_pending = 1U;
    s_checkpoint_save_since_ms = plat_tick_get_ms();
    s_checkpoint_save_wait_ms = CHECKPOINT_SAVE_QUIET_MS;
  }
  return ret;
}

static void checkpoint_comm_device_id_changed(void *p_context, uint8_t device_id)
{
  checkpoint_config_t *p_config = p_context;
  if(NULL != p_config)
  {
    p_config->device_id = device_id;
    (void)checkpoint_config_mark_changed(PLATFORM_ERR_OK);
  }
}

static void checkpoint_comm_config_poll(void *p_context)
{
  checkpoint_config_t *p_config = p_context;
  uint8_t volume_level = 0U;
  if ((NULL != p_config) && (0U != s_checkpoint_storage_ready) &&
      (PLATFORM_ERR_OK == board_poll_app_volume_get(&volume_level)) &&
      (p_config->volume_level != volume_level))
  {
    p_config->volume_level = volume_level;
    (void)checkpoint_config_mark_changed(PLATFORM_ERR_OK);
  }
  if((NULL == p_config) || (0U == s_checkpoint_save_pending))
  {
    return;
  }
  const uint32_t now_ms = plat_tick_get_ms();
  if((uint32_t)(now_ms - s_checkpoint_save_since_ms) < s_checkpoint_save_wait_ms)
  {
    return;
  }

  if (NULL == p_qspi_lock || pdTRUE != xSemaphoreTake(p_qspi_lock, 0U))
  {
    return;
  }
  if (0U != s_checkpoint_imported)
  {
    s_checkpoint_save_pending = 0U;
    (void)xSemaphoreGive(p_qspi_lock);
    plat_log_w("Checkpoint save deferred: reboot to apply imported configuration");
    return;
  }
  const storage_filesystem_service_ret_t ret = checkpoint_config_storage_save(p_config);
  (void)xSemaphoreGive(p_qspi_lock);
  const uint32_t done_ms = plat_tick_get_ms();
  if(STORAGE_FILESYSTEM_SERVICE_RET_OK == ret)
  {
    s_checkpoint_save_pending = 0U;
    plat_log_i("Checkpoint QSPI saved: id=%02X took=%lu ms stack_free=%lu words",
               (unsigned int)p_config->device_id, (unsigned long)(done_ms - now_ms),
               (unsigned long)uxTaskGetStackHighWaterMark(NULL));
  }
  else
  {
    s_checkpoint_save_since_ms = done_ms;
    s_checkpoint_save_wait_ms = CHECKPOINT_SAVE_RETRY_MS;
    plat_log_w("Checkpoint QSPI save failed: ret=%d, retry scheduled", (int)ret);
  }
}

static platform_err_t checkpoint_comm_voice_set(void *p_context,
                                                uint8_t item_number,
                                                const uint8_t *p_text,
                                                uint16_t text_size)
{
  return checkpoint_config_mark_changed(
      checkpoint_config_voice_set(p_context, item_number, p_text, text_size));
}

static platform_err_t checkpoint_comm_voice_repeat_set(void *p_context,
                                                       uint8_t repeat_count)
{
  return checkpoint_config_mark_changed(
      checkpoint_config_voice_repeat_set(p_context, repeat_count));
}

static platform_err_t checkpoint_comm_display_set(void *p_context,
                                                  uint8_t item_number,
                                                  const uint8_t *p_text,
                                                  uint16_t text_size)
{
  return checkpoint_config_mark_changed(
      checkpoint_config_display_set(p_context, item_number, p_text, text_size));
}

static platform_err_t checkpoint_comm_display_repeat_set(void *p_context,
                                                         uint8_t repeat_count)
{
  return checkpoint_config_mark_changed(
      checkpoint_config_display_repeat_set(p_context, repeat_count));
}

static platform_err_t checkpoint_play_item(const checkpoint_config_t *p_config,
                                           uint8_t item_number,
                                           audio_playback_origin_t origin)
{
  const checkpoint_item_config_t *p_item =
      checkpoint_config_item_get(p_config, item_number);

  if((NULL == p_item) || (0U == p_item->voice_text_size))
  {
    return PLATFORM_ERR_PARAM;
  }

  const audio_playback_voice_request_t request =
  {
    .encoding = BSP_VOICE_SYNTHESIS_ENCODING_GBK,
    .p_text = p_item->voice_text,
    .text_size = p_item->voice_text_size,
    .repeat_count = p_config->voice_repeat,
    .p_caption_gbk = p_item->display_text,
    .caption_size = p_item->display_text_size,
    .caption_cycles = (0U == p_config->display_repeat) ? 1U : p_config->display_repeat,
    .origin = origin
  };
  return audio_playback_app_voice_request(&request);
}

static platform_err_t checkpoint_comm_play(void *p_context, uint8_t item_number)
{
  return checkpoint_play_item(p_context, item_number, AUDIO_PLAYBACK_ORIGIN_COMM);
}

static platform_err_t checkpoint_comm_stop(void *p_context)
{
  (void)p_context;
  return audio_playback_app_stop();
}

/* ISR owns the counters. COMM consumes PIR edges; the board test reports both inputs. */
static volatile uint32_t gpio_irq_test_count[2];
static uint32_t s_pir_edge_consumed;
static uint32_t s_pir_last_accepted_ms;
static uint8_t s_pir_edge_accepted;
static uint32_t gpio_irq_test_reported[2];
static const plat_gpio_id_t gpio_irq_test_ids[2] =
{
  BOARD_GPIO_ALARM_IN, BOARD_GPIO_PIR_IN
};
static const char *const gpio_irq_test_names[2] =
{
  "ALARM_IN PD7", "PIR_IN PC10"
};

static void gpio_irq_test_callback(plat_gpio_id_t id)
{
  if(id == BOARD_GPIO_ALARM_IN)
    gpio_irq_test_count[0]++;
  else if(id == BOARD_GPIO_PIR_IN)
    gpio_irq_test_count[1]++;
}

static platform_err_t checkpoint_comm_pir_enable_set(void *p_context, uint8_t enabled)
{
  checkpoint_config_t *p_config = p_context;
  if(NULL == p_config)
  {
    return PLATFORM_ERR_PARAM;
  }

  const uint8_t was_enabled = p_config->pir_enabled;
  const platform_err_t ret = checkpoint_config_pir_enable_set(p_config, enabled);
  if((PLATFORM_ERR_OK == ret) && (0U == was_enabled) && (0U != enabled))
  {
    /* Ignore edges from before PIR was enabled. Only the ISR updates the counter. */
    s_pir_edge_consumed = gpio_irq_test_count[1U];
    s_pir_edge_accepted = 0U;
  }
  return (was_enabled != enabled) ? checkpoint_config_mark_changed(ret) : ret;
}

static platform_err_t checkpoint_comm_pir_item_set(void *p_context, uint8_t item_number)
{
  return checkpoint_config_mark_changed(checkpoint_config_pir_item_set(p_context, item_number));
}

static platform_err_t checkpoint_comm_setting_get(void *p_context, uint8_t command,
                                                  uint8_t *p_value)
{
  const checkpoint_config_t *p_config = p_context;
  if ((NULL == p_config) || (NULL == p_value))
  {
    return PLATFORM_ERR_PARAM;
  }
  switch (command)
  {
    case PROTO_CHECKPOINT_PIR_ENABLE: *p_value = p_config->pir_enabled; break;
    case PROTO_CHECKPOINT_PIR_ITEM: *p_value = p_config->pir_item_number; break;
    case PROTO_CHECKPOINT_VOICE_REPEAT: *p_value = p_config->voice_repeat; break;
    case PROTO_CHECKPOINT_DISPLAY_REPEAT: *p_value = p_config->display_repeat; break;
    case PROTO_CHECKPOINT_PLAY: *p_value = audio_playback_app_is_playing(); break;
    case PROTO_CHECKPOINT_LED_MODE: *p_value = p_config->led_mode; break;
    case PROTO_CHECKPOINT_VOLUME: return board_poll_app_volume_get(p_value);
    case PROTO_CHECKPOINT_FEATURES: *p_value = p_config->features; break;
    default: return PLATFORM_ERR_PARAM;
  }
  return PLATFORM_ERR_OK;
}

static platform_err_t checkpoint_comm_output_setting_set(void *p_context, uint8_t command,
                                                         uint8_t value)
{
  checkpoint_config_t *p_config = p_context;
  if (NULL == p_config)
  {
    return PLATFORM_ERR_PARAM;
  }
  switch (command)
  {
    case PROTO_CHECKPOINT_LED_MODE:
      if (value > 1U)
      {
        return PLATFORM_ERR_PARAM;
      }
      p_config->led_mode = value;
      break;
    case PROTO_CHECKPOINT_VOLUME:
    {
      const platform_err_t ret = board_poll_app_volume_set(value);
      if (PLATFORM_ERR_OK != ret)
      {
        return ret;
      }
      p_config->volume_level = value;
      break;
    }
    case PROTO_CHECKPOINT_FEATURES:
      if (value > 0x0FU)
      {
        return PLATFORM_ERR_PARAM;
      }
      p_config->features = (uint8_t)(value & CHECKPOINT_CONFIG_FEATURE_DEFAULT);
      break;
    default:
      return PLATFORM_ERR_PARAM;
  }
  audio_playback_app_outputs_set(p_config->features, p_config->led_mode);
  return checkpoint_config_mark_changed(PLATFORM_ERR_OK);
}

static void checkpoint_comm_pir_poll(void *p_context)
{
  const checkpoint_config_t *p_config = p_context;
  const uint32_t edge_count = gpio_irq_test_count[1U];
  if((NULL == p_config) || (edge_count == s_pir_edge_consumed))
  {
    return;
  }

  /* Coalesce edges between polls; do not retry a rejected request. */
  s_pir_edge_consumed = edge_count;
  if(0U != p_config->pir_enabled)
  {
    const uint32_t now_ms = plat_tick_get_ms();
    if((0U != s_pir_edge_accepted) &&
       ((uint32_t)(now_ms - s_pir_last_accepted_ms) < CHECKPOINT_PIR_MIN_INTERVAL_MS))
    {
      return;
    }

    /* Ignored edges do not extend the window, even if the player is busy. */
    s_pir_last_accepted_ms = now_ms;
    s_pir_edge_accepted = 1U;
    const uint8_t item_number = p_config->pir_item_number;
    const platform_err_t ret = checkpoint_play_item(p_config, item_number,
                                                    AUDIO_PLAYBACK_ORIGIN_PIR);
    if(PLATFORM_ERR_OK == ret)
    {
      plat_log_i("PIR falling edge, voice enqueued: item=%u stack_free=%lu words",
                 (unsigned int)item_number,
                 (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    }
    else
    {
      plat_log_w("PIR falling edge, voice not enqueued: item=%u ret=%d",
                 (unsigned int)item_number, (int)ret);
    }
  }
}

static void gpio_irq_test_init(void)
{
  unsigned int index;
  platform_err_t result;

  for(index = 0U; index < 2U; index++)
  {
    result = plat_gpio_irq_disable(gpio_irq_test_ids[index]);
    if(result == PLATFORM_ERR_OK)
      result = plat_gpio_set_irq_callback(gpio_irq_test_ids[index],
                                           gpio_irq_test_callback);
    if(result == PLATFORM_ERR_OK)
      result = plat_gpio_irq_enable(gpio_irq_test_ids[index]);
    if(result == PLATFORM_ERR_OK)
      plat_log_i("EXTI_TEST ready: %s falling edge", gpio_irq_test_names[index]);
    else
      plat_log_e("EXTI_TEST init failed: %s ret=%d",
                 gpio_irq_test_names[index], (int)result);
  }
}

static void gpio_irq_test_poll(void)
{
  uint32_t snapshot[2];
  uint32_t delta;
  unsigned int index;

  /* Priority-5 EXINTs are masked only during this two-word snapshot. */
  taskENTER_CRITICAL();
  snapshot[0] = gpio_irq_test_count[0];
  snapshot[1] = gpio_irq_test_count[1];
  taskEXIT_CRITICAL();

  for(index = 0U; index < 2U; index++)
  {
    delta = snapshot[index] - gpio_irq_test_reported[index];
    if(delta != 0U)
    {
      gpio_irq_test_reported[index] = snapshot[index];
      plat_log_i("EXTI_TEST %s falling: delta=%lu total=%lu stack_free=%lu words",
                 gpio_irq_test_names[index], (unsigned long)delta,
                 (unsigned long)snapshot[index],
                 (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    }
  }
}

static uint8_t checkpoint_qspi_try_lock(void)
{
  return NULL != p_qspi_lock && pdTRUE == xSemaphoreTake(p_qspi_lock, 0U);
}

static void checkpoint_qspi_unlock(void)
{
  (void)xSemaphoreGive(p_qspi_lock);
}

/* add user code end 0 */

/* task handler */
TaskHandle_t start_test_tasks_handle;

/* Idle task control block and stack */
static StackType_t idle_task_stack[configMINIMAL_STACK_SIZE];
static StackType_t timer_task_stack[configTIMER_TASK_STACK_DEPTH];

static StaticTask_t idle_task_tcb;
static StaticTask_t timer_task_tcb;

/* External Idle and Timer task static memory allocation functions */
extern void vApplicationGetIdleTaskMemory( StaticTask_t ** ppxIdleTaskTCBBuffer, StackType_t ** ppxIdleTaskStackBuffer, uint32_t *pulIdleTaskStackSize );
extern void vApplicationGetTimerTaskMemory( StaticTask_t ** ppxTimerTaskTCBBuffer, StackType_t ** ppxTimerTaskStackBuffer, uint32_t * pulTimerTaskStackSize );

/*
  vApplicationGetIdleTaskMemory gets called when configSUPPORT_STATIC_ALLOCATION
  equals to 1 and is required for static memory allocation support.
*/
void vApplicationGetIdleTaskMemory( StaticTask_t ** ppxIdleTaskTCBBuffer, StackType_t ** ppxIdleTaskStackBuffer, uint32_t *pulIdleTaskStackSize )
{
  *ppxIdleTaskTCBBuffer = &idle_task_tcb;
  *ppxIdleTaskStackBuffer = &idle_task_stack[0];
  *pulIdleTaskStackSize = (uint32_t)configMINIMAL_STACK_SIZE;
}
/*
  vApplicationGetTimerTaskMemory gets called when configSUPPORT_STATIC_ALLOCATION
  equals to 1 and is required for static memory allocation support.
*/
void vApplicationGetTimerTaskMemory( StaticTask_t ** ppxTimerTaskTCBBuffer, StackType_t ** ppxTimerTaskStackBuffer, uint32_t * pulTimerTaskStackSize )
{
  *ppxTimerTaskTCBBuffer = &timer_task_tcb;
  *ppxTimerTaskStackBuffer = &timer_task_stack[0];
  *pulTimerTaskStackSize = (uint32_t)configTIMER_TASK_STACK_DEPTH;
}

void vApplicationIdleHook( void )
{
  /* vApplicationIdleHook() will only be called if configUSE_IDLE_HOOK is set
   to 1 in FreeRTOSConfig.h. It will be called on each iteration of the idle
   task. It is essential that code added to this hook function never attempts
   to block in any way (for example, call xQueueReceive() with a block time
   specified, or call vTaskDelay()). If the application makes use of the
   vTaskDelete() API function (as this demo application does) then it is also
   important that vApplicationIdleHook() is permitted to return to its calling
   function, because it is the responsibility of the idle task to clean up
   memory allocated by the kernel to any task that has since been deleted. */
   
/* add user code begin vApplicationIdleHook */

/* add user code end vApplicationIdleHook */
}

void vApplicationTickHook( void )
{
  /* This function will be called by each tick interrupt if
   configUSE_TICK_HOOK is set to 1 in FreeRTOSConfig.h. User code can be
   added here, but the tick hook is called from an interrupt context, so
   code must not attempt to block, and only the interrupt safe FreeRTOS API
   functions can be used (those that end in FromISR()). */

/* add user code begin vApplicationTickHook */

/* add user code end vApplicationTickHook */
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
  /* Run time stack overflow checking is performed if
   configCHECK_FOR_STACK_OVERFLOW is defined to 1 or 2. This hook function is
   called if a stack overflow is detected. */

/* add user code begin vApplicationStackOverflowHook */

/* add user code end vApplicationStackOverflowHook */
}

/* add user code begin 1 */

/* add user code end 1 */

/**
  * @brief  initializes all task.
  * @param  none
  * @retval none
  */
void freertos_task_create(void)
{
  /* create start_test_tasks task */
  xTaskCreate(start_or_test_f,
              "start_test_tasks",
              1536,
              NULL,
              0,
              &start_test_tasks_handle);
}

/**
  * @brief  freertos init and begin run.
  * @param  none
  * @retval none
  */
void wk_freertos_init(void)
{
  /* add user code begin freertos_init 0 */

  /* add user code end freertos_init 0 */

  /* enter critical */
  taskENTER_CRITICAL();

  freertos_task_create();
	
  /* add user code begin freertos_init 1 */

  /* add user code end freertos_init 1 */

  /* exit critical */
  taskEXIT_CRITICAL();

  /* start scheduler */
  vTaskStartScheduler();
}

/**
  * @brief start_test_tasks function.
  * @param  none
  * @retval none
  */
void start_or_test_f(void *pvParameters)
{
  /* add user code begin start_or_test_f 0 */
  (void)pvParameters;

  /* add user code end start_or_test_f 0 */

  /* add user code begin start_or_test_f 2 */
  const platform_err_t log_ret = plat_log_init();
  plat_log_e("NEWAPP");
//  plat_log_e("OLDAPP");
  gpio_irq_test_init();
  p_qspi_lock = xSemaphoreCreateMutexStatic(&s_qspi_lock_storage);
  if (NULL == p_qspi_lock)
  {
    plat_log_e("QSPI lock unavailable");
  }
  checkpoint_storage_init();
  if (0U != s_checkpoint_storage_ready)
  {
    audio_import_app_log_catalog();
  }
  if (0U != s_checkpoint_storage_ready && NULL != p_qspi_lock)
  {
    const firmware_upgrade_lock_t upgrade_lock =
    {
      .pf_try_lock = checkpoint_qspi_try_lock,
      .pf_unlock = checkpoint_qspi_unlock
    };
    firmware_upgrade_app_init(&upgrade_lock);
  }
  plat_log_i("TF_CD_TEST app init ret=%d, debounce=50 ms",
             (int)sd_card_presence_app_init());
  sd_card_presence_app_poll();
  plat_log_i("Audio MP3 application start, log_init=%d", (int32_t)log_ret);
  board_poll_app_prepare(s_checkpoint_config.volume_level);
  audio_playback_app_outputs_set(s_checkpoint_config.features, s_checkpoint_config.led_mode);
  const platform_err_t presentation_ret = voice_presentation_app_init();
  plat_log_i("Voice presentation app init=%d, idle display/LEDs=off",
             (int32_t)presentation_ret);
  const platform_err_t app_ret =
      audio_playback_app_init((0U != s_checkpoint_storage_ready) ? p_qspi_lock : NULL);
  if (PLATFORM_ERR_OK != app_ret)
  {
    plat_log_e("Audio player startup failed: ret=%d", (int)app_ret);
  }
  {
    const comm_app_io_t comm_io =
    {
      .pf_init = bsp_rs485_init,
      .pf_receive = bsp_rs485_poll,
      .pf_send = bsp_rs485_send,
      .pf_get_rx_progress = bsp_rs485_get_rx_progress
    };
    const comm_app_actions_t comm_actions =
    {
      .p_context = &s_checkpoint_config,
      .pf_voice_set = checkpoint_comm_voice_set,
      .pf_voice_repeat_set = checkpoint_comm_voice_repeat_set,
      .pf_display_set = checkpoint_comm_display_set,
      .pf_display_repeat_set = checkpoint_comm_display_repeat_set,
      .pf_play = checkpoint_comm_play,
      .pf_stop = checkpoint_comm_stop,
      .pf_pir_enable_set = checkpoint_comm_pir_enable_set,
      .pf_pir_item_set = checkpoint_comm_pir_item_set,
      .pf_setting_get = checkpoint_comm_setting_get,
      .pf_output_setting_set = checkpoint_comm_output_setting_set,
      .pf_pir_poll = checkpoint_comm_pir_poll,
      .pf_device_id_changed = checkpoint_comm_device_id_changed,
      .pf_config_poll = checkpoint_comm_config_poll
    };
    s_pir_edge_consumed = gpio_irq_test_count[1U];
    const platform_err_t comm_ret = comm_app_init(&comm_io, &comm_actions,
                                                  s_checkpoint_config.device_id);
    if (PLATFORM_ERR_OK != comm_ret)
      plat_log_e("COMM startup failed: ret=%d", (int)comm_ret);
  }
#if START_TEST_4G_ENABLED
  {
    const remote_modem_app_io_t modem_io = {NULL, NULL, 1U};
    plat_log_i("4G application init=%d, test: newline echo enabled",
               (int32_t)remote_modem_app_init(&modem_io));
  }
#endif
  {
    const board_media_io_t media_io =
    {
      .pf_usb_host_poll = wk_usb_app_task,
      .tf_upgrade = {tf_upgrade_port_request, tf_upgrade_port_poll, tf_upgrade_port_is_active},
      .usb_upgrade = {usb_upgrade_port_request, usb_upgrade_port_poll, usb_upgrade_port_is_active},
      .usb_import =
      {
        .p_name = "USB",
        .volume = 1U,
        .pf_acquire = usb_upgrade_port_media_acquire,
        .pf_present = usb_upgrade_port_media_present,
        .pf_release = usb_upgrade_port_media_release
      },
      .pf_post_events = board_poll_app_post_media_events
    };
    const audio_import_app_lock_t import_lock =
    {
      .pf_try_lock = checkpoint_qspi_try_lock,
      .pf_unlock = checkpoint_qspi_unlock
    };
    const uint8_t import_ready = (0U != s_checkpoint_storage_ready && NULL != p_qspi_lock);
    if (0U == board_media_app_start(&media_io,
                                    (0U != import_ready) ? &import_lock : NULL,
                                    checkpoint_import_save))
    {
      plat_log_e("Board media task unavailable");
    }
  }
  /* Key input can submit media requests once the media App has been started. */
  if (0U == board_poll_app_start(gpio_irq_test_poll))
  {
    plat_log_e("Board poll task unavailable");
  }

  plat_log_i("Startup complete: stack_free=%lu words",
             (unsigned long)uxTaskGetStackHighWaterMark(NULL));
  start_test_tasks_handle = NULL;
  vTaskDelete(NULL);

  /* add user code end start_or_test_f 2 */

  /* Infinite loop */
  while(1)
  {
    /* when use usb,the function wk_usb_app_task() will be generated,
       which is the usb application layer code that users can improve themselves */
    wk_usb_app_task();

  /* add user code begin start_or_test_f 1 */
  /* add user code end start_or_test_f 1 */
  }
}


/* add user code begin 2 */

/* add user code end 2 */

