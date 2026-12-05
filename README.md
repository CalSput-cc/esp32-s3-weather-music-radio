# ESP32-S3 天气收音机

基于 ESP-IDF 和 C++ 的桌面信息终端。使用 ST7789 横屏显示本地时钟、联网天气、SHT30 室内温湿度、FM 频率和音乐播放进度，通过旋转编码器切换来源、调频和调节音量。

## 项目状态

> **本项目正在开发中，不是最终版本。**
> 功能、接线、界面和代码结构都可能随时调整，尚未经过完整测试，请勿将其视为稳定发布版本。
>
> **本项目代码 100% 由 AI 生成。**
> 全部源码（包括硬件驱动、界面逻辑和工具脚本）均由 AI 编写，可能存在错误、遗漏或不符合最佳实践之处。使用前请自行审查代码，并在实际硬件上充分验证。

## 概述

工程面向 **ESP32-S3、16 MB Flash** 和 **ESP-IDF v5.5.6**。默认使用纯色背景，无需额外素材即可构建并使用 FM 功能。本地壁纸和音乐均为可选。

天气功能通过公网 IP 做大致定位，再由 [Open-Meteo](https://open-meteo.com/) 获取数据。公网 IP 定位可能显示运营商出口城市。设备联网后直接请求定位和天气服务。不启用 Wi-Fi 时，音乐、FM 和室内温湿度功能仍可正常使用。

## 接线

以下为 GPIO 编号，接线时请按模块丝印确认。所有模块与 ESP32-S3 共地。

| 模块 | 信号 | ESP32-S3 |
| --- | --- | --- |
| ST7789 240×320 | SCL / SDA / CS / DC / RESET | GPIO12 / GPIO11 / GPIO10 / GPIO9 / GPIO14 |
| ST7789 | VCC / BL / GND | 3.3 V / 3.3 V / GND |
| SHT30 | SDA / SCL | GPIO4 / GPIO5 |
| TEA5767 | SDA / SCL | GPIO6 / GPIO7 |
| 旋转编码器 | KEY / S2 / S1 | GPIO16 / GPIO17 / GPIO18 |
| 板载 WS2812 类 RGB LED | 数据 | GPIO48（请按开发板版本核对） |
| MAX98357A | SD / GAIN / DIN / BCLK / LRC | GPIO1 / GPIO2（高阻输入）/ GPIO42 / GPIO41 / GPIO40 |

I²C 信号需通过上拉电阻接 3.3 V。MAX98357A 的扬声器接 SPK+ 和 SPK−。

本地音乐通过 I²S 功放播放。若希望 FM 也通过该功放播放，可将 TEA5767 的一路模拟音频经 1 µF 无极性电容接入 GPIO8，并用两个 10 kΩ 电阻分别将 GPIO8 连接到 3.3 V 和 GND，以建立 ADC 偏置。TEA5767 自带的耳机接口也可直接试听 FM。

## 构建和烧录

建议将项目放在纯英文路径下。在 ESP-IDF 终端中运行：

```sh
idf.py set-target esp32s3
idf.py menuconfig
idf.py build
idf.py -p PORT flash monitor
```

将 `PORT` 替换为开发板串口，例如 `COM4`。在 `menuconfig` 的 **Weather dashboard** 中填入 2.4 GHz Wi-Fi 的 SSID 和密码。配置会写入本机的 `sdkconfig`，该文件默认被 Git 忽略，请勿提交包含凭据的 `sdkconfig` 或编译产物。

## 旋钮操作

| 页面 | 转动 | 短按 | 长按 |
| --- | --- | --- | --- |
| 音乐 | 音量每格调整 5% | 播放或暂停 | 返回来源菜单 |
| FM | 每格预选 0.1 MHz | 确认新频率；已确认时暂停或继续 | 返回来源菜单 |
| 来源菜单 | 在音乐和电台之间切换 | 确认来源 | — |

## 可选本地素材和字库

仓库随附开源中文位图字库。如需重新生成字库，请先安装 Pillow，再将 [Noto Sans CJK SC Regular](https://github.com/notofonts/noto-cjk/tree/Sans2.004/Sans/OTF/SimplifiedChinese) 字体路径传给：

```sh
python tools/generate_font.py FONT.otf
```

可选素材：

- `main/demo_music.pcm`：16 kHz、单声道、16 bit little-endian PCM 音乐。
- `main/display_image.rgb565`：320×240 逻辑画面的 RGB565 壁纸，按面板方向旋转，高字节在前。

这两个文件默认被 Git 忽略，放入或替换后重新构建即可生效。

## 许可和数据来源

- 项目源码采用 [MIT](LICENSE)。
- 中文位图字库基于 Noto Sans CJK SC 生成，保留 [SIL Open Font License 1.1 和版权声明](licenses/OFL-Noto-CJK.txt)。
- 天气数据来自 [Open-Meteo](https://open-meteo.com/)，IP 定位来自 [ipwho.is](https://ipwho.is/)。使用这些服务时适用各自的服务条款。
。
