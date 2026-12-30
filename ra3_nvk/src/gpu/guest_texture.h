#pragma once

#include <rex/graphics/pipeline/texture/util.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <expected>
#include <span>
#include <vector>

namespace ra3::gpu::texture {
namespace xe = rex::graphics::xenos;
namespace util = rex::graphics::texture_util;

// Expand RGB565 endpoints into the little-endian RGBA8 upload format.
inline uint32_t endpoint(uint16_t value) {
  const unsigned r=value>>11, g=(value>>5)&63, b=value&31;
  return ((r<<3)|(r>>2)) | (((g<<2)|(g>>4))<<8) | (((b<<3)|(b>>2))<<16);
}

inline uint32_t mix(uint32_t a,uint32_t b,unsigned weight,unsigned denominator) {
  uint32_t result=0;
  for (unsigned shift=0;shift<24;shift+=8) {
    unsigned x=(a>>shift)&255, y=(b>>shift)&255;
    result|=((x*weight+y*(denominator-weight))/denominator)<<shift;
  }
  return result;
}

// Input words have already been converted from the fetch constant's byte order.
inline std::array<uint32_t,16> decompress(xe::TextureFormat format,const uint32_t* block) {
  const bool bc1=format==xe::TextureFormat::k_DXT1;
  const bool bc2=format==xe::TextureFormat::k_DXT2_3;
  const auto* color=block+(bc1 ? 0 : 2);
  const uint16_t c0=uint16_t(color[0]), c1=uint16_t(color[0]>>16);
  const bool transparent=bc1 && c0<=c1;
  const auto a=endpoint(c0), b=endpoint(c1);
  const uint32_t palette[]={a,b,transparent ? mix(a,b,1,2) : mix(a,b,2,3),
                           transparent ? 0u : mix(a,b,1,3)};
  const uint64_t alphaBits=uint64_t(block[0]) | (uint64_t(block[1])<<32);
  unsigned alpha[8]={block[0]&255,(block[0]>>8)&255,0,0,0,0,0,255};
  if (!bc1 && !bc2) {
    const unsigned n=alpha[0]>alpha[1] ? 7 : 5;
    for (unsigned i=1;i<n;++i) alpha[i+1]=(alpha[0]*(n-i)+alpha[1]*i)/n;
  }
  std::array<uint32_t,16> out;
  for (unsigned i=0;i<16;++i) {
    const unsigned index=(color[1]>>(i*2))&3;
    unsigned opacity=255;
    if (bc1) opacity=transparent && index==3 ? 0 : 255;
    else if (bc2) opacity=unsigned((alphaBits>>(4*i))&15)*17;
    else opacity=alpha[(alphaBits>>(16+3*i))&7];
    out[i]=palette[index] | (opacity<<24);
  }
  return out;
}

// In 4, 8 and 16 byte formats a 32x32 tile starts on a whole tile boundary
// and each aligned 16-byte group is contiguous. Derive the offsets from the
// SDK once per format. Smaller formats have a different interleaving.
template<unsigned Bytes>
inline bool untile(std::span<const std::byte> src,std::span<uint32_t> dst,
                   unsigned cols,unsigned rows,unsigned pitch,xe::Endian endian) {
  static_assert(Bytes==4 || Bytes==8 || Bytes==16);
  constexpr unsigned group=16/Bytes, perRow=32/group, tileBytes=32*32*Bytes;
  if (!cols || !rows || cols%32 || pitch%32 || pitch<cols ||
      uint64_t(cols)*rows*Bytes!=dst.size_bytes()) return false;
  static const auto offsets=[] {
    std::array<uint16_t,32*perRow> table{};
    for (unsigned y=0;y<32;++y) for (unsigned i=0;i<perRow;++i)
      table[y*perRow+i]=uint16_t(util::GetTiledOffset2D(i*group,y,32,std::countr_zero(Bytes)));
    return table;
  }();
  // The final tile row can be partial, including 720p framebuffers.
  const uint64_t last=uint64_t((rows-1)/32)*(pitch/32)+cols/32-1;
  const unsigned end=(((rows-1)%32)+1)*perRow;
  const unsigned extent=*std::max_element(offsets.begin(),offsets.begin()+end)+16;
  if (last*tileBytes+extent>src.size()) return false;
  for (unsigned y=0;y<rows;++y) {
    auto* out=dst.data()+size_t(y)*cols*(Bytes/4);
    const auto* row=offsets.data()+(y%32)*perRow;
    const auto* tile=src.data()+size_t(y/32)*(pitch/32)*tileBytes;
    for (unsigned x=0;x<cols/32;++x) {
      for (unsigned i=0;i<perRow;++i)
        std::memcpy(out+4*(x*perRow+i),tile+x*tileBytes+row[i],16);
    }
  }
  // Apply the same word permutation to the contiguous output in one pass.
  switch (endian) {
    case xe::Endian::kNone: break;
    case xe::Endian::k8in16:
      for (auto& v:dst) v=((v&0x00ff00ffu)<<8)|((v&0xff00ff00u)>>8);
      break;
    case xe::Endian::k8in32: for (auto& v:dst) v=std::byteswap(v); break;
    case xe::Endian::k16in32: for (auto& v:dst) v=std::rotl(v,16); break;
  }
  return true;
}

// Single base level. The SDK supplies the row stride and tile address equations
// in units of format blocks. Check the complete mapped extent before any reads.
template<class Read>
std::expected<std::vector<uint32_t>,const char*> decode(const xe::xe_gpu_texture_fetch_t& tf,Read&& read,
                                                       bool keepBlocks=false) {
  const auto format=tf.format;
  const bool rgba4=format==xe::TextureFormat::k_4_4_4_4;
  const bool raw=format==xe::TextureFormat::k_8_8_8_8 || rgba4;
  if (rgba4 && keepBlocks) return std::unexpected("Packed RGBA4 needs expansion");
  if (!raw && format!=xe::TextureFormat::k_DXT1 && format!=xe::TextureFormat::k_DXT2_3 &&
      format!=xe::TextureFormat::k_DXT4_5) return std::unexpected("Unsupported texture format");
  const uint32_t width=tf.size_2d.width+1, height=tf.size_2d.height+1;
  if (tf.dimension!=xe::DataDimension::k2DOrStacked || tf.stacked || width>4096 || height>2048 ||
      width*height>2048*2048 ||
      tf.pitch*32u<width || tf.mip_min_level || tf.mip_max_level)
    return std::unexpected("Unsupported texture extent");
  const auto base=util::GetGuestTextureLayout(tf.dimension,tf.pitch,width,height,1,tf.tiled,
                                               format,tf.packed_mips,true,0).base;
  const uint32_t blockWidth=raw ? 1 : 4;
  const uint32_t bytes=rgba4 ? 2 : raw ? 4 : format==xe::TextureFormat::k_DXT1 ? 8 : 16;
  const uint32_t pitch=base.row_pitch_bytes/bytes;
  uint32_t x0=0,y0=0,z0=0;
  if (tf.packed_mips && util::GetPackedMipLevel(width,height)==0)
    util::GetPackedMipOffset(width,height,1,format,0,x0,y0,z0);
  if (x0+(width+blockWidth-1)/blockWidth>pitch ||
      (!tf.tiled && base.row_pitch_bytes%xe::kTextureLinearRowAlignmentBytes))
    return std::unexpected("Invalid texture pitch");
  auto src=read(uint32_t(tf.base_address)<<12,base.level_data_extent_bytes);
  if (src.empty() || src.size()!=base.level_data_extent_bytes)
    return std::unexpected("Unmapped texture");
  const uint32_t columns=(width+blockWidth-1)/blockWidth, rows=(height+blockWidth-1)/blockWidth;
  std::vector<uint32_t> out(keepBlocks ? columns*rows*(bytes/4) : width*height);
  if (tf.tiled && !x0 && !y0 && !rgba4 && (raw || keepBlocks)) {
    const bool done=bytes==4 ? untile<4>(src,out,columns,rows,pitch,tf.endianness) :
                    bytes==8 ? untile<8>(src,out,columns,rows,pitch,tf.endianness) :
                               untile<16>(src,out,columns,rows,pitch,tf.endianness);
    if (done) return out;
  }
  for (uint32_t y=0;y<height;y+=blockWidth) {
    for (uint32_t x=0;x<width;x+=blockWidth) {
      const uint32_t bx=x0+x/blockWidth, by=y0+y/blockWidth;
      const uint32_t offset=tf.tiled
          ? uint32_t(util::GetTiledOffset2D(bx,by,pitch,std::countr_zero(bytes)))
          : by*base.row_pitch_bytes+bx*bytes;
      if (offset>src.size() || bytes>src.size()-offset) return std::unexpected("Short texture block");
      if (rgba4) {
        // Byte order applies to a pair of 16-bit pixels, even in tiled
        // storage. Expand each nibble before screen::color applies BGRA.
        constexpr unsigned flip[]={0,1,3,2};
        const unsigned lane=flip[unsigned(tf.endianness)];
        const unsigned lo=offset^lane,hi=(offset+1)^lane;
        if (lo>=src.size() || hi>=src.size()) return std::unexpected("Short RGBA4 pair");
        const unsigned v=std::to_integer<unsigned>(src[lo])|(std::to_integer<unsigned>(src[hi])<<8);
        const unsigned expanded=(v&15)|((v&0xf0)<<4)|((v&0xf00)<<8)|((v&0xf000u)<<12);
        out[y*width+x]=expanded*17u;
        continue;
      }
      uint32_t words[4];
      std::memcpy(words,src.data()+offset,bytes);
      for (unsigned i=0;i<bytes/4;++i) words[i]=xe::GpuSwap(words[i],tf.endianness);
      if (keepBlocks) {
        std::memcpy(out.data()+(by-y0)*columns*(bytes/4)+(bx-x0)*(bytes/4),words,bytes);
      } else if (raw) {
        out[y*width+x]=words[0];
      } else {
        const auto pixels=decompress(format,words);
        for (unsigned dy=0;dy<4 && y+dy<height;++dy)
          std::copy_n(pixels.data()+dy*4,std::min(4u,width-x),out.data()+(y+dy)*width+x);
      }
    }
  }
  return out;
}
}  // namespace ra3::gpu::texture
