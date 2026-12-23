# 文件传输工具

目标板需要运行支持对应入口的 APP。用 4G 时，先连接平台并关闭占用虚拟串口的程序。用 Wi-Fi 时，电脑连设备热点，关闭使用 TCP 8080 的其他业务客户端，命令加 `--tcp IP:8080`。固件使用 `firmware_packer` 签名生成的 VCP2 `UPDATE.BIN`。

双击 `file_transfer_tool.exe`，依次输入虚拟 COM 号、波特率和文件路径。交互模式默认 9600；串口号和波特率按电脑虚拟串口实际配置填写。也可以用 PowerShell 或 Git Bash：

```powershell
./file_transfer_tool.exe --help
./file_transfer_tool.exe list
./file_transfer_tool.exe send COM14 9600 "D:/firmware/UPDATE.BIN"
./file_transfer_tool.exe import-mp3 COM15 9600 "17-测试曲目.mp3"
./file_transfer_tool.exe send --tcp 192.168.4.1:8080 "UPDATE.BIN"
./file_transfer_tool.exe import-mp3 --tcp 192.168.4.1:8080 "17-测试曲目.mp3"
```

工具显示已发出的字节数，板端会按需重复索取同一块。到 100% 仍需等板子回读 QSPI 并验包；收到成功结果后，再检查重启后的固件版本。收到错误或断线时，重新连通后从头发起传输。测试安装应选可用烧录器恢复的板，并准备不同版本的签名固件。

`import-mp3` 在接收和 QSPI 回读均通过 CRC32 检查后发布到曲库，成功显示 `MP3 imported`。同编号曲目会被替换；首次板测建议用空闲编号，再用 MP3 控制工具查询和点播。若工具在最后等不到结果，先查询曲库确认设备是否已经发布。

播放 QSPI MP3 时，设备等播放缓冲满足条件后逐扇区擦除，不要求等整首播完。新版工具会显示等待和继续传输的状态，无需重新发送；旧工具无法识别等待通知，长时间等待时可能按断线退出。

从源码构建：在本目录运行 `cargo build --release --locked`，输出默认在 `target/release/file_transfer_tool.exe`。线协议见 [文件传输协议](../../99_Doc/file_transfer_protocol.md)。
