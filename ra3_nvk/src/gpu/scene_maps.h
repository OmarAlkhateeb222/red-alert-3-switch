#pragma once
#include "ui_draw.h"
#include <cmath>

namespace ra3::gpu::world {
using Bank=std::array<uint32_t,1024>;
inline float constant(const Bank& bank,unsigned row,unsigned col) {
  return std::bit_cast<float>(bank[4*row+col]);
}

// Reproject cached reflections with the camera that produced the image.
// Wake particles use their own XY transform and change every frame.
struct WaterView {
  std::array<float,12> rows{};
  bool ready=false,seen=false;
  unsigned reuse=0;
  bool project(const Bank& bank,const frame::State& state,bool wake) {
    const unsigned base=wake ? 28 : 119;
    const auto& s=state.system;
    for (unsigned j=0;j<4;++j) {
      const float w=constant(bank,base+3,j);
      const float x=constant(bank,base,j)*s[0]+w*s[4];
      const float y=constant(bank,base+1,j)*s[1]+w*s[5];
      if (!std::isfinite(x+y+w)) return false;
      rows[j]=.5f*(w+x);
      rows[4+j]=.5f*(w-y);
      rows[8+j]=w;
    }
    if (wake) {
      // The guest uses dot2 plus bias, ignoring Z.
      rows[2]=rows[6]=rows[10]=0;
      return rows[11]>.00001f;
    }
    // Exclude overhead maps and the main camera.
    return rows[10]>.001f && rows[10]<1.1f;
  }
  void advance(bool busy) {
    if (!seen || !ready) { *this={}; return; }
    seen=false;
    if (reuse) --reuse;
    else reuse=busy ? 2 : 1;
    ready=reuse!=0;
  }
  bool supply(Bank& bank,unsigned base) const {
    if (!ready || !seen) return false;
    std::memcpy(bank.data()+base*4,rows.data(),sizeof(rows));
    return true;
  }
};

// Fold the terrain's c11 scale and bias into the inverse camera once.
// A pixel in the completed depth buffer then needs three dot products.
struct Visibility {
  std::array<float,16> rows{};
  bool projection(const Bank& bank,const frame::State& state) {
    const auto& s=state.system;
    double m[4][8]{};
    for (unsigned i=0;i<4;++i) {
      for (unsigned j=0;j<4;++j) {
        const auto w=constant(bank,122,j);
        m[i][j]=i==3 ? w : constant(bank,119+i,j)*s[i]+w*s[4+i];
        if (!std::isfinite(m[i][j])) return false;
      }
      m[i][4+i]=1;
    }
    for (unsigned i=0;i<4;++i) {
      unsigned p=i;
      for (unsigned j=i+1;j<4;++j)
        if (std::abs(m[j][i])>std::abs(m[p][i])) p=j;
      if (std::abs(m[p][i])<1e-9) return false;
      if (p!=i) std::swap(m[p],m[i]);
      const double scale=m[i][i];
      for (auto& v:m[i]) v/=scale;
      for (unsigned j=0;j<4;++j) if (j!=i) {
        const double k=m[j][i];
        for (unsigned col=0;col<8;++col) m[j][col]-=k*m[i][col];
      }
    }
    for (unsigned j=0;j<4;++j) {
      const auto w=m[3][4+j];
      rows[8+j]=float(w);
      for (unsigned i=0;i<2;++i) {
        const float scale=constant(bank,11,i),bias=constant(bank,11,i+2);
        if (!(std::abs(scale)>1e-9f && std::abs(scale)<1.f) || !std::isfinite(bias)) return false;
        rows[4*i+j]=float((m[i][4+j]+bias*w)*scale);
      }
    }
    return true;
  }
};

// RGBA4 visibility maps only need the red nibble. Read one 16-byte group
// at a time, without allocating an RGBA image or changing the sample grid.
inline void visibilityRow(uint8_t* out,const std::byte* src,unsigned groups,unsigned flip,
                          const uint16_t* offsets) {
  for (unsigned g=0;g<groups;++g) {
    const auto* in=reinterpret_cast<const uint8_t*>(src)+(offsets ? offsets[g] : 16*g);
#if defined(__aarch64__)
    const auto pair=vld2_u8(in);
    auto values=(flip&1) ? pair.val[1] : pair.val[0];
    if (flip&2) values=vrev16_u8(values);
    const auto lo=vand_u8(values,vdup_n_u8(15));
    vst1_u8(out+8*g,vorr_u8(lo,vshl_n_u8(lo,4)));
#else
    for (unsigned i=0;i<8;++i) out[8*g+i]=(in[(2*i)^flip]&15)*17;
#endif
  }
}

template<class Read>
bool visibility4(screen::Fetch tf,Read&& read,uint8_t* out,unsigned w,unsigned h) {
  const auto sw=tf.swizzle;
  const bool bgra=sw==XE_GPU_MAKE_TEXTURE_SWIZZLE(B,G,R,A) || sw==XE_GPU_MAKE_TEXTURE_SWIZZLE(B,G,R,1);
  if ((!bgra && sw!=screen::xe::XE_GPU_TEXTURE_SWIZZLE_RGBA && sw!=XE_GPU_MAKE_TEXTURE_SWIZZLE(R,G,B,1))
      || tf.num_format || tf.exp_adjust) return false;
  const auto layout=texture::util::GetGuestTextureLayout(tf.dimension,tf.pitch,w,h,1,tf.tiled,
                                                        tf.format,tf.packed_mips,true,0).base;
  const auto src=read(uint32_t(tf.base_address)<<12,layout.level_data_extent_bytes);
  const unsigned stride=layout.row_pitch_bytes;
  if (src.empty() || src.size()!=layout.level_data_extent_bytes || stride<2*w) return false;
  constexpr unsigned flips[]={0,1,3,2};
  const unsigned flip=flips[unsigned(tf.endianness)]^unsigned(bgra);
  if (!tf.tiled) {
    if (stride%screen::xe::kTextureLinearRowAlignmentBytes || src.size()<(h-1)*stride+2*w) return false;
    for (unsigned y=0;y<h;++y)
      visibilityRow(out+w*y,src.data()+stride*y,w/8,flip,nullptr);
    return true;
  }
  // For 16-bit texels a pair of 32x32 tiles is interleaved. Use the SDK
  // for each origin and for the four contiguous groups in each tile row.
  static const auto rows=[] {
    std::array<std::array<uint16_t,4>,32> offsets{};
    for (unsigned y=0;y<32;++y) for (unsigned i=0;i<4;++i)
      offsets[y][i]=uint16_t(texture::util::GetTiledOffset2D(i*8,y,32,1));
    return offsets;
  }();
  for (unsigned y=0;y<h;y+=32) for (unsigned x=0;x<w;x+=32) {
    const unsigned start=texture::util::GetTiledOffset2D(x,y,stride/2,1);
    if (start>src.size() || src.size()-start<3072) return false;
    for (unsigned j=0;j<32;++j)
      visibilityRow(out+w*(y+j)+x,src.data()+start,4,flip,rows[j].data());
  }
  return true;
}

// Preserve the red channel and row order, including padded linear maps.
template<class Read>
bool visibilityPixels(screen::Fetch tf,Read&& read,std::vector<uint32_t>& dst) {
  const unsigned w=tf.size_2d.width+1,h=tf.size_2d.height+1;
  if (w<8 || h<8 || w>1024 || h>1024 || w*h%4 || !screen::baseLevel(tf,w,h)) return false;
  dst.resize(w*h/4);
  auto* out=reinterpret_cast<uint8_t*>(dst.data());
  if (auto p=screen::plane(tf,w,h,read)) {
    for (unsigned y=0;y<h;++y) {
      if (!p->tiled && !p->flip) std::memcpy(out+w*y,p->bytes.data()+y*p->pitch,w);
      else for (unsigned x=0;x<w;++x) out[w*y+x]=uint8_t(p->sample(x,y));
    }
  } else if (tf.format==screen::Format::k_4_4_4_4 && w%32==0 && h%32==0) {
    if (!visibility4(tf,read,out,w,h)) return false;
  } else {
    auto pixels=screen::color(tf,read);
    if (!pixels || pixels->size()!=size_t(w)*h) return false;
    for (unsigned i=0;i<w*h;++i) out[i]=uint8_t((*pixels)[i]);
  }
  // Ignore cleared targets. A white map needs no pass.
  return std::any_of(dst.begin(),dst.end(),[](uint32_t v){return v!=0;}) &&
         std::any_of(dst.begin(),dst.end(),[](uint32_t v){return v!=0xffffffffu;});
}
}  // namespace ra3::gpu::world
