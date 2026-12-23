# MP3 串口测试工具

连接到板子的 **RS485 从机口**，关闭占用该 COM 口的其它程序。串口为 8N1，波特率可选 `9600`（默认）或 `115200`，须和板端一致。本项目固件的从机口目前仍为 `9600`。下例板子地址为 `0x06`，请按板上设置替换；空白配置默认 `0x02`。

`list` 回包包含曲目编号和标题，请配套使用支持此回包的新固件和新工具。

直接运行 `.\mp3_control_tool.exe`。先选串口（也可以输入 `COM14` 等端口名），再选波特率：`1` 或回车为 `9600`，`2` 为 `115200`，也可以直接输入波特率。最后输入板号（如 `0x06`），回车默认 `0x02`。在串口菜单输入 `r` 可重新扫描。进入 `mp3>` 后，每行输入一条命令：

```text
mp3> list
mp3> play 3
mp3> status
mp3> stop
mp3> loop 3
mp3> sequence
mp3> delete 1
mp3> delete all
mp3> exit
```

已知串口和板号时，`.\mp3_control_tool.exe COM14 0x06` 可跳过菜单直接进入输入模式；带命令则只执行一次。如需改用 `115200`，在串口名之前加 `--baud 115200`：

```powershell
.\mp3_control_tool.exe --help
.\mp3_control_tool.exe COM14 0x06 list
.\mp3_control_tool.exe --baud 115200 COM14 0x06 list
.\mp3_control_tool.exe COM14 0x06 status
.\mp3_control_tool.exe COM14 0x06 play 3
.\mp3_control_tool.exe COM14 0x06 stop
.\mp3_control_tool.exe COM14 0x06 loop 3
.\mp3_control_tool.exe COM14 0x06 sequence
```

`list` 自动翻页，每行显示一个曲目编号和标题。没有标题的曲目只显示编号。`play`、`loop`、`sequence` 和 `stop` 返回 `Request accepted` 代表请求已入队，用 `status` 确认起播或停播。开始另一种播放前，先停止并等状态回到 `idle`。协议见 [MP3 播放控制协议](../../99_Doc/MP3播放控制协议.md)。

`delete 1` 删除曲目 1，`delete all` 清空板上曲库和 MP3 暂存文件，`delet` 也能用。播放中先 `stop`，删除受理后用 `list` 确认结果；如果仍返回忙，等媒体任务执行完再查。

在本目录从源码构建：`cargo build --release --locked`。
