# AGENTS.md

本文件只保留代理在本仓库工作的入口规则。详细设计分别放在 `.agents/` 文档中，避免重复和规则漂移。

## 1. 工作原则

- 实现前先核对工程事实；重大歧义必须说明并询问，不凭经验猜测硬件配置。

- 使用最简单、可验证的方案，只修改需求直接涉及的文件，不顺便重构。

- 保留用户已有改动；发现无关问题只报告，不擅自清理。

- 代码改动必须定义成功标准并验证；优先自动化测试，其次编译和可重复的板上验证。

- 新增或整理日志时，遵循 [固件日志规范](.agents/logging.md)。

- 数组边界、参数检查、硬件等待超时等嵌入式防御措施不得以“简化”为由省略。

### 1.1.1 协作判断

  将用户提出的方案和判断视为待验证的假设，不要默认赞同。

  发现与项目目标、代码事实或约束冲突时，直接指出问题、依据和建议。

  区分已验证事实、推断和偏好；能检查的先检查，不确定时明确说明。

  有充分依据时直接赞同，不要为了表现独立而刻意反对。

## 2. 项目事实

| 项目 | 当前配置 |
| --- | --- |
| MCU | AT32F435VGT7，Cortex-M4，144 MHz，FPU |
| Device Pack | `ArteryTek.AT32F435_437_DFP.2.2.7` |
| 工具链 | Keil MDK 5，Arm Compiler 6.22 |
| RTOS | FreeRTOS Kernel V10.4.3，`heap_4.c` |
| 调试器 | J-Link |
| MDK 工程 | `project/MDK_V5/voice_checkpointe_app.uvprojx` |
| 输出文件 | `project/MDK_V5/objects/voice_checkpointe_app.hex` |

关键约束：

- Flash 1024 KiB；SRAM 384 KiB；主栈 2 KiB；FreeRTOS 堆 64 KiB。实际值以工程文件为准。
- 禁止使用 `malloc`/`free`；动态内存只能使用 FreeRTOS 分配接口，并说明所有权、释放时机和失败处理。
- 任务栈必须通过栈高水位验证。
- `project/` 中厂商生成文件优先只改 user code 区；不得擅自改写生成结构或迁移现有代码。
- libraries和middlewares是厂商文件，基本不用修改，修改前需询问，最好是不修改。
- 临界区必须尽量短，内部禁止执行阻塞、延时、日志输出、外设等待等耗时操作。
- 在任务上下文使用 `taskENTER_CRITICAL()` 后，必须确保每一条控制流路径均配套执行一次 `taskEXIT_CRITICAL()`，任何 `return` 或错误分支不得绕过退出操作。
- 在中断上下文必须使用 `taskENTER_CRITICAL_FROM_ISR()` 和 `taskEXIT_CRITICAL_FROM_ISR()`，并正确保存、恢复中断屏蔽状态；禁止在 ISR 中使用任务上下文版本。
- `taskENTER_CRITICAL()` 只屏蔽 FreeRTOS 配置范围内的中断，不得将其视为关闭全部中断。
- 任务间的长期互斥优先使用互斥量、队列或任务通知；临界区只用于保护耗时极短的共享状态读写。
- 最好不使用goto语句,如果要使用goto语句,不允许乱跳转或重跳转,例如if(xxx){go A} A:goto B,不允许出现N个goto分支,goto标签尽可能保持在2个左右

## 3. 构建与烧录

在 `01_Prg` 根目录使用 Git Bash：

```bash
./keil_build_flash.bash -b  # 编译
./keil_build_flash.bash -f  # 烧录
./keil_build_flash.bash -a  # 编译并烧录
```

- 代码或工程配置修改后默认只编译，要求 0 error、0 warning。
- 只有用户明确要求且开发板已连接时才烧录；纯文档修改无需编译。
- Keil 路径无效时报告环境问题，不擅自修改脚本为未经确认的路径。

## 4. 分层入口

工程依赖方向原则上为：

```text
01_App -> 02_Service -> 03_Platform/bsp
                              |-> 03_Platform/mcu_interface -> 04_Impl
                              `-> 06_Component/ExternalChip
```

- 上层可以依赖下层公开接口，下层禁止反向依赖上层。
- 公共接口使用所属层的通用语义；芯片型号、厂商类型和寄存器定义不得穿透到更高层。
- 类型转换必须在边界层显式完成，禁止仅用强制类型转换掩盖抽象泄漏。
- RTOS 任务、队列、通知和调度只由 App 或 `project/` 的系统装配代码持有；Service 和可复用 Component 禁止依赖 RTOS。
- 各目录的具体规则见其就近 `AGENTS.md`：
  - `00_Project_Config/AGENTS.md`
  - `01_App/AGENTS.md`
  - `02_Service/AGENTS.md`
  - `03_Platform/AGENTS.md`
  - `04_Impl/AGENTS.md`
  - `06_Component/AGENTS.md`
  - `project/AGENTS.md`
