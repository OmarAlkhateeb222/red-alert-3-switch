#pragma once
#include "suite_checks.h"
#include "framebuffer.h"
#include "indexed_catalog.h"
#ifdef RA3_EFFECT_TEST
#include "boot_fixture.h"
#include "ui_fixture.h"
#include "depth_scene.h"
#endif

namespace renderer {
using namespace suite;
using namespace rex::graphics;
namespace fb=ra3::gpu::frame;
using Access=rex::memory::PageAccess;
constexpr uint32_t screenW=1280,screenH=720;
#ifdef RA3_EFFECT_TEST
constexpr unsigned expectedChecks=88, expectedPrograms=7;
#else
constexpr unsigned expectedChecks=45, expectedPrograms=1;
#endif

// A private rectangle and front buffer are the only writable guest resources.
// The draw handler reads its vertex, texture and index data from XboxFixture.
struct Memory {
  static constexpr uint32_t rect=0x100000,base=0x400000;
  std::array<uint32_t,6> corners{};
  std::vector<std::byte> bytes;
  Access access=Access::kReadWrite;
  auto* physical_membase(){return corners.data();}
  auto* GetPhysicalHeap(){return this;}
  Access QueryRangeAccess(uint32_t lo,uint32_t hi) {
    if (lo>=rect && hi-rect<sizeof(corners)) return Access::kReadOnly;
    return lo>=base && hi-base<bytes.size() ? access : Access::kNoAccess;
  }
  template<class T> T TranslatePhysical(uint32_t a) {
    if (a>=base) return reinterpret_cast<T>(bytes.data()+(a-base));
    return reinterpret_cast<T>(reinterpret_cast<std::byte*>(corners.data())+(a-rect));
  }
  void allocate(unsigned w,unsigned h,unsigned pitch) {
    const auto size=texture_util::GetTiledAddressUpperBound2D(w,h,pitch,2);
    bytes.assign(size+16,std::byte{0xa5});
    access=Access::kReadWrite;
  }
};

inline void hide() {
  if (ra3::overlay::IsOpen()) {
    ra3::overlay::Input(ra3::overlay::B,0,0,1000);
    ra3::overlay::Input(0,0,0,1001);
  }
}

template<class Backend>
struct Sweep {
  Backend& gpu;
  Report& report;
  XboxFixture source;
  fixture::replay::CommandProcessor processor{source};
  RegisterFile& r=processor.registers();
  Memory memory;
  std::vector<uint32_t> capture=std::vector<uint32_t>(screenW*screenH);
  unsigned seen=0;
#ifdef RA3_EFFECT_TEST
  BootFixture boot;
  std::vector<uint32_t> panels,scene;
#endif
  static constexpr auto fetch=XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0;
  Sweep(Backend& backend,Report& rpt):gpu(backend),report(rpt){}

  void state(unsigned w,unsigned h,unsigned alpha=0,bool packetRaster=false) {
    r[XE_GPU_REG_RB_MODECONTROL]=4;
    r[XE_GPU_REG_RB_SURFACE_INFO]=w;
    r[XE_GPU_REG_RB_COLOR_INFO]=alpha==8 ? 40 : 8;
    r[XE_GPU_REG_RB_COLOR_MASK]=15;
    r[XE_GPU_REG_RB_COLORCONTROL]=alpha;
    r[XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR]=w|(h<<16);
    if (!packetRaster) {
      r[XE_GPU_REG_RB_BLENDCONTROL0]=0x10001;
      r[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL]=0;
      r[XE_GPU_REG_PA_SC_SCREEN_SCISSOR_BR]=w|(h<<16);
    }
    r[XE_GPU_REG_PA_SU_VTX_CNTL]=1;
    r[XE_GPU_REG_PA_CL_VTE_CNTL]=63;
    const float vp[]={w/4.f,w/2.f,-float(h)/4.f,h/2.f,1.f,0.f};
    std::memcpy(&r[XE_GPU_REG_PA_CL_VPORT_XSCALE],vp,sizeof(vp));
  }
  void front(unsigned w,unsigned h,unsigned pitch,unsigned order,bool bgra=false) {
    r[fetch]=0x80000002u|((pitch/32)<<22);
    r[fetch+1]=memory.base|6|(order<<6);
    r[fetch+2]=(w-1)|((h-1)<<13);
    r[fetch+3]=(bgra ? XE_GPU_MAKE_TEXTURE_SWIZZLE(B,G,R,A) : 0x688u)<<1;
    r[fetch+4]=0;
    r[fetch+5]=1<<9;
  }
  void rectangle(unsigned w,unsigned h,unsigned pitch,unsigned order) {
    memory.allocate(w,h,pitch);
    const float points[]={0.f,0.f,float(w),0.f,0.f,float(h)};
    for (unsigned i=0;i<6;++i)
      memory.corners[i]=std::byteswap(std::bit_cast<uint32_t>(points[i]-.5f));
    r[XE_GPU_REG_PA_SU_VTX_CNTL]=0;
    r[XE_GPU_REG_RB_MODECONTROL]=6;
    r[XE_GPU_REG_VGT_DRAW_INITIATOR]=(3u<<16)|0x88;
    r[XE_GPU_REG_RB_COPY_DEST_BASE]=memory.base;
    r[XE_GPU_REG_RB_COPY_DEST_PITCH]=pitch|(h<<16);
    r[XE_GPU_REG_RB_COPY_DEST_INFO]=(6<<7)|order;
    r[fetch]=memory.rect|3;
    r[fetch+1]=(6u<<2)|2;
  }
  bool copy() {
    return fb::route(r,xe::PrimitiveType::kRectangleList,3,false,false,[]{return false;},
                     [&]{return gpu.copy(r,memory);});
  }
  bool swap(unsigned w,unsigned h) {
    int slot=-1;
    std::fill(capture.begin(),capture.end(),untouched);
    if (!gpu.swap(r,memory,memory.base,w,h,capture,slot) || slot<0 || slot>1) return false;
    seen|=1u<<slot;
    return true;
  }
  void status(const char* name) {
    report.current=name;
    panel=&report;
    ra3::overlay::Show();
    report.log(std::string("BEGIN ")+name);
    gpu.status();
    hide();
  }
  // Compare centers of every input texel after scaling to avoid ambiguous
  // bilinear boundaries. The resolved source is also checked pixel for pixel.
  std::string picture(Frame frame) {
    for (unsigned y=0;y<TH;++y) for (unsigned x=0;x<TW;++x) {
      const auto actual=capture[(y*10+5)*screenW+x*10+5];
      const auto expected=framePixel(frame,x*4,y*4)|0xff000000u;
      if (!closePixel(actual,expected)) {
        char note[85];
        std::snprintf(note,sizeof(note),"display (%u,%u) %08x expected %08x",x,y,unsigned(actual),unsigned(expected));
        return note;
      }
    }
    return {};
  }
  std::string draw(Frame frame,bool fast,unsigned order=2,unsigned w=W,unsigned h=H,bool discard=false) {
    prepareFrame(source,frame);
#ifdef RA3_EFFECT_TEST
    auto upload=processor.run(boot.packets(source,boot.mode));
    if (upload && processor.program()!=(boot.mode==BootFixture::Mode::Fixed ? 1u : 2u))
      return "incorrect packet shader selection";
#else
    auto upload=processor.run(fixture::replay::streamFor(source));
#endif
    if (!upload) return upload.error();
    state(w,h,discard ? 8 : fast ? 0 : 15);
    if (!fb::route(r,xe::PrimitiveType::kTriangleList,6,true,false,
                   [&]{return gpu.draw(r,*upload,processor.program());},[]{return false;})) return "draw rejected";
    const auto pitch=w+64;
    rectangle(w,h,pitch,order);
    if (!copy()) return "resolve rejected";
    if (memory.bytes.back()!=std::byte{0xa5} ||
        memory.bytes[texture_util::GetTiledOffset2D(w,0,pitch,2)]!=std::byte{0xa5}) return "padding modified";
    front(w,h,pitch,order);
    {
      auto decoded=fb::front(r,memory.base,w,h,[&](uint32_t a,size_t n){return ra3::gpu::mapPhysicalRead(memory,a,n);});
      if (!decoded) return decoded.error();
      if (discard)
        return verify(std::all_of(decoded->begin(),decoded->end(),[](auto p){return p==0;}),"alpha discard or clear");
      if (w==W && h==H) {
        auto error=compare(decoded->data(),frame);
        if (!error.empty()) return error;
      } else {
        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
          if ((*decoded)[y*w+x]!=expectedPixel(x*W/w,y*H/h)) return "resized draw mismatch";
      }
    }
    if (!swap(w,h)) return "swap rejected";
    return picture(frame);
  }
  std::string solid(unsigned w,unsigned h,uint32_t color,bool bgra=false) {
    memory.allocate(w,h,w);
    for (size_t i=0;i<memory.bytes.size();i+=4) std::memcpy(memory.bytes.data()+i,&color,4);
    front(w,h,w,0,bgra);
    if (!swap(w,h)) return "CPU swap failed";
    const auto wanted=bgra ? (color&0xff00ff00u)|((color>>16)&255)|((color&255)<<16) : color;
    return verify(std::all_of(capture.begin(),capture.end(),[&](auto p){return p==wanted;}),"CPU image mismatch");
  }
  std::string tests(const std::string& dir) {
    menuChecks(report);
    std::vector<ra3::gpu::ProgramPair> names;
    const bool catalog=report.run(Bindings,"S1 program catalog",true,[&] {
      return verify(ra3::gpu::readCatalog(dir+"indexed.bin",processor.catalog(),names) &&
                    names.size()==expectedPrograms && !names.front().generic,
                    "cannot read indexed.bin");
    });
    const bool programs=report.run(Bindings,"S2 program headers",catalog,[&] {
      return verify(ra3::gpu::programsAvailable(dir,names) &&
                    !ra3::gpu::programAvailable(dir+"present.vert.dksh",1),"missing or incorrect shader stage");
    });
    report.run(Bindings,"S3 shader change",catalog,[&] {
      auto packets=fixture::replay::streamFor(source);
      if (!processor.run(packets)) return std::string("valid pair rejected");
      packets[3]^=1;
      return verify(!processor.run(packets),"unknown code accepted");
    });
#ifdef RA3_EFFECT_TEST
    const bool loaded=report.run(Bindings,"S4 boot program lookup",programs,[&] {
      return verify(boot.init(dir,processor.catalog(),names),"boot shader, map or stage mismatch");
    });
#endif
    const bool opened=report.run(Transfer,"G1 device and programs",programs,[&] {
      return verify(gpu.open(names),"device, programs or display unavailable");
    });
    if (!opened) return report.issues.empty() ? "initialization failed" : report.issues.back();
    const bool fast=report.run(Transfer,"G2 optimized program",true,[&] {
      return verify(gpu.fast() && ra3_setting_short_shaders(),"fast path unavailable");
    });
    status("Checking the first image, render states and program bindings...");
    report.run(Transfer,"G3 CPU startup screen",gpu.healthy(),[&]{return solid(W,H,0xff382e16);});
    for (bool depth:{true,false}) report.run(Direct,depth ? "D1 depth guard" : "D2 blend guard",gpu.healthy(),[&] {
      auto input=source.decode();
      if (!input) return std::string(input.error());
      state(W,H);
      if (depth) r[XE_GPU_REG_RB_DEPTHCONTROL]=2;
      else r[XE_GPU_REG_RB_BLENDCONTROL0]=0x10006;
      const bool rejected=!gpu.draw(r,*input,1);
      r[XE_GPU_REG_RB_DEPTHCONTROL]=0;
      return verify(rejected && gpu.healthy(),"invalid state accepted or GPU stopped");
    });
    report.run(Direct,"D3 alpha discard",gpu.healthy(),[&]{return draw(Frame::Normal,false,2,W,H,true);});
    for (bool optimized:{false,true}) {
      status(optimized ? "Testing optimized packet draws and texture formats..." :
                         "Testing standard packet draws and texture formats...");
      for (auto frame:sequence) {
        const bool tiled=frame>=Frame::Tiled && frame<=Frame::BC3;
        const std::string mode=optimized ? "fast " : "normal ";
        report.run(tiled ? Textures : Replay,"P"+std::to_string(unsigned(frame)+1)+" "+mode+frameName(frame),
                   gpu.healthy() && (!optimized || fast),[&]{return draw(frame,optimized);});
      }
    }
#ifdef RA3_EFFECT_TEST
    using Mode=BootFixture::Mode;
    status("Testing boot-screen shaders and Xbox vertex streams...");
    boot.mode=Mode::Interleaved;
    report.run(Direct,"B1 normal boot shader",loaded && gpu.healthy(),[&]{return draw(Frame::Changed,false);});
    boot.mode=Mode::Split;
    report.run(Direct,"B2 fast boot shader",loaded && gpu.healthy() && fast && gpu.bootFast(),
               [&]{return draw(Frame::Restored,true);});
    boot.mode=Mode::Packed;
    report.run(Direct,"B3 packed BGRA tint",loaded && gpu.healthy(),[&]{return draw(Frame::PackedTint,false);});
    report.run(Direct,"B4 packed fast shader",loaded && gpu.healthy() && fast && gpu.bootFast(),
               [&]{return draw(Frame::PackedTint,true);});
    report.run(Reuse,"B5 vertex layout changes",loaded && gpu.healthy() && fast && gpu.bootFast(),[&] {
      constexpr Mode modes[]={Mode::Fixed,Mode::Split,Mode::Packed,Mode::Interleaved,Mode::Half};
      for (unsigned i=0;i<2*std::size(modes);++i) {
        boot.mode=modes[i%std::size(modes)];
        auto error=draw(boot.mode==Mode::Packed ? Frame::PackedTint : Frame::Normal,i%2);
        if (!error.empty()) return "frame "+std::to_string(i)+" "+error;
      }
      return std::string{};
    });
    boot.mode=Mode::Fixed;
    report.run(Bindings,"B6 shader pair guard",loaded,[&] {
      return verify(boot.rejectShaders(source,processor),"invalid shader or wrong pair accepted");
    });
    report.run(Bindings,"B7 vertex declaration guard",loaded,[&] {
      return verify(boot.rejectFetches(source,processor),"bad fetch accepted or valid rebind failed");
    });
    report.run(Bindings,"B8 vertex stream bounds",loaded,[&] {
      return verify(boot.rejectRanges(source,processor),"bad stream accepted or valid rebind failed");
    });
    boot.mode=Mode::Half;
    report.run(Direct,"B9 half-float attributes",loaded && gpu.healthy(),[&]{return draw(Frame::Normal,false);});
    boot.mode=Mode::Fixed;
    status("Checking 2D transforms, clipping and overlapping panels...");
    ui::checks(*this,programs,fast);
    status("Checking depth comparisons, clipping and perspective...");
    depth::checks(*this,programs,fast);
    status("Drawing the 3D cargo yard in both triangle orders...");
    depth::sceneChecks(*this,programs,fast);
    source=XboxFixture{};
#endif
    status("Checking tiled copies, memory bounds and front buffer updates...");
    for (unsigned i=0;i<4;++i) report.run(Copies,"C"+std::to_string(i+1)+" byte order",gpu.healthy(),
                                         [&]{return draw(Frame::Normal,false,i);});
    for (unsigned i=0;i<3;++i) report.run(Copies,"C"+std::to_string(i+5)+" invalid copy",gpu.healthy(),[&] {
      rectangle(W,H,W+64,2);
      if (!i) memory.corners[2]=std::byteswap(std::bit_cast<uint32_t>(W-8.5f));
      else if (i==1) memory.access=Access::kReadOnly;
      else r[XE_GPU_REG_RB_COPY_DEST_BASE]=0x1ffff000;
      return verify(!copy() && gpu.healthy() &&
          std::all_of(memory.bytes.begin(),memory.bytes.end(),[](auto p){return p==std::byte{0xa5};}),
          "unsafe copy accepted");
    });
    report.run(Filtering,"F1 same address",gpu.healthy(),[&] {
      auto err=solid(W,H,0xff483c18);
      return err.empty() ? solid(W,H,0xff9a3e13) : err;
    });
    report.run(Filtering,"F2 BGRA",gpu.healthy(),[&]{return solid(W,H,0xff7c4a20,true);});
    report.run(Filtering,"F3 address guard",gpu.healthy(),[&] {
      int slot=-1;
      return verify(!gpu.swap(r,memory,memory.base+4096,W,H,capture,slot) && slot==-1 && gpu.healthy(),
                    "wrong front accepted");
    });
    status("Testing 540p input, 720p and 1080p render targets...");
    report.run(Scaling,"R540 CPU image",gpu.healthy(),[&]{return solid(960,540,0xff593320);});
    for (unsigned h:{720,1080}) report.run(Scaling,"R"+std::to_string(h)+" render",gpu.healthy(),
                                          [&]{return draw(Frame::Normal,false,2,h*16/9,h);});
    status("Alternating graphics buffers and checking the menu...");
    report.run(Reuse,"U1 repeated uploads",gpu.healthy() && fast,[&] {
      for (unsigned i=0;i<12;++i) {
        auto result=draw(i%2 ? Frame::Restored : Frame::Changed,(i/2)%2,i%4);
        if (!result.empty()) return "frame "+std::to_string(i)+" "+result;
      }
      return std::string{};
    });
    report.run(Composite,"A1 menu readback",gpu.healthy(),[&] {
      auto err=draw(Frame::Normal,false);
      if (!err.empty()) return err;
      const auto before=capture;
      ra3::overlay::Show();
      bool ok=swap(W,H);
      auto* menu=ra3_menu_picture(screenW,screenH,nullptr);
      if (!ok || !menu) return std::string("menu swap failed");
      unsigned covered=0;
      for (size_t i=0;i<capture.size();++i) {
        unsigned a=menu[i]>>24;
        covered+=a>0;
        for (int s=0;s<24;s+=8) {
          int wanted=((menu[i]>>s)&255)+(((before[i]>>s)&255)*(255-a)+127)/255;
          if (std::abs(int((capture[i]>>s)&255)-wanted)>2) return std::string("blend mismatch");
        }
      }
      return verify(covered>100000 && covered<capture.size(),"menu coverage");
    });
    hide();
    report.run(Composite,"A2 resume drawing",gpu.healthy(),[&]{return draw(Frame::Changed,false);});
    report.run(Display,"V1 both images",gpu.healthy(),[&]{return verify(seen==3,"missing display image");});
    report.pattern=report.run(Display,"V2 final pattern",gpu.healthy(),[&]{return draw(Frame::Restored,false);});
    return gpu.healthy() ? "" : "GPU queue fault";
  }
};
}  // namespace renderer
