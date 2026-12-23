# USB / TF 卡固件升级：APP 与 Boot 交接记录

更新日期：2026-12-14。USB、TF 卡和 4G 入口共用 VCP2 验签、QSPI 暂存和 Boot 安装流程。旧板 USB/TF 验证基线：APP `2948a23`（USB）、`3eb07f4`（TF 卡），Boot `a9a5d18`。4G 已初步通过实板验收，见[文件传输协议与板测](file_transfer_protocol.md)。

本地升级：把签名后的 `UPDATE.BIN` 放到 FAT32 U 盘或 TF 卡的 `2-upgrade/` 目录。长按 SW4 约 1 秒请求停播，松手后进入升级选择；短按 SW3 选 TF 卡，短按 SW4 选 U 盘，再长按 SW4 可取消。长按 SW3 进入资料导入菜单。普通模式下短按 SW3/SW4 调音量。

## 1. USB / TF 基础板测记录

| 场景 | 结果 |
| --- | --- |
| 正式签名、不同镜像 | APP 验签、暂存、软复位；Boot 安装并校验，跳转到 APP。Boot 时钟及 NVIC 清理基线 `45d6505` 的一次记录：304464 字节，CRC32 `229CEEA3`，APP 暂存 7286 ms，Boot 安装 7758 ms。 |
| 正式签名、相同镜像 | Boot 报 `same image, skip`，跳过擦写，随后正常启动 APP。 |
| 包头不变、镜像内容被修改 | APP 通过包头验签，随后回读报 `SHA-256 mismatch`，未发布升级请求、未复位。换回原包后验证通过。 |
| 签名与板上公钥不匹配 | APP 报 `signature rejected`，在暂存前拒绝。 |
| U 盘拔插与升级后启动 | APP 可重新识别 U 盘；升级后 COMM、TF 检测、VTX 与 USB 正常就绪。升级任务栈实测最少剩余 819 字。 |
| TF 卡升级、暂存中拔卡及重试 | 暂存中拔卡后报 `card removed` 并退出；另一次只收到 400/512 字节，同样中止，未重启。重插后重新发起升级，304384 字节包通过校验（CRC32 `B8297A4B`，7082 ms），APP 软复位，Boot 识别同镜像并跳过擦写，APP 正常启动。 |
| SRAM 配置恢复 | 先把测试板设为其他 SRAM 档位，再启动带厂商流程的 Boot，实测能切回 384 KiB。`0x1FFFC010` 的 32 位回读为 `0xFFFFFD02`。 |

### Boot 启动、SRAM 与时钟

- Boot 调用 `wk_system_clock_config()`，完成外设初始化后调用 `extend_sram()`，再进入 `boot_startup_run()`。当前 Boot 每次启动都会检查 SRAM 选项，没有 `USER_SELF_SRAM` 开关。
- `extend_sram()` 读取 `0x1FFFC010` 的 EOPB0。低三位已经是 `0x02` 就直接返回；否则走已实测的厂商顺序：解锁、擦除 USD、写入 `0x02`、锁定、软件复位。`0xFFFFFD02` 中的 `02` 是设置值，`FD` 是反码。该回读只确认 SRAM 选项；厂商流程在切换档位时会擦除整片 USD，不会保留其他选项。原 SRAM 救援实现保留，当前入口未调用。
- 跳转前 Boot 停止并清理 SysTick、清除 SysTick/PendSV 挂起、复位 QSPI1/UART5，并禁用及清除外部 NVIC 中断，然后切换 VTOR/MSP 进入 APP。APP 初始化主时钟时，若 LDO 已经是 1.1 V，就跳过重复写入；这套组合已实测正常启动。重新生成工程后确认主时钟初始化没有重复调用。

## 2. 两侧共用约定

| 区域 | 地址（含末地址） | 用途 |
| --- | --- | --- |
| 内部 Flash：Boot | 0x08000000–0x08007FFF | 32 KiB，Boot 链接上限。 |
| 内部 Flash：APP | 0x08008000–0x080FF7FF | 990 KiB，Keil IROM1 Size 为 0x000F7800。 |
| 内部 Flash：安装保护 | 0x080FF800–0x080FFFFF | 2 KiB 独立扇区。首字 FFFFFFFF 表示空闲，任何非 FFFFFFFF（包括部分写入）都表示安装未结束。 |
| QSPI：LittleFS | 0x00000000–0x00DFFFFF | 14 MiB，存放 MP3 等文件；设备配置在 EEPROM。 |
| QSPI：升级元数据 | 0x00E00000–0x00E00FFF | 4 KiB，独立扇区。 |
| QSPI：暂存镜像 | 0x00E01000–0x00FFFFFF | 镜像大小仍受内部 APP 区容量限制。 |

QSPI 元数据格式为 V1，从 0x00E00000 起依次是四个 32 位小端字段：镜像字节数、CRC32、目标地址 0x08008000、提交字 0x3141544F。APP 暂存前先擦元数据；镜像写入并回读校验后才发布提交字。Boot 消费请求只把 0x00E0000C 处的提交字写零并回读，无需擦 QSPI 扇区。APP 下一次暂存仍负责擦该元数据扇区。

APP 检查 VCP2 包头和 Ed25519 签名，再暂存镜像；QSPI 回读的 SHA-256 与签过的摘要一致后才发布请求并复位。QSPI 存放**链接到 0x08008000 的原始 APP 镜像**和镜像 CRC32，Boot 无需识别 VCP2，也不会验签。当前升级入口拒绝 VCP1。TF 升级与 TF MP3 互斥使用 `0:`；本地升级会先请求停播，并等播放器释放文件。包头定义见 [打包工具说明](../tools/firmware_packer/README.md)。

## 3. Boot 安装顺序

| 条件 | Boot 动作 |
| --- | --- |
| 无安装保护、无有效提交字 | 跳过整包，只检查 APP 向量并跳转。空白新板的 QSPI 元数据全 FF 走这条路径。 |
| 无安装保护、包已确认无效或与当前 APP 相同 | 消费请求，尝试启动当前 APP。QSPI 瞬时读失败则保留请求。 |
| 包有效且与当前 APP 不同 | 先确认目标地址、长度、向量与整包 CRC32；写入并确认内部安装保护字；逐扇区擦除并按 512 字节写入、回读；最后再次核对内部 APP 的整包 CRC32。 |
| APP 校验通过 | 先擦并确认内部安装保护扇区，再消费 QSPI 请求，然后跳转。两步之间掉电时，下次可识别同版并继续消费；消费失败时，可启动已验证的 APP，下次重试清标记。 |
| 有安装保护且安装失败或暂存不可读 | 保留请求和保护字。下次复位若暂存有效可重装；请求缺失或暂存已坏时留在 Boot，现阶段需要烧录器恢复。 |

`same image, skip` 表示 Boot 已校验暂存镜像 CRC32，并按待升级镜像的长度逐块比较了内部 Flash，所有字节一致，因此跳过擦写。向量检查是前置检查，不能用来判断镜像是否相同。

只擦新镜像覆盖的 APP 扇区；不会擦 Boot、LittleFS 或超出镜像覆盖范围的旧 APP 扇区。最后不足 4 字节按 FF 填充。保护扇区必须保持独立；只重烧 Boot 或 APP 不一定会清掉之前留下的保护字。

## 4. 分层与交付

| 层 | 文件及职责 |
| --- | --- |
| APP | `project/src/freertos_app.c` 装配媒体入口。`01_App/board_media_app.c` 处理按键选择和停播协调，`project/src/tf_upgrade_port.c`、`project/src/usb_upgrade_port.c` 负责各自的介质读取、清理和复位。本地两路共用 `01_App/firmware_upgrade_app.c` 和 `02_Service/firmware_staging_service.c`。 |
| Boot 入口 | project/src/main.c 初始化时钟和外设，提供毫秒计时、跳转前清理和留守清理回调；project/src/boot_startup.c 负责调用升级 Service、记录日志和跳转 APP。 |
| Boot Service | 02_Service/boot_update_service.c 决定跳过、丢弃、安装或留在 Boot，负责 CRC32 和擦写顺序。 |
| Boot Platform / Impl | 03_Platform/bsp/bsp_boot_storage.c 处理 QSPI NOR 命令；03_Platform/mcu_interface/boot_internal_flash.h 定义内部 Flash 接口；04_Impl/mcu_at32/at32f435_boot_internal_flash.c 限定擦写范围并调用原厂驱动。 |

### 待验证

- [ ] 烧录由当前 Boot 和 APP 重新合并的 HEX 并冷上电。空白新板（QSPI 元数据全 `FF`、QE 未置位）应走单线元数据读取，打印 `BOOT OTA no request` 并启动 APP。完成一次异镜像升级后再冷上电，确认请求已消费、不重复安装，并记录普通启动耗时。
- [ ] 跨 Bank 2 的 USB 升级：APP 超过 480 KiB 前，用有效签名且在 `0x08080000` 及之后有实际镜像数据的异版本包，验证跨界擦写、回读 CRC32 和跳转。已验证 Bank 2 末尾保护扇区的擦写；跨 Bank 的整镜像安装尚未实测。
- [ ] 在可用烧录器恢复的测试板上验证安装中断电、QSPI 清标记失败。
- 本地 RS485 不承载固件传输；4G 入口及并行播放的验证边界见[文件传输协议与板测](file_transfer_protocol.md)。
- 4G OTA 并行播放记录：先播 QSPI MP3 再开始升级，以及升级中启动播放，两种顺序均已验证；已看到 `underrun=0`。当前按 4 KiB 扇区擦除，播放中要求待播 PCM 至少 45 ms，且上一次放行后有新 PCM 入队；不计入 DMA 里的音频。试验实测擦除峰值 18 ms、写入 17 ms、读取 1 ms，尚未覆盖擦除最坏耗时。
- 播放与后台升级同时运行时，板上 RS485 主机口曾偶发发送超时，后续轮询可自行恢复；见 [RS485 主机口排查记录](RS485从机Modbus接入.md#主机口偶发发送超时待排查)。

### 构建与烧录

两工程的 HEX 各自在 `project/MDK_V5/objects/`；用于签名的 APP BIN 在 APP 工程的 `project/MDK_V5/listings/voice_checkpointe_app.bin`。合并 HEX 应从本次构建的 Boot 和 APP 产物重新生成，只覆盖各自的镜像地址，保留 Boot 的启动记录和唯一的结束记录。

分开下载时使用 Erase Sectors，避免擦掉另一个镜像。分开下载和合并 HEX 都不会清除镜像范围之外的安装保护扇区或外部 QSPI；板上若已有保护标志或待升级请求，下次启动仍按 Boot 安装流程处理。
