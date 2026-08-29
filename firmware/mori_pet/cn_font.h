#pragma once
#include <Arduino.h>
struct CnGlyph{uint16_t codepoint;uint16_t rows[16];};
extern const CnGlyph CN_GLYPHS[];
extern const uint16_t CN_GLYPH_COUNT;
