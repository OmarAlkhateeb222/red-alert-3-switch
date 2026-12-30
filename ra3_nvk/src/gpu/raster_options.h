#pragma once
#include <cstdint>

namespace ra3::gpu {
struct RasterOptions {
  bool operator==(const RasterOptions&) const=default;
  enum class Blend { Replace, Straight, Premultiplied, Additive, AlphaAdditive, Multiply };
  Blend blend=Blend::Replace;
  uint32_t writeMask=15;
  // Top-left origin, exclusive right and bottom. Unset for standalone draws.
  uint32_t x=0,y=0,width=0,height=0;
  // Xenos compare function, in the order Never through Always.
  uint32_t depthFunc=0;
  bool depthWrite=false;
  enum class Cull { None, Front, Back };
  Cull cull=Cull::None;
  bool clockwise=false;
  bool strip=false,restart=false,lines=false;
  uint8_t stencilRef=0,stencilWrite=0;
  bool uiLayer=false,uiStencil=false;
  uint8_t stencilRead=255,stencilFunc=7,stencilPass=2,stencilFail=0;
};
}  // namespace ra3::gpu
