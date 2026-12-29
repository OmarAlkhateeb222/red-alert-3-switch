#pragma once

#include <array>
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <string>

namespace fixture {
constexpr uint32_t TW = 128, TH = 72, W = TW * 4, H = TH * 4;
struct Vertex { float xyzw[4]; float uv[4]; };
// The 0.5 position scale and the red channel multiplier make both uniform blocks observable.
constexpr Vertex vertices[] = {
  {{-2,  2, 0, 1}, {0, 0, 0, 1}}, {{2,  2, 0, 1}, {1, 0, 0, 1}},
  {{-2, -2, 0, 1}, {0, 1, 0, 1}}, {{2, -2, 0, 1}, {1, 1, 0, 1}},
};
constexpr uint16_t indices[] = {0, 1, 2, 2, 1, 3};
constexpr std::array<float, 1024> constants{2,1,1,1};
constexpr std::array<float, 64> sys{0.5f,0.5f,1,0};

inline uint32_t texel(int x, int y) {
  const unsigned palette[] = {0xffbcd10e,0xff585678,0xff3db377,0xffed7049};
  // Clockwise from top left: teal, coral, violet, amber. White ring marks top left.
  const int r2 = (x-16)*(x-16) + (y-15)*(y-15);
  if (r2 >= 25 && r2 < 50) return 0xfff8f87c;
  if (x == 63 || x == 64 || y == 35 || y == 36) return 0xff201406;
  const auto color = palette[(x >= 64) + 2*(y >= 36)];
  return ((x/8 + y/8) & 1) ? color : color - 0x00141006;
}

inline uint32_t expectedPixel(unsigned x, unsigned y) {
  const auto color = texel(x/4, y/4);
  return color + (color & 255); // mul oC0, r1, c0. The source red never exceeds 127.
}

inline unsigned mismatches(const uint32_t* rgba, bool bottomUp) {
  unsigned count = 0;
  for (unsigned y = 0; y < H; y++) {
    for (unsigned x = 0; x < W; x++) {
      count += rgba[(bottomUp ? H-1-y : y)*W+x] != expectedPixel(x,y);
    }
  }
  return count;
}

constexpr uint32_t clearColor = 0xffff00ffu; // magenta, never in the reference image
constexpr uint32_t untouched = 0xa5a5a5a5u;
inline std::string checkReadback(const uint32_t* rgba, bool clearOnly) {
  const auto end = rgba + W*H;
  const unsigned bad = clearOnly ? W*H - std::count(rgba,end,clearColor) : mismatches(rgba,false);
  if (!bad) return {};
  if (std::all_of(rgba,end,[&](uint32_t p){return p==rgba[0];})) {
    if (rgba[0]==untouched) return "GPU copy left the buffer untouched.";
    if (rgba[0]==clearColor) return "Only the clear color was copied. No visible draw.";
    if (rgba[0]==0) return "All pixels are zero.";
  }
  if (!clearOnly && !mismatches(rgba,true)) return "Vertical flip.";
  auto expected = [&](unsigned i){return clearOnly ? clearColor : expectedPixel(i%W,i/W);};
  unsigned i = 0;
  while (i < W*H && rgba[i] == expected(i)) ++i;
  char message[128];
  std::snprintf(message,sizeof(message),"%u/%u differ. (%u,%u) got %08x, expected %08x.",
                bad,W*H,i%W,i/W,unsigned(rgba[i]),unsigned(expected(i)));
  return message;
}
}  // namespace fixture
