#pragma once
#include <stdint.h>

// Fit both 256x192 screens side by side in a landscape slot card.
enum { STATE_IMAGE_WIDTH = 256, STATE_IMAGE_HEIGHT = 96 };
static inline void drastic_snapshot_screen(uint8_t *rgba, const int32_t *pixels, unsigned screen) {
  int argb = 0;
  for (unsigned i = 0; i < 256 * 192; i += 257) {
    const uint32_t p = (uint32_t)pixels[i];
    if ((p & 0xffff0000u) && p != 0xffffffffu) { argb = 1; break; }
  }
  for (unsigned y = 0; y < STATE_IMAGE_HEIGHT; ++y) {
    for (unsigned x = 0; x < 128; ++x) {
      const uint32_t p = (uint32_t)pixels[2 * y * 256 + 2 * x];
      uint8_t *out = rgba + 4 * (y * STATE_IMAGE_WIDTH + screen * 128 + x);
      out[0] = argb ? (p >> 16) & 255 : ((p >> 11) & 31) * 255 / 31;
      out[1] = argb ? (p >> 8) & 255 : ((p >> 5) & 63) * 255 / 63;
      out[2] = argb ? p & 255 : (p & 31) * 255 / 31;
      out[3] = 255;
    }
  }
}
