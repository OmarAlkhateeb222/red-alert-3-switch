#pragma once
#include "ui_draw.h"
#include "scene_maps.h"
#include "terrain_mesh.h"
#include <string>
#include <string_view>

// The light camera has a private target. Keep its draws out of the scene color buffer.
namespace ra3::gpu::world {
namespace xe=rex::graphics::xenos;
namespace reg=rex::graphics::reg;
using screen::Registers;
constexpr unsigned shadowSize=1024;
// Pixel programs from Objects (including treads), Infantry and the two W3D
// families. Buildings, cliffs and foliage remain in the scenery map.
inline bool mobileCaster(uint64_t pixel) {
  return pixel==0xD38A4D72B8D19AEBull || pixel==0xF0726921B600A976ull ||
         pixel==0xEBEAFBBD97E2FBA3ull || pixel==0x93CAF38DCDCB737Aull;
}
enum class Pass { Surface, Ground, Detail, Shadow, Infantry, Team, Water, Tracks, Sprite, Trail, Flash, Particle, Distort, Wake, Beam, Direct };
constexpr unsigned oceanTarget=512;
constexpr unsigned oceanResolution=256;
constexpr uint64_t wakePixel=0x92A494E228E10548ull;
constexpr uint64_t underwaterPixel=0x0A72A6FF07568180ull;
constexpr uint64_t tracksVertex=0x8B85C82194E92CDFull;
constexpr uint64_t spritePixel=0x1E377F6A4E930920ull;
constexpr uint64_t oceanPixel=0x2A319919875061EDull;
constexpr uint64_t oceanVertex=0x949B771EE8BB41AFull;
constexpr uint64_t oceanNoFetch=0xCE973FA0556DCC08ull;
constexpr uint64_t normalMappedPixel=0xFE6FAA91ADC60734ull;
constexpr uint64_t terrainObjectPixel=0x3C18898F6C54249Aull;
// The game marks visible geometry first, then draws stencil-equal fullscreen
// triangles for friendly, hostile and allied highlights. Zero is the clear value.
struct Outlines {
  std::array<uint32_t,256> palette{};
  std::array<bool,256> written{};
  bool active=false;
  bool ready() const { return active; }
  void mark(const RasterOptions& sc) {
    const unsigned id=sc.stencilRef&sc.stencilWrite;
    if (id) {
      written[id]=true;
      active|=palette[id]!=0;
    }
  }
  bool color(const Registers& regs,uint64_t ps) {
    uint32_t rgba;
    switch (ps) {
      case 0x4966A6BD6ADF5292ull: rgba=0xff00ffff; break;
      case 0xBBF2F9DA10FD0AA1ull: rgba=0xff0000ff; break;
      case 0xF7C4EDA325CB6147ull: rgba=0xffffff00; break;
      default:return false;
    }
    const auto depth=regs.Get<reg::RB_DEPTHCONTROL>();
    if (!depth.stencil_enable || depth.stencilfunc!=xe::CompareFunction::kEqual) return false;
    const auto test=regs.Get<reg::RB_STENCILREFMASK>();
    const unsigned value=test.stencilref&test.stencilmask;
    if (value) for (unsigned i=1;i<palette.size();++i) {
      if ((i&test.stencilmask)!=value) continue;
      palette[i]=rgba;
      active|=written[i];
    }
    return true;
  }
};
struct Material {
  uint8_t texture;
  Pass pass;
  bool cutout=false;
  uint8_t textures=1;
  bool terrain() const { return pass==Pass::Ground || pass==Pass::Detail; }
  bool overlay() const { return pass==Pass::Detail; }
  bool shadow() const { return pass==Pass::Shadow; }
  bool solidShadow() const { return shadow() && !cutout; }
  bool effect() const { return pass>=Pass::Tracks; }
  bool water() const { return pass==Pass::Water; }
  bool beam() const { return pass==Pass::Beam; }
  bool translated() const { return beam() || pass==Pass::Direct; }
  bool strips() const { return water() || pass==Pass::Tracks || pass==Pass::Wake || translated(); }
  bool reflects() const { return pass==Pass::Surface || pass==Pass::Team || pass==Pass::Infantry; }
};
inline std::optional<Material> material(uint64_t ps,uint64_t vs=0) {
  // Both track pixels are shared: one with particles, one with boot images.
  if (vs==tracksVertex && (ps==spritePixel || ps==screen::bootPixel))
    return Material{0,Pass::Tracks};
  // Render2D shares its pixels with two world-space line layouts.
  if ((vs==0x9C90A5FAA92689DBull || vs==0x8C64C13D175D02B3ull) &&
      (ps==screen::bootPixel || ps==ui::gammaPixel)) return Material{0,Pass::Beam};
  switch (ps) {
    // These effects take consecutive 2D textures and write scene colour.
    // Depth exports and distortion-vector passes require different targets.
    case 0x5CB8628928D47D07ull: return Material{0,Pass::Direct}; // InfantryFormationPreview
    case 0xD8F6A1F0FA3793CBull: // ObjectsFormationPreview
    case 0xBD4EA2D837F423A3ull: // Rain
    case 0x4A53BB5E79D54007ull: // SwarmParticle
    case 0x4D3EB12066FE2C71ull: return Material{0,Pass::Direct,false,2}; // GPUParticleXY
    case 0x2D38D49761BDA89Bull: return Material{0,Pass::Direct,false,3}; // FXProtonCollider
    case 0x544193BCDEFC8BD4ull: return Material{0,Pass::Beam};
    case 0x46AF263D2218EAF7ull: // Lightning
    case 0x155F139ECD1FF2A4ull: // FXLightning
    case 0x1AF859DD4CB21CC1ull: case 0xD2C6E3AB3035ECE2ull: // LineRenderers
    case 0x648E3B41D7083AF3ull: // ConnectionLine
    case 0x3A537F7F19526043ull: return Material{0,Pass::Beam,false,2}; // FXBeamHit
    case 0xC296A22E91A8FA03ull: case 0x463D0093FBE6DC8Eull: // Laser
    case 0xFDB04BDA9791E827ull: case 0x6E30F1CF74416B19ull: // LaserAlpha
    case 0xE254776EDA8ED657ull: return Material{0,Pass::Beam,false,3}; // Stream
    case oceanPixel: return Material{1,Pass::Water};
    case wakePixel: return Material{0,Pass::Wake};
    // Underwater uses t0 for the water ramp. Its animated sprite and tint
    // are at t1 and o7, matching the distortion variant's interpolators.
    case underwaterPixel: return Material{1,Pass::Distort};
    case 0x610D2213ECA43CC1ull: return Material{1,Pass::Ground};
    case 0x2EE1747267F9623Full:
    case 0x0F53DF9BFC8FB2D9ull:
    case 0xB05A92D369E8BE80ull: return Material{1,Pass::Detail};
    // NormalMapped (including the Krasna-45 cage bars) fetches diffuse
    // from t2 and normals from t3. The animated door uses ObjectsGeneric.
    case normalMappedPixel: return Material{2,Pass::Surface};
    case terrainObjectPixel: // Cliff meshes have regular vertices, unlike terrain tiles.
    case 0xA0CDAD8AA3948378ull: // ObjectsGenericLightmap, base colour
    case 0x2C3E3B600FB91512ull:
    case 0xFEBF3A9B4291D94Full:
    case 0xC84EE9B5651ED8C3ull: return Material{3,Pass::Surface};
    case 0x89708451F1CE3141ull: // ObjectsTesla uses t3 and the same t5.b team mask
    case 0xCE8C47BAA254DAA1ull:
    case 0x82E78FD6D37E0C68ull: return Material{3,Pass::Team};
    case 0x64AEFABEAAF90BFAull: return Material{1,Pass::Infantry};
    case 0xF4CDD1BFDF1562D9ull:
    case 0x29669192E5A0D8EFull: return Material{1,Pass::Surface};
    case 0x2B89EC2F5584DDA0ull: return Material{1,Pass::Surface,true};
    // The light pass emits Z/W in interpolator 1. Foliage needs an alpha mask.
    case 0xD6122803D724FB48ull: // ObjectsTerrain samples t0 alpha before writing o1.x.
    case 0x6FBC5E77FC385756ull: return Material{0,Pass::Shadow,true};
    case 0xD38A4D72B8D19AEBull:
    case 0xEBEAFBBD97E2FBA3ull:
    case 0x93CAF38DCDCB737Aull:
    case 0x2EAC0212A52FBF1Aull:
    case 0x098930D4ADB214E2ull:
    case 0xF0726921B600A976ull: return Material{0,Pass::Shadow};
    // Each effect family exports its tint at a different interpolator.
    case spritePixel: return Material{0,Pass::Sprite};
    case 0xD414A046258A1347ull:
    case 0xD452CCD1D2A91999ull:
    case 0x7D73F19D30D3AADDull: return Material{0,Pass::Trail};
    case 0x79B1EEFD15FD7D54ull:
    case 0x9FDF1AE15A14EDA0ull: return Material{0,Pass::Flash};
    case 0x43EF70E8FE9BD60Aull:
    case 0x91CCCE29DE8C7086ull: return Material{0,Pass::Particle};
    case 0x8E772F7FC93B15B6ull: return Material{0,Pass::Distort};
    default: return {};
  }
}

// Pixel boolean b128 selects the game's RecolorColor constant (pixel c0).
// Infantry keeps the mask in diffuse alpha. Vehicles and buildings use t5.b.
inline bool recolor(const frame::State& state) {
  return (std::bit_cast<uint32_t>(state.system[16])&1u)!=0;
}

// HOME can end the process without closing stderr. Checkpoint complete
// intervals in small groups, limiting both memory and SD use per launch.
struct Reports {
  static constexpr unsigned limit=600;
  std::string pending;
  unsigned count=0;
  bool fresh=true;
  bool push(std::string_view row) {
    if (count>=limit) return false;
    pending+=row;
    ++count;
    return count%5==1 || count==limit;
  }
  void saved() {
    pending.clear();
    fresh=false;
  }
};

// Measure the gap between consecutive game presentations. Never bridge a
// menu, movie, failed swap or scene-mode change. Keep the prior timestamp
// across report boundaries so a long frame at a boundary is still counted.
struct Pacing {
  uint64_t last=0;
  unsigned samples=0;
  uint64_t elapsed=0;
  bool busy=false;
  void reset() { last=elapsed=0; samples=0; busy=false; }
  struct Window {
    uint64_t longest=0,lightUs=0,otherUs=0;
    unsigned lights=0,others=0,over50=0,over100=0;
  } window;
  void presented(uint64_t now,bool refreshed) {
    if (last && now>last) {
      const auto gap=now-last;
      // Ignore individual loading stalls. Require sustained pressure over
      // 30 presentations before changing the default shadow interval.
      elapsed+=std::min<uint64_t>(gap,66667);
      if (++samples==30) {
        if (elapsed>38000*30) busy=true;
        else if (elapsed<35000*30) busy=false;
        elapsed=samples=0;
      }
      auto& w=window;
      w.longest=std::max(w.longest,gap);
      w.over50+=gap>=50000;
      w.over100+=gap>=100000;
      if (refreshed) { ++w.lights; w.lightUs+=gap; }
      else { ++w.others; w.otherUs+=gap; }
    }
    last=now;
  }
};

// Native draws consume this register view before the next command packet.
// Only shadows need to override the projection in the final GPU copy.
struct NativeBank {
  const uint32_t* source=nullptr;
  const uint32_t* projection=nullptr;
  // Preserve the full hardware offsets. Each bit covers 16 vec4 registers.
  // Unannotated programs and indirect indexing always receive every byte.
  uint16_t pages=0xffff;
  static std::optional<uint16_t> pageMask(std::span<const uint8_t> tail) {
    if (tail.empty()) return 0xffff;
    if (tail.size()!=6 || tail[0]!='C' || tail[1]!='1' ||
        (tail[2]^tail[4])!=255 || (tail[3]^tail[5])!=255) return {};
    return uint16_t(tail[2]|(tail[3]<<8));
  }
  void upload(void* destination) const {
    if (pages==0xffff) std::memcpy(destination,source,sizeof(Bank));
    else {
      for (unsigned bits=pages;bits;bits&=bits-1) {
        const unsigned start=std::countr_zero(bits)*64;
        std::memcpy(static_cast<uint32_t*>(destination)+start,source+start,256);
      }
    }
    if (projection) std::memcpy(static_cast<uint32_t*>(destination)+119*4,projection,16*4);
  }
};
// Keep the light map and its receiver matrix together. Reusing the image with
// a new camera's transform would make the shadows slide while panning.
struct LightHistory {
  unsigned remaining=0;
  bool rendered=false,valid=false,ground=false;
  std::array<uint32_t,16> matrix{};
  std::array<uint32_t,16> camera{};
  bool cameraReady=false;
  bool reuse() const { return remaining!=0; }
  // A cached receiver uses the matching light camera. Replace only its
  // projection rows. Model and bone transforms at c124+ must stay live.
  void caster(NativeBank& bank) {
    bank.projection=nullptr;
    if (reuse() && cameraReady) bank.projection=camera.data();
    else if (!cameraReady) {
      std::copy_n(bank.source+119*4,16,camera.begin());
      cameraReady=true;
    }
  }
  void terrain(std::array<uint32_t,1024>& bank) {
    auto* projection=bank.data()+113*4;
    if (reuse()) std::copy(matrix.begin(),matrix.end(),projection);
    else if (rendered && !valid) {
      std::copy_n(projection,16,matrix.begin());
      valid=true;
    }
  }
  bool advance(bool allow,bool busy=false) {
    // Consume the successful base draw here, before resetting frame state.
    if (!allow || !ground || !valid) remaining=0;
    else if (reuse()) --remaining;
    else remaining=busy ? 5 : 2;
    ground=rendered=false;
    valid=reuse();
    if (!valid) cameraReady=false;
    return valid;
  }
};

inline std::optional<frame::State> camera(const Registers& regs,Pass pass=Pass::Surface,bool mirror=false) {
  using namespace rex::graphics;
  const auto limit=regs.Get<reg::PA_SC_WINDOW_SCISSOR_BR>();
  const bool auxiliary=mirror || pass==Pass::Wake;
  const unsigned width=auxiliary ? oceanTarget : pass==Pass::Shadow ? shadowSize : screen::width;
  const unsigned height=auxiliary ? oceanTarget : pass==Pass::Shadow ? shadowSize : screen::height;
  if (limit.br_x!=width || limit.br_y!=height) return {};
  auto state=ui::state(regs,width,height);
  if (!state) return {};
  const auto mode=regs.Get<reg::PA_SU_SC_MODE_CNTL>();
  if (mode.cull_front && mode.cull_back) return {};
  state->raster.clockwise=mode.face;
  if (mode.cull_front) state->raster.cull=RasterOptions::Cull::Front;
  if (mode.cull_back) state->raster.cull=RasterOptions::Cull::Back;
  auto& sys=state->system;
  sys[2]=regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_ZSCALE);
  sys[6]=regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_ZOFFSET);
  if (!std::isfinite(sys[2]) || !std::isfinite(sys[6])) return {};
  std::memcpy(sys.data()+12,&regs[XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031],8*sizeof(uint32_t));
  std::memcpy(sys.data()+20,&regs[XE_GPU_REG_SHADER_CONSTANT_LOOP_00],32*sizeof(uint32_t));
  // Native world fragments only read pixel c0. Append it to the existing
  // system block instead of staging a second 4 KiB bank for every mesh.
  if (pass==Pass::Infantry || pass==Pass::Team) {
    const unsigned ps=regs.Get<reg::SQ_PS_CONST>().base;
    if (ps>256) return {};
    std::memcpy(sys.data()+52,&regs[XE_GPU_REG_SHADER_CONSTANT_000_X+4*ps],16);
  }
  // The depth prepass isn't replayed. Rebuild it from the base colour draws,
  // including draws that normally compare equal with a prior prepass.
  const auto depth=regs.Get<reg::RB_DEPTHCONTROL>();
  if ((pass==Pass::Surface || pass==Pass::Team || pass==Pass::Infantry) &&
      depth.stencil_enable && depth.stencilfunc==xe::CompareFunction::kAlways &&
      depth.stencilzpass==xe::StencilOp::kReplace) {
    const auto stencil=regs.Get<reg::RB_STENCILREFMASK>();
    state->raster.stencilRef=stencil.stencilref;
    state->raster.stencilWrite=stencil.stencilwritemask;
  }
  const unsigned compare=unsigned(depth.zfunc);
  state->raster.depthFunc=(compare==4 || compare==6) ? 6 :
                          (compare==1 || compare==3) ? 3 : sys[2]<0.f ? 6 : 3;
  // Preserve the actual blend factors even for W3D effects sharing a model
  // shader. Additive and alpha-blended billboards only read the scene depth.
  const bool effect=pass>=Pass::Tracks;
  if (pass==Pass::Shadow || pass==Pass::Ground) state->raster.blend=RasterOptions::Blend::Replace;
  state->raster.depthWrite=!effect && (depth.z_write_enable ||
      (!depth.z_enable && pass!=Pass::Detail && state->raster.blend==RasterOptions::Blend::Replace));
  if (effect && !depth.z_enable) state->raster.depthFunc=7;
  if (pass>=Pass::Sprite && pass<=Pass::Distort && state->raster.blend==RasterOptions::Blend::Replace)
    state->raster.blend=RasterOptions::Blend::Straight;
  if (auxiliary) {
    auto& r=state->raster;
    const auto right=(r.x+r.width+1)/2,bottom=(r.y+r.height+1)/2;
    r.x/=2; r.y/=2; r.width=right-r.x; r.height=bottom-r.y;
    r.stencilWrite=0;
    if (r.writeMask) r.writeMask=15;
    r.cull=RasterOptions::Cull::None;
    if (mirror) {
      // The mirror starts at clear depth, without the guest depth prepass.
      // Opaque texture alpha may contain a material mask, not coverage.
      if (r.blend==RasterOptions::Blend::Replace) {
        r.depthWrite=true;
        sys[56]=1.f;
      }
    } else {
      r.writeMask=15;
      r.blend=RasterOptions::Blend::Additive;
      r.depthWrite=false;
      r.depthFunc=7;
      r.strip=regs.Get<reg::VGT_DRAW_INITIATOR>().prim_type==xe::PrimitiveType::kTriangleStrip;
    }
    return state;
  }
  if (pass==Pass::Water || pass==Pass::Tracks || pass==Pass::Beam || pass==Pass::Direct) {
    const auto draw=regs.Get<reg::VGT_DRAW_INITIATOR>();
    auto& raster=state->raster;
    raster.lines=pass==Pass::Beam && (draw.prim_type==xe::PrimitiveType::kLineList ||
                                      draw.prim_type==xe::PrimitiveType::kLineStrip);
    raster.strip=draw.prim_type==xe::PrimitiveType::kTriangleStrip ||
                 (raster.lines && draw.prim_type==xe::PrimitiveType::kLineStrip);
    raster.restart=raster.strip && mode.multi_prim_ib_ena && draw.source_select==xe::SourceSelect::kDMA;
    raster.cull=RasterOptions::Cull::None;
    if (pass==Pass::Beam || pass==Pass::Direct) return state;
    // Test against the reconstructed scene depth, including for the game's
    // equal-only passes. Keep marks on the sand and behind other geometry.
    if (raster.depthFunc==7) raster.depthFunc=sys[2]<0.f ? 6 : 3;
    using Blend=RasterOptions::Blend;
    if (pass==Pass::Water) {
      raster.blend=Blend::Straight;
      raster.depthWrite=true;
    } else {
      sys[6]+=(raster.depthFunc==6 ? 1.f : -1.f)*0.000004f;
      const auto factors=regs.Get<reg::RB_BLENDCONTROL>().value&0x1fffu;
      if (factors==0x400 || factors==8) raster.blend=Blend::Multiply;
      else if (raster.blend==Blend::Replace) raster.blend=Blend::Straight;
    }
  }
  return state;
}

constexpr unsigned maxAttributes=16;
using Format=xe::VertexFormat;
constexpr uint64_t tileShader=0xEC5C33A4EFA29CA8ull;
constexpr unsigned cellWords=terrain::cellWords,cornerWords=terrain::cornerWords;
constexpr unsigned tileWords=terrain::tableWords;

// Xenos packs signed vectors in a single word, X in the low bits. Retain
// sign and the ten high bits per component for Maxwell's normalized format.
inline uint32_t normal10(uint32_t v, Format format) {
  if (format==Format::k_10_11_11)
    return ((v>>1)&1023u)|((v>>2)&0x3ffffc00u);
  return (v&1023u)|((v>>1)&0xffc00u)|((v>>2)&0x3ff00000u);
}

#if defined(__aarch64__)
// Stream two cache lines per iteration. The destination may be the GPU
// upload arena, so never use it as scratch or read it back to shuffle bytes.
template<xe::Endian order>
inline unsigned swapBlocks(uint32_t* dst,const std::byte* src,unsigned words) {
  auto reverse=[](uint8x16_t v) {
    if constexpr (order==xe::Endian::k8in32) return vrev32q_u8(v);
    if constexpr (order==xe::Endian::k8in16) return vrev16q_u8(v);
    return vreinterpretq_u8_u16(vrev32q_u16(vreinterpretq_u16_u8(v)));
  };
  auto* out=reinterpret_cast<uint8_t*>(dst);
  auto* in=reinterpret_cast<const uint8_t*>(src);
  const unsigned blocks=words/32;
  for (unsigned k=0;k<blocks;++k,in+=128,out+=128) {
    if (blocks-k>6) __builtin_prefetch(in+768,0,0);
    for (unsigned j=0;j<128;j+=64) {
      const auto a=vld1q_u8(in+j),b=vld1q_u8(in+j+16);
      const auto c=vld1q_u8(in+j+32),d=vld1q_u8(in+j+48);
      vst1q_u8(out+j,reverse(a));
      vst1q_u8(out+j+16,reverse(b));
      vst1q_u8(out+j+32,reverse(c));
      vst1q_u8(out+j+48,reverse(d));
    }
  }
  unsigned i=blocks*32;
  for (;words-i>=4;i+=4,in+=16,out+=16) vst1q_u8(out,reverse(vld1q_u8(in)));
  return i;
}
#endif

inline void copyWords(uint32_t* dst,const std::byte* src,unsigned words,xe::Endian endian) {
  if (endian==xe::Endian::kNone) {
    std::memcpy(dst,src,4*words);
    return;
  }
  unsigned i=0;
#if defined(__aarch64__)
  switch (endian) {
    case xe::Endian::k8in32: i=swapBlocks<xe::Endian::k8in32>(dst,src,words); break;
    case xe::Endian::k8in16: i=swapBlocks<xe::Endian::k8in16>(dst,src,words); break;
    case xe::Endian::k16in32: i=swapBlocks<xe::Endian::k16in32>(dst,src,words); break;
    default: break;
  }
#else
  if (endian==xe::Endian::k8in32) {
    for (;i+4<=words;i+=4) {
      std::array<uint32_t,4> block;
      std::memcpy(block.data(),src+4*i,16);
      for (auto& word:block) word=std::byteswap(word);
      std::memcpy(dst+i,block.data(),16);
    }
  }
#endif
  for (;i<words;++i) {
    uint32_t v;
    std::memcpy(&v,src+4*i,4);
    dst[i]=xe::GpuSwap(v,endian);
  }
}

// The same unit can be drawn with different transforms. Avoid evicting
// another unit on every alternating draw when their addresses hash alike.
// Keep large models separate so they can't displace the small ones.
struct MeshCache {
  struct Layout {
    struct Part {
      unsigned stride=0,words=0;
      xe::Endian endian{};
      bool operator==(const Part&) const=default;
    };
    // A single slice holds the concatenated streams. Larger declarations
    // still use the direct path, without growing the GPU allocation.
    static constexpr unsigned limit=4;
    std::array<Part,limit> parts{};
    std::array<unsigned,maxAttributes> normals{};
    bool operator==(const Layout&) const=default;
  };
  struct Entry {
    Layout layout{};
    std::vector<std::byte> source;
    std::vector<uint32_t> packed;
    uint64_t gpu=0;
    uint32_t batch=0;
    // Each entry owns one fixed slice. A source change invalidates gpu
    // but must retain the last reader of the old slice until retirement.
    uint32_t offset=0,lastReader=0;
    bool resident=false,occupied=false;
    bool writable(uint32_t current,bool pending) const {
      return !occupied || (lastReader!=current && (!pending || lastReader+1!=current));
    }
    uint32_t address=0;
    uint64_t used=0;
  };
  static constexpr size_t smallLimit=32768,largeLimit=131072;
  static constexpr size_t smallBytes=32*4*smallLimit,storageBytes=smallBytes+4*4*largeLimit;
  using Set=std::array<Entry,4>;
  std::array<Set,32> small{};
  std::array<Set,4> large{};
  uint64_t clock=0;
  uint32_t hits=0,largeHits=0,misses=0;
  Entry& slot(uint32_t address,size_t bytes,const Layout& layout) {
    // Colour and shadow declarations often fetch different spans from one
    // buffer. Give both an entry so neither invalidates the other's upload.
    const unsigned hash=((address>>2) ^ (unsigned(bytes)*0x85ebca6bu))*2654435761u;
    auto& set=bytes<=smallLimit ? small[hash>>27] : large[hash>>30];
    auto* slot=&set.front();
    for (auto& e:set) {
      if (e.used && e.address==address && e.source.size()==bytes && e.layout==layout) { slot=&e; break; }
      if (e.used<slot->used) slot=&e;
    }
    slot->used=++clock;
    slot->address=address;
    const auto way=slot-set.data();
    slot->offset=bytes<=smallLimit ? ((hash>>27)*4+way)*smallLimit
                                  : smallBytes+((hash>>30)*4+way)*largeLimit;
    return *slot;
  }
};

// Uncached streams without packed-normal conversions can be byte-swapped
// straight into the upload arena. All spans expire at the end of this draw.
struct DirectVertices {
  struct Part { const std::byte* source; unsigned words; xe::Endian endian; };
  std::array<Part,maxAttributes> parts;
  unsigned count=0,words=0;
  void upload(uint32_t* dst) const {
    for (unsigned i=0;i<count;++i) {
      const auto& p=parts[i];
      copyWords(dst,p.source,p.words,p.endian);
      dst+=p.words;
    }
  }
};

struct Declaration {
  struct Input {
    unsigned stream,offset;
    Format format;
    bool sign,normalized;
    std::array<int32_t,4> swizzle;
  };
  struct Stream { unsigned slot,stride,extent,start,words; };
  std::array<Input,maxAttributes> attr{};
  mutable std::array<Stream,maxAttributes> streams{};
  unsigned count=0,buffers=0;
  bool tileGrid=false;
  uint64_t vertexProgram=0;
  MeshCache* cache=nullptr;
  mutable MeshCache::Entry* cached=nullptr;
  ui::IndexCache::Entry* indices=nullptr;
  const Declaration* layout=nullptr;
  NativeBank bank{};
  DirectVertices* direct=nullptr;

  static unsigned width(Format format) {
    switch (format) {
      case Format::k_10_11_11: case Format::k_11_11_10:
      case Format::k_8_8_8_8: case Format::k_2_10_10_10: case Format::k_16_16:
      case Format::k_16_16_FLOAT: case Format::k_32_FLOAT: case Format::k_32: return 1;
      case Format::k_16_16_16_16: case Format::k_16_16_16_16_FLOAT:
      case Format::k_32_32_FLOAT: case Format::k_32_32: return 2;
      case Format::k_32_32_32_FLOAT: return 3;
      case Format::k_32_32_32_32_FLOAT: case Format::k_32_32_32_32: return 4;
      default: return 0;
    }
  }
  bool bind(std::span<const uint32_t> words,const GenericVertex& vs,std::span<const uint8_t> map) {
    std::array<GenericVertex::Fetch,maxAttributes> order{};
    if (!vs.count || vs.count>maxAttributes || !vs.match(map,std::span(order).first(vs.count))) return false;
    count=vs.count;
    buffers=0;
    // Walk instructions before remapping to the translated shader's inputs.
    // Mini fetches inherit the last full fetch, even across intervening ALU.
    unsigned stream=maxAttributes;
    for (unsigned at=0;at+2<words.size();at+=3) {
      unsigned i=0;
      while (i<count && order[i].instruction!=at/3) ++i;
      if (i==count) continue;
      const auto f=std::bit_cast<rex::graphics::ucode::VertexFetchInstruction>(
          std::array<uint32_t,3>{words[at],words[at+1],words[at+2]});
      if (f.offset()<0 || f.exp_adjust() || f.is_dest_relative()) return false;
      if (!f.is_mini_fetch()) {
        const unsigned slot=f.fetch_constant_index();
        if (!f.stride() || slot>=xe::kVertexFetchConstantCount || f.is_src_relative()) return false;
        stream=0;
        while (stream<buffers && (streams[stream].slot!=slot || streams[stream].stride!=f.stride())) ++stream;
        if (stream==buffers) streams[buffers++]={slot,f.stride(),0,0,0};
      }
      if (stream>=buffers) return false;
      const auto size=width(f.data_format());
      const auto end=unsigned(f.offset())+size;
      if (!size || end>streams[stream].stride) return false;
      if ((f.data_format()==Format::k_10_11_11 || f.data_format()==Format::k_11_11_10)
          && !f.is_normalized()) return false;
      streams[stream].extent=std::max(streams[stream].extent,end);
      attr[i]={stream,unsigned(f.offset()),f.data_format(),f.is_signed(),f.is_normalized(),order[i].swizzle};
    }
    return buffers>0;
  }

  // The terrain shader computes its own fetch indices. A 16x16 patch has
  // 256 material records but 289 shared corners and up to 1024 vertex IDs.
  // Preserve both tables and the unrebased first ID for terrain::expand.
  template<class Read>
  bool grid(const Registers& regs,Read&& read,std::vector<uint32_t>& out,unsigned first) const {
    if (buffers!=2 || count!=7) return false;
    // Both tables and the final base ID are completely overwritten.
    out.resize(tileWords);
    for (unsigned i=0;i<2;++i) {
      const unsigned words=i ? cornerWords : cellWords;
      const auto vf=regs.GetVertexFetch(94+i);
      if (vf.type!=xe::FetchConstantType::kVertex || vf.size<words) return false;
      const auto data=read(uint32_t(vf.address)<<2,words*4);
      if (data.size()!=words*4) return false;
      auto* dst=out.data()+(i ? cellWords : 0);
      copyWords(dst,data.data(),words,vf.endian);
    }
    out.back()=first;
    return true;
  }

  // Keep the original packed values. Maxwell can convert bytes, half floats
  // and normalized integers directly when fetching vertices.
  template<class Read>
  bool unpackRange(const Registers& regs,unsigned first,unsigned last,Read&& read,
                   std::vector<uint32_t>& vertices,GenericVertex::Swizzles& swizzles) const {
    cached=nullptr;
    if (direct) direct->count=direct->words=0;
    if (last>65535 || !count || !buffers) return false;
    if (buffers>maxAttributes || count>maxAttributes) return false;
    for (unsigned i=0;i<count;++i) swizzles[i]=attr[i].swizzle;
    if (tileGrid) return grid(regs,read,vertices,first);
    bool stream=direct!=nullptr;
    for (unsigned i=0;stream && i<count;++i)
      if (attr[i].format==Format::k_10_11_11 || attr[i].format==Format::k_11_11_10) stream=false;
    DirectVertices::Part inputs[maxAttributes];
    unsigned total=0;
    uint32_t address=0;
    for (unsigned i=0;i<buffers;++i) {
      auto& b=streams[i];
      const auto vf=regs.GetVertexFetch(b.slot);
      const uint64_t skip=uint64_t(first)*b.stride;
      const uint64_t addr=(uint64_t(vf.address)+skip)*4;
      b.start=total;
      if (!b.stride || b.stride>255 || !b.extent || b.extent>b.stride) return false;
      b.words=last*b.stride+b.extent;
      if (vf.type!=xe::FetchConstantType::kVertex || skip+b.words>vf.size ||
          addr+b.words*4>0x100000000ull || b.start+b.words>2*1024*1024) return false;
      const auto data=read(uint32_t(addr),b.words*4);
      if (data.size()!=b.words*4) return false;
      if (!i) address=uint32_t(addr);
      inputs[i]={data.data(),b.words,vf.endian};
      total+=b.words;
    }
    const size_t bytes=4*total;
    if (cache && buffers<=MeshCache::Layout::limit && bytes>=512 && bytes<=MeshCache::largeLimit) {
      MeshCache::Layout layout;
      for (unsigned i=0;i<buffers;++i)
        layout.parts[i]={streams[i].stride,inputs[i].words,inputs[i].endian};
      for (unsigned n=0;n<count;++n) {
        const auto& a=attr[n];
        if (a.format==Format::k_10_11_11 || a.format==Format::k_11_11_10)
          layout.normals[n]=1+2*(a.offset*maxAttributes+a.stream)+unsigned(a.format==Format::k_11_11_10);
      }
      cached=&cache->slot(address,bytes,layout);
      // The address only selects a candidate. Any stream can be recycled or
      // animated independently. Compare all streams before reusing the slice.
      bool match=cached->source.size()==bytes && cached->layout==layout;
      for (unsigned i=0;match && i<buffers;++i)
        match=ui::equalBytes(cached->source.data()+4*streams[i].start,inputs[i].source,4*inputs[i].words);
      if (match) {
        ++cache->hits;
        if (bytes>MeshCache::smallLimit) ++cache->largeHits;
        return true;
      }
      ++cache->misses;
      cached->gpu=0;
      cached->resident=false;
      cached->layout=layout;
      cached->source.clear();
      cached->source.reserve(bytes);
      for (unsigned i=0;i<buffers;++i) {
        const auto* p=inputs[i].source;
        cached->source.insert(cached->source.end(),p,p+4*inputs[i].words);
      }
      if (cached->packed.capacity()<total) cached->packed=std::vector<uint32_t>(total);
      else cached->packed.resize(total);
    } else if (stream) {
      std::copy_n(inputs,buffers,direct->parts.begin());
      direct->count=buffers;
      direct->words=total;
      return true;
    } else vertices.resize(total);
    for (unsigned i=0;i<buffers;++i) {
      const auto b=streams[i];
      auto* dest=(cached ? cached->packed.data() : vertices.data())+b.start;
      copyWords(dest,cached ? cached->source.data()+4*b.start : inputs[i].source,b.words,inputs[i].endian);
      for (unsigned n=0;n<count;++n) {
        const auto a=attr[n];
        if (a.stream!=i || (a.format!=Format::k_10_11_11 && a.format!=Format::k_11_11_10)) continue;
        bool done=false;
        for (unsigned k=0;k<n;++k)
          if (attr[k].stream==i && attr[k].offset==a.offset && attr[k].format==a.format) done=true;
        if (!done) {
          const auto stride=b.stride;
          unsigned j=a.offset;
          for (;j+3*stride<b.words;j+=4*stride) {
            for (unsigned k=0;k<4;++k) dest[j+k*stride]=normal10(dest[j+k*stride],a.format);
          }
          for (;j<b.words;j+=stride) dest[j]=normal10(dest[j],a.format);
        }
      }
    }
    return true;
  }
};
}  // namespace ra3::gpu::world
