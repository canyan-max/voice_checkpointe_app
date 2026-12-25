# Voice Checkpoint 文档入口

查板上跑了哪些任务，看[固件任务清单](固件任务清单.md)；查功能验收和下一步，看[项目进度总览](../.agents/project.md)。操作和协议按以下分类查找。

## 现场操作

| 要做什么 | 看哪里 |
| --- | --- |
| 准备 TF 卡或 U 盘的配置、MP3 和升级目录 | [TF 卡与 U 盘文件命名](TF卡与U盘文件命名.md) |
| 用 U 盘或 TF 卡导入 MP3，删除曲目或清空曲库 | [MP3 导入与删除](MP3导入与删除.md) |
| 生成并导入 `checkpoint.cfg` | [配置工具](../tools/checkpoint_config_tool/README.md) |
| 用 U 盘或 TF 卡升级 | [本地升级步骤](USB固件升级_APP与Boot交接记录.md) |
| 用 4G 或 Wi-Fi 发固件 | [文件传输工具](../tools/file_transfer_tool/README.md)；制作签名包见[固件打包工具](../tools/firmware_packer/README.md) |
| 查曲库、点播、顺播、循环或停止 | [MP3 串口工具](../tools/mp3_control_tool/README.md) |

## 通讯对接

- [卡口语音协议](卡口语音通讯协议简版.md)：TTS、字幕、设备 ID、音量和开关。[多串口接入](卡口多串口接入.md)说明 RS485、4G 和 Wi-Fi 分别支持哪些协议。
- [MP3 控制协议](MP3播放控制协议.md)：查曲库、点播、循环、顺播、停止和删除。
- [CFG 维护协议](CFG维护协议.md)：读取和设置 4G、Wi-Fi 参数。
- [RS485 与 Modbus](RS485从机Modbus接入.md)：主机口采集、从机口查询及 PV/BMS 寄存器。
- [文件传输协议](file_transfer_protocol.md)：4G 和 Wi-Fi 的固件升级、MP3 导入和分块传输。

## 开发与板测

- [播报验收](播报优先级与验收.md)：优先级、PIR、字幕与灯、MP3 和停播。
- [EEPROM](eeprom_bringup.md)、[APP 与 Boot 交接](USB固件升级_APP与Boot交接记录.md)、[4G 模块流程](remote_modem_flow.md)：实现、存储布局及板测边界。
- [日志](../.agents/logging.md)、[HUB12 与字库](../.agents/hub_display_summary.md)、[工程规则](../AGENTS.md)。早期板测和设计过程见[历史记录](../.agents/memory.md)。

查硬件时再打开[引脚资源表](voice_checkpoint_resouce_map.xlsx)或器件笔记：[音量芯片](CAT5171TBI_00GT3.md)、[字库](GT20L16S1Y.md)、[QSPI Flash](HG25Q128BMW.md)、[语音合成](VTX316通讯格式.md)。
