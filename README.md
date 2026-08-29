# 咪咪：你的专属情绪健康伴侣

咪咪基于 ESP32-S3，完成一条实物闭环：按键录音 -> 云端 ASR -> 焦虑评估 -> 屏幕/灯效/动作反馈 -> TTS 播报。

## 项目闭环

1. 按下 GPIO4 说话键开始录音。
2. ESP32-S3 通过 ES8311 采集音频，本地做 VAD 和 WAV 封装。
3. 固件直连 `qwen3-asr-flash` 进行语音转写。
4. 转写结果交给 `qwen-plus` 做焦虑评估和回复生成。
5. 输出驱动三花猫 UI、Supervisor 标识、RGB 呼吸灯和动作切换。
6. TTS 使用 `qwen3-tts-instruct-flash` 生成语音并在扬声器播放。

## 硬件清单

- ESP32-S3 AIoT Basic 开发板
- 1.3 英寸 ST7789 SPI TFT，240 x 240
- ES8311 音频 Codec
- 麦克风
- NS4150B 功放和扬声器
- 独立轻触按键
- 可选 WS2812/RGB LED
- 稳定 USB 数据线和 5V 供电

建议规格：`16MB Flash`、`8MB OPI PSRAM`、`ESP32-S3 Dev Module`。

## 接线

### 总览

```text
按键: GPIO4  <── 按键 ──> GND
屏幕:  GPIO44/43/47/21 ──> ST7789 240x240
音频:  GPIO42/41/39/2/40/38/46 ─> ES8311 + 麦克风/功放
```
## 版本与依赖

- 开发框架: Arduino
- ESP32 开发板包: `esp32 by Espressif Systems 3.3.10-cn`
- 底层 SDK: ESP-IDF `v5.5.4`
- 固件库:
  - Adafruit GFX Library
  - Adafruit ST7735 and ST7789 Library
  - Adafruit NeoPixel
  - ArduinoJson 7.x
- 服务端依赖:
  - `fastapi==0.116.1`
  - `uvicorn[standard]==0.35.0`
  - `httpx==0.28.1`
  - `python-dotenv==1.1.1`
- 云端模型:
  - ASR: `qwen3-asr-flash`
  - Agent: `qwen-plus`
  - TTS: `qwen3-tts-instruct-flash`
  
## 环境准备

### Arduino

1. 安装 Arduino IDE 2.x 或 Arduino CLI。
2. 安装 `esp32 by Espressif Systems`。
3. 安装上面列出的 Adafruit 和 ArduinoJson 库。
4. 开发板选择 `ESP32S3 Dev Module`。
5. 打开 `USB CDC On Boot`，启用 `OPI PSRAM`，Flash 设为 `16MB`。

### Python 服务端

```bash
cd server
python3 -m venv .venv
source .venv/bin/activate
pip install -r requirements.txt
```

## 编译、烧录和运行

### 固件

1. 复制 `firmware/mori_pet/config.local.h.example` 到 `firmware/mori_pet/config.local.h`。
2. 填入 `DASHSCOPE_API_KEY` 和 Wi-Fi。
3. 打开 `firmware/mori_pet/mori_pet.ino`。
4. 选择 `ESP32S3 Dev Module`。
5. 编译并烧录。
6. 串口监视器设置为 `115200`，优先选择原生 USB 口。

## Agent 

- Tool：ASR / LLM / TTS、Wi-Fi 配网、ES8311 音频、ST7789 屏幕、WS2812 灯

## 最短验证路径
按 GPIO4 说话键，输入一句带焦虑线索的话，例如：

```text
我明天要汇报，现在一直心慌，晚上也睡不着。
```

