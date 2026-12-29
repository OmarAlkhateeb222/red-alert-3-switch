#pragma once
#include "pipeline_replay.h"
#include "indexed_catalog.h"

namespace renderer {
// Only the declaration and the guest data are synthetic. Feed the two disc
// programs into the SDK command handlers exactly as for a normal indexed draw.
struct BootFixture {
  using Source=fixture::XboxFixture;
  using Processor=fixture::replay::CommandProcessor;
  enum class Mode { Fixed, Interleaved, Split, Packed, Half };
  Mode mode=Mode::Fixed;
  std::array<uint32_t,30> vs{};
  std::array<uint32_t,15> ps{};
  static constexpr unsigned first=9; // first of three consecutive vertex fetches
  static constexpr unsigned constants=3+30+3+15;
  static constexpr uint32_t tint=Source::vb+256;

  bool init(const std::string& dir,const ra3::gpu::IndexedShaders& shaders,
            const std::vector<ra3::gpu::ProgramPair>& names) {
    const auto code=shaders.sources(2);
    if (names.size()<2 || !names[1].generic || code.vertex.size()!=vs.size() ||
        code.pixel.size()!=ps.size() ||
        !ra3::gpu::programAvailable(dir+ra3::gpu::ProgramPair::file(names[1].pixel,".fast.frag"),1))
      return false;
    auto parsed=ra3::gpu::GenericVertex::parse(code.vertex);
    if (!parsed || ra3::gpu::VertexDeclaration::firstFetch(*parsed)!=first/3) return false;
    std::copy(code.vertex.begin(),code.vertex.end(),vs.begin());
    std::copy(code.pixel.begin(),code.pixel.end(),ps.begin());
    return true;
  }

  std::vector<uint32_t> packets(Source& source,Mode layout) const {
    using namespace fixture;
    if (layout==Mode::Fixed) return replay::streamFor(source);
    auto code=vs;
    const bool split=layout==Mode::Split, packed=layout==Mode::Packed, half=layout==Mode::Half;
    const unsigned stride=split ? 6 : packed ? 5 : half ? 4 : 8;
    // Encode the fetch records independently of the declaration decoder.
    auto fetch=[&](unsigned at,unsigned reg,unsigned mask,unsigned slot,unsigned fmt,
                   unsigned offset,unsigned step) {
      code[at]=(reg<<12) | (1u<<19) | ((slot/3)<<20) | ((slot%3)<<25);
      code[at+1]=mask | (fmt<<16) | (step ? 0u : 1u<<30);
      code[at+2]=(offset<<8) | step;
    };
    if (half) {
      fetch(first,1,0x23f,3,31,0,stride);
      fetch(first+3,1,0xfc8,0,31,1,0);
      fetch(first+6,0,0x688,0,32,2,0);
    } else if (split) {
      // Padded position stream, reversed UV components, reordered instructions
      // and a second stream containing little-endian colors in fetch slot 4.
      fetch(first,1,0xfc1,3,37,3,stride);
      fetch(first+3,1,0x23f,3,37,1,stride);
      fetch(first+6,0,0x688,4,38,0,4);
    } else {
      fetch(first,1,0x23f,3,37,0,stride);
      fetch(first+3,1,0xfc8,0,37,2,0);
      fetch(first+6,0,packed ? 0x60a : 0x688,0,packed ? 6 : 38,4,0);
    }
    for (unsigned i=0;i<4;++i) {
      auto at=Source::vb+4*i*stride;
      if (half) {
        // Four Xenos half pairs per vertex. Position is +/-2, UV is 0/1.
        source.store(at,(i&1 ? 0x4000u : 0xc000u) | (i&2 ? 0xc0000000u : 0x40000000u));
        source.store(at+4,(i&1 ? 0x3c00u : 0u) | (i&2 ? 0x3c000000u : 0u));
        source.store(at+8,0x3c004000u);
        source.store(at+12,0x3c003c00u);
        continue;
      }
      auto put=[&](unsigned offset,float value) {
        source.store(at+4*offset,std::bit_cast<uint32_t>(value));
      };
      if (split) {
        source.store(at,0xdeadbeefu);
        source.store(at+20,0xdeadc0deu);
      }
      for (unsigned j=0;j<2;++j) {
        put(unsigned(split)+j,vertices[i].xyzw[j]);
        put(unsigned(split)+2+j,vertices[i].uv[split ? 1-j : j]);
      }
      if (packed) {
        source.store(at+16,0xff00ffffu); // BGRA, turn red off
      } else {
        for (unsigned j=0;j<4;++j) {
          float value=j==0 ? 2.f : 1.f;
          if (split) std::memcpy(source.memory.data()+tint-Source::base+16*i+4*j,&value,4);
          else put(4+j,value);
        }
      }
    }
    auto stream=replay::streamFor(source,code,ps);
    stream[constants+9]=std::byteswap(((stride*4)<<2)|2u);
    if (split) {
      stream[constants]=std::byteswap(xe::MakePacketType3(xe::PM4_SET_CONSTANT,11));
      stream.insert(stream.begin()+constants+10,{std::byteswap(tint|3u),std::byteswap(16u<<2)});
    }
    return stream;
  }

  bool rejectShaders(Source& source,Processor& cpu) const {
    using namespace fixture::replay;
    const auto good=packets(source,Mode::Interleaved);
    auto changed=good;
    changed[3+first+9]^=std::byteswap(1u); // first non-fetch instruction
    if (cpu.run(changed)) return false;
    changed=good;
    changed[3+vs.size()+3]^=std::byteswap(1u);
    if (cpu.run(changed) || cpu.run(streamFor(source,vs,ps)) ||
        cpu.run(streamFor(source,vertex,ps))) return false;
    auto bound=vs;
    for (size_t i=0;i<bound.size();++i) bound[i]=std::byteswap(good[i+3]);
    return !cpu.run(streamFor(source,bound,pixel)) && cpu.run(good).has_value();
  }

  bool rejectFetches(Source& source,Processor& cpu) const {
    const auto good=packets(source,Mode::Interleaved);
    auto rejected=[&](unsigned index,uint32_t bits) {
      auto bad=good;
      bad[3+first+index]^=std::byteswap(bits);
      return !cpu.run(bad);
    };
    return rejected(2,8) && rejected(0,1u<<20) && rejected(1,1u<<30) && // stride, tf0, leading mini
           rejected(1,1u<<31) && rejected(0,1u<<12) && rejected(1,0x1c0u) && // predicate, reg, mask
           rejected(8,1u<<30) && rejected(8,1u<<8) && rejected(7,38u<<16) && // offset, extent, format
           rejected(4,2u) && cpu.run(good).has_value(); // missing UV component
  }

  bool rejectRanges(Source& source,Processor& cpu) const {
    auto good=packets(source,Mode::Split);
    auto rejected=[&](unsigned index,uint32_t value) {
      auto bad=good;
      bad[constants+index]=std::byteswap(value);
      return !cpu.run(bad);
    };
    return rejected(9,(22u<<2)|2u) && rejected(11,15u<<2) &&
           rejected(10,0xfffffff3u) && rejected(10,Source::base-4+3) &&
           rejected(10,tint|2u) && cpu.run(good).has_value();
  }
};
}  // namespace renderer
