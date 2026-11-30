# USB 固件升级：APP 与 Boot 交接记录

更新日期：2026-11-30。正式安装已接入 Boot，通过主机模拟与 Keil 编译；已在现有板完成一次实际安装和跳转。

## 1. 验证记录

| 环节 | 验证情况 |
| --- | --- |
| USB → QSPI | FAT32 U 盘按 SW2 暂存约 286 KB 的 APP BIN，QSPI 回读 CRC32 与原文件一致，实板通过。曾导出 READBACK.BIN 用电脑逐字节比对，现已移除导出。新版 APP 确认提交标记、关闭文件并卸载 U 盘后自动软复位，已随完整升级流程实板通过。 |
| Boot → APP | 使用复位时钟做最小初始化，再停止 SysTick、清挂起、切换 VTOR/MSP 后跳转，旧版实板通过；APP 播放、读取 QSPI 配置、USB 重新就绪正常。 |
| Boot 元数据单线读取 | **现有板有请求时已随正式安装通过；空白新板（QE=0）只做了模拟，尚未上板验证。** 模拟覆盖 QE=0、元数据全 FF、有意保留的无效标记；没有有效提交字时不走 0x6B 四线镜像读取。 |
| Boot 正式擦写 | 旧尾扇区自检只验证过 Bank 2 的 0x080FF800；现在已移除自检与只读探针。正式安装通过真实 APP BIN（285904 字节，CRC32 7BE2F652）的主机模拟，以及 Keil 全量编译（0 错误、0 警告）。现有板重新下载 Boot 后，成功安装 QSPI 中已有的待升级包，回读校验及跳转通过。跨 Bank、冷启动确认请求已消费和断电恢复待验证。 |

旧版实板参考：USB 暂存约 6.2 秒；异版只检查镜像约 3.1 秒。本次 Boot 日志为「installed, verified: rc=0」，Boot 更新流程用时 23679 ms（含校验、擦写和回读）。随后跳转到 0x08008000，APP 日志、TF 卡识别、VTX 就绪及 USB 就绪均正常。此次用的是 QSPI 已暂存的包。随后用户用新版 APP 实测确认：按 SW2 从 U 盘暂存 → APP 自动软复位 → Boot 安装并校验 → 跳转到 APP，流程跑通。23.679 秒是前一次 Boot 安装日志的耗时。

### 时钟交接

- 当前决定：Boot 保持复位后的 HICK，不调用 wk_system_clock_config()；外设时钟、NVIC、SysTick、GPIO、QSPI 和 UART5 正常初始化，再从第二个用户区调用 boot_startup_run()。APP 在初始化外设之前设置 1.1 V LDO，并启动 HEXT 和 PLL。
- 实板对照：Boot 和 APP 都配置主时钟时，APP 的 LDO 写入前能观察到灯标记，写入后没有看到下一标记。在 Boot 已写 1.1 V 的测试配置下，仅注释 APP 的同档位写入后恢复启动。8 MHz 晶体不振荡是当时的观测，不能据此认定晶体故障；重复写入失败的底层原因未确认。
- 当前 APP 读取 LDO 档位，已经是 1.1 V 就跳过写入，否则设置为 1.1 V。Boot 的 Work Bench 工程已设置不在 main() 自动调用 wk_system_clock_config()；重新生成后仍需核对。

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

升级文件是**链接到 0x08008000 的 APP 原始 BIN**，在 FAT32 根目录命名为 UPDATE.BIN。两侧地址在各自的 00_Project_Config/board_storage_layout.h，APP 的 Keil 链接区也要同时核对。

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
| Boot 入口 | project/src/main.c 保持复位时钟，完成外设初始化后调用启动入口，并提供毫秒计时、跳转前清理和留守清理回调；project/src/boot_startup.c 负责调用升级 Service、记录日志和跳转 APP。 |
| Boot Service | 02_Service/boot_update_service.c 决定跳过、丢弃、安装或留在 Boot，负责 CRC32 和擦写顺序。 |
| Boot Platform / Impl | 03_Platform/bsp/bsp_boot_storage.c 处理 QSPI NOR 命令；03_Platform/mcu_interface/boot_internal_flash.h 定义内部 Flash 接口；04_Impl/mcu_at32/at32f435_boot_internal_flash.c 限定擦写范围并调用原厂驱动。 |

- [ ] 新板首次下载 Boot + APP 后冷启动：QSPI 空白、QE 未置位，确认 BOOT OTA no request 后进入 APP。
- [x] 现有板用新版 APP 验证 USB 暂存、APP 自动软复位、Boot 安装校验及跳转流程。
- [x] 恢复到复位时钟下的最小初始化入口并保留回调后，重烧 Boot 实测通过：无请求检查 1 ms，随后跳转 APP，TF 卡识别、VTX 和 USB 均已就绪。完整初始化后再跳转曾出现反复进入 Boot，具体复位原因未定位。
- [ ] 再冷上电，确认 BOOT OTA no request，记录普通启动和安装耗时；用同版、坏包分别确认不会擦 APP。
- [ ] 有可恢复的测试板后再测跨 Bank、断电恢复和 QSPI 清标记失败。TF、RS485 和 4G 留待后续。

HEX 在两工程各自的 project/MDK_V5/objects/，APP BIN 在 project/MDK_V5/listings/voice_checkpointe_app.bin。单独更新 Boot 用 Erase Sectors，避免擦掉现有 APP。
