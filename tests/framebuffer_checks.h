#pragma once

#include "framebuffer.h"
#include "indexed_catalog.h"
#include "pipeline_replay.h"
#include <filesystem>

namespace host_checks {
using namespace fixture;
namespace fb=ra3::gpu::frame;
using namespace rex::graphics;
using Access=rex::memory::PageAccess;

inline void check(bool ok,const char* reason) {
  if (!ok) {
    std::fprintf(stderr,"FAIL frame: %s\n",reason);
    std::exit(1);
  }
}

inline void catalog(const std::filesystem::path& folder) {
  using namespace ra3::gpu;
  const auto dir=folder/"translated/romfs/shaders";
  IndexedShaders bank;
  std::vector<ProgramPair> names;
#ifdef RA3_EFFECT_TEST
  constexpr size_t pairCount=7;
#else
  constexpr size_t pairCount=1;
#endif
  check(readCatalog((dir/"indexed.bin").string(),bank,names) && names.size()==pairCount,"valid catalog");
  check(programsAvailable(dir.string()+"/",names),"program preflight");
  check(!programAvailable((dir/"present.vert.dksh").string(),1) &&
        !programAvailable((folder/"short.bin").string(),0),"wrong stage or incomplete program");
  auto missing=names;
  ++missing[0].pixel;
  check(!programsAvailable(dir.string()+"/",missing),"missing catalog program");
  for (auto name:{"missing.bin","short.bin","extra.bin","oversize.bin"})
    check(!readCatalog((folder/name).string(),bank,names),"accepted invalid catalog");
#ifdef RA3_EFFECT_TEST
  for (auto name:{"vs-key.bin","ps-key.bin","vs-code.bin","ps-code.bin","map.bin","duplicate.bin","conflict.bin"})
    check(!readCatalog((folder/name).string(),bank,names),"accepted invalid generic program or map");
  check(names[1].generic && bank.sources(2).vertex.size()==30 && bank.sources(2).pixel.size()==15,
        "failed load replaced the working generic program");
#endif
  auto v=replay::vertex,p=replay::pixel;
  for (auto& word:v) word=std::byteswap(word);
  for (auto& word:p) word=std::byteswap(word);
  auto* vs=bank.load(xe::ShaderType::kVertex,0,v.data(),v.size());
  auto* ps=bank.load(xe::ShaderType::kPixel,0,p.data(),p.size());
  check(bank.match(vs,ps)==replay::layout && names.size()==pairCount,"original bank survives load failure");
  v[0]^=1;
  check(!bank.load(xe::ShaderType::kVertex,0,v.data(),v.size()),"unknown vertex program");
}

inline auto setup() {
  auto regs=std::make_unique<RegisterFile>();
  auto& r=*regs;
  r[XE_GPU_REG_RB_MODECONTROL]=4;
  r[XE_GPU_REG_RB_SURFACE_INFO]=W;
  r[XE_GPU_REG_RB_COLOR_INFO]=8;
  r[XE_GPU_REG_RB_COLOR_MASK]=15;
  r[XE_GPU_REG_RB_BLENDCONTROL0]=0x10001;
  r[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR]=r[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_BR]=W|(H<<16);
  r[XE_GPU_REG_PA_SU_VTX_CNTL]=1;
  r[XE_GPU_REG_PA_CL_VTE_CNTL]=63;
  float viewport[]={W/4.f,W/2.f,-float(H)/4.f,H/2.f,1.f,0.f};
  std::memcpy(&r[XE_GPU_REG_PA_CL_VPORT_XSCALE],viewport,sizeof(viewport));
  return regs;
}

inline std::array<float,64> raster() {
  auto regs=setup();
  auto& r=*regs;
  XboxFixture sample;
  check(sample.replay(r),"packet replay");
  r[XE_GPU_REG_SQ_VS_CONST]=1;
  r[XE_GPU_REG_SHADER_CONSTANT_000_X+4]=0x41200000;
  auto state=fb::drawState(r);
  check(state && state->system==sys,"viewport and system block");
  auto submit=[&] {
    auto data=ra3::gpu::decodeIndexedDraw(r,3,0,[&](uint32_t a,size_t n){return sample.map(a,n);});
    return data && data->vertexConstants[0]==0x41200000 && data->pixelConstants[0]==0x40000000;
  };
  check(fb::route(r,xe::PrimitiveType::kTriangleList,6,true,false,submit,[]{return false;}),"draw route and banks");
  r[XE_GPU_REG_SQ_VS_CONST]=511|(1u<<12);
  check(!submit(),"invalid vertex bank");
  auto reject=[&](unsigned reg,uint32_t bad) {
    const auto original=r[reg];
    r[reg]=bad;
    check(!fb::drawState(r),"unsupported state accepted");
    r[reg]=original;
  };
  reject(XE_GPU_REG_RB_DEPTHCONTROL,2);
  reject(XE_GPU_REG_RB_DEPTHCONTROL,1);
  r[XE_GPU_REG_RB_DEPTHCONTROL]=0x16;
  r[XE_GPU_REG_PA_CL_CLIP_CNTL]=1u<<19;
  const auto firstFree=state->target.base+state->target.tiles();
  r[XE_GPU_REG_RB_DEPTH_INFO]=firstFree;
  auto z=fb::drawState(r);
  check(z && z->depth && z->depth->base==firstFree && z->raster.depthWrite &&
        z->raster.depthFunc==1,"adjacent color and depth tiles");
  reject(XE_GPU_REG_RB_DEPTH_INFO,firstFree-1);
  r[XE_GPU_REG_RB_DEPTH_INFO]=xe::kEdramTileCount-state->target.tiles();
  check(bool(fb::drawState(r)),"last usable depth tile");
  reject(XE_GPU_REG_RB_DEPTH_INFO,r[XE_GPU_REG_RB_DEPTH_INFO]+1);
  r[XE_GPU_REG_RB_DEPTHCONTROL]=r[XE_GPU_REG_PA_CL_CLIP_CNTL]=r[XE_GPU_REG_RB_DEPTH_INFO]=0;
  reject(XE_GPU_REG_RB_BLENDCONTROL0,0x10006);
  reject(XE_GPU_REG_RB_COLOR_MASK,255);
  reject(XE_GPU_REG_PA_SU_SC_MODE_CNTL,3);
  reject(XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL,1);
  reject(XE_GPU_REG_RB_COLOR_INFO,2047);
  reject(XE_GPU_REG_RB_SURFACE_INFO,W|0x10000);
  reject(XE_GPU_REG_PA_CL_VPORT_XSCALE,0x7fc00000);
  r[XE_GPU_REG_RB_COLORCONTROL]=12;
  r[XE_GPU_REG_RB_ALPHA_REF]=std::bit_cast<uint32_t>(0.25f);
  r[XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031]=0x80000000;
  r[XE_GPU_REG_SHADER_CONSTANT_LOOP_00+31]=42;
  auto alpha=fb::drawState(r);
  check(alpha && alpha->system[8]==1 && alpha->system[9]==4 && alpha->system[10]==.25f &&
        std::bit_cast<uint32_t>(alpha->system[12])==0x80000000 &&
        std::bit_cast<uint32_t>(alpha->system[51])==42,"alpha, bool and loop banks");
  return state->system;
}

struct Memory {
  static constexpr uint32_t base=0x400000;
  std::vector<std::byte> data;
  Access access=Access::kReadWrite;
  auto* physical_membase(){return data.data();}
  auto* GetPhysicalHeap(){return this;}
  Access QueryRangeAccess(uint32_t low,uint32_t high) {
    return low>=base && high-base<data.size() ? access : Access::kNoAccess;
  }
  template<class T> T TranslatePhysical(uint32_t address) {
    return reinterpret_cast<T>(data.data()+address-base);
  }
};

inline void screenSizes() {
  for (uint32_t h:{540,720,1080}) {
    const uint32_t w=h*16/9;
    const auto extent=texture_util::GetTiledAddressUpperBound2D(w,h,w,2);
    Memory mem;
    mem.data.resize(extent);
    std::vector<uint32_t> pixels(w*h);
    for (unsigned i=0;i<w*h;++i) pixels[i]=0xff000000u|i;
    const fb::Resolve resolve{{0,w,h},Memory::base,w,extent,xe::Endian::k8in32};
    check(fb::write(resolve,pixels,mem.data),"screen tile write");
    auto regs=std::make_unique<RegisterFile>();
    auto* words=&(*regs)[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0];
    words[0]=0x80000002u|((w/32)<<22);
    words[1]=mem.base|6|(2<<6);
    words[2]=(w-1)|((h-1)<<13);
    words[3]=0x688u<<1;
    words[5]=1<<9;
    auto frame=fb::front(*regs,mem.base,w,h,[&](uint32_t a,size_t n){
      return ra3::gpu::mapPhysicalRead(mem,a,n);
    });
    check(frame && *frame==pixels,"screen tile roundtrip");
  }
  std::puts("PASS: 540p, 720p and 1080p tiled memory roundtrips, including incomplete tile rows.");
}

inline std::vector<uint32_t> roundtrip(const std::vector<uint32_t>& pixels) {
  auto regs=setup();
  auto& r=*regs;
  constexpr auto fetch=XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0;
  constexpr uint32_t pitch=W+64;
  const fb::Target source{8,W,H};
  XboxFixture sample;
  auto read=[&](uint32_t a,size_t n){return sample.map(a,n);};
  auto rectangle=[&](float correction) {
    float points[]={0,0,float(W),0,0,float(H)};
    for (unsigned i=0;i<6;++i)
      sample.store(sample.vb+4*i,std::bit_cast<uint32_t>(points[i]-correction));
    r[fetch]=sample.vb|3;
    r[fetch+1]=6u<<2|2;
  };
  auto plan=[&]{return fb::plan(r,source,read);};
  r[XE_GPU_REG_RB_MODECONTROL]=6;
  r[XE_GPU_REG_VGT_DRAW_INITIATOR]=(3u<<16)|0x88;
  r[XE_GPU_REG_RB_COPY_DEST_BASE]=Memory::base;
  r[XE_GPU_REG_RB_COPY_DEST_PITCH]=pitch|(H<<16);
  r[XE_GPU_REG_RB_COPY_DEST_INFO]=6<<7;
  rectangle(0);
  unsigned copies=0;
  auto route=[&](bool indexed){return fb::route(r,xe::PrimitiveType::kRectangleList,3,indexed,false,
      []{return false;},[&]{++copies;return plan().has_value();});};
  check(route(false) && !route(true) && copies==1,"copy dispatch");
  r[XE_GPU_REG_RB_MODECONTROL]=5;
  check(!route(false),"depth-only route");
  r[XE_GPU_REG_RB_MODECONTROL]=0;
  check(route(false) && copies==1,"disabled rasterization");
  r[XE_GPU_REG_RB_MODECONTROL]=6;
  sample.store(sample.vb+8,std::bit_cast<uint32_t>(float(W-8)));
  check(!plan(),"partial copy");
  rectangle(.5f);
  r[XE_GPU_REG_PA_SU_VTX_CNTL]=0;
  check(bool(plan()),"D3D9 half pixel");
  auto reject=[&](unsigned reg,uint32_t value) {
    const auto saved=r[reg];
    r[reg]=value;
    check(!plan(),"unsupported resolve accepted");
    r[reg]=saved;
  };
  reject(fetch+1,5u<<2|2);
  reject(fetch,0x500003);
  reject(XE_GPU_REG_RB_COPY_CONTROL,256);
  reject(XE_GPU_REG_RB_COPY_CONTROL,512);
  reject(XE_GPU_REG_RB_COPY_CONTROL,4);
  reject(XE_GPU_REG_RB_COPY_DEST_BASE,0x1ffff000);
  reject(XE_GPU_REG_RB_COPY_DEST_INFO,6<<7|5);
  reject(XE_GPU_REG_RB_COPY_DEST_PITCH,(W-32)|(H<<16));
  Memory mem;
  auto readGuest=[&](uint32_t a,size_t n){return ra3::gpu::mapPhysicalRead(mem,a,n);};
  auto swap=[&]{return fb::front(r,mem.base,W,H,readGuest);};
  std::vector<uint32_t> result;
  for (unsigned order=0;order<4;++order) {
    rectangle(.5f);
    r[XE_GPU_REG_RB_COPY_DEST_INFO]=(6<<7)|order;
    auto resolve=plan();
    check(bool(resolve),"valid resolve");
    mem.data.assign(resolve->bytes+16,std::byte{0xa5});
    mem.access=Access::kReadOnly;
    check(fb::mapWrite(mem,mem.base,resolve->bytes).empty(),"write to read-only page");
    mem.access=Access::kReadWrite;
    auto dest=fb::mapWrite(mem,mem.base,resolve->bytes);
    check(!fb::write(*resolve,pixels,dest.first(dest.size()-1)) && mem.data[0]==std::byte{0xa5},
          "short write modified memory");
    check(fb::write(*resolve,pixels,dest),"tiled write");
    check(mem.data[resolve->bytes]==std::byte{0xa5} &&
          mem.data[rex::graphics::texture_util::GetTiledOffset2D(W,0,pitch,2)]==std::byte{0xa5},
          "padding or sentinel modified");
    r[fetch]=0x80000002u|((pitch/32)<<22);
    r[fetch+1]=mem.base|6|(order<<6);
    r[fetch+2]=(W-1)|((H-1)<<13);
    r[fetch+3]=0x688u<<1;
    r[fetch+4]=0;
    r[fetch+5]=1<<9;
    auto frame=swap();
    check(frame && *frame==pixels,"tiled front readback");
    check(!fb::front(r,mem.base+4096,W,H,readGuest) && !fb::front(r,mem.base,W-1,H,readGuest),
          "mismatched swap metadata");
    result=std::move(*frame);
    uint32_t replacement=xe::GpuSwap(0xff123456u,xe::Endian(order));
    std::memcpy(mem.data.data(),&replacement,4);
    auto changed=swap();
    check(changed && changed->front()==0xff123456u,"stale front buffer");
    r[fetch+3]=XE_GPU_MAKE_TEXTURE_SWIZZLE(B,G,R,A)<<1;
    changed=swap();
    check(changed && changed->front()==0xff563412u,"BGRA");
    mem.access=Access::kNoAccess;
    check(!swap(),"unreadable front buffer");
  }
  std::puts("PASS: catalog, draw state, copy route, four tiled byte orders, CPU updates, BGRA and invalid ranges.");
  return result;
}
}  // namespace host_checks
