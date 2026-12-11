# Checkpoint 配置工具

板子从 TF 卡或 U 盘读取二进制 `checkpoint.cfg`，校验后写入 EEPROM。工具可以查看和转换 CPCF V1、V2 文件，`encode` 统一生成 CPCF V2。文件里的语音、字幕采用 GBK，编辑用的 JSON 采用 UTF-8。

在本目录用 `cargo build --release --locked` 编译，可执行文件在 `target/release/`。用 PowerShell 在可执行文件和待转换文件所在的目录执行：

```powershell
.\checkpoint_config_tool.exe show checkpoint.cfg
.\checkpoint_config_tool.exe decode checkpoint.cfg checkpoint.json
# 用记事本编辑 checkpoint.json（UTF-8），再从 JSON 生成 CFG：
.\checkpoint_config_tool.exe encode checkpoint.json checkpoint.cfg --force
```

没有现成的配置可以用 `init checkpoint.json` 生成模板。默认设备 ID 是 `2`（`0x02`），播报和显示各 1 次，PIR 开启并触发第 1 条。最多三条内容，按数组顺序对应条目 1～3。每条语音和字幕的上限分别为 400 个 GBK 字节（全是常用汉字时各约 200 字）。缺失或空白内容会填成「无播报内容」，无法编码和超长的文字会报错。

| JSON 字段 | 可用值 | 默认值 |
| --- | --- | --- |
| `led_mode` | `0` 慢闪，`1` 快闪 | `1` |
| `volume_level` | `0`～`31` | `0` |
| `features` | 位掩码：显示 `1`、扬声器 `2`、LED `4`，相加即可组合 | `7`（全开） |

V1 文件没有这三项，工具查看时显示固件默认值。直接导入旧 V1 文件时，已有配置的板子会保留这三项原值；用工具重新编码成 V2 后，板子会按 JSON 中的值更新它们。想保留原设置时，重新编码前先核对这三项。

`--force` 用来明确覆盖现有 CFG。生成后，把 `checkpoint.cfg` 放到 TF 卡或 U 盘根目录。长按 SW3 进入资料导入，松手后短按 SW3 选 TF 卡，短按 SW4 选 U 盘。板上没有有效配置时采用文件中的设备 ID；已有有效配置时保留原 ID。配置保存成功后，设备在整轮导入和结果语音完成后自动重启。若结果语音未能确认完成，请手动重启应用配置。
