// Use the same schedule, pixel references, report and UI as the Switch suite.
// The GL backend exercises shader code without simulating a physical Switch.
#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>
#include <GL/glcorearb.h>
#include <png.h>
#include <fstream>
#include <functional>
#include "suite_checks.h"
#include "framebuffer_checks.h"
#ifdef RA3_RENDERER_TEST
#include "renderer_checks.h"
namespace renderer {
struct DesktopBackend {
  std::function<bool(const RegisterFile&,const IndexedUpload&,uint32_t)> draw;
  std::function<bool(const RegisterFile&,Memory&,uint32_t,uint32_t,uint32_t,std::span<uint32_t>,int&)> swap;
  std::optional<fb::Target> current,depth;
  std::function<bool(float)> clearDepth;
  std::vector<uint32_t> rgba;
  bool open(const std::vector<ra3::gpu::ProgramPair>& names) {
    return names.size()==expectedPrograms;
  }
  bool fast() const {return true;}
  bool bootFast() const {return true;}
  bool uiFast() const {return true;}
  bool depthFast() const {return true;}
  bool healthy() const {return true;}
  void status() {}
  bool copy(const RegisterFile& r,Memory& m) {
    return current && fb::resolve(r,*current,m,[&]{return std::span(rgba);},depth,clearDepth);
  }
};
}
#endif

namespace {
using namespace suite;
void require(bool value,const std::string& why) {
  if (!value) { std::fprintf(stderr,"FAIL %s\n",why.c_str()); std::exit(1); }
}
#ifdef RA3_EFFECT_TEST
// The plugin catalog starts with the boot pair. The same guest address must
// work across changes to both the vertex layout and the pixel program.
void checkRuntime(const std::string& dir) {
  using namespace ra3::gpu;
  using Mode=renderer::BootFixture::Mode;
  IndexedShaders bank;
  std::vector<ProgramPair> names;
  require(readCatalog(dir+"indexed.bin",bank,names) && names.size()==6 && names.front().generic &&
          programsAvailable(dir,names),"standalone plugin catalog");
  const auto code=bank.sources(1);
  renderer::BootFixture fixture;
  require(code.vertex.size()==fixture.vs.size() && code.pixel.size()==fixture.ps.size(),"boot code lengths");
  std::copy(code.vertex.begin(),code.vertex.end(),fixture.vs.begin());
  std::copy(code.pixel.begin(),code.pixel.end(),fixture.ps.begin());
  XboxFixture source;
  std::array<rex::graphics::Shader*,4> bound{};
  for (unsigned pass=0;pass<2;++pass) {
    unsigned i=0;
    for (Mode mode:{Mode::Interleaved,Mode::Split,Mode::Packed,Mode::Half}) {
      auto words=fixture.packets(source,mode);
      auto* vs=bank.load(xe::ShaderType::kVertex,0x1000,words.data()+3,fixture.vs.size());
      auto* ps=bank.load(xe::ShaderType::kPixel,0x1000,words.data()+6+fixture.vs.size(),fixture.ps.size());
      const auto pair=bank.match(vs,ps);
      require(pair && pair->id==1 && pair->declaration,"standalone shader binding");
      if (pass) require(vs==bound[i],"unstable vertex cache");
      else {
        require(std::find(bound.begin(),bound.end(),vs)==bound.end(),"incorrect declaration reused");
        bound[i]=vs;
      }
      ++i;
    }
    bank.invalidateAddresses();
  }
  rex::graphics::Shader* shared[2]{};
  for (unsigned id:{2,3,4,5,6,3,2,4,6,5}) {
    const auto program=bank.sources(id);
    const auto vertex=renderer::ui::positionUVTint(program.vertex);
    require(!vertex.empty(),"standalone vertex declaration");
    const auto words=fixture::replay::streamFor(source,vertex,program.pixel);
    auto* vs=bank.load(xe::ShaderType::kVertex,0x1000,words.data()+3,program.vertex.size());
    auto* ps=bank.load(xe::ShaderType::kPixel,0x1000,words.data()+6+program.vertex.size(),program.pixel.size());
    const auto pair=bank.match(vs,ps);
    auto& cached=shared[id>=5];
    require(pair && pair->id==id && pair->declaration && (!cached || cached==vs),"generic vertex reuse");
    require(bank.match(bound[0],ps).has_value()==(id==2 || id==6),"unregistered boot pixel pairing");
    cached=vs;
    if (id==4) bank.invalidateAddresses();
  }
  require(shared[0]!=shared[1],"track and UI vertex programs aliased");
  std::puts("PASS standalone boot, 2D and track layouts, pixel switches and cache invalidation.");
}
#endif
struct Desktop {
  bool ready(bool) const { return true; }
  std::function<std::string(const IndexedUpload&,bool,Frame)> draw;
};
void saveImage(const char* path,const uint32_t* data,unsigned width,unsigned height) {
  png_image png{};
  png.version=PNG_IMAGE_VERSION;
  png.width=width; png.height=height; png.format=PNG_FORMAT_RGBA;
  require(png_image_write_to_file(&png,path,0,data,0,nullptr),path);
  png_image_free(&png);
}
void screenshot(Report& r,const char* path) {
  panel=&r;
  ra3::overlay::Show();
  const auto* data=ra3_menu_picture(1280,720,nullptr);
  require(data && data[360*1280+640] && !data[360*1280],"missing report center or margin");
  saveImage(path,data,1280,720);
  panel=nullptr;
}
}

int main(int argc,char** argv) {
#ifdef RA3_EFFECT_TEST
  require(argc==4 || argc==5,"expected font, shader directory, log directory and optional runtime");
  if (argc==5) checkRuntime(std::string(argv[4])+"/");
#else
  require(argc==4,"usage: suite_host font shader_directory log_directory");
#endif
  host_checks::catalog(argv[3]);
  host_checks::screenSizes();
  const auto systemBlock=host_checks::raster();
  ra3::overlay::Settings settings;
#ifdef RA3_RENDERER_TEST
  settings.shortShaders=true;
#endif
  require(ra3::overlay::Init(settings, {}, nullptr,argv[1]),"shared menu initialization");
  Report report;
  report.start(argv[3]);
#ifndef RA3_RENDERER_TEST
  menuChecks(report);
  bindingChecks(report);
#endif
  SDL_SetMainReady();
  require(SDL_Init(SDL_INIT_VIDEO)==0,"SDL video");
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,6);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
  auto* win=SDL_CreateWindow("Suite",0,0,16,16,SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  require(win,"window");
  auto ctx=SDL_GL_CreateContext(win);
  require(ctx,"OpenGL context");
#define GL(symbol,Type) auto symbol=reinterpret_cast<PFNGL##Type##PROC>(SDL_GL_GetProcAddress(#symbol)); require(symbol,#symbol)
  GL(glCreateShader,CREATESHADER); GL(glShaderSource,SHADERSOURCE); GL(glCompileShader,COMPILESHADER);
  GL(glCreateProgram,CREATEPROGRAM); GL(glAttachShader,ATTACHSHADER); GL(glLinkProgram,LINKPROGRAM);
  GL(glGetProgramiv,GETPROGRAMIV); GL(glUseProgram,USEPROGRAM); GL(glGenVertexArrays,GENVERTEXARRAYS);
  GL(glBindVertexArray,BINDVERTEXARRAY); GL(glGenBuffers,GENBUFFERS); GL(glBindBuffer,BINDBUFFER);
  GL(glBindBufferBase,BINDBUFFERBASE); GL(glBufferData,BUFFERDATA); GL(glVertexAttribPointer,VERTEXATTRIBPOINTER);
  GL(glEnableVertexAttribArray,ENABLEVERTEXATTRIBARRAY); GL(glGenTextures,GENTEXTURES);
  GL(glDisableVertexAttribArray,DISABLEVERTEXATTRIBARRAY);
  GL(glBindTexture,BINDTEXTURE); GL(glTexImage2D,TEXIMAGE2D); GL(glTexParameteri,TEXPARAMETERI);
  GL(glGenFramebuffers,GENFRAMEBUFFERS); GL(glBindFramebuffer,BINDFRAMEBUFFER);
  GL(glFramebufferTexture2D,FRAMEBUFFERTEXTURE2D); GL(glViewport,VIEWPORT); GL(glDisable,DISABLE);
  GL(glEnable,ENABLE); GL(glBlendFunc,BLENDFUNC); GL(glGetError,GETERROR); GL(glDrawArrays,DRAWARRAYS);
  GL(glDrawElements,DRAWELEMENTS); GL(glReadPixels,READPIXELS); GL(glClearColor,CLEARCOLOR);
  GL(glClear,CLEAR); GL(glCopyImageSubData,COPYIMAGESUBDATA);
  GL(glScissor,SCISSOR); GL(glBlendFuncSeparate,BLENDFUNCSEPARATE);
#ifdef RA3_RENDERER_TEST
  GL(glClipControl,CLIPCONTROL); GL(glClearDepth,CLEARDEPTH); GL(glDepthFunc,DEPTHFUNC);
  GL(glFrontFace,FRONTFACE); GL(glCullFace,CULLFACE);
  GL(glDepthMask,DEPTHMASK); GL(glGenRenderbuffers,GENRENDERBUFFERS);
  GL(glBindRenderbuffer,BINDRENDERBUFFER); GL(glRenderbufferStorage,RENDERBUFFERSTORAGE);
  GL(glFramebufferRenderbuffer,FRAMEBUFFERRENDERBUFFER); GL(glCheckFramebufferStatus,CHECKFRAMEBUFFERSTATUS);
#endif
#undef GL
  const std::string path=std::string(argv[2])+"/";
  auto program=[&](std::string vertex,std::string fragment,bool fxaa=false) {
    const auto id=glCreateProgram();
    for (bool vs:{true,false}) {
      auto file=vs ? vertex : fragment;
      std::ifstream in(file);
      std::string src{std::istreambuf_iterator<char>(in),{}};
      require(!src.empty(),file);
      // Deko3D has separate uniform slots per stage. GL links the two banks
      // unless we give the vertex block and its member distinct names.
      if (vs && file.ends_with(".gvert.glsl")) {
        const std::string block="layout(std140, binding = 0) uniform Consts";
        const auto pos=src.find(block);
        require(pos!=std::string::npos,"vertex constant declaration");
        src.replace(pos,block.size(),"layout(std140, binding = 3) uniform VertexConsts");
        src.insert(src.find('\n')+1,"#define c vertexConstants\n");
      }
      if (fxaa && !vs) src.insert(src.find('\n')+1,"#define FXAA\n");
      const char* lines=src.c_str();
      auto shader=glCreateShader(vs ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
      glShaderSource(shader,1,&lines,nullptr);
      glCompileShader(shader);
      glAttachShader(id,shader);
    }
    glLinkProgram(id);
    GLint ok=0;
    glGetProgramiv(id,GL_LINK_STATUS,&ok);
    require(ok,"link "+fragment);
    return id;
  };
  const std::string gpu="ra3_nvk/src/gpu/shaders/",fullscreen=gpu+"present.vert";
  const GLuint normal=program(path+"quad.vert.glsl",path+"quad.frag.glsl"),
    fast=program(path+"quad.vert.glsl",path+"shader_0000000000000030.fast.frag.glsl"),
    linear=program(fullscreen,gpu+"present.frag"),fxaa=program(fullscreen,gpu+"present.frag",true),
    copy=program(fullscreen,gpu+"resolve.frag"),overlay=program(fullscreen,gpu+"menu.frag");
#ifdef RA3_EFFECT_TEST
  std::array<std::array<GLuint,2>,6> disc{};
  const char* fragments[]={"boot","boot","gray","opaque","gamma","boot"};
  for (unsigned i=0;i<disc.size();++i) for (unsigned j=0;j<2;++j)
    disc[i][j]=program(path+(i>=4 ? "track" : i ? "ui" : "boot")+".gvert.glsl",
                       path+fragments[i]+(j ? ".fast.frag.glsl" : ".frag.glsl"));
#endif
  GLuint vao[2],buffers[6],tex[5],fbo;
  glGenVertexArrays(2,vao); glBindVertexArray(vao[0]);
  glGenBuffers(6,buffers); glGenTextures(5,tex);
  glGenFramebuffers(1,&fbo); glBindFramebuffer(GL_FRAMEBUFFER,fbo);
  glDisable(GL_DITHER);
  auto texture=[&](int i,unsigned w,unsigned h,const void* ptr,GLint filter=GL_NEAREST) {
    glBindTexture(GL_TEXTURE_2D,tex[i]);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,filter);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,filter);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,ptr);
  };
  auto target=[&](unsigned i,unsigned w,unsigned h) {
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex[i],0);
    glViewport(0,0,w,h);
  };
  auto read=[&](unsigned w,unsigned h) {
    std::vector<uint32_t> pixels(w*h);
    glReadPixels(0,0,w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    require(glGetError()==GL_NO_ERROR,"draw or readback");
    for (unsigned y=0;y<h/2;++y)
      std::swap_ranges(pixels.begin()+y*w,pixels.begin()+(y+1)*w,pixels.begin()+(h-1-y)*w);
    return pixels;
  };
  auto indexed=[&](const IndexedUpload& u,bool optimized,const std::array<float,64>& uniforms,uint32_t id=1) {
    GLuint active=optimized ? fast : normal;
    require((id==1)==!u.fetch && id>0,"indexed shader binding");
#ifdef RA3_EFFECT_TEST
    if (u.fetch) active=disc.at(id-2)[optimized];
#endif
    glUseProgram(active);
    auto upload=[&](int i,GLenum type,const void* p,size_t n) {
      glBindBuffer(type,buffers[i]); glBufferData(type,n,p,GL_STREAM_DRAW);
    };
    upload(0,GL_ARRAY_BUFFER,u.vertices.data(),u.vertices.size()*4);
    upload(1,GL_ELEMENT_ARRAY_BUFFER,u.indices.data(),u.indices.size()*2);
    upload(2,GL_UNIFORM_BUFFER,u.pixelConstants.data(),sizeof(u.pixelConstants));
    upload(3,GL_UNIFORM_BUFFER,uniforms.data(),sizeof(uniforms));
    upload(5,GL_UNIFORM_BUFFER,u.vertexConstants.data(),sizeof(u.vertexConstants));
    glBindBufferBase(GL_UNIFORM_BUFFER,3,buffers[5]);
    if (u.fetch) upload(4,GL_UNIFORM_BUFFER,u.fetch->data(),sizeof(*u.fetch));
    else glDisableVertexAttribArray(2);
    const int attributes=u.fetch ? 3 : 2;
    for (int i=0;i<attributes;++i) {
      glBindBufferBase(GL_UNIFORM_BUFFER,i,buffers[2+i]);
      glVertexAttribPointer(i,4,GL_FLOAT,GL_FALSE,attributes*16,reinterpret_cast<void*>(uintptr_t(i*16)));
      glEnableVertexAttribArray(i);
    }
    texture(1,u.width,u.height,u.rgba.data());
    glDrawElements(GL_TRIANGLES,u.indices.size(),GL_UNSIGNED_SHORT,nullptr);
  };
#ifdef RA3_RENDERER_TEST
  renderer::DesktopBackend host;
  glClipControl(GL_LOWER_LEFT,GL_ZERO_TO_ONE);
  GLuint zbuffer;
  glGenRenderbuffers(1,&zbuffer);
  auto bindDepth=[&](GLuint id) {
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_RENDERBUFFER,id);
    require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"depth framebuffer");
  };
  host.clearDepth=[&](float value) {
    if (!host.depth) return false;
    target(0,host.depth->width,host.depth->height);
    bindDepth(zbuffer);
    glDepthMask(GL_TRUE);
    glClearDepth(value);
    glClear(GL_DEPTH_BUFFER_BIT);
    bindDepth(0);
    return glGetError()==GL_NO_ERROR;
  };
  host.draw=[&](const sdk::RegisterFile& regs,const IndexedUpload& src,uint32_t id) {
    auto state=ra3::gpu::frame::drawState(regs);
    if (!state) return false;
    glBindVertexArray(vao[0]);
    auto [base,w,h]=state->target;
    if (state->target!=host.current) {
      texture(0,w,h,nullptr);
      target(0,w,h);
      glClearColor(0,0,0,0);
      glClear(GL_COLOR_BUFFER_BIT);
      host.current=state->target;
      host.depth.reset();
    } else target(0,w,h);
    const auto& clip=state->raster;
    using Cull=ra3::gpu::RasterOptions::Cull;
    if (clip.cull!=Cull::None) {
      glEnable(GL_CULL_FACE);
      glFrontFace(clip.clockwise ? GL_CW : GL_CCW);
      glCullFace(clip.cull==Cull::Back ? GL_BACK : GL_FRONT);
    }
    if (state->depth) {
      if (host.depth!=state->depth) {
        glBindRenderbuffer(GL_RENDERBUFFER,zbuffer);
        glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,w,h);
        host.depth=state->depth;
        if (!host.clearDepth(1.f)) return false;
      }
      bindDepth(zbuffer);
      glEnable(GL_DEPTH_TEST);
      glDepthMask(clip.depthWrite);
      constexpr GLenum compare[]={GL_NEVER,GL_LESS,GL_EQUAL,GL_LEQUAL,GL_GREATER,GL_NOTEQUAL,GL_GEQUAL,GL_ALWAYS};
      glDepthFunc(compare[clip.depthFunc]);
    }
    glEnable(GL_SCISSOR_TEST);
    glScissor(clip.x,h-clip.y-clip.height,clip.width,clip.height);
    using Blend=ra3::gpu::RasterOptions::Blend;
    if (clip.blend!=Blend::Replace) {
      glEnable(GL_BLEND);
      if (clip.blend==Blend::Additive) glBlendFuncSeparate(GL_ONE,GL_ONE,GL_ZERO,GL_ONE);
      else glBlendFuncSeparate(clip.blend==Blend::Straight ? GL_SRC_ALPHA : GL_ONE,
                               GL_ONE_MINUS_SRC_ALPHA,GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    }
    indexed(src,ra3_setting_short_shaders() && !state->system[8],state->system,id);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    if (state->depth) {
      glDisable(GL_DEPTH_TEST);
      glDepthMask(GL_TRUE);
      bindDepth(0);
    }
    host.rgba=read(w,h);
    return true;
  };
  unsigned next=0;
  host.swap=[&](const sdk::RegisterFile& regs,renderer::Memory& mem,uint32_t address,uint32_t w,
                uint32_t h,std::span<uint32_t> capture,int& slot) {
    auto image=ra3::gpu::frame::front(regs,address,w,h,[&](uint32_t a,size_t n) {
      return ra3::gpu::mapPhysicalRead(mem,a,n);
    });
    if (!image) return false;
    glBindVertexArray(vao[1]);
    slot=next++%2;
    unsigned dst=slot ? 4 : 2;
    texture(dst,1280,720,nullptr);
    target(dst,1280,720);
    texture(1,w,h,image->data(),GL_LINEAR);
    glUseProgram(linear);
    glDrawArrays(GL_TRIANGLES,0,3);
    if (auto* menu=ra3_menu_picture(1280,720,nullptr)) {
      texture(3,1280,720,menu,GL_LINEAR);
      glUseProgram(overlay);
      glEnable(GL_BLEND);
      glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
      glDrawArrays(GL_TRIANGLES,0,3);
      glDisable(GL_BLEND);
    }
    const auto pixels=read(1280,720);
    std::copy(pixels.begin(),pixels.end(),capture.begin());
    return true;
  };
  renderer::Sweep sweep(host,report);
  const auto error=sweep.tests(std::string(argv[3])+"/translated/romfs/shaders/");
  report.finish();
  std::puts(report.totals().c_str());
  for (const auto& issue:report.issues) std::fprintf(stderr,"%s\n",issue.c_str());
#ifdef RA3_EFFECT_TEST
  if (sweep.scene.size()==W*H) saveImage("out/depth-scene.png",sweep.scene.data(),W,H);
#endif
  require(error.empty() && report.good() && report.passed==renderer::expectedChecks &&
          report.pattern && report.saved,"renderer schedule "+error);
#ifdef RA3_EFFECT_TEST
  require(report.layers && sweep.panels.size()==W*H,"missing layered picture");
  require(report.scene && sweep.scene.size()==W*H,"missing depth picture");
  for (auto& pixel:sweep.panels) pixel|=0xff000000u; // Match the display shader.
  saveImage("out/depth-panels.png",sweep.panels.data(),W,H);
  screenshot(report,"out/depth-desktop.png");
#else
  screenshot(report,"out/renderer-desktop.png");
#endif
  ra3::overlay::Shutdown();
  SDL_GL_DeleteContext(ctx); SDL_DestroyWindow(win); SDL_Quit();
  return 0;
#endif
  texture(0,W,H,nullptr); target(0,W,H);
  report.run(Transfer,"clear and copy",true,[&] {
    glClearColor(1,0,1,1); glClear(GL_COLOR_BUFFER_BIT);
    return checkReadback(read(W,H).data(),true);
  });
  Desktop desktop;
  std::vector<uint32_t> last;
  desktop.draw=[&](const IndexedUpload& u,bool optimized,Frame frame) {
    indexed(u,optimized,systemBlock);
    last=read(W,H);
    return compare(last.data(),frame);
  };
  drawChecks(report,desktop);
  last=host_checks::roundtrip(last);
  glBindVertexArray(vao[1]);
  // Upload the readback top-down to match deko3D's sampling convention.
  texture(1,W,H,last.data(),GL_LINEAR);
  auto pass=[&](GLuint shader,unsigned w,unsigned h) {
    texture(2,w,h,nullptr); target(2,w,h);
    glBindTexture(GL_TEXTURE_2D,tex[1]); glUseProgram(shader);
    glDrawArrays(GL_TRIANGLES,0,3);
    return read(w,h);
  };
  report.run(Copies,"image copy",true,[&] {
    texture(2,W,H,nullptr); target(2,W,H);
    glCopyImageSubData(tex[0],GL_TEXTURE_2D,0,0,0,0,tex[2],GL_TEXTURE_2D,0,0,0,0,W,H,1);
    return checkReadback(read(W,H).data(),false);
  });
  report.run(Copies,"shader copy",true,[&]{return checkReadback(pass(copy,W,H).data(),false);});
  for (unsigned h:{540,720,1080}) report.run(Scaling,std::to_string(h)+"p",true,[&] {
    unsigned w=h*16/9;
    auto pixels=pass(copy,w,h);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
      if (!scaledPixel(x,y,w,h,pixels[y*w+x])) return std::string("sampling error");
    return std::string{};
  });
  for (bool filtered:{false,true}) report.run(Filtering,filtered?"FXAA":"linear",true,[&] {
    auto pixels=pass(filtered?fxaa:linear,W,H);
    unsigned changed=0;
    for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
      if (closePixel(pixels[y*W+x],expectedPixel(x,y))) continue;
      if (x%4!=0 && x%4!=3 && y%4!=0 && y%4!=3) return std::string("flat interior changed");
      ++changed;
    }
    return verify(filtered ? changed>0 : !changed,"edge filter result");
  });
  report.run(Composite,"premultiplied menu",true,[&] {
    auto base=pass(linear,1280,720);
    const auto* menu=ra3_menu_picture(1280,720,nullptr);
    require(menu,"menu image");
    texture(3,1280,720,menu,GL_LINEAR);
    glUseProgram(overlay); glEnable(GL_BLEND); glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES,0,3); glDisable(GL_BLEND);
    auto actual=read(1280,720);
    for (size_t i=0;i<base.size();++i) for (int s=0;s<24;s+=8) {
      int expected=((menu[i]>>s)&255)+(((base[i]>>s)&255)*(255-(menu[i]>>24))+127)/255;
      if (std::abs(expected-int((actual[i]>>s)&255))>2) return std::string("blend mismatch");
    }
    return std::string{};
  });
  report.run(Display,"desktop offscreen readback",true,[&]{return checkReadback(last.data(),false);});
  report.finish();
  for (auto& issue:report.issues) std::fprintf(stderr,"%s\n",issue.c_str());
  std::puts(report.totals().c_str());
  require(report.saved && report.good(),"desktop graphics sweep or report");
  screenshot(report,"out/suite-desktop.png");
  Report forced;
  forced.start(argv[3]);
  for (int i=0;i<Count;++i)
    forced.run(Group(i),"simulated "+std::to_string(i),i!=Copies,[i]{return verify(i!=Replay,"forced error");});
  forced.finish();
  require(forced.saved && !forced.good() && forced.failed==1 && forced.skipped==1 && forced.passed==10 &&
          forced.filename!=report.filename,"failure isolation and log retention");
  require(previousStep(argv[3]).find("FAIL simulated")!=std::string::npos,"failure recovery");
  {
    Report interrupted;
    interrupted.start(argv[3]);
    interrupted.log("BEGIN mock interrupted draw");
    require(previousStep(argv[3]).find("BEGIN mock interrupted draw")!=std::string::npos,
            "checkpoint recovery");
  }
  screenshot(forced,"out/suite-error-example.png");
  Report missing;
  missing.start(std::string(argv[3])+"/not-present");
  missing.finish();
  require(!missing.saved && !missing.good() && missing.skipped==Count,"missing SD fallback");
  std::puts("PASS: log retention, fault isolation, absent storage and summary rendering.");
  ra3::overlay::Shutdown();
  SDL_GL_DeleteContext(ctx); SDL_DestroyWindow(win); SDL_Quit();
}
