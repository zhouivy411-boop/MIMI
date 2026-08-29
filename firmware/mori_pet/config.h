#pragma once

// Optional local overrides.
// Create config.local.h from config.local.h.example and keep real secrets out
// of the repository.
#if defined(__has_include)
#if __has_include("config.local.h")
#include "config.local.h"
#endif
#endif

// ---------- Network ----------
#ifndef WIFI_SSID
#define WIFI_SSID "YOUR_WIFI"
#endif

#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD "YOUR_PASSWORD"
#endif

#ifndef DEVICE_ID
#define DEVICE_ID "mori-001"
#endif

#ifndef MINOR_PROTECTION
#define MINOR_PROTECTION true
#endif

// ---------- Qwen / DashScope direct cloud connection ----------
// ESP32-S3 calls these HTTPS APIs itself; no PC/Python server is required.
#ifndef DASHSCOPE_API_KEY
#define DASHSCOPE_API_KEY ""
#endif

#ifndef DASHSCOPE_CHAT_URL
#define DASHSCOPE_CHAT_URL "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions"
#endif

#ifndef DASHSCOPE_TTS_URL
#define DASHSCOPE_TTS_URL "https://dashscope.aliyuncs.com/api/v1/services/aigc/multimodal-generation/generation"
#endif

#ifndef QWEN_ASR_MODEL
#define QWEN_ASR_MODEL "qwen3-asr-flash"
#endif

#ifndef QWEN_CHAT_MODEL
#define QWEN_CHAT_MODEL "qwen-plus"
#endif

#ifndef QWEN_TTS_MODEL
#define QWEN_TTS_MODEL "qwen3-tts-instruct-flash"
#endif

#ifndef QWEN_TTS_VOICE
#define QWEN_TTS_VOICE "Maia"
#endif

// ---------- LCD: 1.3 inch ST7789 240x240 ----------
#ifndef PIN_LCD_CS
#define PIN_LCD_CS 44
#endif

#ifndef PIN_LCD_DC
#define PIN_LCD_DC 43
#endif

#ifndef PIN_LCD_MOSI
#define PIN_LCD_MOSI 47
#endif

#ifndef PIN_LCD_SCLK
#define PIN_LCD_SCLK 21
#endif

#ifndef PIN_LCD_RST
#define PIN_LCD_RST -1
#endif

#ifndef LCD_ROTATION
#define LCD_ROTATION 2  // 180 degree rotation
#endif

#ifndef LCD_INVERT
#define LCD_INVERT true
#endif

#ifndef LCD_SPI_HZ
#define LCD_SPI_HZ 60000000UL
#endif

#ifndef UI_FRAME_MS
#define UI_FRAME_MS 20  // stable 50 FPS target on the AIoT ribbon/module
#endif

// ---------- ES8311 / NS4150B ----------
#ifndef PIN_CODEC_SCL
#define PIN_CODEC_SCL 42
#endif

#ifndef PIN_CODEC_SDA
#define PIN_CODEC_SDA 41
#endif

#ifndef PIN_I2S_BCLK
#define PIN_I2S_BCLK 39
#endif

#ifndef PIN_I2S_LRCK
#define PIN_I2S_LRCK 2
#endif

#ifndef PIN_I2S_DIN
#define PIN_I2S_DIN 40  // ES8311 ASDOUT -> ESP32
#endif

#ifndef PIN_I2S_DOUT
#define PIN_I2S_DOUT 38  // ESP32 -> ES8311 DSDIN
#endif

#ifndef PIN_I2S_MCLK
#define PIN_I2S_MCLK 46
#endif

#ifndef ES8311_ADDR
#define ES8311_ADDR 0x18
#endif

#ifndef AUDIO_SAMPLE_RATE
#define AUDIO_SAMPLE_RATE 16000
#endif

#ifndef RECORD_MAX_SECONDS
#define RECORD_MAX_SECONDS 8
#endif

// NS4150B power-amplifier enable. The AIoT Basic audio module normally keeps
// the PA enabled in hardware. If your module exposes PA_EN, put its GPIO here.
#ifndef PIN_PA_ENABLE
#define PIN_PA_ENABLE -1
#endif

#ifndef PA_ENABLE_LEVEL
#define PA_ENABLE_LEVEL HIGH
#endif

// ---------- Interaction ----------
#ifndef PIN_TALK_BUTTON
#define PIN_TALK_BUTTON 4  // independent talk key: GPIO4 -> button -> GND
#endif

#ifndef BUTTON_ACTIVE_LOW
#define BUTTON_ACTIVE_LOW true
#endif

// Many ESP32-S3 boards use GPIO48 for an onboard WS2812.
// Set to -1 if this board has no addressable RGB LED.
#ifndef PIN_RGB_LED
#define PIN_RGB_LED 48 // WS2812/NeoPixel on the ESP32-S3 core board
#endif

#ifndef RGB_LED_COUNT
#define RGB_LED_COUNT 1
#endif

#ifndef RGB_LED_BRIGHTNESS
#define RGB_LED_BRIGHTNESS 128
#endif
