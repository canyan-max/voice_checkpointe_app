# Checkpoint 配置工具

板子直接读取二进制 `checkpoint.cfg`。需要查看或修改时，用这个工具转成 UTF-8 JSON。工具按固件的 CPCF V1 格式生成 GBK 文本、字段长度和 CRC32。

在本目录用 `cargo build --release --locked` 编译，可执行文件在 `target/release/`。用 PowerShell 在可执行文件和待转换文件所在的目录执行：

```powershell
.\checkpoint_config_tool.exe show checkpoint.cfg
.\checkpoint_config_tool.exe decode checkpoint.cfg checkpoint.json
# 用记事本编辑 checkpoint.json（UTF-8），再从 JSON 生成 CFG：
.\checkpoint_config_tool.exe encode checkpoint.json checkpoint.cfg --force
```

没有现成的配置可以用 `init checkpoint.json` 生成模板。默认播报和显示各 1 次，PIR 开启并触发第 1 条。最多三条内容，按数组顺序对应条目 1～3。缺失或空白的语音、字幕在打包时会填成「无播报内容」。无法转成 GBK 的字符和转换后超长的文字会报错。

`--force` 用来明确覆盖现有 CFG。生成后，把 `checkpoint.cfg` 放到 TF 卡或 U 盘根目录。长按 SW3 进入资料导入，松手后短按 SW3 选 TF 卡，短按 SW4 选 U 盘。板上没有有效配置时采用文件中的设备 ID；已有有效配置时保留原 ID。配置保存成功后，设备在整轮导入和结果语音完成后自动重启。若结果语音未能确认完成，请手动重启应用配置。
