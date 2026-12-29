// Standalone, single-launch graphics checks. Only the report directory is written.
#include <switch.h>
#include <sys/stat.h>
#include "suite_checks.h"
#include "indexed_stream.h"
#include "presentation.h"
#ifdef RA3_RENDERER_TEST
#include "renderer_switch.h"
#endif

namespace suite {
#ifndef RA3_RENDERER_TEST
using ra3::gpu::Presentation;
using Filter=Presentation::Filter;
constexpr unsigned screenW=1280,screenH=720;
constexpr char shaderDir[]="romfs:/shaders/";

struct Surface {
  dk::UniqueMemBlock memory;
  dk::Image image;
  uint32_t w=0,h=0;
  bool init(dk::Device device,uint32_t width,uint32_t height) {
    w=width; h=height;
    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setDimensions(w,h).setFormat(DkImageFormat_RGBA8_Unorm)
        .setFlags(DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine).initialize(layout);
    memory=dk::MemBlockMaker(device,Presentation::aligned(layout.getSize()))
        .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image).create();
    if (!memory) return false;
    image.initialize(layout,memory,0);
    return true;
  }
};

struct Runner {
  dk::UniqueDevice device;
  Presentation present;
  dk::UniqueMemBlock commands, readback, displays, background;
  dk::UniqueCmdBuf cmd;
  std::array<dk::Image,2> buffers;
  dk::Image neutral;
  dk::UniqueSwapchain chain;
  dk::UniqueQueue queue;
  Surface target;
  ra3::gpu::Program vertex,normal,fast;
  ra3::gpu::IndexedStream stream;
  bool normalReady=false,fastReady=false,copyReady=false,verified=false;
  std::vector<uint32_t> pixels;

  std::string init() {
    device=dk::DeviceMaker{}.create();
    if (!device) return "G1 device";
    if (!present.init(device,screenW,screenH,shaderDir)) return "G2 presentation";
    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setDimensions(screenW,screenH).setFormat(DkImageFormat_RGBA8_Unorm)
        .setFlags(DkImageFlags_UsageRender | DkImageFlags_UsagePresent).initialize(layout);
    const uint32_t stride=(layout.getSize()+layout.getAlignment()-1)&~(layout.getAlignment()-1);
    displays=dk::MemBlockMaker(device,Presentation::aligned(2*stride))
        .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image).create();
    if (!displays) return "G3 display buffers";
    for (int i=0;i<2;++i) buffers[i].initialize(layout,displays,i*stride);
    const DkImage* ptrs[]={&buffers[0],&buffers[1]};
    chain=dk::SwapchainMaker(device,nwindowGetDefault(),ptrs,2).create();
    if (!chain) return "G4 swapchain";
    background=dk::MemBlockMaker(device,DK_MEMBLOCK_ALIGNMENT).create();
    if (!background) return "G5 background";
    dk::ImageLayoutMaker(device).setDimensions(32,32).setFormat(DkImageFormat_RGBA8_Unorm)
        .setFlags(DkImageFlags_PitchLinear).setPitchStride(128).initialize(layout);
    neutral.initialize(layout,background,0);
    std::fill_n(static_cast<uint32_t*>(background.getCpuAddr()),1024,0xff362519u);
    commands=dk::MemBlockMaker(device,65536).create();
    cmd=dk::CmdBufMaker(device).create();
    queue=dk::QueueMaker(device).create();
    if (!commands || !cmd || !queue) return "G6 command queue";
    return {};
  }
  bool healthy() { return queue && !queue.isInErrorState(); }
  bool ready(bool optimized) { return healthy() && (optimized ? fastReady : normalReady); }
  void begin() {
    cmd.clear();
    cmd.addMemory(commands,0,commands.getSize());
  }
  bool submit() {
    queue.submitCommands(cmd.finishList());
    queue.waitIdle();
    return healthy();
  }
  bool display(const dk::Image& image,int* slot=nullptr) {
    if (!healthy()) return false;
    queue.waitIdle();
    const int index=queue.acquireImage(chain);
    if (index<0 || index>1) return false;
    if (slot) *slot=index;
    begin();
    present.draw(cmd,index,image,buffers[index]);
    queue.submitCommands(cmd.finishList());
    queue.presentImage(chain,index);
    queue.waitIdle();
    return healthy();
  }
  void status(Report& report,const char* name) {
    panel=&report;
    report.current=name;
    ra3::overlay::Show();
    display(neutral);
  }
  std::string read(Surface& src) {
    const unsigned bytes=src.w*src.h*4;
    if (!readback || readback.getSize()<bytes) {
      readback=dk::MemBlockMaker(device,Presentation::aligned(bytes)).create();
      if (!readback) return "readback allocation";
    }
    std::memset(readback.getCpuAddr(),untouched&255,bytes);
    begin();
    cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
    cmd.copyImageToBuffer(dk::ImageView(src.image),{0,0,0,src.w,src.h,1},{readback.getGpuAddr(),0,0});
    if (!submit()) return "readback queue fault";
    pixels.resize(src.w*src.h);
    std::memcpy(pixels.data(),readback.getCpuAddr(),bytes);
    return {};
  }
  std::string clear() {
    begin();
    dk::ImageView view(target.image);
    cmd.bindRenderTargets({&view});
    cmd.setViewports(0,{DkViewport{0,0,float(W),float(H),0,1}});
    cmd.setScissors(0,{DkScissor{0,0,W,H}});
    cmd.bindColorWriteState(dk::ColorWriteState{});
    cmd.clearColor(0,DkColorMask_RGBA,1.f,0.f,1.f,1.f);
    if (!submit()) return "clear queue fault";
    auto error=read(target);
    return error.empty() ? checkReadback(pixels.data(),true) : error;
  }
  std::string draw(const IndexedUpload& data,bool optimized,Frame frame) {
    verified=false;
    if (!stream.submit(data,{vertex,optimized ? fast : normal,target.image,W,H,sys}))
      return healthy() ? "draw rejected" : "draw queue fault";
    auto error=read(target);
    if (!error.empty()) return error;
    error=compare(pixels.data(),frame);
    verified=error.empty() && (frame==Frame::Normal || frame==Frame::Restored);
    return error;
  }
  std::string pass(Surface& output,Filter filter,bool menu=false) {
    begin();
    if (!present.drawPass(cmd,0,target.image,output.image,output.w,output.h,filter,menu))
      return "unsupported presentation pass";
    if (!submit()) return "presentation queue fault";
    return read(output);
  }
  std::string copyCheck(bool shader) {
    Surface out;
    if (!out.init(device,W,H)) return "destination allocation";
    std::string error;
    if (shader) error=pass(out,Filter::Nearest);
    else {
      begin();
      cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
      cmd.copyImage(dk::ImageView(target.image),{0,0,0,W,H,1},dk::ImageView(out.image),{0,0,0,W,H,1});
      if (!submit()) return "GPU copy fault";
      error=read(out);
    }
    return error.empty() ? checkReadback(pixels.data(),false) : error;
  }
  std::string scale(unsigned height) {
    Surface out;
    if (!out.init(device,height*16/9,height)) return "scaled target allocation";
    auto error=pass(out,Filter::Nearest);
    if (!error.empty()) return error;
    unsigned bad=0;
    for (unsigned y=0;y<out.h;++y) for (unsigned x=0;x<out.w;++x)
      bad+=!scaledPixel(x,y,out.w,out.h,pixels[y*out.w+x]);
    return bad ? std::to_string(bad)+" pixels outside sampling bounds" : "";
  }
  std::string filterCheck(bool fxaa) {
    Surface out;
    if (!out.init(device,W,H)) return "filter target allocation";
    auto error=pass(out,fxaa ? Filter::Fxaa : Filter::Linear);
    if (!error.empty()) return error;
    unsigned changed=0;
    for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
      const auto actual=pixels[y*W+x];
      if ((actual>>24)!=255) return "unexpected output alpha";
      if (closePixel(actual,expectedPixel(x,y))) continue;
      if (!fxaa) return "linear sampler changed source colors";
      if (x%4!=0 && x%4!=3 && y%4!=0 && y%4!=3) return "FXAA changed flat interior";
      ++changed;
    }
    return verify(!fxaa || changed>0,"FXAA made no visible changes");
  }
  std::string blendCheck() {
    Surface out;
    if (!out.init(device,screenW,screenH)) return "overlay allocation";
    auto error=pass(out,Filter::Linear);
    if (!error.empty()) return error;
    auto base=pixels;
    panel=nullptr;
    ra3::overlay::Show();
    error=pass(out,Filter::Linear,true);
    if (!error.empty()) return error;
    const auto* menu=ra3_menu_picture(screenW,screenH,nullptr);
    if (!menu) return "overlay missing";
    unsigned covered=0;
    for (size_t i=0;i<pixels.size();++i) {
      const unsigned alpha=menu[i]>>24;
      covered+=alpha!=0;
      uint32_t expected=0xff000000;
      for (unsigned shift=0;shift<24;shift+=8) {
        auto color=((menu[i]>>shift)&255)+(((base[i]>>shift)&255)*(255-alpha)+127)/255;
        expected|=std::min(255u,color)<<shift;
      }
      if (!closePixel(expected,pixels[i],2)) return "premultiplied alpha mismatch";
    }
    return verify(covered>100000 && covered<pixels.size(),"empty or clipped overlay");
  }
  void tests(Report& report) {
    using namespace ra3::overlay;
    status(report,"Testing menu controls and shader bindings...");
    menuChecks(report);
    bindingChecks(report);
    status(report,"Checking graphics memory and shader programs...");
    const bool allocated=report.run(Transfer,"G7 render target",healthy(),[&] {
      return verify(target.init(device,W,H),"target allocation");
    });
    report.run(Transfer,"G8 clear and copy",allocated && healthy(),[&]{return clear();});
    bool common=report.run(Bindings,"S4 vertex program and stream",allocated && healthy(),[&] {
      return verify(vertex.load(device,"romfs:/shaders/quad.vert.dksh",0) && stream.open(device,queue),
                    "vertex or stream unavailable");
    });
    normalReady=report.run(Bindings,"S5 normal program",common,[&] {
      return verify(normal.load(device,"romfs:/shaders/quad.frag.dksh",1),"normal program missing");
    });
    fastReady=report.run(Bindings,"S6 optimized program",common,[&] {
      return verify(fast.load(device,"romfs:/shaders/quad.fast.frag.dksh",1),"optimized program missing");
    });
    copyReady=report.run(Bindings,"S7 copy program",healthy(),[&] {
      return verify(present.loadCopy(device,shaderDir),"copy program missing");
    });
    status(report,"Drawing Xbox packets, changing textures and reusing GPU buffers...");
    drawChecks(report,*this);
    // A bad final optimized frame must not block independent copy tests.
    if (!verified && (ready(false) || ready(true)))
      report.run(Direct,"D3 restore source",true,[&]{return draw(directUpload(),!ready(false),Frame::Normal);});
    report.pattern=verified;
    status(report,"Checking framebuffer copies, scaling and filtering...");
    report.run(Copies,"C1 image to image",verified && healthy(),[&]{return copyCheck(false);});
    report.run(Copies,"C2 shader copy",verified && healthy() && copyReady,[&]{return copyCheck(true);});
    for (unsigned h:{540,720,1080})
      report.run(Scaling,"R"+std::to_string(h)+" offscreen",verified && healthy() && copyReady,[&]{return scale(h);});
    report.run(Filtering,"F1 linear",verified && healthy(),[&]{return filterCheck(false);});
    report.run(Filtering,"F2 FXAA",verified && healthy(),[&]{return filterCheck(true);});
    report.run(Composite,"A1 menu alpha",verified && healthy(),[&]{return blendCheck();});
    status(report,"Checking the display buffers...");
    report.run(Display,"V1 present frames",healthy(),[&] {
      unsigned seen=0;
      for (int i=0;i<12;++i) {
        int index=-1;
        if (!display(verified ? target.image : neutral,&index)) return std::string("present failed");
        seen|=1u<<index;
      }
      return verify(seen==3,"only one swapchain image returned");
    });
  }
};

#endif
std::string run(Report& report) {
#ifdef RA3_RENDERER_TEST
  renderer::SwitchBackend backend;
  renderer::Sweep sweep(backend,report);
  auto error=sweep.tests("romfs:/shaders/");
  if (!error.empty()) return error;
  if (report.passed+report.failed+report.skipped!=renderer::expectedChecks) return "unexpected check count";
  report.finish();
#else
  Runner runner;
  auto error=runner.init();
  if (!error.empty()) return error;
  runner.tests(report);
  report.finish();
  if (!runner.healthy()) return "GPU queue fault";
#endif
  panel=&report;
  ra3::overlay::Show();
  PadState pad{};
  padInitializeDefault(&pad);
  uint64_t hiddenUntil=0;
  bool showLayers=false,showScene=false;
  while (appletMainLoop()) {
    padUpdate(&pad);
    const auto b=padGetButtons(&pad), down=padGetButtonsDown(&pad);
    constexpr uint64_t exitChord=HidNpadButton_ZL|HidNpadButton_ZR;
    if ((b&exitChord)==exitChord) break;
    auto now=armTicksToNs(armGetSystemTick())/1000000;
    if (!hiddenUntil && (((down&HidNpadButton_B) && report.pattern) ||
                         ((down&HidNpadButton_A) && report.layers) ||
                         ((down&HidNpadButton_Y) && report.scene))) {
      showLayers=(down&HidNpadButton_A) && report.layers;
      showScene=(down&HidNpadButton_Y) && report.scene;
      ra3::overlay::Input(ra3::overlay::B,0,0,now);
      ra3::overlay::Input(0,0,0,now);
      hiddenUntil=now+(showScene ? 8000 : 3000);
    }
    if (hiddenUntil && now>=hiddenUntil) {
      hiddenUntil=0;
      ra3::overlay::Show();
    }
    if ((down&(HidNpadButton_L|HidNpadButton_R)) && report.issues.size()>1) {
      const unsigned n=report.issues.size();
      report.selected=(report.selected+(down&HidNpadButton_R ? 1 : n-1))%n;
      hiddenUntil=0;
      ra3::overlay::Show();
    }
#ifdef RA3_RENDERER_TEST
    if (!backend.display(sweep,showLayers,showScene)) return "results display failed";
#else
    (void)showLayers;
    if (!runner.display(report.pattern ? runner.target.image : runner.neutral)) return "results display failed";
#endif
  }
  return {};
}
}  // namespace suite

int main() {
  suite::Report report;
  const auto folder=std::string("sdmc:/switch/")+suite::folderName;
  // Hold X on a later launch to inspect a previous checkpoint without a GPU context.
  padConfigureInput(1,HidNpadStyleSet_NpadStandard);
  PadState startup{};
  padInitializeDefault(&startup);
  padUpdate(&startup);
  if (padGetButtons(&startup)&HidNpadButton_X) {
    const auto note=std::string(suite::appName)+" / Last recorded step\n"+suite::previousStep(folder);
    ErrorApplicationConfig dialog{};
    if (R_SUCCEEDED(errorApplicationCreate(&dialog,note.c_str(),nullptr))) errorApplicationShow(&dialog);
    return 0;
  }
  mkdir(folder.c_str(),0777);
  report.start(folder);
  report.log("BEGIN initialization");
  std::string error;
  if (R_FAILED(romfsInit())) error="G0 RomFS";
  else {
    ra3::overlay::Settings settings;
#ifdef RA3_RENDERER_TEST
    settings.shortShaders=true;
#endif
    if (!ra3::overlay::Init(settings, {}, nullptr)) error="M0 shared font";
    else error=suite::run(report);
    suite::panel=nullptr;
    ra3::overlay::Shutdown();
    romfsExit();
  }
  if (!error.empty()) {
    std::string message=std::string(suite::appName)+" " RA3_TEST_VERSION " / "+error+". "+report.totals();
    if (!report.issues.empty()) message+=". "+report.issues.front();
    report.log("STOP "+message);
    ErrorApplicationConfig dialog{};
    if (R_SUCCEEDED(errorApplicationCreate(&dialog,message.c_str(),nullptr))) errorApplicationShow(&dialog);
  }
  return 0;
}
