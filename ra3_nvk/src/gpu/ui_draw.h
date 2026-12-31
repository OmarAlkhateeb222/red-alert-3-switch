#pragma once
#include "framebuffer.h"
#include "parallel_scan.h"
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

// The title's Render2D batches use a position, UV and diffuse color. They can
// reference a subrectangle of a much larger atlas, including a 4096x1024 BC3.
namespace ra3::gpu::ui {
namespace xe=rex::graphics::xenos;
namespace reg=rex::graphics::reg;
using screen::Registers;
using screen::Fetch;
constexpr uint64_t render2D=0xA09D15C344237F6Bull;
constexpr uint64_t observedVertex=0xA1E54232BBC24282ull;
constexpr uint64_t movieVertex=0xBEECAB170DC8D7A4ull;
constexpr uint64_t gammaPixel=0xA485E7DB21092E79ull;

inline bool candidate(const Registers& regs,xe::PrimitiveType type,uint32_t count,
                      bool indexed,bool explicitMode,bool allowQuads=false,bool allowStrips=false,bool allowLines=false) {
  const auto draw=regs.Get<reg::VGT_DRAW_INITIATOR>();
  const bool faces=(type==xe::PrimitiveType::kTriangleList && count%3==0) ||
                   (allowLines && type==xe::PrimitiveType::kLineList && count%2==0) ||
                   (allowLines && type==xe::PrimitiveType::kLineStrip && count>=2) ||
                   (allowStrips && type==xe::PrimitiveType::kTriangleStrip && count>=3) ||
                   (allowQuads && type==xe::PrimitiveType::kQuadList && count%4==0 && count/4<=65535/6);
  return !explicitMode && count && count<=65535 && faces && type==draw.prim_type &&
         count==draw.num_indices && !draw.not_eop && draw.major_mode==xe::MajorMode::kImplicit &&
         draw.source_select==(indexed ? xe::SourceSelect::kDMA : xe::SourceSelect::kAutoIndex) &&
         regs.Get<reg::RB_MODECONTROL>().edram_mode==xe::EdramMode::kColorDepth;
}

// Read unaligned DMA data in 16-byte blocks so the compiler can reverse
// bytes and reduce eight index ranges in parallel on ARM64.
template<bool Swap>
inline std::pair<unsigned,unsigned> indices16(const std::byte* src,std::span<uint16_t> dst) {
  std::array<uint16_t,8> lo{},hi{},block;
  lo.fill(0xffff);
  size_t i=0;
  for (;i+8<=dst.size();i+=8) {
    std::memcpy(block.data(),src+2*i,16);
    for (unsigned j=0;j<8;++j) {
      if constexpr (Swap) block[j]=std::byteswap(block[j]);
      lo[j]=std::min(lo[j],block[j]);
      hi[j]=std::max(hi[j],block[j]);
    }
    std::memcpy(dst.data()+i,block.data(),16);
  }
  auto first=*std::min_element(lo.begin(),lo.end()),last=*std::max_element(hi.begin(),hi.end());
  for (;i<dst.size();++i) {
    uint16_t v;
    std::memcpy(&v,src+2*i,2);
    if constexpr (Swap) v=std::byteswap(v);
    dst[i]=v;
    first=std::min(first,v);
    last=std::max(last,v);
  }
  if (first) for (auto& v:dst) v=uint16_t(v-first);
  return {first,last};
}

inline bool equalBytes(const std::byte* a,const std::byte* b,size_t size);

// Identical DMA lists often serve the light, reflection and main passes.
// Each slot owns a fixed GPU slice. Keep the source in CPU memory so a hit
// never reads back from the GPU. The current base vertex is applied afterwards.
struct IndexCache {
  static constexpr unsigned limit=16384, ways=4, sets=32, storageBytes=limit*ways*sets;
  struct Entry {
    std::vector<std::byte> source;
    uint64_t used=0;
    uint32_t address=0,offset=0,reader=0;
    unsigned lo=0,hi=0;
    bool swap=false,resident=false,occupied=false;
    bool writable(uint32_t batch,bool pending) const {
      return !occupied || (reader!=batch && (!pending || reader+1!=batch));
    }
  };
  std::array<std::array<Entry,ways>,sets> slots{};
  uint64_t clock=0;
  uint32_t bypasses=0;
  Entry* decode(uint32_t address,std::span<const std::byte> src,bool swap,
                std::vector<uint16_t>& dst) {
    if (src.size()<256 || src.size()>limit || src.size()%2) return nullptr;
    ++clock;
    const unsigned set=(((address>>1)^uint32_t(src.size()))*2654435761u)>>27;
    auto& bucket=slots[set];
    auto* slot=&bucket.front();
    for (auto& e:bucket) {
      if (e.address==address && e.source.size()==src.size() && e.swap==swap) {
        if (e.resident && equalBytes(src.data(),e.source.data(),src.size())) {
          e.used=clock;
          dst.clear();
          return &e;
        }
        // Prefer the same slot for a modified list once it is cold.
        slot=&e;
        break;
      }
      if (e.used<slot->used) slot=&e;
    }
    // A sweep of unique models can cycle through every way without a
    // single hit. Protect recently used slices for about two busy frames.
    // A bypass still decodes the current bytes into the transient arena.
    if (slot->occupied && clock-slot->used<=1024) {
      ++bypasses;
      return nullptr;
    }
    // Evict only the CPU view here. An older command list may still use
    // the slice, in which case submit() uses its normal transient arena.
    slot->resident=false;
    slot->used=clock;
    slot->address=address;
    slot->offset=(set*ways+(slot-bucket.data()))*limit;
    slot->swap=swap;
    slot->source.assign(src.begin(),src.end());
    dst.resize(src.size()/2);
    auto range=swap ? indices16<true>(slot->source.data(),dst) : indices16<false>(slot->source.data(),dst);
    slot->lo=range.first;
    slot->hi=range.second;
    return slot;
  }
};

// Include the base vertex before compacting the active interval. Xbox offsets
// wrap at 24 bits, so a negative base may cancel an unsigned DMA index.
template<class Declaration,class Read>
bool geometry(const Registers& regs,const Declaration& decl,Read&& read,IndexedUpload& out,
              bool allowQuads=false,bool copyPixelBank=true,bool allowStrips=false,bool allowLines=false,
              const uint32_t** directBank=nullptr,IndexCache* cache=nullptr,
              IndexCache::Entry** indexSlot=nullptr) {
  using namespace rex::graphics;
  if (indexSlot) *indexSlot=nullptr;
  const auto draw=regs.Get<reg::VGT_DRAW_INITIATOR>();
  const unsigned count=draw.num_indices;
  if (!candidate(regs,draw.prim_type,count,draw.source_select==xe::SourceSelect::kDMA,false,allowQuads,allowStrips,allowLines)) return false;
  const auto dma=regs.Get<reg::VGT_DMA_SIZE>();
  const unsigned base=regs.Get<reg::VGT_INDX_OFFSET>().indx_offset;
  const unsigned step=draw.index_size==xe::IndexFormat::kInt16 ? 2 : 4;
  std::span<const std::byte> ib;
  if (draw.source_select==xe::SourceSelect::kDMA) {
    if (dma.num_words<count || (step==2 && dma.swap_mode!=xe::Endian::kNone &&
        dma.swap_mode!=xe::Endian::k8in16)) return false;
    ib=read(regs[XE_GPU_REG_VGT_DMA_BASE]&~(step-1),count*step);
    if (ib.size()!=count*step) return false;
  }
  auto index=[&](unsigned i) {
    uint32_t value=i;
    if (!ib.empty()) {
      if (step==2) {
        uint16_t word;
        std::memcpy(&word,ib.data()+2*i,2);
        value=xe::GpuSwap(word,dma.swap_mode);
      } else {
        std::memcpy(&value,ib.data()+4*i,4);
        value=xe::GpuSwap(value,dma.swap_mode);
      }
    }
    return (value+base)&0xffffffu;
  };
  const bool quads=draw.prim_type==xe::PrimitiveType::kQuadList;
  unsigned first=0xffffffu,last=0;
  if ((draw.prim_type==xe::PrimitiveType::kTriangleStrip || draw.prim_type==xe::PrimitiveType::kLineStrip) && !ib.empty() &&
      regs.Get<reg::PA_SU_SC_MODE_CNTL>().multi_prim_ib_ena) {
    // Identify the reset before rebasing, and exclude it from the fetch span.
    out.indices.resize(count);
    const auto reset=regs.Get<reg::VGT_MULTI_PRIM_IB_RESET_INDX>().reset_indx;
    const unsigned marker=(base+(step==2 ? uint16_t(reset) : reset))&0xffffffu;
    for (unsigned i=0;i<count;++i) {
      const unsigned v=index(i);
      if (v==marker) continue;
      first=std::min(first,v); last=std::max(last,v);
    }
    if (last<first || last-first>=65535) return false;
    for (unsigned i=0;i<count;++i) {
      const unsigned v=index(i);
      out.indices[i]=v==marker ? 0xffffu : uint16_t(v-first);
    }
  } else if (!quads && !ib.empty() && step==2) {
    const bool swap=dma.swap_mode==xe::Endian::k8in16;
    IndexCache::Entry* entry=nullptr;
    if (cache && indexSlot)
      *indexSlot=entry=cache->decode(regs[XE_GPU_REG_VGT_DMA_BASE]&~1u,ib,swap,out.indices);
    if (!entry) out.indices.resize(count);
    const auto [lo,hi]=entry ? std::pair{entry->lo,entry->hi} :
        swap ? indices16<true>(ib.data(),out.indices) : indices16<false>(ib.data(),out.indices);
    first=(base+lo)&0xffffffu;
    last=(base+hi)&0xffffffu;
    // A partial wrap spans more than 65535 vertices. A full wrap, such
    // as a negative base cancelling every index, preserves the deltas.
    if (last<first) return false;
  } else {
    if (!quads) out.indices.resize(count);
    for (unsigned i=0;i<count;++i) {
      const auto v=index(i);
      if (!quads) out.indices[i]=uint16_t(v);
      first=std::min(first,v); last=std::max(last,v);
    }
    if (last-first>65535) return false;
    if (quads) {
      out.indices.clear();
      out.indices.reserve(count/4*6);
      for (unsigned i=0;i<count;i+=4)
        for (unsigned j:{0,1,2,0,2,3}) out.indices.push_back(uint16_t(index(i+j)-first));
    } else if (uint16_t(first)) {
      for (auto& v:out.indices) v=uint16_t(v-uint16_t(first));
    }
  }
  if constexpr (std::is_same_v<Declaration,VertexDeclaration>) {
    if (!decl.unpack(regs,out.indices,read,out.vertices,out.fetch.emplace(),first)) return false;
  } else if (!decl.unpackRange(regs,first,last-first,read,out.vertices,out.fetch.emplace())) return false;
  // Render2D uses c124..127. Copy the complete hardware constant bank, even
  // when the guest size register only describes the last uploaded range.
  const auto vs=regs.Get<reg::SQ_VS_CONST>().base,ps=regs.Get<reg::SQ_PS_CONST>().base;
  if (vs>256 || ps>256) return false;
  const auto* constants=&regs[XE_GPU_REG_SHADER_CONSTANT_000_X+4*vs];
  if (directBank) *directBank=constants;
  else std::memcpy(out.vertexConstants.data(),constants,4096);
  if (copyPixelBank) std::memcpy(out.pixelConstants.data(),&regs[XE_GPU_REG_SHADER_CONSTANT_000_X+4*ps],4096);
  return true;
}

// Menu atlas padding can carry saturated RGB under zero alpha. Keep the BC3
// alpha plane and clear only fully invisible blocks before linear filtering.
inline unsigned clearPadding(std::span<uint32_t> bc3) {
  unsigned cleared=0;
  for (size_t i=0;i+3<bc3.size();i+=4) {
    // Endpoints 255,0 and sixteen selectors of 1.
    if (bc3[i]!=0x924900ffu || bc3[i+1]!=0x24924924u || !(bc3[i+2]|bc3[i+3])) continue;
    bc3[i+2]=bc3[i+3]=0;
    ++cleared;
  }
  return cleared;
}

inline Fetch atlasKey(Fetch tf) {
  // The same image can be bound for two different passes. A 2D
  // non-array sampler only uses X/Y addressing, never clamp_z.
  if (tf.dimension==xe::DataDimension::k2DOrStacked && !tf.stacked)
    tf.clamp_z=xe::ClampMode::kRepeat;
  return tf;
}

// Wrapping and filtering are draw state. They never affect the bytes decoded
// from the base level. Keep format, mip placement, swizzle and size in the key.
inline bool sameImage(Fetch a,Fetch b) {
  a.clamp_x=b.clamp_x;
  a.clamp_y=b.clamp_y;
  a.mag_filter=b.mag_filter;
  a.min_filter=b.min_filter;
  a.mip_filter=b.mip_filter;
  a.aniso_filter=b.aniso_filter;
  a.lod_bias=b.lod_bias;
  return !std::memcmp(&a,&b,sizeof(a));
}

// A single address can have more than one view, for example a diffuse map
// and an opaque-alpha variant. Keep distinct images in the existing LRU.
// Switching views invalidates the same-frame shortcut for the other view.
template<class Slots>
auto* atlasSlot(Slots& slots,uint8_t& hint,const Fetch& tf,bool clean,
                typename Slots::value_type* pinned,typename Slots::value_type* other) {
  auto available=[&](auto& e){return &e!=pinned && &e!=other;};
  auto matches=[&](auto& e){return e.cleaned==clean && sameImage(tf,e.source.descriptor);};
  auto& recent=slots[hint];
  if (available(recent) && matches(recent)) return &recent;
  typename Slots::value_type *found=nullptr,*oldest=nullptr;
  for (auto& e:slots) {
    if (e.source.descriptor.base_address==tf.base_address) {
      if (available(e) && matches(e)) found=&e;
      else { e.checked=0; e.source.scan={}; }
    }
    if (available(e) && (!oldest || e.source.used<oldest->source.used)) oldest=&e;
  }
  auto* slot=found ? found : oldest;
  if (slot) hint=uint8_t(slot-slots.data());
  return slot;
}

// Guest addresses can be recycled. Compare every byte before reusing a match.
inline bool equalBytes(const std::byte* a,const std::byte* b,size_t size) {
#if defined(__aarch64__)
  auto line=[&](unsigned i) {
    const auto x=vld1q_u8_x4(reinterpret_cast<const uint8_t*>(a+i));
    const auto y=vld1q_u8_x4(reinterpret_cast<const uint8_t*>(b+i));
    const auto lo=vorrq_u8(veorq_u8(x.val[0],y.val[0]),veorq_u8(x.val[1],y.val[1]));
    const auto hi=vorrq_u8(veorq_u8(x.val[2],y.val[2]),veorq_u8(x.val[3],y.val[3]));
    // A pairwise maximum preserves every nonzero difference and avoids a
    // serial OR dependency spanning all sixteen vectors.
    return vpmaxq_u8(lo,hi);
  };
  // Reject a changed prefix early. For large matching spans accumulate
  // differences in NEON and branch on the result once per 2 KiB. OR keeps
  // even identical differences in multiple blocks from cancelling out.
  auto group=[&]() {
    const auto lo=vorrq_u8(line(0),line(64));
    const auto hi=vorrq_u8(line(128),line(192));
    return vorrq_u8(lo,hi);
  };
  auto prefetch=[&]() {
    __builtin_prefetch(a+768,0,0);
    __builtin_prefetch(b+768,0,0);
    __builtin_prefetch(a+896,0,0);
    __builtin_prefetch(b+896,0,0);
  };
  if (size>=4096) {
    prefetch();
    if (vmaxvq_u8(group())) return false;
    a+=256; b+=256; size-=256;
    do {
      uint8x16_t diff{};
      const auto* end=a+2048;
      do {
        prefetch();
        diff=vorrq_u8(diff,group());
        a+=256; b+=256;
      } while (a!=end);
      if (vmaxvq_u8(diff)) return false;
      size-=2048;
    } while (size>=3072);  // Leave at least 1 KiB for the prefetches.
  }
  for (;size>=256;size-=256,a+=256,b+=256) {
    if (size>=1024) prefetch();
    if (vmaxvq_u8(group())) return false;
  }
  for (;size>=64;size-=64,a+=64,b+=64) if (vmaxvq_u8(line(0))) return false;
#endif
  return !size || !std::memcmp(a,b,size);
}

using TextureScan=ParallelScan<equalBytes>;
inline bool compareTexture(TextureScan* worker,const std::byte* a,const std::byte* b,size_t bytes) {
  return worker && bytes>=TextureScan::minimum ? worker->matches(a,b,bytes) : equalBytes(a,b,bytes);
}

// Large compressed world textures are expensive to scan in full each frame.
// Require four consecutive matches, then check one quarter plus anchors.
// An isolated edit away from the anchors is detected within four frames.
// A gap, descriptor change or any other texture use restores full validation.
struct MaterialScan {
  uint32_t last=0;
  unsigned stable=0;
  bool matches(std::span<const std::byte> now,std::span<const std::byte> previous,uint32_t frame,
               TextureScan* worker=nullptr) {
    if (now.size()!=previous.size()) { *this={}; return false; }
    if (!frame || last+1!=frame || now.size()<65536) stable=0;
    last=frame;
    const auto same=[&](size_t offset,size_t length) {
      return compareTexture(worker,now.data()+offset,previous.data()+offset,length);
    };
    const auto n=now.size();
    if (stable<4) {
      const bool match=same(0,n);
      stable=match ? stable+1 : 0;
      return match;
    }
    const size_t begin=n*(frame%4)/4,end=n*(frame%4+1)/4;
    if (same(0,128) && same(n/2,128) && same(n-128,128) && same(begin,end-begin)) return true;
    stable=0;
    return false;
  }
};

struct Atlas {
  MaterialScan scan;
  Fetch descriptor{};
  std::vector<std::byte> bytes;
  uint64_t used=0;

  // FXOceanCubeMap has six contiguous 128x128 FP16 faces. The
  // remaining levels live at a different address. Never treat them as faces.
  template<class Read>
  bool oceanCube(Fetch tf,Read&& read,IndexedUpload& out,bool resident,TextureScan* worker=nullptr) {
    if (tf.type!=xe::FetchConstantType::kTexture || !tf.base_address ||
        tf.dimension!=xe::DataDimension::kCube || tf.size_2d.stack_depth!=5 || tf.stacked ||
        tf.size_2d.width!=127 || tf.size_2d.height!=127 || tf.pitch!=4 ||
        tf.format!=screen::Format::k_16_16_16_16_FLOAT ||
        tf.mip_min_level) return false;
    constexpr unsigned length=128*128*6*8;
    auto src=read(uint32_t(tf.base_address)<<12,length);
    if (src.size()!=length) return false;
    out.rgba.clear();
    if (resident && bytes.size()==length && !std::memcmp(&tf,&descriptor,sizeof(tf)) &&
        compareTexture(worker,src.data(),bytes.data(),length)) return true;
    bytes.assign(src.begin(),src.end());
    descriptor=tf;
    out.rgba.resize(length/4);
    if (!tf.tiled && tf.endianness==xe::Endian::kNone) {
      std::memcpy(out.rgba.data(),bytes.data(),length);
      return true;
    }
    for (unsigned y=0;y<128;++y) for (unsigned x=0;x<128;++x) {
      const unsigned offset=tf.tiled ? rex::graphics::texture_util::GetTiledOffset2D(x,y,128,3) : 8*(128*y+x);
      for (unsigned face=0;face<6;++face) {
        uint32_t pair[2];
        std::memcpy(pair,bytes.data()+face*128*128*8+offset,8);
        auto* dst=out.rgba.data()+2*(face*128*128+y*128+x);
        dst[0]=xe::GpuSwap(pair[0],tf.endianness);
        dst[1]=xe::GpuSwap(pair[1],tf.endianness);
      }
    }
    return true;
  }

  template<class Read>
  bool prepare(Fetch tf,Read&& read,IndexedUpload& out,bool resident,bool native=false,uint32_t worldFrame=0,
               TextureScan* worker=nullptr) {
    tf=atlasKey(tf);
    out.width=tf.size_2d.width+1;
    out.height=tf.size_2d.height+1;
    const unsigned w=out.width,h=out.height;
    if (!screen::baseLevel(tf,w,h) || h>2048 || w*h>2048*2048) return false;
    if (resident && !bytes.empty() && sameImage(tf,descriptor)) {
      auto now=read(uint32_t(tf.base_address)<<12,bytes.size());
      // Always check the entire source on a sampler change. Update the draw
      // descriptor even if we can keep the existing GPU image.
      const bool unchanged=!std::memcmp(&tf,&descriptor,sizeof(tf));
      if (scan.matches(now,bytes,native && unchanged ? worldFrame : 0,worker)) {
        descriptor=tf;
        out.rgba.clear();
        return true;
      }
    }
    scan={};
    std::span<const std::byte> source;
    auto map=[&](uint32_t a,size_t n) {
      if (n<=16*1024*1024) source=read(a,n);
      return source;
    };
    auto level=tf;
    level.mip_max_level=0;
    using F=screen::Format;
    if (!native && (tf.format==F::k_8 || tf.format==F::k_8_A || tf.format==F::k_8_B) &&
        !tf.num_format && !tf.exp_adjust && !tf.packed_mips) {
      // Single-channel coverage, noise and visibility maps can route R
      // to any combination of colour/alpha lanes. Reject absent channels.
      uint32_t repeat=0,ones=0;
      for (unsigned i=0;i<4;++i) {
        const unsigned lane=(tf.swizzle>>(3*i))&7;
        if (!lane) repeat|=1u<<(8*i);
        else if (lane==5) ones|=255u<<(8*i);
        else if (lane!=4) return false;
      }
      auto coverage=screen::plane(tf,w,h,map);
      if (!coverage) return false;
      out.rgba.resize(w*h);
      for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
        out.rgba[y*w+x]=ones|repeat*coverage->sample(x,y);
      bytes.assign(source.begin(),source.end());
      descriptor=tf;
      return true;
    }
    auto pixels=native ? texture::decode(level,map,true) : screen::color(tf,map);
    if (!pixels || source.empty()) return false;
    bytes.assign(source.begin(),source.end());
    descriptor=tf;
    out.rgba=std::move(*pixels);
    return true;
  }
};

// Render2D clips nested panels with colour-disabled geometry. Keep these
// separate from world selection IDs, even when the HUD overlays a battle.
inline void stencil(const Registers& regs,RasterOptions& r) {
  const auto control=regs.Get<reg::RB_DEPTHCONTROL>();
  r.uiLayer=true;
  r.uiStencil=control.stencil_enable;
  r.stencilWrite=0;
  if (!r.uiStencil) return;
  const auto ref=regs.Get<reg::RB_STENCILREFMASK>();
  r.stencilRef=ref.stencilref;
  r.stencilRead=ref.stencilmask;
  r.stencilWrite=ref.stencilwritemask;
  r.stencilFunc=uint8_t(control.stencilfunc);
  r.stencilFail=uint8_t(control.stencilfail);
  r.stencilPass=uint8_t(control.stencilzpass);
}

// Plain clip shapes need no atlas at all. Preserve the original textured
// pixel shader whenever an alpha comparison can cut holes in the shape.
inline bool solidClip(const frame::State& s) {
  return s.raster.uiStencil && !s.raster.writeMask && (!s.system[8] || s.system[9]==7.f);
}

// A 720p layer, independent of the strict standalone EDRAM
// resolve path. Use the hardware viewport and clip the two scissor rectangles.
inline std::optional<frame::State> state(const Registers& regs,unsigned width=screen::width,unsigned height=screen::height) {
  using namespace rex::graphics;
  using Blend=RasterOptions::Blend;
  frame::State s{{regs.Get<reg::RB_COLOR_INFO>().color_base,width,height}};
  const auto window=regs.Get<reg::PA_SC_WINDOW_SCISSOR_TL>();
  const auto limit=regs.Get<reg::PA_SC_WINDOW_SCISSOR_BR>();
  const auto tl=regs.Get<reg::PA_SC_SCREEN_SCISSOR_TL>();
  const auto br=regs.Get<reg::PA_SC_SCREEN_SCISSOR_BR>();
  const auto offset=regs.Get<reg::PA_SC_WINDOW_OFFSET>();
  const int ox=window.window_offset_disable ? 0 : int(offset.window_x_offset);
  const int oy=window.window_offset_disable ? 0 : int(offset.window_y_offset);
  const int x=std::max({0,int(tl.tl_x),int(window.tl_x)+ox});
  const int y=std::max({0,int(tl.tl_y),int(window.tl_y)+oy});
  const int right=std::min({int(width),int(br.br_x),int(limit.br_x)+ox});
  const int bottom=std::min({int(height),int(br.br_y),int(limit.br_y)+oy});
  if (right<=x || bottom<=y) return {};
  auto& r=s.raster;
  r.x=x; r.y=y; r.width=right-x; r.height=bottom-y;
  const auto color=regs.Get<reg::RB_COLORCONTROL>();
  r.writeMask=regs.Get<reg::RB_COLOR_MASK>().value&15;
  const auto blend=regs.Get<reg::RB_BLENDCONTROL>().value&0x1fffu;
  r.blend=blend==0x101 ? Blend::Additive : blend==0x701 ? Blend::Premultiplied :
          blend==0x106 ? Blend::AlphaAdditive : blend==1 ? Blend::Replace : Blend::Straight;
  const bool move=regs.Get<reg::PA_SU_SC_MODE_CNTL>().vtx_window_offset_enable;
  const float adjust=regs.Get<reg::PA_SU_VTX_CNTL>().pix_center==xe::PixelCenter::kD3DZero ? .5f : 0.f;
  const float sx=2.f/width,sy=-2.f/height;
  auto& sys=s.system;
  sys[0]=sx*regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_XSCALE);
  sys[1]=sy*regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_YSCALE);
  // UI has no depth test. Keep all vertices inside the clip interval.
  sys[2]=0.f; sys[6]=.5f;
  sys[4]=sx*(regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_XOFFSET)+adjust+(move ? offset.window_x_offset : 0))-1.f;
  sys[5]=sy*(regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_YOFFSET)+adjust+(move ? offset.window_y_offset : 0))+1.f;
  sys[8]=float(color.alpha_test_enable);
  sys[9]=float(color.alpha_func);
  sys[10]=color.alpha_test_enable ? regs.Get<float>(XE_GPU_REG_RB_ALPHA_REF) : 0.f;
  if (!sys[0] || !sys[1] || !std::all_of(sys.begin(),sys.begin()+11,[](float v){return std::isfinite(v);})) return {};
  return s;
}
}  // namespace ra3::gpu::ui
