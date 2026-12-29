#pragma once
#include "xenos_fixture.h"

namespace fixture {
enum class Frame { Normal, Changed, Tiled, BC1, BC2, BC3, Restored, PackedTint };
inline constexpr Frame sequence[]={Frame::Normal,Frame::Changed,Frame::Tiled,
                                   Frame::BC1,Frame::BC2,Frame::BC3,Frame::Restored};
inline const char* frameName(Frame frame) {
  constexpr const char* names[]={"Normal","Changed texel","Tiled RGBA8","Tiled BC1","Tiled BC2","Tiled BC3","Restored","Packed tint"};
  return names[unsigned(frame)];
}

inline void prepareFrame(XboxFixture& source,Frame frame) {
  if (frame==Frame::Changed) {
    source.store(source.tex,0xff00ff00u);
    return;
  }
  if (frame==Frame::Normal || frame==Frame::Restored || frame==Frame::PackedTint) {
    source=XboxFixture{};
    return;
  }
  static_assert(TW==128 && TH==72);
  namespace util=rex::graphics::texture_util;
  const bool raw=frame==Frame::Tiled;
  const auto format=raw ? xe::TextureFormat::k_8_8_8_8 : frame==Frame::BC1 ? xe::TextureFormat::k_DXT1 :
                    frame==Frame::BC2 ? xe::TextureFormat::k_DXT2_3 : xe::TextureFormat::k_DXT4_5;
  const unsigned bytes=raw ? 4 : frame==Frame::BC1 ? 8 : 16;
  const unsigned stride=raw ? 1 : 4;
  source.packets[2]=std::byteswap(0x80000000u | 2u | (2u<<10) | (2u<<13) | ((TW/32)<<22));
  source.packets[3]=std::byteswap(source.tex | uint32_t(format) | (2u<<6));
  const auto extent=util::GetTiledAddressUpperBound2D(TW/stride,TH/stride,TW/stride,std::countr_zero(bytes));
  source.memory.resize(source.tex-source.base+extent);
  for (unsigned y=0;y<TH;y+=stride) for (unsigned x=0;x<TW;x+=stride) {
    const auto address=source.tex+util::GetTiledOffset2D(x/stride,y/stride,TW/stride,std::countr_zero(bytes));
    if (raw) {
      source.store(address,texel(x,y));
      continue;
    }
    // Use exact RGB565 endpoints. Set alpha separately so the three
    // compressed draws are distinguishable even if a previous frame is reused.
    if (frame==Frame::BC2) {
      source.store(address,0x88888888u);
      source.store(address+4,0x88888888u);
    } else if (frame==Frame::BC3) {
      source.store(address,0x0000ff46u);
      source.store(address+4,0u);
    }
    const bool green=((x/4+y/4)&1)!=0;
    source.store(address+bytes-8,green ? 0x07e0u : 0x001fu);
    source.store(address+bytes-4,0u);
  }
}

inline uint32_t framePixel(Frame frame,unsigned x,unsigned y) {
  if (frame==Frame::PackedTint) return texel(x/4,y/4)&0xffffff00u;
  if (frame==Frame::Changed && x<4 && y<4) return 0xff00ff00u;
  if (frame==Frame::BC1 || frame==Frame::BC2 || frame==Frame::BC3) {
    const uint32_t alpha=frame==Frame::BC1 ? 255 : frame==Frame::BC2 ? 136 : 70;
    return (alpha<<24) | (((x/16+y/16)&1) ? 0x0000ff00u : 0x00ff0000u);
  }
  return expectedPixel(x,y);
}
}  // namespace fixture
