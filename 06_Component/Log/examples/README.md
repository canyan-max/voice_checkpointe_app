# 板级日志接入示例

[board_log_port.c](board_log_port.c) 是接入模板。把它复制到新工程的板级启动目录，在 UART 初始化后调用一次 `board_log_start()`；在启动头文件里声明 `bool board_log_start(void);`。

- **裸机**：加入 `logger.c/.h` 和这份示例，保持 `LOGGER_USE_OS=0`（默认）。日志在调用处直接发出，不需要任务或主循环轮询。
- **FreeRTOS**：按[移植说明](../README.md)加入 `logger.c` 和 [logger_freertos.c](freertos/logger_freertos.c)，定义 `LOGGER_USE_OS=1`。在业务任务开始打日志之前调用 `board_log_start()`。

两种方式都只需用目标板的 UART 实现 `board_uart_send()`。回调收到的是完整的一行（已含 `\r\n`），按给定长度发送，不要用 `strlen()`。在传入的总超时内完整发送返回 `true`，部分发送或超时返回 `false`。如果用中断或 DMA，返回前要完成发送或解除对该缓冲的引用。回调里不要再打日志。

本仓库的[实际 UART5 适配](../../../project/src/log_uart_port.c)可以作为中断发送参考：发送任务等待完成通知，超时先取消发送，下次补一个换行恢复行边界。示例文件不加入本板 Keil 工程。
