#include "pipeline_replay.h"
#include <cstdio>
#include <cstdlib>

static void check(bool ok,const char* reason) {
  if (!ok) {
    std::fprintf(stderr,"FAIL: %s\n",reason);
    std::exit(1);
  }
}

int main() {
  using namespace fixture;
  using namespace fixture::replay;
  using Stage=xe::ShaderType;
  ra3::gpu::IndexedShaders bank;
  auto another=vertex;
  another.back()^=1;
  check(bank.add(layout,1,vertex,2,pixel),"register shader pair");
  check(bank.add(layout,1,vertex,2,pixel),"repeat pair registration");
  check(!bank.add({2,3,0},1,another,2,pixel),"vertex key collision");
  check(!bank.add({2,0,0},3,another,2,pixel),"overlapping slots");
  check(bank.add({2,3,0},3,another,2,pixel),"shared pixel shader");
  auto load=[&](Stage stage,uint32_t address,auto code) {
    for (auto& word:code) word=std::byteswap(word);
    return bank.load(stage,address,code.data(),code.size());
  };
  auto* v=load(Stage::kVertex,0x100,vertex);
  auto* p=load(Stage::kPixel,0x100,pixel);
  check(v && p && bank.match(v,p)==layout && !bank.match(p,v),"stage separation");
  check(load(Stage::kVertex,0x200,vertex)==v,"moving code");
  auto* replaced=load(Stage::kVertex,0x100,another);
  check(replaced && replaced!=v && bank.match(replaced,p)==ra3::gpu::IndexedLayout{2,3,0},"same address, new code");
  check(!load(Stage::kVertex,0x100,pixel),"unsupported code at a cached address");
  bank.invalidateAddresses();
  check(load(Stage::kVertex,0x100,vertex)==v,"address invalidation");
  const std::array<uint32_t,4> oversized{};
  check(!bank.load(Stage::kPixel,0,nullptr,3) && !bank.load(Stage::kPixel,0,oversized.data(),4),
        "invalid shader size");

  XboxFixture source;
  fixture::replay::CommandProcessor processor(source);
#ifdef RA3_CONSTANT_TEST
  check(processor.constants(0x4000,false,0) && processor.constants(0x4800,false,0) &&
        processor.constants(0x4921,false,0),"wrapped shader constant banks");
  check(processor.constants(0x4922,false,7) && processor.constants(0x3fff,false,7) &&
        processor.constants(0x2000,false,7) && processor.constants(0x4000,true,7),
        "crossing or repeated register writes bypassed scalar handler");
#endif
  auto packets=streamFor(source);
  auto result=processor.run(packets);
  if (!result) check(false,result.error());
  check(!std::memcmp(result->vertices.data(),vertices,sizeof(vertices)) &&
        !std::memcmp(result->indices.data(),indices,sizeof(indices)) &&
        !std::memcmp(result->pixelConstants.data(),constants.data(),sizeof(constants)),
        "SDK packet draw inputs");
  for (size_t i=0;i<packets.size();++i)
    check(!processor.run(std::span(packets).first(i)),"truncated packet accepted");
  packets[3]^=1;
  check(!processor.run(packets),"unknown shader survived previous bind");
  packets[3]^=1;
  packets[2]=std::byteswap(10u);
  check(!processor.run(packets),"truncated immediate program");
  source.store(XboxFixture::tex,uint32_t{0x12345678});
  const auto next=processor.run(streamFor(source));
  check(next && next->rgba.front()==0x12345678 && result->rgba.front()==texel(0,0),
        "updated texture or retained frame");
  std::puts("PASS: SDK shader objects, stage rebinding, packet replay, invalid inputs and guest texture update.");
}
