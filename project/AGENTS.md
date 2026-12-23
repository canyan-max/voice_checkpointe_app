# Project 装配层规则

本目录包含厂商生成工程、启动配置和 FreeRTOS 任务装配，同时继承仓库根目录 `AGENTS.md`。

- 厂商生成的 `.c/.h` 优先只修改 user code 区，禁止改变生成器维护的结构和标记。
- `freertos_app.c` 负责创建系统任务及临时板上验证入口；业务处理应调用 App 接口，不得直接调用 BSP、平台 UART 或 ExternalChip 驱动。
- 板上验证完成后，将需要保留的流程和业务规则分别归入对应的 App 和 Service。`freertos_app.c` 只保留生成器结构、系统初始化、接口装配和任务启动。
- `start_or_test_f` 负责一次性启动装配，完成后自行退出。按键和媒体轮询分别由 `board_poll_app` 和 `board_media_app` 持有。
- 外设引脚、DMA、时钟和中断配置以生成工程和资源表核对结果为准，不凭其他项目的配置直接移植。
- 修改 `.uvprojx` 时只增删需求涉及的文件、分组和包含路径，并确认通配工程脚本仍能定位该工程。
- 代码或工程配置修改后执行完整 Keil 编译并要求 0 error、0 warning；仅文档变化无需编译。

## 生成后检查

1. 重新生成前保留可对比的 Git 提交，生成后先和该提交比较。重点检查 `project/src/at32_sdio.c`、`project/src/sd_diskio.c`，生成器会覆盖这两个文件中已有的自维护逻辑。
2. 保留本次有意修改的 `.ATWP`、引脚和时钟配置。按差异恢复 SDIO 的接收流控、软件超时、缓冲区边界检查、异常清理及 FatFs 底层错误码日志；同时核对 `freertos_app.c`，USB Host 轮询由 `board_media_app` 持有。
3. Keil 在 Build / Rebuild 前通过 [TF/SDIO 补丁检查](../tools/check_tf_sdio_patches.ps1) 核对实际代码。仅当缺少补丁的文件与已核对的 Work Bench V1.2.07 生成结果一致，且 Git 暂存区没有这两个文件的改动时，才从当前 `HEAD` 恢复对应文件并继续编译。生成前先提交需要保留的 TF/SDIO 改动；遇到新分频、新版生成器或其他未识别的差异，脚本会停止，请按第 2 步处理。保留源文件里的 `#error`；只补宏不会通过检查。单独运行脚本且不传 `-RestoreKnown` 时只检查，不写文件。
4. 完整编译后板测 TF 导入、TF 升级和读卡中拔卡后重插。编译通过不能验证这些路径。
