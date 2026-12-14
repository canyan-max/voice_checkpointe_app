# 固件日志规范

## 写什么

- App 和 Service 统一使用 `plat_log_*`。消息正文用 `模块 事件 key=value`，一条记录描述一个事件；级别由日志接口提供。模块名保持固定，比如 `PIR`、`VOLUME`、`EEPROM`、`RS485_MASTER`、`RS485_SLAVE`。
- `INFO` 记录启动、状态变化和重要操作结果；正常轮询和逐包收发不刷屏。`WARN` 记录可恢复的异常，持续重复时记录首次、恢复或定期汇总。`ERROR` 记录导致功能或操作失败的错误。帧内容、逐包分析和常规栈余量放在 `DEBUG`，需要排查时打开。
- 入队、开始执行和完成必须区分。错误带必要的对象和原因，例如 `RS485_MASTER sample_failed id=0x08 reason=crc bytes=109`。字节数、耗时等字段统一写成 `bytes=109`、`elapsed_ms=37`；栈诊断注明单位，如 `stack_free_words=216`。
- 轮询中优先记录状态变化；保留按键这类“首次失败才报，恢复后重新记”的去重。中断和临界区内不打印。远程可见的常规日志不带完整设备识别号、接入凭据或协议载荷。

示例：

```text
I [12480 ms] PIR voice_queued item=1
I [12498 ms] VOLUME applied step=-1 level=5
W [12506 ms] RS485_MASTER sample_failed id=0x08 reason=crc bytes=109
I [12535 ms] EEPROM saved elapsed_ms=37
```

## 首版如何输出

- 固件保留 plat_log_* 调用，Keil 不再编译 EasyLogger。每行由一字母等级、正文和 CRLF 组成，默认 INFO、无 ANSI 颜色。记录中的换行和控制字符替换为空格；超长记录以 ... 标记并保留行尾。卡口正常收发和 4G AT 收发归 DEBUG；卡口地址变化、RS485 主机采样状态变化、4G 配置和连接结果仍可在 INFO 查看。4G 即使在 DEBUG 也只记 AT 字节数和回复状态；开机只记录各识别字段是否读到。
- 本板以 `plat_tick_get_ms()` 读取启动后的毫秒计数，格式为 `I [12480 ms] 正文`。时间在调用处获取，早于后台排队和发送。启动加载器仍使用原来的输出格式。时间戳占用原有记录中的部分正文空间，不增加每条记录的容量。
- 调用方在自己的临时缓冲格式化一条记录，投递只复制记录，等待时间为零；满时丢弃新记录。单个后台任务顺序发送 UART5，115200 8N1。UART 中断推进发送，后台任务等待完成通知；UART5 中断优先级低于现有 RS485 和 4G 接收中断。
- LOG 启动约 1 秒后首次输出统计；之后最多每秒报告一次变化。queue_drops 是队列满的累计次数，send_failures 是发送失败的累计次数，stack_free_words 是任务栈的最低余量。发送失败不重发；UART 部分发送后，下一次在记录前补换行以恢复行边界。
- 日志只在任务上下文、临界区之外调用。启动绑定前的日志直接忽略，复位时队列中尚未发出的日志可能丢失；复位和其它业务动作不等待日志。
- 将来 UART5 接入 ESP 后，由 ESP 通讯模块统一发送，日志作为协议的 LOG 帧，业务回包优先。同一物理链路只保留一个发送方。RTT 可作备选，首版不接 ESP 或 RTT。

## 移植日志

移植时复制 `06_Component/Log` 目录，按[移植说明](../06_Component/Log/README.md)选用裸机核心或 FreeRTOS 后台。日志核心仅使用 C 标准库，不初始化串口，也不依赖 MCU 或 RTOS。可直接参考[板级日志接入示例](../06_Component/Log/examples/README.md)。

裸机默认 `LOGGER_USE_OS=0`。板子初始化 UART 后调用 `logger_init()`，后续直接用 `logger_i()` 等接口。只需实现 `board_send`；它在调用日志的上下文内发送，这种模式不建队列或任务，也不需要在主循环里额外轮询。不要从中断调用。

```c
#include "logger.h"

/* 由板级串口实现，成功发完返回 true。 */
bool board_send(void *p_context, const uint8_t *p_data,
                uint16_t size, uint32_t timeout_ms);

void board_logging_init(void) {
    if (logger_init(board_send, NULL)) {
        logger_i("BOARD ready");
    }
}
```

用 OS 时，对整个工程定义 `LOGGER_USE_OS=1`。同一对文件负责过滤、格式化并调 `logger_bind()` 绑定的投递函数。投递函数在返回前复制记录，不等待串口；由这个工程的任务消费队列，所以核心里不包含 FreeRTOS。裸机工程若要异步，也可以选择此模式并把消费放在主循环。

- 本板保留 `plat_log_*` 作为项目别名。启动只调用 `board_log_start()`；`project/src/log_uart_port.c` 配置发送中断、提供 UART 回调并调用 `logger_freertos_start(send, context)`。随包提供的 `examples/freertos/logger_freertos.c` 负责 FreeRTOS 静态队列、发送任务和统计，在 Keil 的 `06_Component/Log` 分组中和日志核心一起显示。
- 两种模式的回调都不保留日志记录指针。发送回调在总超时内操作，完整发送返回 `true`；超时或部分发送返回 `false`，返回前解除 DMA 或中断对记录的引用。回调里不再打日志。
- 默认级别为 INFO。需要详细输出时定义 `LOGGER_MAX_LEVEL=LOGGER_LEVEL_DEBUG`，需要控制 RAM 时可统一设置 `LOGGER_RECORD_BYTES`。本项目去掉 `USE_DEBUG_LOG` 可禁用业务日志和日志任务。
- UART5 沿用生成的引脚和波特率配置。若生成器今后也定义 `UART5_IRQHandler`，应把转发合并到唯一的中断入口。

## 内存和验证

- 默认每条 192 B（含长度），队列 8 条共 1536 B；任务栈 512 words 共 2048 B，队列与任务控制块共 172 B。Keil map 中日志队列、任务、绑定和板级发送状态共 3789 B 静态 RAM，低于 4 KiB 预算。
- 每次日志调用使用一条栈上记录。板测时同时关注日志、通讯和轮询任务的栈最低余量；日志任务的统计不能替代其它任务的栈检查。
- Keil 全量编译通过，0 错误、0 警告。电脑侧已验证只复制两个文件的裸机直发（INFO 和 DEBUG）、记录边界、OS 模式的队列容量、FIFO 和失败统计。UART 超时取消、迟到完成通知和下一行恢复已在板级适配的模拟环境验证。
- 上板验证：打开板上实际连接的调试串口（当前板测用 COM3，115200），分别触发播报、按键及 RS485，检查输出是否仍有串行穿插，并观察 LOG 统计。启动或密集操作时如果丢弃持续增加，再根据实测调整输出量或队列。
