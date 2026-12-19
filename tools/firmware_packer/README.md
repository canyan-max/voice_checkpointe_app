# 卡口语音固件打包工具

双击 `firmware_packer.exe`，选 Keil 输出的原始 APP BIN，再选择与板端公钥
匹配的签名私钥（32 字节原始种子），保存为 `UPDATE.BIN`。默认软件版本
是 `1.0.0`，与打包工具自身的版本无关。

如需修改写入包头的版本，可在 PowerShell 中运行：

```powershell
.\firmware_packer.exe --version 1.2.3
```

命令行支持：

- `firmware_packer.exe --pack-signed release.key INPUT.BIN UPDATE.BIN 1.2.3`：制作 VCP2。
- `firmware_packer.exe --keygen release.key release.pub`：创建一对新密钥（不会覆盖已有文件）。
- `firmware_packer.exe --pack-legacy INPUT.BIN UPDATE.BIN 1.2.3`：供已经支持 VCP1
  的现场 APP 首次迁移到 VCP2。

在 PowerShell 中用 `Start-Process -Wait -PassThru` 可等待并检查退出码。
需要重新编译工具时，在本目录运行 `cargo build --release --locked`。

工具检查镜像长度和 ARM 向量是否符合本项目 APP 地址范围。向量检查不能区分
恰好使用相同地址布局的其他工程，输入应选用本工程 Keil 输出的原始 APP BIN。
VCP2 对固件做签名和完整性校验，镜像仍是明文。

当前 APP 的 U 盘、TF 卡和 4G 升级都只接受 VCP2。APP 先验签，然后暂存镜像并对 QSPI
回读数据计算 SHA-256；摘要一致后才提交镜像 CRC32 和升级标志。现场按键和安装流程见
[USB / TF 卡升级与 Boot 交接](../../99_Doc/USB固件升级_APP与Boot交接记录.md)，远程传输见
[4G 文件传输](../../99_Doc/file_transfer_protocol.md)。发布公钥编入 `00_Project_Config/board_ota_public_key.h`。
从联调公钥首次切换到发布公钥时，用烧录器下载新版 APP 并保留 Boot。以后继续使用
与板端公钥配对的发布私钥签包。私钥只留在发布机器，不能进入仓库、设备或 U 盘。
Boot 从 QSPI 按升级记录校验并安装原始镜像，不解析 VCP2 包头。

## V2 文件格式

文件由 112 字节包头和原始 APP 镜像组成，整数为 32 位小端。

| 偏移 | 字段 | 取值 |
| ---: | --- | --- |
| 0 | 固定识别码 | ASCII `VCP2` |
| 4 | 软件版本 | 同 V1 |
| 8 | 镜像类型 | `1` = APP |
| 12 | 镜像长度 | 原始 BIN 的字节数 |
| 16 | 镜像摘要 | 原始 BIN 的 SHA-256，32 字节 |
| 48 | 签名 | 标准 Ed25519，签文件前 48 字节，签名长 64 字节 |
| 112 | 镜像 | Keil 原始 APP BIN |

## V1 文件格式（迁移用）

文件由 20 字节包头和原始 APP 镜像组成，整数均为 32 位小端。

| 偏移 | 字段 | 取值 |
| ---: | --- | --- |
| 0 | 固定识别码 | ASCII `VCP1`（`56 43 50 31`） |
| 4 | 软件版本 | `主版本 << 16 \| 次版本 << 8 \| 修订号` |
| 8 | 镜像类型 | `1` = APP；其它值保留 |
| 12 | 镜像长度 | 原始 BIN 的字节数 |
| 16 | CRC32 | 先计算包头字节 `[0, 16)`，再接着计算原始镜像 `[20, 文件末尾)` |
| 20 | 镜像 | Keil 原始 APP BIN，字节不变 |

CRC32 使用 IEEE 算法：反射多项式 `0xEDB88320`、初始值和最终异或值均为
`0xFFFFFFFF`。文件大小必须等于 `20 + 镜像长度`。保护扇区不属于 APP 地址范围：
APP 起址为 `0x08008000`，上限为 `0x080FF800`（不含）。
