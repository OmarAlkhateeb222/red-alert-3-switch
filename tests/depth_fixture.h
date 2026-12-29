#pragma once
#include "ui_fixture.h"

namespace renderer::depth {
using namespace suite;
using namespace rex::graphics;
namespace fb=ra3::gpu::frame;
using Matrix=std::array<float,16>;
constexpr Matrix screen={2,0,0,0, 0,2,0,0, 0,0,1,0, 0,0,0,1};
constexpr uint32_t blue=0xffbc6528, coral=0xff3356ee, mint=0xff87df35;
constexpr uint32_t base=256, less=0x16, always=0x76;

struct Point { float x,y,z; };
struct Mesh {
  std::vector<std::array<float,9>> attributes;
  std::vector<uint16_t> elements;
  void quad(Point a,Point b,Point c,Point d,uint32_t color,float light=1.f) {
    const unsigned start=attributes.size();
    for (unsigned i:fixture::indices) elements.push_back(uint16_t(start+i));
    unsigned i=0;
    for (auto p:{a,b,c,d}) {
      const auto& uv=fixture::vertices[i++].uv;
      attributes.push_back({p.x,p.y,p.z,uv[0],uv[1],(color&255)*light/255,
                            ((color>>8)&255)*light/255,((color>>16)&255)*light/255,(color>>24)/255.f});
    }
  }
  void strip(float x0,float x1,float z,uint32_t color) {
    quad({x0,1,z},{x1,1,z},{x0,-1,z},{x1,-1,z},color);
  }
  void reverseTriangles() {
    for (size_t i=0;i<elements.size()/3/2;++i)
      for (unsigned j=0;j<3;++j) std::swap(elements[3*i+j],elements[elements.size()-3-3*i+j]);
  }
};

inline Mesh plane(float z,uint32_t color) {
  Mesh mesh;
  mesh.strip(-1,1,z,color);
  return mesh;
}

enum class Texture { White, Power, Bands };
inline uint32_t sample(Texture texture,unsigned x) {
  if (texture==Texture::Power) return 0xff4080c0u;
  if (texture==Texture::Bands) return 0xff284018u+(x/16)*0x0011181du;
  return 0xffffffffu;
}

struct Draw {
  unsigned control=less,depthBase=base;
  bool fast=false,cutoff=false;
  Texture texture=Texture::White;
  unsigned faces=0;
};

// Use separate, bounded vertex and index regions after the fixture texture.
// The track effect takes its 4x4 matrix in vertex constants 119 through 122.
inline std::vector<uint32_t> packets(XboxFixture& src,ra3::gpu::IndexedShaders::Sources code,
                                     const Mesh& mesh,const Matrix& transform,Draw draw) {
  auto vs=ui::positionUVTint(code.vertex);
  if (vs.empty() || mesh.attributes.empty() || mesh.attributes.size()>65536 ||
      mesh.elements.empty() || mesh.elements.size()>65535 || mesh.elements.size()%3) return {};
  src=XboxFixture{};
  constexpr uint32_t vb=0x120000;
  const uint32_t words=uint32_t(mesh.attributes.size())*9, ib=vb+words*4;
  src.memory.resize(ib-src.base+mesh.elements.size()*2);
  uint32_t address=vb;
  for (const auto& v:mesh.attributes) for (float f:v) {
    src.store(address,std::bit_cast<uint32_t>(f));
    address+=4;
  }
  for (auto i:mesh.elements) { src.store(address,i); address+=2; }
  for (unsigned y=0;y<TH;++y) for (unsigned x=0;x<TW;++x)
    src.store(src.tex+y*src.pitch+4*x,sample(draw.texture,x));
  auto& data=src.packets;
  data[8]=std::byteswap(vb|3u);
  data[9]=std::byteswap((words<<2)|2u);
  const uint32_t count=mesh.elements.size();
  data[data.size()-3]=std::byteswap((count<<16)|4u);
  data[data.size()-2]=std::byteswap(ib);
  data.back()=std::byteswap((1u<<30)|count);
  auto stream=fixture::replay::streamFor(src,vs,code.pixel);
  const auto set=[](unsigned n){return xe::MakePacketType3(xe::PM4_SET_CONSTANT,n);};
  const auto reg=[](unsigned n){return (4u<<16)|(n-0x2000);};
  std::vector<uint32_t> state{
    set(2),reg(XE_GPU_REG_RB_DEPTHCONTROL),draw.control,
    set(2),reg(XE_GPU_REG_RB_DEPTH_INFO),draw.depthBase,
    set(2),reg(XE_GPU_REG_PA_CL_CLIP_CNTL),1u<<19,
    set(2),reg(XE_GPU_REG_PA_SU_SC_MODE_CNTL),draw.faces,
    set(2),reg(XE_GPU_REG_SQ_VS_CONST),122u<<12,
    set(2),reg(XE_GPU_REG_SQ_PS_CONST),(255u<<12)|256u,
    set(5),511*4,0x40000000,0,0,0,
    set(17),119*4
  };
  for (float f:transform) state.push_back(std::bit_cast<uint32_t>(f));
  for (auto& word:state) word=std::byteswap(word);
  stream.insert(stream.end()-5,state.begin(),state.end());
  return stream;
}

template<class Sweep>
struct Runner {
  Sweep& t;
  std::string issue;
  std::vector<uint32_t> pixels;
  bool draw(const Mesh& mesh,Draw opt={},const Matrix& transform=screen) {
    auto& cpu=t.processor;
    const auto id=opt.texture==Texture::Power ? 6u : 7u;
    auto upload=cpu.run(packets(t.source,cpu.catalog().sources(id),mesh,transform,opt));
    if (!upload) {issue=upload.error(); return false;}
    if (cpu.program()!=id || upload->indices!=mesh.elements ||
        upload->vertices.size()!=mesh.attributes.size()*12) {issue="wrong indexed mesh"; return false;}
    t.state(W,H,opt.cutoff ? 12 : opt.fast ? 0 : 15);
    t.r[XE_GPU_REG_RB_ALPHA_REF]=std::bit_cast<uint32_t>(.5f);
    if (!fb::route(t.r,xe::PrimitiveType::kTriangleList,upload->indices.size(),true,false,
                   [&]{return t.gpu.draw(t.r,*upload,cpu.program());},[]{return false;})) {
      issue="depth draw rejected"; return false;
    }
    return true;
  }
  bool seed(float z=.5f) { return draw(plane(z,blue),{always}); }
  bool read() {
    t.rectangle(W,H,W+64,2);
    if (!t.copy()) {issue="depth frame resolve"; return false;}
    t.front(W,H,W+64,2);
    auto image=fb::front(t.r,t.memory.base,W,H,[&](uint32_t a,size_t n){
      return ra3::gpu::mapPhysicalRead(t.memory,a,n);
    });
    if (!image) {issue=image.error();return false;}
    pixels=std::move(*image);
    return true;
  }
  template<class Pixel>
  std::string check(Pixel pixel) {
    if (!read()) return issue;
    for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
      const uint32_t got=pixels[y*W+x], want=pixel(x);
      if (!closePixel(got,want)) {
        char message[96];
        std::snprintf(message,sizeof(message),"pixel (%u,%u) %08x expected %08x",x,y,unsigned(got),unsigned(want));
        return message;
      }
    }
    return {};
  }
  std::string solid(uint32_t color) {return check([=](unsigned){return color;});}
};

template<class Sweep>
void checks(Sweep& t,bool ready,bool fast) {
  Runner<Sweep> run{t,{},{}};
  auto test=[&](const char* name,auto body,bool optimized=false) {
    return t.report.run(Direct,name,ready && t.gpu.healthy() && (!optimized || (fast && t.gpu.depthFast())),body);
  };
  // The three bits encode which of nearer, equal and farther should pass.
  constexpr const char* names[]={"Z1 never","Z2 less","Z3 equal","Z4 less or equal",
                                 "Z5 greater","Z6 not equal","Z7 greater or equal","Z8 always"};
  Mesh strips;
  strips.strip(-1,-.5f,.25f,coral);
  strips.strip(-.5f,.5f,.5f,coral);
  strips.strip(.5f,1,.75f,coral);
  for (unsigned func=0;func<8;++func) test(names[func],[&] {
    if (!run.seed() || !run.draw(strips,{2u|(func<<4)})) return run.issue;
    return run.check([&](unsigned x){return (func&(x<W/4 ? 1 : x<3*W/4 ? 2 : 4)) ? coral : blue;});
  });
  test("Z9 read-only depth",[&] {
    Mesh half;
    half.strip(-1,0,.5f,mint);
    if (!run.seed(.75f) || !run.draw(plane(.25f,coral),{0x12}) || !run.draw(half)) return run.issue;
    return run.check([](unsigned x){return x<W/2 ? mint : coral;});
  });
  test("Z10 2D interleave",[&] {
    if (!run.seed(.25f) || !run.draw(plane(.9f,coral),{0}) || !run.draw(plane(.75f,mint))) return run.issue;
    return run.solid(coral);
  });
  test("Z11 near and far clip",[&] {
    Mesh ramp;
    ramp.quad({-1,1,-.5f},{1,1,1.5f},{-1,-1,-.5f},{1,-1,1.5f},coral);
    if (!run.seed() || !run.draw(ramp,{always})) return run.issue;
    return run.check([](unsigned x){return x>=W/4 && x<3*W/4 ? coral : blue;});
  });
  test("Z12 alpha discard depth",[&] {
    if (!run.seed(.9f) || !run.draw(plane(.2f,coral&0x3fffffffu),{less,base,false,true}) ||
        !run.draw(plane(.6f,mint))) return run.issue;
    return run.solid(mint);
  });
  test("Z13 resolve depth clear",[&] {
    if (!run.seed(.125f)) return run.issue;
    t.r[XE_GPU_REG_RB_COPY_CONTROL]=1u<<9;
    t.r[XE_GPU_REG_RB_DEPTH_CLEAR]=0x80000000u;
    if (!run.read()) return run.issue;
    if (!std::all_of(run.pixels.begin(),run.pixels.end(),[](auto p){return closePixel(p,blue);}))
      return std::string("clear changed color copy");
    Mesh halves;
    halves.strip(-1,0,.375f,mint);
    halves.strip(0,1,.625f,coral);
    if (!run.draw(halves)) return run.issue;
    return run.check([](unsigned x){return x<W/2 ? mint : blue;});
  });
  test("Z14 failed clear isolation",[&] {
    if (!run.seed(.25f)) return run.issue;
    t.rectangle(W,H,W+64,2);
    t.r[XE_GPU_REG_RB_COPY_CONTROL]=1u<<9;
    t.r[XE_GPU_REG_RB_DEPTH_CLEAR]=0xffffff00u;
    t.r[XE_GPU_REG_RB_DEPTH_INFO]=base+128;
    if (t.copy()) return std::string("mismatched depth cleared");
    t.r[XE_GPU_REG_RB_DEPTH_INFO]=base;
    t.memory.access=rex::memory::PageAccess::kReadOnly;
    if (t.copy()) return std::string("read-only copy accepted");
    if (!run.draw(plane(.75f,coral))) return run.issue;
    return run.solid(blue);
  });
  test("Z15 depth base change",[&] {
    if (!run.seed(.125f) || !run.draw(plane(.75f,coral),{less,base+128})) return run.issue;
    return run.solid(coral);
  });
  test("Z16 depth guards",[&] {
    if (!run.seed()) return run.issue;
    auto& r=t.r;
    auto reject=[&](unsigned index,uint32_t value) {
      const auto old=r[index]; r[index]=value;
      const bool rejected=!fb::drawState(r);
      r[index]=old;
      return rejected;
    };
    return verify(reject(XE_GPU_REG_RB_DEPTH_INFO,8) && reject(XE_GPU_REG_RB_DEPTH_INFO,2047) &&
      reject(XE_GPU_REG_RB_DEPTH_INFO,base|0x800) && reject(XE_GPU_REG_RB_DEPTH_INFO,base|0x10000) &&
      reject(XE_GPU_REG_RB_DEPTHCONTROL,less|1) && reject(XE_GPU_REG_RB_DEPTHCONTROL,4) &&
      reject(XE_GPU_REG_PA_CL_CLIP_CNTL,0) && reject(XE_GPU_REG_PA_CL_VPORT_ZOFFSET,0x3f000000),
      "accepted invalid surface, format, stencil or clip state");
  });
  test("Z17 track power curve",[&] {
    for (bool shortShader:{false,true}) {
      if (!run.draw(plane(.5f,0xffffffff),{always,base,shortShader,false,Texture::Power})) return run.issue;
      auto error=run.solid(0xff104091u);
      if (!error.empty()) return error;
    }
    return std::string{};
  },true);
  test("Z18 perspective UV",[&] {
    Mesh slope;
    slope.quad({-2,2,2},{6,6,6},{-2,-2,2},{6,-6,6},0xffffffff);
    constexpr Matrix perspective={2,0,0,0, 0,2,0,0, 0,0,1.125f,-1.125f, 0,0,1,0};
    if (!run.draw(slope,{always,base,true,false,Texture::Bands},perspective)) return run.issue;
    return run.check([](unsigned x){
      const unsigned t=2*x+1;
      return sample(Texture::Bands,TW*t/(6*W-2*t));
    });
  },true);
  // Both halves have the same color but opposite winding. Check which
  // survives for each culling direction and each definition of the front.
  Mesh facing;
  facing.strip(-1,0,.25f,coral);
  facing.strip(1,0,.25f,coral);
  for (bool cw:{false,true}) test(cw ? "Z20 clockwise front" : "Z19 counterclockwise front",[&] {
    for (unsigned cull:{1u,2u}) {
      Draw mode;
      mode.faces=cull|(cw ? 4u : 0u);
      if (!run.seed() || !run.draw(facing,mode)) return run.issue;
      const bool left=cw==(cull==2);
      auto error=run.check([&](unsigned x){return ((x<W/2)==left) ? coral : blue;});
      if (!error.empty()) return error;
    }
    return std::string{};
  });
}
}  // namespace renderer::depth
