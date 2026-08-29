#pragma once
#include <Arduino.h>

constexpr uint16_t CAT_TRANSPARENT = 0xF81F;

struct CatSprite {
  int16_t sourceX;
  int16_t sourceY;
  uint16_t width;
  uint16_t height;
  const uint16_t* rle; // words: high byte run length, low byte palette index
  uint32_t pairCount;
};

extern const uint16_t CAT_PALETTE[129];
extern const CatSprite CAT_FRAMES[160];
