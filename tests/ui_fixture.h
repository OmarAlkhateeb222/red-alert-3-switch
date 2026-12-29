#pragma once
#include "pipeline_replay.h"
#include "framebuffer.h"
#include "suite_checks.h"

namespace renderer::ui {
using namespace suite;
using namespace rex::graphics;
namespace frame=ra3::gpu::frame;

enum Mode : uint32_t { Replace=0x10001, Over=0x07010706, Premul=0x07010701, Add=0x01000101 };
struct Panel {
  unsigned id,x,y,zoom;
  Mode mode=Replace;
  bool clip=false,fast=false,discard=false;
};
constexpr unsigned left=91,top=49,right=287,bottom=163;
constexpr Panel background{3,0,0,4};

inline uint32_t rgba(unsigned x,unsigned y,Mode mode) {
  const auto rgb=texel(x,y);
  const unsigned alpha=85*((x/16+y/12)%4);
  uint32_t color=alpha<<24;
  for (unsigned shift=0;shift<24;shift+=8) {
    unsigned channel=(rgb>>shift)&255;
    if (mode==Premul) channel=(channel*alpha+127)/255;
    color|=channel<<shift;
  }
  return color;
}

// Only replace the fetch slots in the unbound disc template. Use one stream
// of float3 position, float2 UV and float4 tint. R2.w is synthesized as one.
inline std::vector<uint32_t> positionUVTint(std::span<const uint32_t> code) {
  if (code.size()!=39) return {};
  std::vector<uint32_t> vs(code.begin(),code.end());
  vs[9]=(2u<<12)|(1u<<19)|(1u<<20); vs[10]=0xa88|(57u<<16); vs[11]=9;
  vs[12]=(1u<<12)|(1u<<19); vs[13]=0xfc8|(37u<<16)|(1u<<30); vs[14]=3u<<8;
  vs[15]=1u<<19; vs[16]=0x688|(38u<<16)|(1u<<30); vs[17]=5u<<8;
  return vs;
}

inline std::vector<uint32_t> packets(XboxFixture& src,ra3::gpu::IndexedShaders::Sources code,Panel p) {
  auto vs=positionUVTint(code.vertex);
  if (vs.empty() || (code.pixel.size()!=15 && code.pixel.size()!=18)) return {};
  src=XboxFixture{};
  for (unsigned i=0;i<4;++i) {
    const auto& uv=vertices[i].uv;
    const float v[]={uv[0],uv[1],0,uv[0],uv[1],1,p.zoom==4 ? 1.f : .5f,1,1};
    for (unsigned j=0;j<9;++j)
      src.store(src.vb+(9*i+j)*4,std::bit_cast<uint32_t>(v[j]));
  }
  src.packets[9]=std::byteswap((36u<<2)|2u);
  for (unsigned y=0;y<TH;++y) for (unsigned x=0;x<TW;++x)
    src.store(src.tex+y*src.pitch+x*4,rgba(x,y,p.mode));

  auto stream=fixture::replay::streamFor(src,vs,code.pixel);
  const auto set=[](unsigned n){return xe::MakePacketType3(xe::PM4_SET_CONSTANT,n);};
  const auto reg=[](unsigned n){return (4u<<16)|(n-0x2000);};
  std::vector<uint32_t> extra{
    set(2),reg(XE_GPU_REG_RB_BLENDCONTROL0),p.mode,
    set(3),reg(XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL),
    p.clip ? left|(top<<16) : 0u,p.clip ? right|(bottom<<16) : W|(H<<16),
    set(2),reg(XE_GPU_REG_SQ_VS_CONST),127u<<12,
    set(2),reg(XE_GPU_REG_SQ_PS_CONST),(255u<<12)|256u,
    set(17),124*4
  };
  // The test viewport scales NDC by 0.5. Transform the unit quad to pixels.
  const float matrix[]={4.f*TW*p.zoom/W,0,0,4.f*p.x/W-2.f,
                        0,-4.f*TH*p.zoom/H,0,2.f-4.f*p.y/H,
                        0,0,1,0, 0,0,0,1};
  for (float f:matrix) extra.push_back(std::bit_cast<uint32_t>(f));
  extra.insert(extra.end(),{set(5),511*4,0x3e800000,0x3f000000,0x3e800000,0});
  for (auto& word:extra) word=std::byteswap(word);
  stream.insert(stream.end()-5,extra.begin(),extra.end());
  return stream;
}

// Independent reference in integer screen coordinates. The gray program takes
// a B,R,G dot product. Alpha is composited separately from the three colors.
inline uint32_t composite(Panel p,unsigned x,unsigned y,uint32_t dst) {
  if (x<p.x || y<p.y || x>=p.x+TW*p.zoom || y>=p.y+TH*p.zoom ||
      (p.clip && (x<left || x>=right || y<top || y>=bottom))) return dst;
  const auto src=rgba((x-p.x)/p.zoom,(y-p.y)/p.zoom,p.mode);
  const unsigned alpha=p.id==5 ? 255 : src>>24;
  if (p.discard && alpha<=127) return dst;
  const float gray=(((src>>16)&255)+2*(src&255)+((src>>8)&255))*.25f;
  uint32_t out=0;
  for (unsigned s=0;s<32;s+=8) {
    float a=s==24 ? float(alpha) : p.id==4 ? gray : float((src>>s)&255);
    if (p.zoom!=4 && s==8) a*=.5f;
    const float b=(dst>>s)&255;
    if (p.mode==Over || p.mode==Premul) {
      if (p.mode==Over && s!=24) a*=alpha/255.f;
      a+=b*((255-alpha)/255.f);
    } else if (p.mode==Add) a=s==24 ? b : a+b;
    out|=std::min(255u,unsigned(a+.5f))<<s;
  }
  return out;
}

// 512x288 to 1280x720. Each destination pixel center is (4*x-3)/10
// source texels from the first center, with clamp-to-edge at the borders.
inline std::string checkDisplay(std::span<const uint32_t> src,std::span<const uint32_t> screen) {
  if (src.size()!=W*H || screen.size()!=1280*720) return "incorrect 2D display size";
  for (int y=0;y<720;++y) for (int x=0;x<1280;++x) {
    const int u=std::clamp(4*x-3,0,int(W-1)*10), v=std::clamp(4*y-3,0,int(H-1)*10);
    const unsigned i=(v/10)*W+u/10, dx=u%10, dy=v%10;
    const unsigned ix=i+(dx!=0), row=dy ? W : 0;
    uint32_t want=0xff000000u;
    for (unsigned s=0;s<24;s+=8) {
      auto horizontal=[&](unsigned offset) {
        return ((src[i+offset]>>s)&255)*(10-dx)+((src[ix+offset]>>s)&255)*dx;
      };
      want|=((horizontal(0)*(10-dy)+horizontal(row)*dy+50)/100)<<s;
    }
    if (!closePixel(screen[y*1280+x],want,2))
      return "2D display mismatch at "+std::to_string(x)+","+std::to_string(y);
  }
  return {};
}

template<class Sweep>
std::string render(Sweep& test,std::initializer_list<Panel> layers,bool present=false) {
  auto& cpu=test.processor;
  auto& r=test.r;
  auto draw=[&](Panel p)->std::string {
    auto input=cpu.run(packets(test.source,cpu.catalog().sources(p.id),p));
    if (!input) return input.error();
    if (cpu.program()!=p.id || !input->fetch) return "incorrect 2D program";
    test.state(W,H,p.discard ? 12 : p.fast ? 0 : 15,true);
    r[XE_GPU_REG_RB_ALPHA_REF]=std::bit_cast<uint32_t>(.5f);
    if (!frame::route(r,xe::PrimitiveType::kTriangleList,6,true,false,
                      [&]{return test.gpu.draw(r,*input,cpu.program());},[]{return false;}))
      return "2D draw rejected";
    return {};
  };
  auto err=draw(background);
  if (!err.empty()) return err;
  for (auto p:layers) {
    err=draw(p);
    if (!err.empty()) return err;
  }
  test.state(W,H);
  test.rectangle(W,H,W+64,2);
  if (!test.copy()) return "2D resolve failed";
  test.front(W,H,W+64,2);
  auto decoded=frame::front(r,test.memory.base,W,H,[&](uint32_t a,size_t n){
    return ra3::gpu::mapPhysicalRead(test.memory,a,n);
  });
  if (!decoded) return decoded.error();
  for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
    auto want=composite(background,x,y,0);
    for (auto p:layers) want=composite(p,x,y,want);
    auto got=(*decoded)[y*W+x];
    if (!closePixel(got,want)) {
      char message[96];
      std::snprintf(message,sizeof(message),"pixel (%u,%u) %08x expected %08x",x,y,unsigned(got),unsigned(want));
      return message;
    }
  }
  if (present) {
    if (!test.swap(W,H)) return "2D display swap failed";
    auto error=checkDisplay(*decoded,test.capture);
    if (!error.empty()) return error;
    test.panels=std::move(*decoded);
  }
  return {};
}

template<class Sweep>
void checks(Sweep& t,bool ready,bool fast) {
  auto run=[&](const char* label,std::initializer_list<Panel> layers) {
    const bool optimized=std::any_of(layers.begin(),layers.end(),[](Panel p){return p.fast;});
    t.report.run(Direct,label,ready && t.gpu.healthy() && (!optimized || (fast && t.gpu.uiFast())),
                 [&]{return render(t,layers);});
  };
  run("I1 matrix and tint",{{3,64,40,2}});
  run("I2 gray and clip",{{4,64,40,2,Replace,true}});
  run("I3 opaque alpha",{{5,64,40,2}});
  run("I4 straight alpha",{{3,64,40,2,Over,true}});
  run("I5 premultiplied",{{3,64,40,2,Premul,false,true}});
  run("I6 additive RGB",{{3,64,40,2,Add,true}});
  run("I7 alpha cutoff",{{3,64,40,2,Replace,false,false,true}});
  run("I8 fast 2D layers",{{5,16,24,2,Replace,false,true},{4,72,30,2,Over,true,true},
                           {3,192,108,2,Replace,false,true}});
  run("I9 restore blend and clip",{{3,64,40,2,Over,true},{5,200,108,2},{4,13,81,1}});
  t.report.run(Direct,"I10 scissor guards",ready && t.gpu.healthy(),[&] {
    t.state(W,H);
    auto& r=t.r;
    r[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL]=W;
    const bool empty=!frame::drawState(r);
    r[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL]=0xffffffff;
    r[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_BR]=(W+40)|((H+20)<<16);
    const auto full=frame::drawState(r);
    r[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL]=left|(top<<16);
    t.rectangle(W,H,W+64,2);
    return verify(empty && full && full->raster.x==0 && full->raster.y==0 &&
                  full->raster.width==W && full->raster.height==H && !t.copy() &&
                  std::all_of(t.memory.bytes.begin(),t.memory.bytes.end(),[](auto v){return v==std::byte{0xa5};}),
                  "empty scissor, screen bounds or partial copy");
  });
  t.report.layers=t.report.run(Display,"I11 layered 720p display",ready && t.gpu.healthy(),[&]{
    return render(t,{{5,30,18,2},{4,64,40,2,Replace,true},{3,196,114,2,Over}},true);
  });
}
}  // namespace renderer::ui
