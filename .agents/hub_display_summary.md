# HUB12 显示与 GT20L16S1Y 字库

当前支持厂家配套的 HUB12 单色屏。字幕使用 GT20L16S1Y 字库流式读取，支持静态和滚动显示。HUB08/HUB75 暂无驱动。引脚和资源以[板级资源表](../99_Doc/voice_checkpoint_resouce_map.xlsx)及 [board_at32f435_binding.h](../00_Project_Config/board_at32f435_binding.h) 为准，厂家 LED012 样例只参考扫描时序与数据布局。

## 供电与信号

- PC9 低有效，控制屏幕和 USB 共用的 4.8VOUT。GPIO 初始化完成后拉低，运行期保持供电。停显和异常只禁用刷新与输出，不切断电源。
- 两片 74HCT245PW 为非反相缓冲，DIR 固定为 MCU A 侧到屏幕 B 侧；`HUB_OE245` 共用低有效使能，R46 将它上拉到 3.3 V，上电默认隔离。屏幕侧 SCK 串联 R22（33 Ω）。
- `HUB_OE` 控制屏幕消隐（当前屏低电平消隐），`HUB_OE245` 只负责接通或隔离整组总线，正常扫描保持低。每行切换时先消隐，再移位、锁存和选行，最后恢复显示。

## 刷新、滚动与字库

- 以 5 ms 为一个扫描相位，A/B 循环四相，C/D 保持固定；R1/G1 发送相同的低有效点阵数据，每相位 256 bit，完整画面约 50 Hz。`HUB_DISPLAY_SCROLL_STEP_FRAMES_NORMAL` 设置为每 3 帧推进一个点（约 60 ms），数值越小滚动越快。
- 屏幕同时显示 4 个字位，滚动再准备 1 个待进入的字位。字形宽 16 点，另有 1 点字间距；服务按相位和位移生成扫描数据。厂家 `hubram[8][16]` 是 128 字节的扫描布局，移位顺序含块倒序和列组倒序，不能直接按自然坐标解释成二维画面。
- [hub_display_app.c](../01_App/hub_display_app.c) 管理扫描定时器、显示启停及任务内的字模预取。[hub_display_service.c](../02_Service/hub_display_service.c) 管理字模缓存和滚动位置；[bsp_font_rom.c](../03_Platform/bsp/bsp_font_rom.c) 封装 [GT20L16S1Y 字库](../99_Doc/GT20L16S1Y.md)。扫描回调使用已缓存字形，SPI 字库读取不放进扫描回调。
- [bsp_hub_display.c](../03_Platform/bsp/bsp_hub_display.c) 控制 HUB GPIO、移位、锁存、选行和停机隔离。字幕和红蓝灯由 `voice_presentation_app` 编排，和播放器各自收尾，规则见[播报优先级与验收](../99_Doc/播报优先级与验收.md#播放完成与字幕收尾状态分离已初验)。

回归时用长字幕检查完整滚动、连续停启和混合字符；同时访问 U 盘，确认停显不会让 USB 掉电。需要测波形时分别观察 OE、OE245、SCK、LAT 和 A/B。
