#pragma once

#include "generic_vertex.h"
#include <rex/graphics/format/ucode.h>
#include <rex/graphics/register_file.h>
#include <bit>
#include <cstring>
#include <vector>

namespace ra3::gpu {
// Three independent inputs, in the order expected by the compiled shader.
// Counts, strides and offsets in the Xbox fetch instructions are in dwords.
struct VertexDeclaration {
  using Format=rex::graphics::xenos::VertexFormat;
  struct Attribute {
    uint32_t slot, stride, offset, words;
    Format format;
    std::array<int32_t,4> swizzle;
    bool operator==(const Attribute&) const = default;
  };
  std::array<Attribute,3> inputs{};
  bool operator==(const VertexDeclaration&) const = default;

  // Only a contiguous set of fetches can be reordered without crossing ALU
  // instructions. Check all remaining instructions byte for byte at bind time.
  static std::optional<unsigned> firstFetch(const GenericVertex& vs) {
    if (vs.count!=3) return {};
    unsigned first=vs.fetches[0].instruction,last=first;
    for (unsigned i=1;i<3;++i) {
      for (unsigned j=0;j<i;++j)
        if (vs.fetches[j].reg==vs.fetches[i].reg && (vs.fetches[j].mask&vs.fetches[i].mask))
          return {};
      first=std::min(first,unsigned(vs.fetches[i].instruction));
      last=std::max(last,unsigned(vs.fetches[i].instruction));
    }
    return last==first+2 ? std::optional(first) : std::nullopt;
  }

  static std::optional<VertexDeclaration> bind(std::span<const uint32_t> words,
      const GenericVertex& vs,std::span<const uint8_t> map,unsigned texture) {
    using namespace rex::graphics;
    auto start=firstFetch(vs);
    std::array<GenericVertex::Fetch,3> order;
    if (!start || (*start+3)*3>words.size() || !vs.match(map,order)) return {};
    VertexDeclaration result;
    unsigned slot=0,stride=0;
    bool indexOverwritten=false;
    // Mini fetches inherit the last full fetch in execution order, before
    // remapping destinations to the compiler's input order.
    for (unsigned at=*start;at<*start+3;++at) {
      std::array<uint32_t,3> packed{};
      std::memcpy(packed.data(),words.data()+at*3,sizeof(packed));
      const auto f=std::bit_cast<ucode::VertexFetchInstruction>(packed);
      if (f.opcode()!=ucode::FetchOpcode::kVertexFetch || f.is_predicated() ||
          f.is_dest_relative() || f.exp_adjust() || f.offset()<0) return {};
      if (f.is_mini_fetch()) {
        if (!stride || (f.stride() && f.stride()!=stride)) return {};
      } else {
        if (indexOverwritten || f.src()!=0 || f.src_swizzle()!=0 || f.is_src_relative() ||
            ((packed[0]>>25)&3)==3 || !f.stride()) return {};
        slot=f.fetch_constant_index();
        stride=f.stride();
        if (slot>=xenos::kVertexFetchConstantCount || slot/3==texture) return {};
      }
      unsigned width=0,components=0;
      switch (f.data_format()) {
        case Format::k_16_16_FLOAT: width=1; components=2; break;
        case Format::k_16_16_16_16_FLOAT: width=2; components=4; break;
        case Format::k_32_FLOAT: width=components=1; break;
        case Format::k_32_32_FLOAT: width=components=2; break;
        case Format::k_32_32_32_FLOAT: width=components=3; break;
        case Format::k_32_32_32_32_FLOAT: width=components=4; break;
        case Format::k_8_8_8_8:
          if (f.is_signed() || !f.is_normalized()) return {};
          width=1; components=4; break;
        default: return {};
      }
      if (unsigned(f.offset())+width>stride) return {};
      for (unsigned i=0;i<3;++i) if (order[i].instruction==at) {
        if (!order[i].reg && (order[i].mask&1)) indexOverwritten=true;
        for (int s:order[i].swizzle) if (s<4 && unsigned(s)>=components) return {};
        result.inputs[i]={slot,stride,unsigned(f.offset()),width,f.data_format(),order[i].swizzle};
      }
    }
    return result;
  }

  template<class Read>
  bool unpack(const rex::graphics::RegisterFile& regs,std::span<const uint16_t> indices,
              Read&& read,std::vector<uint32_t>& vertices,GenericVertex::Swizzles& swizzles,
              uint32_t baseVertex=0) const {
    using namespace rex::graphics::xenos;
    if (indices.empty()) return false;
    unsigned last=*std::max_element(indices.begin(),indices.end());
    std::array<std::span<const std::byte>,3> buffers;
    std::array<Endian,3> endian{};
    for (unsigned i=0;i<3;++i) {
      const auto& a=inputs[i];
      if (a.slot>=kVertexFetchConstantCount || !a.stride || a.stride>255 || !a.words ||
          a.words>4 || a.words>a.stride || a.offset>a.stride-a.words) return false;
      const auto vf=regs.GetVertexFetch(a.slot);
      const unsigned extent=last*a.stride+a.offset+a.words;
      const uint64_t skip=uint64_t(baseVertex)*a.stride;
      const uint64_t address=(uint64_t(vf.address)+skip)*4;
      if (vf.type!=FetchConstantType::kVertex || skip+extent>vf.size ||
          address+4ull*extent>0x100000000ull) return false;
      buffers[i]=read(uint32_t(address),extent*4);
      if (buffers[i].size()!=extent*4) return false;
      endian[i]=vf.endian;
      swizzles[i]=a.swizzle;
    }
    // Read only indexed vertices. Holes in a sparse draw remain zero.
    vertices.assign((last+1)*12,0);
    std::vector<bool> seen(last+1);
    for (unsigned index:indices) {
      if (seen[index]) continue;
      seen[index]=true;
      for (unsigned i=0;i<3;++i) {
        const auto& a=inputs[i];
        const auto* src=buffers[i].data()+(index*a.stride+a.offset)*4;
        auto* dst=vertices.data()+index*12+i*4;
        const bool half=a.format==Format::k_16_16_FLOAT || a.format==Format::k_16_16_16_16_FLOAT;
        for (unsigned j=0;j<a.words;++j) {
          uint32_t raw;
          std::memcpy(&raw,src+j*4,4);
          raw=GpuSwap(raw,endian[i]);
          if (half) {
            dst[2*j]=std::bit_cast<uint32_t>(rex::xenos_half_to_float(uint16_t(raw)));
            dst[2*j+1]=std::bit_cast<uint32_t>(rex::xenos_half_to_float(uint16_t(raw>>16)));
          } else dst[j]=raw;
        }
        if (a.format==Format::k_8_8_8_8) {
          const uint32_t color=*dst;
          for (unsigned j=0;j<4;++j)
            dst[j]=std::bit_cast<uint32_t>(float((color>>(8*j))&255)/255.f);
        }
      }
    }
    return true;
  }
};
}  // namespace ra3::gpu
