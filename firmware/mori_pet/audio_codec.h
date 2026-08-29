#pragma once
#include <Arduino.h>

class AudioCodec {
 public:
  bool begin();
  bool startRecord();
  size_t readMono(int16_t* out, size_t maxSamples, float& rms);
  void stopRecord();
  bool playWavFromUrl(const String& url, void (*pumpUi)(), void (*onPlaybackStart)()=nullptr);
  void playBootChime();
  void playProvisioningPrompt(void (*pumpUi)());
  void setVolume(uint8_t percent);

 private:
  bool installed_ = false;
  int8_t adcChannel_ = -1;
  bool writeReg(uint8_t reg, uint8_t value);
  bool readReg(uint8_t reg, uint8_t& value);
  bool initEs8311();
  bool configureI2s();
};
