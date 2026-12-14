# Logger 移植说明

复制整个 `Log` 目录，按下面的方式选择源文件。板子只需要实现同一种[发送回调](examples/README.md)，业务代码用 `logger_i()`、`logger_w()`、`logger_e()` 等接口。

| 环境 | 加入工程的源文件 | 启动接口 |
| --- | --- | --- |
| 裸机 | `logger.c` | `logger_init(send, context)`，在调用处直接发送。 |
| FreeRTOS | `logger.c` 和 `examples/freertos/logger_freertos.c` | 全工程定义 `LOGGER_USE_OS=1`，调用 `logger_freertos_start(send, context)`，由后台任务发送。 |

两种方式都把 `Log` 加到头文件搜索路径。用 FreeRTOS 时再加入 `Log/examples/freertos`，运行所需的 FreeRTOS 内核配置见下。可选的 [`board_log_port.c`](examples/board_log_port.c) 展示了怎样把初始化和发串口接起来；也可以直接调用表中的启动接口。先初始化发送设备，再启动日志，检查启动函数的返回值。

需要时间戳时，在启动日志前调用 `logger_set_clock(now_ms)`，传入一个返回 `uint32_t` 毫秒计数的函数。日志在调用处取时间，输出如 `I [12480 ms] LOG ready`。回调只读计数，不等待也不打日志。不提供回调时仍输出 `I LOG ready`；32 位毫秒计数约 49.7 天回绕。

FreeRTOS 适配是随包提供的 App 层代码，使用静态队列和一个发送任务。它不依赖本板、`plat_log_*` 或 `USE_DEBUG_LOG`。已有 FreeRTOS 工程需启用 `configSUPPORT_STATIC_ALLOCATION`、`INCLUDE_vTaskDelete` 和 `INCLUDE_uxTaskGetStackHighWaterMark`；移植到其他 RTOS 时，可用 `logger_bind()` 接入自己的投递函数。日志只能从主循环或任务调用。

FreeRTOS 默认队列 8 条，任务栈 512 个 `StackType_t`，任务优先级为 `tskIDLE_PRIORITY`。需要覆盖时可定义 `LOGGER_FREERTOS_QUEUE_DEPTH`、`LOGGER_FREERTOS_STACK_WORDS`、`LOGGER_FREERTOS_TASK_PRIORITY`。换平台后，用日志输出中的 `stack_free_words` 检查最坏情况下的栈余量。
