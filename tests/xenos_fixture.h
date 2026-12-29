#pragma once

#include "texture_fixture.h"
#include "xenos_draw.h"
#include <bit>
#include <memory>

namespace fixture {
namespace sdk = rex::graphics;
namespace xe = sdk::xenos;

// One synthetic Xbox memory window. Give every row 64 extra pixels of poison
// padding and end the mapping immediately after the last real texel.
struct XboxFixture {
  static constexpr uint32_t base = 0x100000, vb = base+64, ib = base+512, tex = base+4096;
  static constexpr uint32_t pitch = (TW+64)*4;
  std::vector<std::byte> memory;
  std::vector<uint32_t> packets;

  template<class T> void store(uint32_t address,T value) {
    const auto big = std::byteswap(value);
    std::memcpy(memory.data()+address-base,&big,sizeof(big));
  }
  XboxFixture() : memory(tex-base + (TH-1)*pitch + TW*4,std::byte{0xcd}) {
    static_assert(std::endian::native == std::endian::little);
    const auto words = std::bit_cast<std::array<uint32_t,32>>(vertices);
    for (unsigned i=0;i<words.size();++i) store(vb+4*i,words[i]);
    for (unsigned i=0;i<std::size(indices);++i) store(ib+2*i,indices[i]);
    for (unsigned y=0;y<TH;++y)
      for (unsigned x=0;x<TW;++x) store(tex+y*pitch+x*4,texel(x,y));

    // Store raw PM4 words separately from the SDK's bitfield decoding. tf0
    // consumes the first six fetch words, so vf3 starts at word six.
    packets = {
      xe::MakePacketType3(xe::PM4_SET_CONSTANT,9), 1u<<16,
      2u | (2u<<10) | (2u<<13) | ((pitch/128)<<22), // texture, clamp S/T, row pitch
      tex | 6u | (2u<<6),                           // RGBA8, swap bytes within words
      (TW-1) | ((TH-1)<<13), (0x688u<<1) | (2u<<23), 0, 1u<<9,
      vb | 3u, (32u<<2) | 2u,                     // vertex fetch, 32 words, swap bytes
      xe::MakePacketType3(xe::PM4_SET_CONSTANT,2), (4u<<16) | (sdk::XE_GPU_REG_SQ_PS_CONST-0x2000),
      256,                                         // pixel constant bank, one vec4
      xe::MakePacketType3(xe::PM4_SET_CONSTANT,5), 256*4,
      0x40000000,0x3f800000,0x3f800000,0x3f800000,
      xe::MakePacketType3(xe::PM4_DRAW_INDX,4), 0, (6u<<16) | 4u, ib, (1u<<30) | 6u
    };
    for (auto& word : packets) word = std::byteswap(word);
  }

  std::span<const std::byte> map(uint32_t address,size_t count) const {
    if (address < base || address-base > memory.size() || count > memory.size()-(address-base))
      return {};
    return {memory.data()+(address-base),count};
  }

  // Test-only reader for one draw. The full SDK command processor will supply
  // the same register file directly when the renderer is integrated.
  bool replay(sdk::RegisterFile& regs) const {
    std::span<const uint32_t> stream(packets);
    auto next = [&] {
      const auto word = std::byteswap(stream.front());
      stream = stream.subspan(1);
      return word;
    };
    while (!stream.empty()) {
      const auto header = next();
      const auto count = 1 + ((header>>16)&0x3fff);
      if ((header & 0xc00080ffu) != 0xc0000000u || stream.size()<count) return false;
      const auto opcode = (header>>8)&127;
      if (opcode == xe::PM4_DRAW_INDX) {
        if (count!=4 || stream.size()!=4 || next()!=0) return false;
        regs[sdk::XE_GPU_REG_VGT_DRAW_INITIATOR] = next();
        regs[sdk::XE_GPU_REG_VGT_DMA_BASE] = next();
        regs[sdk::XE_GPU_REG_VGT_DMA_SIZE] = next();
        return true;
      }
      if (opcode!=xe::PM4_SET_CONSTANT || count<2) return false;
      const auto target = next();
      const auto offset = target&0x7ff;
      if (target & 0xff00f800u) return false;
      uint32_t first;
      switch (target>>16) {
        case 0:
          if (offset + count-1 > 512*4) return false;
          first = sdk::XE_GPU_REG_SHADER_CONSTANT_000_X + offset;
          break;
        case 1:
          if (offset + count-1 > 32*6) return false;
          first = sdk::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + offset;
          break;
        case 4:
          first = 0x2000 + offset;
          if (first!=sdk::XE_GPU_REG_SQ_PS_CONST || count!=2) return false;
          break;
        default: return false;
      }
      for (uint32_t i=0;i<count-1;++i) regs[first+i] = next();
    }
    return false;
  }

  std::expected<ra3::gpu::IndexedUpload,const char*> decode() const {
    auto regs = std::make_unique<sdk::RegisterFile>();
    if (!replay(*regs)) return std::unexpected("Invalid PM4 test packet");
    auto input = ra3::gpu::decodeIndexedDraw(*regs,3,0,
        [&](uint32_t address,size_t count){return map(address,count);});
    if (input && (input->width!=TW || input->height!=TH ||
                  input->vertices.size()!=32 || input->indices.size()!=6))
      return std::unexpected("Unexpected test draw dimensions");
    return input;
  }
};
}  // namespace fixture
