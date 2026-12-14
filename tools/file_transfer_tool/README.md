# 文件传输串口工具

先在电脑上打开平台的虚拟串口，并暂停使用同一串口的 Modbus 轮询。目标板需要已烧录支持文件传输的 APP，且 4G 链路已连通。第一个版本只接受由 `firmware_packer` 签名生成的 VCP2 `UPDATE.BIN`。

双击 `file_transfer_tool.exe`，依次输入虚拟 COM 号、波特率和文件路径。交互模式默认 9600；串口号和波特率按电脑虚拟串口实际配置填写。也可以用 PowerShell 或 Git Bash：

```powershell
./file_transfer_tool.exe --help
./file_transfer_tool.exe list
./file_transfer_tool.exe send COM14 9600 "D:/firmware/UPDATE.BIN"
```

工具显示已发出的字节数，板端会按需重复索取同一块。到 100% 仍需等板子回读 QSPI 并验包；收到成功结果后，再检查重启后的固件版本。收到错误或断线时，重新连通后从头发起传输。测试安装应选可用烧录器恢复的板，并准备不同版本的签名固件。

播放 QSPI MP3 时，设备等播放缓冲满足条件后逐扇区擦除，不要求等整首播完。新版工具会显示等待和继续传输的状态，无需重新发送；旧工具无法识别等待通知，长时间等待时可能按断线退出。

从源码构建：在本目录运行 `cargo build --release --locked`，输出默认在 `target/release/file_transfer_tool.exe`。线协议见 [文件传输协议](../../99_Doc/file_transfer_protocol.md)。
