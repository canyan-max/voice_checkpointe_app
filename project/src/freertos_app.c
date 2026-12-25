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
#include "log_uart_port.h"
#include "wifi_app.h"
#include "bsp_edge_input.h"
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
#include "checkpoint_runtime.h"
#include "checkpoint_persist_app.h"
#include "qspi_access_port.h"
#include "i2c_access_port.h"
#include "eeprom_slot_bench_app.h"
#include "firmware_upgrade_app.h"
/* add user code end private includes */

/* private typedef -----------------------------------------------------------*/
/* add user code begin private typedef */
/* add user code end private typedef */

/* private define ------------------------------------------------------------*/
/* add user code begin private define */
#define START_MODEM_ENABLED                 (1U) /* Disable AT traffic for power measurements. */
#define START_EEPROM_SLOT_BENCH             (0U) /* 1=half, 2=recover, 3=verify. */
#define START_WIFI_ENABLED                  (1U) /* UART5 is owned by the Wi-Fi task. */

/* add user code end private define */

/* private macro -------------------------------------------------------------*/
/* add user code begin private macro */

/* add user code end private macro */

/* private variables ---------------------------------------------------------*/
/* add user code begin private variables */

/* add user code end private variables */

/* private function prototypes --------------------------------------------*/
/* add user code begin function prototypes */

/* add user code end function prototypes */

/* private user code ---------------------------------------------------------*/
/* add user code begin 0 */
static const qspi_access_t *startup_storage_init(uint8_t eeprom_ready) {
    const qspi_access_t *p_access = qspi_access_port_init();
    if (NULL == p_access) {
        plat_log_e("QSPI lock unavailable");
    }
    if (0U == checkpoint_runtime_init(eeprom_ready)) {
        return NULL;
    }
    audio_import_app_log_catalog();
    if (NULL != p_access) {
        firmware_upgrade_app_init(p_access);
    }
    return p_access;
}

static void startup_tf_presence_init(void) {
    plat_log_i("TF_CD_TEST app init ret=%d, debounce=50 ms",
               (int)sd_card_presence_app_init());
    sd_card_presence_app_poll();
}

static void startup_audio_init(const qspi_access_t *p_access) {
    plat_log_i("Audio MP3 application start");
    checkpoint_runtime_apply_startup_settings();
    const platform_err_t presentation_ret = voice_presentation_app_init();
    plat_log_i("Voice presentation app init=%d, idle display/LEDs=off",
               (int32_t)presentation_ret);
    const platform_err_t app_ret = audio_playback_app_init(p_access);
    if (PLATFORM_ERR_OK != app_ret) {
        plat_log_e("Audio player startup failed: ret=%d", (int)app_ret);
    }
}

static void startup_comm_start(void) {
    const comm_app_io_t master_io = {
        .pf_init = bsp_rs485_master_init,
        .pf_receive = bsp_rs485_master_poll,
        .pf_get_rx_progress = bsp_rs485_master_get_rx_progress,
        .pf_send_start = bsp_rs485_master_send_it,
        .pf_send_abort = bsp_rs485_master_send_it_abort
    };
    const platform_err_t master_ret = comm_app_master_init(&master_io);
    if (PLATFORM_ERR_OK != master_ret) {
        plat_log_e("RS485 master startup failed: ret=%d", (int)master_ret);
    }
    const comm_app_io_t comm_io = {
        .pf_init = bsp_rs485_init,
        .pf_receive = bsp_rs485_poll,
        .pf_get_rx_progress = bsp_rs485_get_rx_progress,
        .pf_send_start = bsp_rs485_send_it,
        .pf_send_abort = bsp_rs485_send_it_abort
    };
    const platform_err_t comm_ret = checkpoint_runtime_comm_start(&comm_io);
    if (PLATFORM_ERR_OK != comm_ret) {
        plat_log_e("COMM startup failed: ret=%d", (int)comm_ret);
    }
}

#if START_MODEM_ENABLED
static void startup_modem_start(void) {
    const remote_modem_app_io_t modem_io = {
        .pf_modbus_read = comm_app_energy_read,
        .pf_file_receive = remote_file_app_receive,
        .pf_file_active = remote_file_app_modem_is_active,
        .pf_checkpoint = checkpoint_runtime_request,
        .pf_checkpoint_id = checkpoint_runtime_device_id
    };
    plat_log_i("4G application init=%d", (int32_t)remote_modem_app_init(&modem_io));
}
#endif

static void startup_media_start(const qspi_access_t *p_access) {
    const board_media_io_t media_io = {
        .pf_usb_host_poll = wk_usb_app_task,
        .tf_upgrade = {tf_upgrade_port_request, tf_upgrade_port_poll, tf_upgrade_port_is_active},
        .usb_upgrade = {usb_upgrade_port_request, usb_upgrade_port_poll, usb_upgrade_port_is_active},
        .usb_import = {
            .p_name = "USB",
            .volume = 1U,
            .pf_acquire = usb_upgrade_port_media_acquire,
            .pf_present = usb_upgrade_port_media_present,
            .pf_release = usb_upgrade_port_media_release
        },
        .pf_post_events = board_poll_app_post_media_events,
#if START_MODEM_ENABLED
        .pf_remote_send = remote_modem_app_send_notify,
#endif
#if START_WIFI_ENABLED
        .pf_wifi_file_send = wifi_app_file_send,
#endif
    };
    if (0U == board_media_app_start(&media_io, p_access, checkpoint_persist_app_import)) {
        plat_log_e("Board media task unavailable");
    }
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
#if !START_WIFI_ENABLED
  (void)board_log_start();
#endif
  const platform_err_t i2c_ret = i2c_access_port_init();
  if (PLATFORM_ERR_OK != i2c_ret)
  {
    plat_log_e("Shared I2C lock init failed: ret=%d", (int)i2c_ret);
    plat_log_e("Shared I2C lock init failed: ret=%d", (int)i2c_ret);
  }
#if START_EEPROM_SLOT_BENCH
  if (PLATFORM_ERR_OK == i2c_ret)
  {
    eeprom_slot_bench_app_run(START_EEPROM_SLOT_BENCH);
  }
  else
  {
    plat_log_e("E2P_SLOT FAIL I2C unavailable");
  }
#endif
  const platform_err_t pir_irq_ret = bsp_edge_input_pir_init();
  if (PLATFORM_ERR_OK != pir_irq_ret)
  {
    plat_log_e("PIR IRQ init failed: ret=%d", (int)pir_irq_ret);
  }
  const qspi_access_t *p_qspi_access = startup_storage_init(PLATFORM_ERR_OK == i2c_ret);
  startup_tf_presence_init();
  startup_audio_init(p_qspi_access);
  if (PLATFORM_ERR_OK == pir_irq_ret)
  {
    const platform_err_t pir_ret = checkpoint_runtime_pir_init(bsp_edge_input_pir_count);
    if (PLATFORM_ERR_OK != pir_ret)
    {
      plat_log_e("PIR polling init failed: ret=%d", (int)pir_ret);
    }
  }
  startup_comm_start();
  startup_media_start(p_qspi_access);
#if START_MODEM_ENABLED
  startup_modem_start();
#endif
  /* Key input can submit media requests once the media App has been started. */
  if (0U == board_poll_app_start(checkpoint_runtime_pir_poll))
  {
    plat_log_e("Board poll task unavailable");
  }

#if START_WIFI_ENABLED
  (void)wifi_app_start(); /* Startup result is available in the Wi-Fi debug snapshot. */
#endif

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

