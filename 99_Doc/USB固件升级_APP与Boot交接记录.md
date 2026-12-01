# USB 固件升级：APP 与 Boot 交接记录

更新日期：2026-12-01。USB VCP2 签名升级已在现有板通过验证。包含最新主时钟及 NVIC 清理变更的 APP 和 Boot 均已全量编译通过，实板异镜像更新和跳转正常。合并 HEX 已核对地址、记录校验和及内容，等待烧录验证。

## 1. 验证记录

| 环节 | 验证情况 |
| --- | --- |
| USB → QSPI | FAT32 U 盘按 SW2 暂存约 286 KB 的 APP BIN，QSPI 回读 CRC32 与原文件一致，实板通过。曾导出 READBACK.BIN 用电脑逐字节比对，现已移除导出。新版 APP 确认提交标记、关闭文件并卸载 U 盘后自动软复位，已随完整升级流程实板通过。 |
| Boot → APP | 使用复位时钟做最小初始化，再停止 SysTick、清挂起、切换 VTOR/MSP 后跳转，旧版实板通过；APP 播放、读取 QSPI 配置、USB 重新就绪正常。 |
| Boot 元数据单线读取 | **现有板有请求时已随正式安装通过；空白新板（QE=0）只做了模拟，尚未上板验证。** 模拟覆盖 QE=0、元数据全 FF、有意保留的无效标记；没有有效提交字时不走 0x6B 四线镜像读取。 |
| Boot 正式擦写 | 旧尾扇区自检只验证过 Bank 2 的 0x080FF800；现在已移除自检与只读探针。正式安装通过真实 APP BIN（285904 字节，CRC32 7BE2F652）的主机模拟，以及 Keil 全量编译（0 错误、0 警告）。现有板重新下载 Boot 后，成功安装 QSPI 中已有的待升级包，回读校验及跳转通过。跨 Bank、冷启动确认请求已消费和断电恢复待验证。 |

旧版实板参考：USB 暂存约 6.2 秒；异版只检查镜像约 3.1 秒。本次 Boot 日志为「installed, verified: rc=0」，Boot 更新流程用时 23679 ms（含校验、擦写和回读）。随后跳转到 0x08008000，APP 日志、TF 卡识别、VTX 就绪及 USB 就绪均正常。此次用的是 QSPI 已暂存的包。随后用户用新版 APP 实测确认：按 SW2 从 U 盘暂存 → APP 自动软复位 → Boot 安装并校验 → 跳转到 APP，流程跑通。23.679 秒是前一次 Boot 安装日志的耗时。

### VCP2 实板验证（2026-12-01）

| 场景 | 实测结果 |
| --- | --- |
| 正常签名包、异镜像 | APP 验签并暂存成功后软复位，Boot 安装并校验成功，跳转到 APP。一次记录：暂存 7331 ms，Boot 安装 25379 ms。 |
| 正常签名包、同镜像 | Boot 报 `same image, skip`，跳过擦写，随后正常启动 APP。 |
| 包头不变、修改镜像 | APP 验签通过，QSPI 回读报 `SHA-256 mismatch`，未提交升级、未复位。恢复原包后校验通过，镜像 CRC32 为 `09D81733`。 |
| 用联调公钥验证正式私钥签名包 | 未更新公钥的旧 APP 报 `signature rejected`，在暂存前拒绝。 |
| U 盘拔插与升级后重启 | 实测可重新识别 U 盘，进入就绪状态；自动重启后 APP 可正常启动。 |
| 升级任务栈 | 实测高水位最少剩余 819 字。 |
| Boot 主时钟与 NVIC 清理版（`45d6505`） | 用 304464 字节的正式签名异镜像复测，CRC32 为 `229CEEA3`。APP 暂存 7286 ms 后软复位；Boot 安装并校验成功（`rc=0`，7758 ms），跳转后 APP 的 COMM、TF 检测、语音及 USB 均正常就绪。 |

拔插记录不代表已验证搬运或擦写进行到一半时拔盘、断电。无请求冷上电的确认仍以对应 Boot 日志为准。

### 时钟与 NVIC 交接

- 已验证的回退方案：Boot 保持复位后的 HICK，不调用 `wk_system_clock_config()`；外设时钟、NVIC、SysTick、GPIO、QSPI 和 UART5 初始化后，从第二个用户区调用 `boot_startup_run()`。对应 Boot 基线为 `2a0abb6`。
- 实板对照：Boot 和 APP 都配置主时钟时，APP 的 LDO 写入前能观察到灯标记，写入后没有看到下一标记。在 Boot 已写 1.1 V 的测试配置下，仅注释 APP 的同档位写入后恢复启动。8 MHz 晶体不振荡是当时的观测，不能据此认定晶体故障；重复写入失败的底层原因未确认。
- 当前版本：Boot 在第一个用户区主动调用 `wk_system_clock_config()`，并在启动流程前点亮运行灯。APP 把原有 LDO 档位判断提取到 `boot_is_enable_ldo()`，已经是 1.1 V 就跳过写入，否则设置为 1.1 V。用户实测 Boot 和 APP 分别初始化主时钟、APP 跳过相同档位的 LDO 写入时，整机能正常运行。这个结论针对当前板和配置；重新生成 Boot 工程后检查主时钟函数仍只调用一次。
- 跳转 APP 前置于全局中断屏蔽下：停止并清理 SysTick，清除 SysTick 和 PendSV 挂起，复位 QSPI1/UART5，经 NVIC 的 ICER/ICPR 禁用外部中断并清挂起，随后切换 VTOR/MSP 并跳转。停留在 Boot 时也会停止 SysTick、复位外设并清理外部 NVIC；当前没有串口救援模式。
- 当前产物：APP 和 Boot 均用 Keil 全量重编译，**0 错误、0 警告**。检查 HEX 数据地址：APP 为 `0x08008000–0x0805254F`，Boot 为 `0x08000000–0x0800454F`，均在各自分区内。

## 2. 两侧共用约定

| 区域 | 地址（含末地址） | 用途 |
| --- | --- | --- |
| 内部 Flash：Boot | 0x08000000–0x08007FFF | 32 KiB，Boot 链接上限。 |
| 内部 Flash：APP | 0x08008000–0x080FF7FF | 990 KiB，Keil IROM1 Size 为 0x000F7800。 |
| 内部 Flash：安装保护 | 0x080FF800–0x080FFFFF | 2 KiB 独立扇区，原自检区。首字 FFFFFFFF 表示空闲，任何非 FFFFFFFF（包括部分写入）都表示安装未结束。 |
| QSPI：LittleFS | 0x00000000–0x00DFFFFF | 14 MiB，存放配置。 |
| QSPI：升级元数据 | 0x00E00000–0x00E00FFF | 4 KiB，独立扇区。 |
| QSPI：暂存镜像 | 0x00E01000–0x00FFFFFF | 镜像大小仍受内部 APP 区容量限制。 |

元数据 V1 不变，从 0x00E00000 起依次是四个 32 位小端字段：镜像字节数、CRC32、目标地址 0x08008000、提交字 0x3141544F。APP 暂存前先擦元数据；镜像写入并回读校验后才发布提交字。Boot 消费请求只把 0x00E0000C 处的提交字写零并回读，无需擦 QSPI 扇区。APP 下一次暂存仍负责擦该元数据扇区。

支持 VCP2 的 APP 使用签名后的 `UPDATE.BIN`，放在 FAT32 根目录。按 SW2，APP 检查包头和 Ed25519 签名后才搬运，QSPI 回读的 SHA-256 与签过的摘要一致后才发布请求并复位。QSPI 仍存放**链接到 0x08008000 的原始 APP 镜像**和镜像 CRC32，Boot 无需识别 VCP2，也不会验签。已经支持 VCP1 的 APP 可用 VCP1 首次迁移；装上 VCP2 APP 后，USB 入口拒绝 VCP1。TF 升级尚未接入。包头定义见 [打包工具说明](../tools/firmware_packer/README.md)。

## 3. Boot 安装顺序

| 条件 | Boot 动作 |
| --- | --- |
| 无安装保护、无有效提交字 | 跳过整包，只检查 APP 向量并跳转。空白新板的 QSPI 元数据全 FF 走这条路径。 |
| 无安装保护、包已确认无效或与当前 APP 相同 | 消费请求，尝试启动当前 APP。QSPI 瞬时读失败则保留请求。 |
| 包有效且与当前 APP 不同 | 先确认目标地址、长度、向量与整包 CRC32；写入并确认内部安装保护字；逐扇区擦除并按 512 字节写入、回读；最后再次核对内部 APP 的整包 CRC32。 |
| APP 校验通过 | 先擦并确认内部安装保护扇区，再消费 QSPI 请求，然后跳转。两步之间掉电时，下次可识别同版并继续消费；消费失败时，可启动已验证的 APP，下次重试清标记。 |
| 有安装保护且安装失败或暂存不可读 | 保留请求和保护字。下次复位若暂存有效可重装；请求缺失或暂存已坏时留在 Boot，现阶段需要烧录器恢复。 |

只擦新镜像覆盖的 APP 扇区；不会擦 Boot、LittleFS 或超出镜像覆盖范围的旧 APP 扇区。最后不足 4 字节按 FF 填充。保护扇区必须保持独立；只重烧 Boot 或 APP 不一定会清掉之前留下的保护字。

## 4. 分层和待验证事项

| 层 | 文件及职责 |
| --- | --- |
| APP | project/src/usb_upgrade_port.c 处理 U 盘、按键和软复位；01_App/firmware_upgrade_app.c 管理暂存会话；02_Service/firmware_staging_service.c 管理写入、校验和标记。 |
| Boot 入口 | project/src/main.c 初始化时钟和外设，提供毫秒计时、跳转前清理和留守清理回调；project/src/boot_startup.c 负责调用升级 Service、记录日志和跳转 APP。 |
| Boot Service | 02_Service/boot_update_service.c 决定跳过、丢弃、安装或留在 Boot，负责 CRC32 和擦写顺序。 |
| Boot Platform / Impl | 03_Platform/bsp/bsp_boot_storage.c 处理 QSPI NOR 命令；03_Platform/mcu_interface/boot_internal_flash.h 定义内部 Flash 接口；04_Impl/mcu_at32/at32f435_boot_internal_flash.c 限定擦写范围并调用原厂驱动。 |

- [ ] 新板首次下载 Boot + APP 后冷启动：QSPI 空白、QE 未置位，确认 BOOT OTA no request 后进入 APP。
- [x] 现有板用新版 APP 验证 USB 暂存、APP 自动软复位、Boot 安装校验及跳转流程。
- [x] 恢复到复位时钟下的最小初始化入口并保留回调后，重烧 Boot 实测通过：无请求检查 1 ms，随后跳转 APP，TF 卡识别、VTX 和 USB 均已就绪。完整初始化后再跳转曾出现反复进入 Boot，具体复位原因未定位。
- [x] VCP2 实测同镜像不重复擦写、修改镜像拒绝提交，以及 U 盘拔插和升级后的正常重启。
- [x] 本次 Boot + APP 组合可正常运行，用户已确认。
- [x] 用本次 Boot + APP 组合，按 SW2 用不同镜像的正式签名包复测安装、软复位和启动。
- [ ] 下载 `voice_checkpoint_combined.hex` 并冷上电。无待处理升级请求时，预期 Boot 打印 `no request`，随后跳到 `08008000` 且 APP 正常启动。
- [ ] 再冷上电，确认 `BOOT OTA no request`，记录普通启动耗时。
- [ ] 有可恢复的测试板后再测跨 Bank、断电恢复和 QSPI 清标记失败。TF、RS485 和 4G 留待后续。

HEX 在两工程各自的 project/MDK_V5/objects/，APP BIN 在 project/MDK_V5/listings/voice_checkpointe_app.bin。单独更新 Boot 用 Erase Sectors，避免擦掉现有 APP。

本次生成的合并 HEX 在 APP 的 `project/MDK_V5/objects/voice_checkpoint_combined.hex`，只包含上述两段 HEX 的原始数据；保留 Boot 的启动地址记录和唯一的结束记录。不覆盖内部安装保护扇区，也不包含外部 QSPI。现有测试板用 Erase Sectors 时会保留镜像范围外的内容；如果之前留下了安装保护字或 QSPI 待升级请求，冷启动仍会按现有 Boot 逻辑处理。
