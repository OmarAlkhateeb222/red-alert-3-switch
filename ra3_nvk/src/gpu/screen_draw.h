#pragma once
#include "xenos_draw.h"
#include <algorithm>
#include <cmath>

// Fast paths for the EN/ES startup screens and movie draws. Read the actual
// GPU textures while they are bound. VdSwap overwrites fetch slot zero.
namespace ra3::gpu::screen {
namespace xe = rex::graphics::xenos;
namespace reg = rex::graphics::reg;
using Fetch = xe::xe_gpu_texture_fetch_t;
using Format = xe::TextureFormat;
using Registers = rex::graphics::RegisterFile;
constexpr uint32_t width=1280, height=720;
constexpr uint64_t videoPixel=0x0562B42EC70DC083ull;
constexpr uint64_t bootPixel=0x5782B410D6BC7335ull;

inline bool candidate(const Registers& regs,xe::PrimitiveType primitive,uint32_t count,
                      bool indexed,bool explicitMode) {
  const auto draw=regs.Get<reg::VGT_DRAW_INITIATOR>();
  return !indexed && !explicitMode && draw.source_select==xe::SourceSelect::kAutoIndex &&
         draw.prim_type==primitive && draw.num_indices==count &&
         draw.major_mode==xe::MajorMode::kImplicit && !draw.not_eop &&
         regs.Get<reg::RB_MODECONTROL>().edram_mode==xe::EdramMode::kColorDepth &&
         ((primitive==xe::PrimitiveType::kQuadList && count==4) ||
          (primitive==xe::PrimitiveType::kTriangleList && count==6));
}

inline bool baseLevel(const Fetch& tf,uint32_t w,uint32_t h) {
  return tf.type==xe::FetchConstantType::kTexture && tf.base_address &&
         tf.dimension==xe::DataDimension::k2DOrStacked && !tf.stacked && !tf.border_size &&
         tf.size_2d.width+1u==w && tf.size_2d.height+1u==h &&
         tf.pitch*32u>=w && tf.pitch*32u<=4096 && !tf.mip_min_level;
}

// Bit layouts for RGB scanout and the RGB startup image. D3D header samplers
// can allow further mips even though a scanout reads only level zero.
template<class Read>
std::expected<std::vector<uint32_t>,const char*> color(Fetch tf,Read&& read) {
  const auto sw=tf.swizzle;
  const bool bgra=sw==XE_GPU_MAKE_TEXTURE_SWIZZLE(B,G,R,A) || sw==XE_GPU_MAKE_TEXTURE_SWIZZLE(B,G,R,1);
  const bool opaque=(sw>>9)==5;
  if (!bgra && sw!=xe::XE_GPU_TEXTURE_SWIZZLE_RGBA && sw!=XE_GPU_MAKE_TEXTURE_SWIZZLE(R,G,B,1))
    return std::unexpected("Unsupported RGB swizzle");
  if (tf.mip_min_level || tf.num_format || tf.exp_adjust || tf.border_size)
    return std::unexpected("Unsupported RGB sampling");
  tf.mip_max_level=0;
  bool ten=false;
  switch(tf.format) {
    case Format::k_2_10_10_10: case Format::k_2_10_10_10_AS_16_16_16_16:
      ten=true;
      [[fallthrough]];
    case Format::k_8_8_8_8_AS_16_16_16_16: tf.format=Format::k_8_8_8_8; break;
    case Format::k_DXT1_AS_16_16_16_16: tf.format=Format::k_DXT1; break;
    case Format::k_DXT2_3_AS_16_16_16_16: tf.format=Format::k_DXT2_3; break;
    case Format::k_DXT4_5_AS_16_16_16_16: tf.format=Format::k_DXT4_5; break;
    default: break;
  }
  auto pixels=texture::decode(tf,read);
  if (pixels && (ten || bgra || opaque)) {
    for (auto& p:*pixels) {
      if (ten) p=((p>>2)&255u) | ((p>>4)&0xff00u) | ((p>>6)&0xff0000u) | ((p>>30)*0x55000000u);
      if (bgra) p=(p&0xff00ff00u)|((p>>16)&255u)|((p&255u)<<16);
      if (opaque) p|=0xff000000u;
    }
  }
  return pixels;
}

struct Plane {
  std::span<const std::byte> bytes;
  uint32_t pitch,flip;
  bool tiled;
  unsigned sample(unsigned x,unsigned y) const {
    auto offset=tiled ? unsigned(texture::util::GetTiledOffset2D(x,y,pitch,0)) : pitch*y+x;
    return std::to_integer<unsigned>(bytes[offset^flip]);
  }
  // Game movie planes start at the bottom. Snapshot before the decoder
  // reuses them. The observed 720p frames have native order and padded UV.
  bool matches(const uint8_t* dest,unsigned w,unsigned h) const {
    if (tiled || flip) return false;
    for (unsigned y=0;y<h;++y,dest+=w)
      if (std::memcmp(dest,bytes.data()+(h-1-y)*pitch,w)) return false;
    return true;
  }
  void copyTopDown(uint8_t* dest,unsigned w,unsigned h) const {
    for (unsigned y=0;y<h;++y,dest+=w) {
      const unsigned srcY=h-1-y;
      if (!tiled && !flip) std::memcpy(dest,bytes.data()+srcY*pitch,w);
      else for (unsigned x=0;x<w;++x) dest[x]=uint8_t(sample(x,srcY));
    }
  }
};

template<class Read>
std::optional<Plane> plane(const Fetch& tf,uint32_t w,uint32_t h,Read&& read) {
  const uint32_t actual=tf.size_2d.height+1u;
  if ((tf.format!=Format::k_8 && tf.format!=Format::k_8_A && tf.format!=Format::k_8_B) ||
      !baseLevel(tf,w,actual) || actual<h || actual>((h+31)&~31u)) return {};
  const uint32_t pitch=tf.pitch*32u;
  const uint32_t size=tf.tiled ? texture::util::GetTiledAddressUpperBound2D(w,h,pitch,0)
                               : (h-1)*pitch+w;
  // GpuSwap on a word maps each byte within that word using these XORs.
  constexpr unsigned flips[]={0,1,3,2};
  if (!size || size%4 || size>8*1024*1024 || unsigned(tf.endianness)>=4) return {};
  auto bytes=read(uint32_t(tf.base_address)<<12,size);
  if (bytes.size()!=size) return {};
  return Plane{bytes,pitch,flips[unsigned(tf.endianness)],bool(tf.tiled)};
}

// Smaller movies are textured geometry in the scene. Keep the original
// row order for the guest UVs and leave the full-screen Frame untouched.
struct Inset {
  std::array<std::vector<uint32_t>,3> planes;
  static bool supported(unsigned w,unsigned h) { return (w==288 || w==512) && h==288; }
  template<class Read>
  bool capture(const Registers& regs,Read&& read) {
    const auto first=regs.GetTextureFetch(0);
    const unsigned w=first.size_2d.width+1,h=first.size_2d.height+1;
    if (!supported(w,h)) return false;
    const auto second=regs.GetTextureFetch(1),third=regs.GetTextureFetch(2);
    if (second.base_address==third.base_address || first.base_address==second.base_address ||
        first.base_address==third.base_address) return false;
    auto y=plane(first,w,h,read),u=plane(second,w/2,h/2,read),v=plane(third,w/2,h/2,read);
    if (!y || !u || !v) return false;
    auto copy=[&](unsigned i,const Plane& p,unsigned cols,unsigned rows) {
      planes[i].resize(cols*rows/4);
      auto* dst=reinterpret_cast<uint8_t*>(planes[i].data());
      for (unsigned row=0;row<rows;++row,dst+=cols) {
        if (!p.tiled && !p.flip) std::memcpy(dst,p.bytes.data()+row*p.pitch,cols);
        else for (unsigned x=0;x<cols;++x) dst[x]=uint8_t(p.sample(x,row));
      }
    };
    copy(0,*y,w,h);
    copy(1,*u,w/2,h/2);
    copy(2,*v,w/2,h/2);
    return true;
  }
};

// video.fxo samples x from textures 0,1,2. The three dot products use
// ZYX, XYZ and ZXY, respectively. Convert the coefficients once per draw.
struct ColorMatrix {
  struct Row {
    int y,u,v,bias;
    uint32_t value(int a,int b,int c) const {
      return uint32_t(std::clamp((a*y+b*u+c*v+bias+128)>>8,0,255));
    }
  };
  Row rgb[3];
  std::array<float,12> normalized() const {
    std::array<float,12> result{};
    for (unsigned i=0;i<3;++i) {
      const auto& r=rgb[i];
      result[i*4]=r.y/256.f;
      result[i*4+1]=r.u/256.f;
      result[i*4+2]=r.v/256.f;
      result[i*4+3]=r.bias/(255.f*256.f);
    }
    return result;
  }
  uint32_t pixel(int a,int b,int c) const {
    return 0xff000000u | rgb[0].value(a,b,c) | (rgb[1].value(a,b,c)<<8) | (rgb[2].value(a,b,c)<<16);
  }
  static ColorMatrix from(const Registers& regs) {
    // Limited-range BT.601 for draws that don't supply the conversion block.
    const ColorMatrix standard{{{298,0,409,-298*16-409*128},
                                {298,-100,-208,-298*16+308*128},
                                {298,516,0,-298*16-516*128}}};
    const unsigned base=regs.Get<reg::SQ_PS_CONST>().base;
    if (base>256) return standard;
    auto c=[&](unsigned row,unsigned lane) {
      return std::bit_cast<float>(regs[rex::graphics::XE_GPU_REG_SHADER_CONSTANT_000_X+4*(base+row)+lane]);
    };
    const float yOffset=c(255,0),uvOffset=c(255,1);
    if (!(yOffset>=-0.15f && yOffset<=0.05f && uvOffset>=-0.6f && uvOffset<=-0.4f)) return standard;
    ColorMatrix result{};
    constexpr unsigned rows[]={253,252,254};
    constexpr unsigned channels[][3]={{2,1,0},{0,1,2},{1,2,0}};
    for (unsigned i=0;i<3;++i) {
      const float y=c(rows[i],channels[i][0]),u=c(rows[i],channels[i][1]),v=c(rows[i],channels[i][2]);
      if (!(y>=0.5f && y<=2.f && std::abs(u)<=3.f && std::abs(v)<=3.f)) return standard;
      auto& r=result.rgb[i];
      r.y=int(std::round(y*256)); r.u=int(std::round(u*256)); r.v=int(std::round(v*256));
      r.bias=int(std::round(255.f*(yOffset*r.y+uvOffset*(r.u+r.v))));
    }
    return result;
  }
};

enum class Source { None, Image, Video };
// Retain only timing counters while the intro plays. A forced HOME exit
// can leave the continuously open stderr log truncated on the SD card.
struct IntroTiming {
  struct Sample { unsigned flips=0,changes=0; };
  std::array<Sample,90> seconds{};
  uint64_t start=0,elapsed=0;
  unsigned menus=0;
  bool saved=false;
  void frame(uint64_t now,bool changed) {
    if (saved) return;
    if (!seconds[0].flips) start=now;
    menus=0;
    elapsed=now-start;
    const auto i=elapsed/1000;
    if (i>=seconds.size()) return;
    ++seconds[i].flips;
    if (changed) ++seconds[i].changes;
  }
  bool menu() {
    if (saved || !seconds[0].flips || ++menus<30) return false;
    saved=true;
    return true;
  }
};
struct Frame {
  bool repeated=false;
  std::vector<uint32_t> pixels;
  std::vector<uint8_t> yuv;
  ColorMatrix matrix{};
  Source source=Source::None;
  Fetch imageFetch{};
  std::vector<std::byte> imageBytes;
  void reset() {
    repeated=false;
    source=Source::None;
    if (imageBytes.empty()) pixels.clear();
  }

  // Reference conversion and fallback when the extra fragment program is absent.
  void convert() {
    if (source!=Source::Video) return;
    pixels.resize(width*height);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
      const unsigned i=y*width+x, j=width*height+(y/2)*(width/2)+x/2;
      pixels[i]=matrix.pixel(yuv[i],yuv[j],yuv[j+width*height/4]);
    }
  }

  template<class Read>
  bool capture(const Registers& regs,uint64_t pixelKey,Read&& read,std::span<const uint8_t> previous={}) {
    const auto first=regs.GetTextureFetch(0);
    if (first.type!=xe::FetchConstantType::kTexture || first.size_2d.width+1u!=width) return false;
    if (first.format==Format::k_8 || first.format==Format::k_8_A || first.format==Format::k_8_B) {
      const auto second=regs.GetTextureFetch(1),third=regs.GetTextureFetch(2);
      if (second.base_address==third.base_address || first.base_address==second.base_address ||
          first.base_address==third.base_address) return false;
      auto y=plane(first,width,height,read);
      auto u=plane(second,width/2,height/2,read);
      auto v=plane(third,width/2,height/2,read);
      if (!y || !u || !v) return false;
      if (!imageBytes.empty()) {
        std::vector<std::byte>().swap(imageBytes);
        pixels.clear();
      }
      matrix=ColorMatrix::from(regs);
      // A held frame at 50 flips/s does not need a second 1.38 MB snapshot.
      // Compare all visible bytes, including both chroma planes, before reuse.
      repeated=previous.size()==width*height*3/2 && y->matches(previous.data(),width,height) &&
               u->matches(previous.data()+width*height,width/2,height/2) &&
               v->matches(previous.data()+width*height*5/4,width/2,height/2);
      if (repeated) { source=Source::Video; return true; }
      yuv.resize(width*height*3/2);
      y->copyTopDown(yuv.data(),width,height);
      u->copyTopDown(yuv.data()+width*height,width/2,height/2);
      v->copyTopDown(yuv.data()+width*height*5/4,width/2,height/2);
      source=Source::Video;
      return true;
    }
    if (pixelKey==videoPixel || !baseLevel(first,width,height)) return false;
    // A second fullscreen pass can refer to an unresolved render target.
    // Keep decoded video over that intermediate texture until the next flip.
    if (source==Source::Video) return false;
    // The opening slides submit the same tiled texture for many flips.
    // Compare the whole input, since the game can rewrite the same address.
    const bool boot=pixelKey==bootPixel;
    if (boot && !imageBytes.empty() && !std::memcmp(&imageFetch,&first,sizeof(first))) {
      auto src=read(uint32_t(first.base_address)<<12,imageBytes.size());
      if (src.size()!=imageBytes.size()) return false;
      if (!std::memcmp(src.data(),imageBytes.data(),src.size())) {
        source=Source::Image;
        return true;
      }
    }
    imageBytes.clear();
    auto image=color(first,[&](uint32_t a,size_t n)->std::span<const std::byte> {
      auto src=read(a,n);
      if (!boot || src.size()!=n || n>4*1024*1024) return src;
      imageBytes.assign(src.begin(),src.end());
      imageFetch=first;
      return imageBytes;
    });
    if (!image) return false;
    pixels=std::move(*image);
    source=Source::Image;
    return true;
  }
};
// Keep the displayed snapshot separate from the decoder's writable guest
// buffers. A pointer or a frame number alone cannot identify repeats.
struct MovieHistory {
  std::vector<uint8_t> last;
  std::array<float,12> matrix{};
  unsigned held=0;
  void reset() { last.clear(); held=0; }
  bool matches(const Frame& frame) const {
    return !last.empty() && frame.source==Source::Video &&
           frame.matrix.normalized()==matrix && (frame.repeated || last==frame.yuv);
  }
  void restore(Frame& frame) {
    if (frame.repeated) {
      frame.yuv.swap(last);
      frame.repeated=false;
    }
  }
  void remember(Frame& frame) {
    held=0;
    matrix=frame.matrix.normalized();
    last.swap(frame.yuv);
  }
};
}  // namespace ra3::gpu::screen
