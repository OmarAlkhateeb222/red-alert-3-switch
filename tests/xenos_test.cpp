#include "xenos_fixture.h"
#include <cstdio>
#include <cstdlib>

static void check(bool ok,const char* name) {
  if (!ok) {
    std::fprintf(stderr,"FAIL: %s\n",name);
    std::exit(1);
  }
}

// Check the inclusive access query without reserving a 512 MiB address space.
struct TestMemory {
  std::array<std::byte,32> bytes{};
  uint32_t low = 0, high = 0, translations = 0;
  bool readable = true;
  auto physical_membase() { return bytes.data(); }
  TestMemory* GetPhysicalHeap() { return this; }
  rex::memory::PageAccess QueryRangeAccess(uint32_t first,uint32_t last) {
    low=first;
    high=last;
    return readable && last<bytes.size() ? rex::memory::PageAccess::kReadOnly
                                         : rex::memory::PageAccess::kNoAccess;
  }
  template<class T> T TranslatePhysical(uint32_t address) {
    ++translations;
    return bytes.data()+address;
  }
};

int main() {
  using namespace fixture;
  const XboxFixture sample;
  const auto draw = sample.decode();
  if (!draw) check(false,draw.error());
  check(!std::memcmp(draw->vertices.data(),vertices,sizeof(vertices)),"vertex endian");
  check(!std::memcmp(draw->indices.data(),indices,sizeof(indices)),"index endian");
  check(!std::memcmp(draw->pixelConstants.data(),constants.data(),sizeof(constants)),"constant bank");
  for (unsigned y=0;y<TH;++y)
    for (unsigned x=0;x<TW;++x)
      check(draw->rgba[y*TW+x]==texel(x,y),"padded texture or texel endian");

  auto regs = std::make_unique<sdk::RegisterFile>();
  check(sample.replay(*regs),"PM4 replay");
  struct Dma {
    xe::IndexFormat format = xe::IndexFormat::kInt16;
    xe::Endian endianness = xe::Endian::k8in16;
    uint32_t count = 6, guest_base = XboxFixture::ib;
    size_t length = 12;
  } info;
  auto matches = [&](const Dma* dma,bool explicitMode=false) {
    return ra3::gpu::matchesIndexedDraw(*regs,xe::PrimitiveType::kTriangleList,6,dma,explicitMode);
  };
  check(matches(&info) && !matches(nullptr) && !matches(&info,true),"callback metadata");
  info.length = 10;
  check(!matches(&info),"short callback DMA");
  info.length = 12;
  info.guest_base += 2;
  check(!matches(&info),"stale callback address");
  TestMemory memory;
  using ra3::gpu::mapPhysicalRead;
  const auto view = mapPhysicalRead(memory,0xa0000008,24);
  check(view.data()==memory.bytes.data()+8 && view.size()==24 && memory.low==8 && memory.high==31,
        "physical alias and inclusive range");
  check(mapPhysicalRead(memory,0,0).empty() && mapPhysicalRead(memory,0x1ffffffc,8).empty() &&
        mapPhysicalRead(memory,0,33).empty(),"physical boundaries");
  memory.readable = false;
  check(mapPhysicalRead(memory,4,4).empty() && memory.translations==1,"denied page translated");
  auto map = [&](uint32_t address,size_t count){return sample.map(address,count);};
  auto decode = [&](unsigned vf=3,unsigned tf=0){return ra3::gpu::decodeIndexedDraw(*regs,vf,tf,map);};
  check(!decode(0) && !decode(2) && !decode(96) && !decode(3,32),"fetch alias and bounds");
  auto reject = [&](unsigned index,uint32_t value,const char* why) {
    auto saved = (*regs)[index];
    (*regs)[index] = value;
    check(!decode(),why);
    (*regs)[index] = saved;
  };
  constexpr auto fetch = sdk::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0;
  reject(fetch,(*regs)[fetch] | 0x80000000,"short tiled texture allocation");
  reject(fetch,(*regs)[fetch] & ~(511u<<22),"zero pitch");
  reject(fetch+1,(*regs)[fetch+1] ^ 1,"format");
  reject(fetch+1,(*regs)[fetch+1] | 0xfffff000,"address wraps 32 bits");
  reject(fetch+3,0,"swizzle and filtering");
  reject(fetch+6,3,"unmapped vertices");
  reject(fetch+7,8u<<2,"vertex index outside stream");
  reject(sdk::XE_GPU_REG_SQ_PS_CONST,511u | (1u<<12),"pixel bank overflow");
  reject(sdk::XE_GPU_REG_VGT_DMA_BASE,XboxFixture::ib+1,"misaligned DMA");
  reject(sdk::XE_GPU_REG_VGT_DMA_SIZE,5,"short DMA");
  reject(sdk::XE_GPU_REG_VGT_DRAW_INITIATOR,(6u<<16) | 4 | (1u<<11),"32-bit indices");
  reject(sdk::XE_GPU_REG_VGT_INDX_OFFSET,1,"nonzero base vertex");

  auto invalid = sample;
  invalid.memory.pop_back();
  check(!invalid.decode(),"truncated final texture row");
  invalid = sample;
  invalid.store(XboxFixture::ib,uint16_t{4});
  check(!invalid.decode(),"index out of bounds");
  invalid = sample;
  invalid.packets[1] = std::byteswap((1u<<16) | 191u);
  check(!invalid.decode(),"overrun fetch bank");
  invalid = sample;
  invalid.packets.push_back(0);
  check(!invalid.decode(),"extra command after draw");
  while (!invalid.packets.empty()) {
    invalid.packets.pop_back();
    if (invalid.packets.size()<sample.packets.size())
      check(!invalid.decode(),"truncated command stream");
  }
  // Prove that changing the guest data changes the upload independently of the reference.
  auto changed = sample;
  changed.store(XboxFixture::tex+XboxFixture::pitch+8,uint32_t{0x89abcdef});
  const auto second = changed.decode();
  check(second && second->rgba[TW+2]==0x89abcdef && second->rgba[TW+1]==texel(1,1),"guest data propagation");
  std::puts("PASS: SDK register replay, DMA, padded RGBA8 rows, byte swaps, constants and invalid draws.");
}
