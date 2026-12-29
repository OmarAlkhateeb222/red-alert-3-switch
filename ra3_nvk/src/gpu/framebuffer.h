#pragma once

#include "xenos_draw.h"
#include "screen_draw.h"
#include "raster_options.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace ra3::gpu::frame {
namespace xe = rex::graphics::xenos;
namespace reg = rex::graphics::reg;
using rex::graphics::RegisterFile;

// The SDK routes both rasterization and EDRAM resolves through IssueDraw.
// A resolve has a different vertex format and doesn't bind the indexed pair.
template<class Draw,class Copy>
bool route(const RegisterFile& regs,xe::PrimitiveType primitive,uint32_t count,
           bool indexed,bool explicitMode,Draw&& draw,Copy&& copy) {
  switch (regs.Get<reg::RB_MODECONTROL>().edram_mode) {
    case xe::EdramMode::kNoOperation: return true;
    case xe::EdramMode::kColorDepth: return draw();
    case xe::EdramMode::kCopy: {
      const auto vgt=regs.Get<reg::VGT_DRAW_INITIATOR>();
      return !indexed && !explicitMode && primitive==xe::PrimitiveType::kRectangleList &&
             count==3 && vgt.prim_type==primitive && vgt.num_indices==count &&
             vgt.source_select==xe::SourceSelect::kAutoIndex && !vgt.not_eop &&
             vgt.major_mode==xe::MajorMode::kImplicit && !regs.Get<reg::VGT_INDX_OFFSET>().indx_offset &&
             copy();
    }
    default: return false;
  }
}

struct Target {
  uint32_t base,width,height;
  bool operator==(const Target&) const = default;
  uint32_t tiles() const {
    return xe::GetSurfacePitchTiles(width,xe::MsaaSamples::k1X,false) *
           ((height+xe::kEdramTileHeightSamples-1)/xe::kEdramTileHeightSamples);
  }
};

inline bool compatible(const RegisterFile& regs,Target target,bool allowClip=false) {
  const auto surface=regs.Get<reg::RB_SURFACE_INFO>();
  const auto color=regs.Get<reg::RB_COLOR_INFO>();
  const auto screen=regs.Get<reg::PA_SC_SCREEN_SCISSOR_TL>();
  const auto end=regs.Get<reg::PA_SC_SCREEN_SCISSOR_BR>();
  const auto window=regs.Get<reg::PA_SC_WINDOW_SCISSOR_TL>();
  const auto limit=regs.Get<reg::PA_SC_WINDOW_SCISSOR_BR>();
  return target.width && target.width<=1920 && target.height && target.height<=1080 &&
         target.base==color.color_base && !color.color_base_bit_11 && target.base+target.tiles()<=xe::kEdramTileCount &&
         color.color_format==xe::ColorRenderTargetFormat::k_8_8_8_8 && !color.color_exp_bias &&
         surface.msaa_samples==xe::MsaaSamples::k1X && surface.surface_pitch==target.width &&
         (allowClip || (screen.tl_x<=0 && screen.tl_y<=0 &&
                        end.br_x>=int(target.width) && end.br_y>=int(target.height))) &&
         !window.tl_x && !window.tl_y && limit.br_x>=target.width && limit.br_y>=target.height &&
         !regs.Get<reg::PA_SC_WINDOW_OFFSET>().value;
}

// Only single-sample, disjoint 32-bit color and depth surfaces. Wrapped
// EDRAM or aliasing would require sharing the underlying tile storage.
inline std::optional<Target> depthTarget(const RegisterFile& regs,Target color) {
  const auto info=regs.Get<reg::RB_DEPTH_INFO>();
  const uint32_t base=info.depth_base, tiles=color.tiles();
  if (info.depth_base_bit_11 || info.depth_format!=xe::DepthRenderTargetFormat::kD24S8 ||
      base+tiles>xe::kEdramTileCount || (base<color.base+tiles && color.base<base+tiles)) return {};
  return Target{base,color.width,color.height};
}

struct State {
  Target target;
  std::array<float,64> system{};
  RasterOptions raster{};
  std::optional<Target> depth{};
};

// The window scissor defines the target. Screen clipping can vary between
// layers without changing that target or the translated viewport transform.
inline std::optional<State> drawState(const RegisterFile& regs) {
  using namespace rex::graphics;
  const auto limit=regs.Get<reg::PA_SC_WINDOW_SCISSOR_BR>();
  State state{{regs.Get<reg::RB_COLOR_INFO>().color_base,limit.br_x,limit.br_y}};
  const auto depth=regs.Get<reg::RB_DEPTHCONTROL>();
  const auto blend=regs.Get<reg::RB_BLENDCONTROL>();
  const auto color=regs.Get<reg::RB_COLORCONTROL>();
  const auto raster=regs.Get<reg::PA_SU_SC_MODE_CNTL>();
  const auto clip=regs.Get<reg::PA_CL_CLIP_CNTL>();
  if (regs.Get<reg::RB_MODECONTROL>().edram_mode!=xe::EdramMode::kColorDepth ||
      !compatible(regs,state.target,true) || regs.Get<reg::RB_COLOR_MASK>().value!=15 ||
      (!depth.z_enable && depth.z_write_enable) || depth.stencil_enable ||
      color.alpha_to_mask_enable || (raster.cull_front && raster.cull_back) || raster.multi_prim_ib_ena ||
      raster.persp_corr_dis || raster.poly_mode!=xe::PolygonModeEnable::kDisabled ||
      raster.poly_offset_front_enable || raster.poly_offset_back_enable ||
      clip.ucp_ena || clip.clip_disable || regs.Get<reg::PA_CL_VTE_CNTL>().value!=0x3f) return {};
  const auto tl=regs.Get<reg::PA_SC_SCREEN_SCISSOR_TL>();
  const auto br=regs.Get<reg::PA_SC_SCREEN_SCISSOR_BR>();
  const int x=std::max(0,int(tl.tl_x)), y=std::max(0,int(tl.tl_y));
  const int right=std::min(int(state.target.width),int(br.br_x));
  const int bottom=std::min(int(state.target.height),int(br.br_y));
  if (right<=x || bottom<=y) return {};
  using Blend=RasterOptions::Blend;
  auto& out=state.raster;
  if (raster.cull_front) out.cull=RasterOptions::Cull::Front;
  if (raster.cull_back) out.cull=RasterOptions::Cull::Back;
  out.clockwise=raster.face;
  out.x=x; out.y=y; out.width=right-x; out.height=bottom-y;
  switch (blend.value) {
    case 0x00010001: out.blend=Blend::Replace; break;
    case 0x07010706: out.blend=Blend::Straight; break;
    case 0x07010701: out.blend=Blend::Premultiplied; break;
    case 0x01000101: out.blend=Blend::Additive; break; // Preserve destination alpha.
    default: return {};
  }
  auto& sys=state.system;
  const float adjust=regs.Get<reg::PA_SU_VTX_CNTL>().pix_center==xe::PixelCenter::kD3DZero ? 0.5f : 0.f;
  const float sx=2.f/state.target.width, sy=-2.f/state.target.height;
  sys[0]=sx*regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_XSCALE);
  sys[1]=sy*regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_YSCALE);
  sys[2]=regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_ZSCALE);
  sys[4]=sx*(regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_XOFFSET)+adjust)-1.f;
  sys[5]=sy*(regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_YOFFSET)+adjust)+1.f;
  sys[6]=regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_ZOFFSET);
  if (depth.z_enable) {
    // The vertex translator applies the viewport before hardware clipping.
    // Only the default D3D depth interval preserves both clip planes here.
    if (!clip.dx_clip_space_def || sys[2]!=1.f || sys[6]!=0.f) return {};
    state.depth=depthTarget(regs,state.target);
    if (!state.depth) return {};
    out.depthFunc=uint32_t(depth.zfunc);
    out.depthWrite=depth.z_write_enable;
  }
  sys[8]=float(color.alpha_test_enable);
  sys[9]=float(color.alpha_func);
  sys[10]=color.alpha_test_enable ? regs.Get<float>(XE_GPU_REG_RB_ALPHA_REF) : 0.f;
  if (!sys[0] || !sys[1] || !std::all_of(sys.begin(),sys.begin()+11,[](float f){return std::isfinite(f);}))
    return {};
  std::memcpy(sys.data()+12,&regs[XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031],8*sizeof(uint32_t));
  std::memcpy(sys.data()+20,&regs[XE_GPU_REG_SHADER_CONSTANT_LOOP_00],32*sizeof(uint32_t));
  return state;
}

struct Resolve {
  Target source;
  uint32_t address,pitch,bytes;
  xe::Endian endian;
};

// Restrict resolves to an exact, full-surface rectangle. The destination pitch
// may include unused tiles. Never treat a partial rectangle as a full copy.
template<class Read>
std::optional<Resolve> plan(const RegisterFile& regs,Target target,Read&& read,
                            std::optional<Target> boundDepth={}) {
  using namespace rex::graphics;
  const auto control=regs.Get<reg::RB_COPY_CONTROL>();
  const auto info=regs.Get<reg::RB_COPY_DEST_INFO>();
  const auto size=regs.Get<reg::RB_COPY_DEST_PITCH>();
  const uint32_t address=regs[XE_GPU_REG_RB_COPY_DEST_BASE];
  const auto fetch=regs.GetVertexFetch(0);
  if (regs.Get<reg::RB_MODECONTROL>().edram_mode!=xe::EdramMode::kCopy || !compatible(regs,target) ||
      (target.width|target.height)%xe::kResolveAlignmentPixels ||
      control.copy_src_select || control.copy_sample_select!=xe::CopySampleSelect::k0 ||
      control.copy_command!=xe::CopyCommand::kRaw || control.color_clear_enable ||
      (control.depth_clear_enable && (!boundDepth || depthTarget(regs,target)!=boundDepth)) ||
      info.copy_dest_format!=xe::ColorFormat::k_8_8_8_8 || info.copy_dest_array || info.copy_dest_slice ||
      info.copy_dest_swap || info.copy_dest_exp_bias || info.copy_dest_endian>xe::Endian128::k16in32 ||
      info.copy_dest_number!=xe::SurfaceNumberFormat::kUnsignedRepeatingFraction ||
      !address || address%xe::kTextureSubresourceAlignmentBytes || size.copy_dest_pitch<target.width ||
      size.copy_dest_pitch%32 || size.copy_dest_pitch>2048 || size.copy_dest_height!=target.height ||
      fetch.type!=xe::FetchConstantType::kVertex || fetch.size<6 || fetch.endian!=xe::Endian::k8in32)
    return {};
  auto pos=read(uint32_t(fetch.address)<<2,24);
  if (pos.size()!=24) return {};
  const float adjust=regs.Get<reg::PA_SU_VTX_CNTL>().pix_center==xe::PixelCenter::kD3DZero ? 0.5f : 0.f;
  unsigned corners=0;
  for (unsigned i=0;i<3;++i) {
    uint32_t words[2];
    std::memcpy(words,pos.data()+i*8,8);
    float x=std::bit_cast<float>(std::byteswap(words[0]))+adjust;
    float y=std::bit_cast<float>(std::byteswap(words[1]))+adjust;
    if ((x!=0 && x!=target.width) || (y!=0 && y!=target.height)) return {};
    corners|=1u<<((x!=0)+2*(y!=0));
  }
  if (std::popcount(corners)!=3) return {};
  auto bytes=texture::util::GetTiledAddressUpperBound2D(target.width,target.height,size.copy_dest_pitch,2);
  if (address>=0x20000000u || bytes>0x20000000u-address) return {};
  return Resolve{target,address,size.copy_dest_pitch,bytes,xe::Endian(info.copy_dest_endian)};
}

template<class Memory>
std::span<std::byte> mapWrite(Memory& memory,uint32_t address,size_t bytes) {
  if (!bytes || address>=0x20000000u || bytes>0x20000000u-address || !memory.physical_membase()) return {};
  auto* heap=memory.GetPhysicalHeap();
  if (!heap || heap->QueryRangeAccess(address,address+uint32_t(bytes)-1)!=rex::memory::PageAccess::kReadWrite)
    return {};
  auto* ptr=memory.template TranslatePhysical<std::byte*>(address);
  return ptr ? std::span<std::byte>{ptr,bytes} : std::span<std::byte>{};
}

inline bool write(const Resolve& r,std::span<const uint32_t> rgba,std::span<std::byte> dest) {
  const auto [base,w,h]=r.source;
  if (dest.size()!=r.bytes || rgba.size()!=size_t(w)*h || r.pitch<w || r.pitch%32 ||
      !w || !h || w>1920 || h>1080 || r.pitch>2048 ||
      r.bytes!=texture::util::GetTiledAddressUpperBound2D(w,h,r.pitch,2)) return false;
  for (uint32_t y=0;y<h;++y) for (uint32_t x=0;x<w;++x) {
    const auto offset=texture::util::GetTiledOffset2D(x,y,r.pitch,2);
    const auto word=xe::GpuSwap(rgba[y*w+x],r.endian);
    std::memcpy(dest.data()+offset,&word,4);
  }
  return true;
}

template<class Memory,class Readback,class Clear>
bool resolve(const RegisterFile& regs,Target target,Memory& memory,Readback&& readback,
             std::optional<Target> depth,Clear&& clear) {
  auto r=plan(regs,target,[&](uint32_t a,size_t n){return mapPhysicalRead(memory,a,n);},depth);
  if (!r) return false;
  auto pixels=readback();
  // Check write permissions after the GPU wait, immediately before the write.
  if (pixels.empty() || !write(*r,pixels,mapWrite(memory,r->address,r->bytes))) return false;
  // A failed or partial copy must leave depth intact. D24S8 packs the
  // normalized depth in the high 24 bits and stencil in the low byte.
  if (!regs.Get<reg::RB_COPY_CONTROL>().depth_clear_enable) return true;
  return clear(xe::UNorm24To32(regs[rex::graphics::XE_GPU_REG_RB_DEPTH_CLEAR]>>8));
}

// VdSwap programs texture slot zero before XE_SWAP. Always reread it, even
// when the CPU filled this buffer or reused a previously resolved address.
template<class Read>
std::expected<std::vector<uint32_t>,const char*> front(const RegisterFile& regs,uint32_t address,
                                                       uint32_t w,uint32_t h,Read&& read) {
  const auto tf=regs.GetTextureFetch(0);
  if (!address || address>=0x20000000u || (uint32_t(tf.base_address)<<12)!=address ||
      tf.type!=xe::FetchConstantType::kTexture ||
      (tf.format!=xe::TextureFormat::k_8_8_8_8 && tf.format!=xe::TextureFormat::k_8_8_8_8_AS_16_16_16_16 &&
       tf.format!=xe::TextureFormat::k_2_10_10_10 && tf.format!=xe::TextureFormat::k_2_10_10_10_AS_16_16_16_16) ||
      w!=1u+tf.size_2d.width || h!=1u+tf.size_2d.height || w>1920 || h>1080 ||
      tf.sign_x!=xe::TextureSign::kUnsigned || tf.sign_y!=xe::TextureSign::kUnsigned ||
      tf.sign_z!=xe::TextureSign::kUnsigned || tf.sign_w!=xe::TextureSign::kUnsigned ||
      tf.num_format || tf.exp_adjust || tf.border_size)
    return std::unexpected("Unsupported or mismatched front buffer");
  return screen::color(tf,read);
}
}  // namespace ra3::gpu::frame
