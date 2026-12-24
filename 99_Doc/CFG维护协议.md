# CFG 维护协议

从本板 RS485 从机口（9600 bps、8N1）或 ESP 的 Wi-Fi 业务口（TCP `8080`，默认 `192.168.4.1`）发送。
两路使用相同的命令和回包，每条命令末尾追加实际的 CR LF（`0D 0A`）。TCP 客户端直接发送原始文本。
命令无板地址和 CRC，通过 RS485 配置时总线上只连接目标板。4G 透传口不接收此维护命令。

| 命令（末尾再加 CR LF） | 行为 |
| --- | --- |
| `CFG:4G,READ,CONFIG` | 读取 RAM 缓存中的注册 ID、服务器地址和端口 |
| `CFG:4G,READ,IDENTITY` | 读取 RAM 缓存中的 IMEI、ICCID、IMSI 和信号质量 CSQ |
| `CFG:WIFI,READ,CONFIG` | 读取 RAM 缓存中的热点名称、密码和 ESP 固件版本 |
| `CFG:WIFI,SET,{"ssid":"VoiceBox","password":"MyPass2026"}` | 一起替换热点名称和密码，由 ESP 保存到 NVS 后重启 |
| `CFG:WIFI,FACTORY_RESET` | 删除 ESP 的自定义热点配置，重启后使用默认名称和密码 |
| `CFG:4G,SET,{"access_id":"0123456789ABCDEF"}` | 配置 4G 注册 ID，使用默认 TCP 服务器 |
| `CFG:4G,SET,{"access_id":"0123456789ABCDEF","host":"tcp.example.com","port":16000}` | 配置 4G 注册 ID，并指定 TCP 服务器和端口 |

`SET` 的配置对象是一行 JSON。字段次序不限；对象内允许空格或 Tab；必填字段必须各出现一次，未知字段报错。
字段名和命令区分大小写。字符串用 UTF-8 直接发送；支持 JSON 的反斜杠、斜杠和引号转义，
不支持 `\uXXXX` 或控制字符转义。热点名为 1–32 字节；密码为 8–63 个可打印 ASCII 字符。
受当前 ESP 指令格式限制，热点名和密码均不能包含 ASCII 双引号。4G 注册 ID 为 16 个 ASCII 字母或数字。
`CFG:` 后至 CR LF 前最多 256 字节。中文热点名按 UTF-8 字节数计算。

4G 的 `access_id` 必填。`host` 接受域名或 IPv4 地址，最长 128 个 ASCII 字节，不带
`http://`、端口或路径。`port` 用 1–65535 的 JSON 整数。两者可分别省略或传空字符串
`""`，本次分别使用 `62195.cnsh.iot-tcp.com` 和 `15000`，不会沿用上次的自定义值。

| 回包（均以 CR LF 结尾） | 含义 |
| --- | --- |
| `CFG:ACCEPTED` | 请求已交给对应任务；此时不能确认已写入 |
| `CFG:BUSY` | 模块正在启动、读取或处理配置，请稍后重试 |
| `CFG:ERR` | 请求不合法，或没有有效的模块配置缓存 |

`READ,CONFIG` 和 `READ,IDENTITY` 直接返回 RAM 缓存，不向模块发送 AT 指令。缓存来自上电或配置／重启后
模块实际读回的值，不使用 `SET` 请求值或默认值填补未读到的字段。4G 查询的是主通道 TCP 服务器；
Wi-Fi 密码和完整的 4G 标识符在原请求口返回，不写日志。TCP `8080` 没有额外的应用层认证，只向可信网络开放。
`READ,IDENTITY` 要求三个标识符都已读到，不依赖 `access_id` 或服务器配置。三个标识符以字符串返回，保留前导零。
`csq` 为模块 `AT+CSQ` 回读的 `"RSSI,BER"` 原始值，例如 `"18,99"`。没有有效读回时返回 `""`；
模块实际返回的 `"99,99"` 原样保留，其中 RSSI 为 `99` 表示未知。CSQ 不代表服务器已连通。

```text
CFG:4G,DATA,CONFIG,{"access_id":"0123456789ABCDEF","host":"62195.cnsh.iot-tcp.com","port":15000}
CFG:4G,DATA,IDENTITY,{"imei":"862538061285488","iccid":"89861123214091467470","imsi":"460113988324842","csq":"18,99"}
CFG:WIFI,DATA,CONFIG,{"ssid":"VoiceBox","password":"MyPass2026","version":"V1.1"}
```

回包结尾仍是实际 CR LF。JSON 字符串中的反斜杠会转义；客户端按键名取值，忽略以后新增的字段。

ESP 上电或重启后，AT32 读到热点配置就会在后台查询一次固件版本。`version` 是只读字段，
取自 ESP 实际回包，可对照 TCP `8082` 的 OTA 页面。版本还未读到、旧固件不支持或查询超时时，
热点名称和密码照常返回，`version` 为 `""`。

从 TCP 下发热点设置或恢复出厂时，AT32 先发送 `CFG:ACCEPTED`，再发配置命令给 ESP。
Wi-Fi 配置成功后，热点及现有 TCP 连接会短暂断开。用更新后的热点重新连接并读回配置，
或在 DAP 核对 `g_wifi_app_debug.config_status`：`WIFI_LINK_CONFIG_APPLIED` 表示 ESP 已回 `OK` 并重新上报 `READY`。
随后原有上电读取会更新 RAM 的热点配置；`apcfg_valid=1` 表示读回有效。AT32 不把热点配置写入 EEPROM。
若发送失败或 7 秒内未收到完整确认，先检查热点实际状态，重新上电后再试；不自动重发。
4G 的配置结果仍看其配置日志。协议没有异步完成回包。

板测已确认从本地 RS485 可以读到 4G 和 Wi-Fi 的配置，也可以通过 `CFG:4G,READ,IDENTITY` 读到 IMEI、ICCID 和 IMSI。
Wi-Fi `8080` 的 CFG 查询已做基础联调。热点设置后重连读回、恢复出厂仍需通过 TCP 单独复测；复测恢复出厂前先确认默认热点凭据。
