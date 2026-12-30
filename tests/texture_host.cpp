// Exercise actual translated GLSL on the PC GPU. No controller, console or game files required.
#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>
#include <GL/glcorearb.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>
#include "texture_fixture.h"
#ifdef RA3_GRID_TEST
#include "terrain_mesh.h"
#endif
#ifdef RA3_BOOT_TEST
#include "generic_vertex.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#endif
#ifdef RA3_PIPELINE_TEST
#include "pipeline_replay.h"
#include "pipeline_frames.h"
#elif defined(RA3_XENOS_TEST)
#include "xenos_fixture.h"
#endif

static void require(bool ok, const char* why) {
  if (!ok) { std::fprintf(stderr, "%s (%s)\n", why, SDL_GetError()); std::exit(1); }
}

int main(int argc, char** argv) {
#ifdef RA3_BOOT_TEST
  require(argc == 5 || (argc == 6 && std::string(argv[5]) == "--boot-tga"),
          "Expected two GLSL paths, vertex words, generic map and optional --boot-tga");
#elif defined(RA3_GRID_TEST)
  require(argc==3 || (argc==4 && (std::string(argv[3])=="--link" || std::string(argv[3])=="--detail" ||
                                  std::string(argv[3])=="--ocean124" || std::string(argv[3])=="--ocean33" ||
                                  std::string(argv[3])=="--tracks" || std::string(argv[3])=="--outline" ||
                                  std::string(argv[3])=="--beam" ||
                                  std::string(argv[3])=="--inset" || std::string(argv[3])=="--tint" ||
                                  std::string(argv[3])=="--native" || std::string(argv[3])=="--effect" ||
                                  std::string(argv[3])=="--caster" || std::string(argv[3])=="--solid" ||
                                  std::string(argv[3])=="--infantry" || std::string(argv[3])=="--team")),
          "Unexpected grid test mode");
#else
  require(argc == 3, "Expected two GLSL paths");
#endif
  SDL_SetMainReady();
  require(SDL_Init(SDL_INIT_VIDEO)==0, "SDL video");
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,6);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
  auto* win = SDL_CreateWindow("Texture readback",0,0,16,16,SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  require(win,"OpenGL window");
  auto ctx = SDL_GL_CreateContext(win);
  require(ctx,"OpenGL 4.6");
#define LOAD(type, name) auto name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#name)); require(name, #name)
  LOAD(PFNGLGETSTRINGPROC, glGetString);
#ifdef RA3_GRID_TEST
  LOAD(PFNGLCLIPCONTROLPROC, glClipControl);
#endif
  LOAD(PFNGLCREATESHADERPROC, glCreateShader);
  LOAD(PFNGLSHADERSOURCEPROC, glShaderSource);
  LOAD(PFNGLCOMPILESHADERPROC, glCompileShader);
  LOAD(PFNGLGETSHADERIVPROC, glGetShaderiv);
  LOAD(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog);
  LOAD(PFNGLCREATEPROGRAMPROC, glCreateProgram);
  LOAD(PFNGLATTACHSHADERPROC, glAttachShader);
  LOAD(PFNGLLINKPROGRAMPROC, glLinkProgram);
  LOAD(PFNGLGETPROGRAMIVPROC, glGetProgramiv);
  LOAD(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog);
  LOAD(PFNGLUSEPROGRAMPROC, glUseProgram);
  LOAD(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays);
  LOAD(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray);
  LOAD(PFNGLGENBUFFERSPROC, glGenBuffers);
  LOAD(PFNGLBINDBUFFERPROC, glBindBuffer);
  LOAD(PFNGLBUFFERDATAPROC, glBufferData);
  LOAD(PFNGLBINDBUFFERBASEPROC, glBindBufferBase);
  LOAD(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray);
  LOAD(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer);
  LOAD(PFNGLGENTEXTURESPROC, glGenTextures);
  LOAD(PFNGLBINDTEXTUREPROC, glBindTexture);
  LOAD(PFNGLTEXIMAGE2DPROC, glTexImage2D);
  LOAD(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D);
  LOAD(PFNGLTEXPARAMETERIPROC, glTexParameteri);
  LOAD(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers);
  LOAD(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer);
  LOAD(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D);
  LOAD(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus);
  LOAD(PFNGLVIEWPORTPROC, glViewport);
  LOAD(PFNGLDISABLEPROC, glDisable);
  LOAD(PFNGLDRAWELEMENTSPROC, glDrawElements);
  LOAD(PFNGLREADPIXELSPROC, glReadPixels);
  LOAD(PFNGLGETERRORPROC, glGetError);
#ifdef RA3_GRID_TEST
  LOAD(PFNGLGETBUFFERSUBDATAPROC, glGetBufferSubData);
  LOAD(PFNGLACTIVETEXTUREPROC, glActiveTexture);
  LOAD(PFNGLMEMORYBARRIERPROC, glMemoryBarrier);
  LOAD(PFNGLENABLEPROC, glEnable);
  LOAD(PFNGLDRAWARRAYSPROC, glDrawArrays);
  LOAD(PFNGLBLENDFUNCPROC, glBlendFunc);
  LOAD(PFNGLCLEARCOLORPROC, glClearColor);
  LOAD(PFNGLCLEARPROC, glClear);
  LOAD(PFNGLCOLORMASKPROC, glColorMask);
  LOAD(PFNGLSTENCILFUNCPROC, glStencilFunc);
  LOAD(PFNGLSTENCILOPPROC, glStencilOp);
#endif
#undef LOAD
  std::printf("OpenGL: %s / %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
  auto program = glCreateProgram();
  char log[4096]{};
  GLint good;
  for (int i=1; i<=2; ++i) {
    std::ifstream in(argv[i]);
    const std::string src{std::istreambuf_iterator<char>(in), {}};
    require(!src.empty(),"Empty shader");
    const char* ptr = src.c_str();
    auto shader = glCreateShader(i==1 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
    glShaderSource(shader,1,&ptr,nullptr);
    glCompileShader(shader);
    glGetShaderiv(shader,GL_COMPILE_STATUS,&good);
    if (!good) { glGetShaderInfoLog(shader,sizeof(log),nullptr,log); require(false,log); }
    glAttachShader(program,shader);
  }
  glLinkProgram(program);
  glGetProgramiv(program,GL_LINK_STATUS,&good);
  if (!good) { glGetProgramInfoLog(program,sizeof(log),nullptr,log); require(false,log); }
  glUseProgram(program);
  using namespace fixture;
  GLuint vao, buffers[5], textures[2], fbo;
  glGenVertexArrays(1,&vao);
  glBindVertexArray(vao);
  glGenBuffers(5,buffers);
  auto bind = [&](int i, GLenum target, const void* data, size_t bytes) {
    glBindBuffer(target,buffers[i]);
    glBufferData(target,bytes,data,GL_STATIC_DRAW);
  };
#ifdef RA3_GRID_TEST
  if (argc==3) {
    // Constants select the top-left shared corner for each of the four IDs
    // per cell. Read the actual shader variables before rasterization.
    float bank[1024]{};
    bank[127*4]=.25f; bank[86*4]=.0625f; bank[86*4+3]=17.f; bank[108*4+3]=16.f;
    unsigned grid[2176]{},zero[128]{};
    for (unsigned i=0;i<256;++i) grid[5*i]=i|((0u-i)<<16);
    for (unsigned i=0;i<289;++i) {
      grid[1280+3*i]=i;
      grid[1280+3*i+2]=(i%251)<<16;
    }
    bind(0,GL_UNIFORM_BUFFER,bank,sizeof(bank));
    bind(1,GL_UNIFORM_BUFFER,zero,sizeof(zero));
    bind(2,GL_UNIFORM_BUFFER,zero,sizeof(zero));
    bind(3,GL_UNIFORM_BUFFER,grid,sizeof(grid));
    for (int i=0;i<4;++i) glBindBufferBase(GL_UNIFORM_BUFFER,i,buffers[i]);
    float got[1024][4]{};
    bind(4,GL_SHADER_STORAGE_BUFFER,got,sizeof(got));
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,buffers[4]);
    glEnable(GL_RASTERIZER_DISCARD);
    glDrawArrays(GL_POINTS,0,1024);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,0,sizeof(got),got);
    require(glGetError()==GL_NO_ERROR,"Grid readback");
    for (int i=0;i<1024;++i) {
      const int cell=i/4,corner=cell/16*17+cell%16;
      require(got[i][0]==cell && got[i][1]==-cell && got[i][2]==corner &&
              got[i][3]==corner%251,"Wrong terrain table lookup");
    }
    std::puts("PASS: 1024 terrain IDs, signed cell pairs, shared corner lookup and unsigned normals.");
  } else if (std::string(argv[3])=="--inset" || std::string(argv[3])=="--tint") {
    const bool movie=std::string(argv[3])=="--inset";
    float bank[1024]{},view[64]={1,1,1};
    int swizzle[128]={0,1,0,1, 0,1,4,4, 0,1,2,3};
    if (movie) {
      bank[127*4]=1; bank[127*4+1]=-1; bank[127*4+2]=2;
      // Select a different plane for each channel so swapped samplers fail.
      bank[253*4+2]=bank[252*4+1]=bank[254*4]=1;
    } else {
      swizzle[2]=2; swizzle[3]=3;
      bank[124*4]=2; bank[124*4+3]=-1;
      bank[125*4+1]=-2; bank[125*4+3]=1; bank[127*4+3]=1;
      bank[255*4]=2;
    }
    bind(0,GL_UNIFORM_BUFFER,bank,sizeof(bank));
    bind(1,GL_UNIFORM_BUFFER,view,sizeof(view));
    bind(2,GL_UNIFORM_BUFFER,swizzle,sizeof(swizzle));
    for (int i=0;i<3;++i) glBindBufferBase(GL_UNIFORM_BUFFER,i,buffers[i]);
    const float strip[4][12]={
      {0,0,0,1, 0,1,0,0, .5f,1,.25f,.75f}, {1,0,0,1, 1,1,0,0, .5f,1,.25f,.75f},
      {0,1,0,1, 0,0,0,0, .5f,1,.25f,.75f}, {1,1,0,1, 1,0,0,0, .5f,1,.25f,.75f}};
    bind(3,GL_ARRAY_BUFFER,strip,sizeof(strip));
    for (int i=0;i<3;++i) {
      glEnableVertexAttribArray(i);
      glVertexAttribPointer(i,4,GL_FLOAT,GL_FALSE,sizeof(strip[0]),reinterpret_cast<void*>(uintptr_t(i*16)));
    }
    GLuint images[4];
    glGenTextures(4,images);
    glBindTexture(GL_TEXTURE_2D,images[3]);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,8,8,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glGenFramebuffers(1,&fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,images[3],0);
    require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"HUD test target");
    const unsigned char samples[][8]={{64,64,64,64,192,192,192,192},{128,128,128,128},{96,96,96,96},{128,64,192,128}};
    for (int i=0;i<(movie ? 3 : 1);++i) {
      glActiveTexture(GL_TEXTURE0+i);
      glBindTexture(GL_TEXTURE_2D,images[i]);
      if (movie) glTexImage2D(GL_TEXTURE_2D,0,GL_R8,4,i ? 1 : 2,0,GL_RED,GL_UNSIGNED_BYTE,samples[i]);
      else glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,samples[3]);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    }
    glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
    glViewport(2,2,4,4);
    glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    unsigned char pixels[8][8][4]{};
    glReadPixels(0,0,8,8,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    require(glGetError()==GL_NO_ERROR,"HUD readback");
    for (int y=0;y<8;++y) for (int x=0;x<8;++x) {
      const bool inside=x>=2 && x<6 && y>=2 && y<6;
      const int expected[]={movie ? (y<4 ? 32 : 96) : 32,movie ? 128 : 16,movie ? 24 : 36,movie ? 191 : 96};
      for (int i=0;i<4;++i)
        require(std::abs(int(pixels[y][x][i])-(inside ? expected[i] : (i==3 ? 255 : 0)))<=1,"HUD pixel mismatch");
    }
    std::puts(movie ? "PASS: video geometry, UV orientation, three samplers, tint and HUD bounds."
                    : "PASS: gamma-corrected UI color, tint, alpha and HUD bounds.");
    if (!movie) {
      // Draw a large moving map behind a smaller left-hand opening. Use
      // the translated UI shaders for the invisible shape and colour draws.
      GLuint clip;
      glGenTextures(1,&clip);
      glBindTexture(GL_TEXTURE_2D,clip);
      glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH24_STENCIL8,8,8,0,GL_DEPTH_STENCIL,GL_UNSIGNED_INT_24_8,nullptr);
      glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_TEXTURE_2D,clip,0);
      glBindTexture(GL_TEXTURE_2D,images[0]);
      require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Briefing target");
      glEnable(GL_STENCIL_TEST);
      glClearColor(0,0,1,1);
      glClear(GL_COLOR_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
      auto layer=[&](int x,int width,int level,GLenum op) {
        const GLboolean visible=op==GL_KEEP;
        glColorMask(visible,visible,visible,visible);
        glStencilFunc(GL_EQUAL,level,255);
        glStencilOp(GL_KEEP,GL_KEEP,op);
        glViewport(x,1,width,6);
        glDrawArrays(GL_TRIANGLE_STRIP,0,4);
      };
      layer(1,3,0,GL_INCR);
      layer(-1,10,1,GL_KEEP);
      layer(1,3,1,GL_DECR);
      layer(6,1,0,GL_KEEP);
      glReadPixels(0,0,8,8,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
      for (int y=0;y<8;++y) for (int x=0;x<8;++x) {
        const bool painted=y>=1 && y<7 && ((x>=1 && x<4) || x==6);
        require(std::abs(int(pixels[y][x][2])-(painted ? 36 : 255))<=1,"Map crossed the objectives panel");
      }
      unsigned char refs[64]{};
      glReadPixels(0,0,8,8,GL_STENCIL_INDEX,GL_UNSIGNED_BYTE,refs);
      for (auto ref:refs) require(!ref,"Stale UI clip level");
      require(!glGetError(),"Briefing readback");
      std::puts("PASS: oversized briefing map, separate objectives and restored UI stencil.");
    }
  } else if (std::string(argv[3])=="--beam") {
    float constants[1024]{},sys[64]{};
    constants[44]=constants[45]=constants[46]=constants[47]=1;
    constants[255*4]=constants[255*4+2]=1;
    sys[11]=1;
    bind(0,GL_UNIFORM_BUFFER,constants,sizeof(constants));
    bind(1,GL_UNIFORM_BUFFER,sys,sizeof(sys));
    for (int i=0;i<2;++i) glBindBufferBase(GL_UNIFORM_BUFFER,i,buffers[i]);
    GLuint layers[3];
    glGenTextures(3,layers);
    for (int i=2;i>=0;--i) {
      glActiveTexture(GL_TEXTURE0+i);
      glBindTexture(GL_TEXTURE_2D,layers[i]);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
      const uint8_t texel[]={255,255,255,255};
      glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,texel);
    }
    glViewport(0,0,16,16);
    glClearColor(0,0,0,1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    uint8_t result[256][4]{};
    glReadPixels(0,0,16,16,GL_RGBA,GL_UNSIGNED_BYTE,result);
    for (int y=0;y<16;++y) for (int x=0;x<16;++x) {
      const auto* p=result[16*y+x];
      const bool beam=x>=2 && x<14 && y>=7 && y<9;
      require(beam ? p[0]+p[1]+p[2]>50 : !p[0] && !p[1] && !p[2],"Beam visibility and endpoints");
    }
    require(!glGetError(),"Beam readback");
    std::printf("PASS: %s visible beam confined to its strip.\n",argv[2]);
  } else if (std::string(argv[3])=="--outline") {
    uint8_t ids[16*16]{};
    for (int y=4;y<12;++y) for (int x=4;x<12;++x) ids[y*16+x]=173;
    ids[8*16]=34;
    uint32_t palette[256]{};
    palette[173]=0xff00ffff;
    bind(0,GL_UNIFORM_BUFFER,palette,sizeof(palette));
    glBindBufferBase(GL_UNIFORM_BUFFER,0,buffers[0]);
    float rows[16]={.5f,0,0,.5f,0,0,0,.5f,0,0,0,1,1,0};
    bind(1,GL_UNIFORM_BUFFER,rows,sizeof(rows));
    glBindBufferBase(GL_UNIFORM_BUFFER,1,buffers[1]);
    glGenTextures(1,textures);
    glBindTexture(GL_TEXTURE_2D,textures[0]);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D,0,GL_R8UI,16,16,0,GL_RED_INTEGER,GL_UNSIGNED_BYTE,ids);
    glViewport(0,0,16,16);
    glClearColor(0,0,0,1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES,0,3);
    uint8_t result[256][4]{};
    glReadPixels(0,0,16,16,GL_RGBA,GL_UNSIGNED_BYTE,result);
    for (int y=0;y<16;++y) for (int x=0;x<16;++x) {
      auto* p=result[16*y+x];
      if (x==3 && y==7) require(p[0]>240 && p[1]>240 && !p[2],"yellow silhouette");
      if (ids[16*y+x] || x<2 || y<2 || x>=14 || y>=14)
        require(!p[0] && !p[1] && !p[2],"unselected pixels, model interior and screen edge");
    }
    require(!glGetError(),"outline readback");
    GLuint maps[2]{};
    glGenTextures(2,maps);
    std::array<uint8_t,256> visibility{};
    for (unsigned j=0;j<256;++j) visibility[j]=j%16<8 ? 0 : 255;
    for (unsigned i=0;i<2;++i) {
      glActiveTexture(GL_TEXTURE1+i);
      glBindTexture(GL_TEXTURE_2D,maps[i]);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
      glTexImage2D(GL_TEXTURE_2D,0,GL_R8,16,16,0,GL_RED,GL_UNSIGNED_BYTE,visibility.data());
    }
    rows[13]=1;
    bind(1,GL_UNIFORM_BUFFER,rows,sizeof(rows));
    glBindBufferBase(GL_UNIFORM_BUFFER,1,buffers[1]);
    glClearColor(1,1,1,1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES,0,3);
    glReadPixels(0,0,16,16,GL_RGBA,GL_UNSIGNED_BYTE,result);
    require(!glGetError() && !result[0][0] && result[15][0]==255 && !result[7*16+3][0] &&
            result[7*16+12][0]==255 && result[7*16+12][2]==0,"Fog and selection compositing");
    // Move the view beyond each edge. A visible outermost texel must not
    // repeat into the margin. Confirm partial visibility stays proportional.
    visibility.fill(255);
    visibility[9*16+9]=128;
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,16,16,GL_RED,GL_UNSIGNED_BYTE,visibility.data());
    rows[0]=rows[5]=1;
    rows[12]=0;
    bind(1,GL_UNIFORM_BUFFER,rows,sizeof(rows));
    glBindBufferBase(GL_UNIFORM_BUFFER,1,buffers[1]);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES,0,3);
    glReadPixels(0,0,16,16,GL_RGBA,GL_UNSIGNED_BYTE,result);
    require(!glGetError(),"Map edge readback");
    for (int y=0;y<16;++y) for (int x=0;x<16;++x) {
      const int expected=x<4 || x>=12 || y<4 || y>=12 ? 0 : x==8 && y==7 ? 128 : 255;
      for (int channel=0;channel<3;++channel)
        require(std::abs(int(result[16*y+x][channel])-expected)<=1,"Map bounds and shroud opacity");
    }
    std::puts("PASS: selection, fog intensity and all four map edges.");
  } else if (std::string(argv[3])=="--ocean124" || std::string(argv[3])=="--ocean33" ||
             std::string(argv[3])=="--tracks") {
    const bool tracks=std::string(argv[3])=="--tracks";
    const bool sky=std::string(argv[2]).find("water_sky")!=std::string::npos;
    const bool coast=sky || std::string(argv[2]).find("water_coast")!=std::string::npos;
    const unsigned base=std::string(argv[3])=="--ocean124" ? 124 : 33;
    float bank[1024]{}, view[64]={1,1,1};
    bank[119*4]=bank[120*4+1]=tracks ? 1.f : .01f;
    bank[121*4+2]=bank[122*4+3]=1;
    bank[base*4]=bank[base*4+5]=100;
    int swizzle[128]={1,0,2,5, 0,1,4,4, 0,1,2,3};
    if (tracks) { swizzle[0]=0; swizzle[1]=1; }
    bind(2,GL_UNIFORM_BUFFER,swizzle,sizeof(swizzle));
    glBindBufferBase(GL_UNIFORM_BUFFER,2,buffers[2]);
    float strip[4][12]={
      {-1,-1,0,1, 0,0,0,0, .5f,1,1,.5f},
      { 1,-1,0,1, 1,0,0,0, .5f,1,1,.5f},
      {-1, 1,0,1, 0,1,0,0, .5f,1,1,.5f},
      { 1, 1,0,1, 1,1,0,0, .5f,1,1,.5f}};
    bind(3,GL_ARRAY_BUFFER,strip,sizeof(strip));
    for (int i=0;i<(tracks ? 3 : 1);++i) {
      glEnableVertexAttribArray(i);
      glVertexAttribPointer(i,4,GL_FLOAT,GL_FALSE,sizeof(strip[0]),reinterpret_cast<void*>(uintptr_t(i*16)));
    }
    glGenTextures(2,textures);
    glGenFramebuffers(1,&fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glBindTexture(GL_TEXTURE_2D,textures[1]);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,12,4,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[1],0);
    require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Coast test target");
    glBindTexture(GL_TEXTURE_2D,textures[0]);
    const uint8_t pixels[]={255,255,255,0, 128,64,32,255, 0,0,0,0};
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,3,1,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glViewport(0,0,12,4);
    glDisable(GL_DITHER);
    glClearColor(1.f,.75f,.5f,1.f);
    if (coast) {
      GLuint extra[5];
      glGenTextures(5,extra);
      // Project everything at .5 with an orthographic view, then put a
      // shallow shelf on the left and a deeper seafloor on the right.
      bank[121*4+2]=.001f;
      view[53]=1; view[58]=200;
      for (int i=0;i<5;++i) {
        glActiveTexture(GL_TEXTURE1+i);
        const GLenum target=i==4 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
        glBindTexture(target,extra[i]);
        glTexParameteri(target,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        std::array<float,12*4> z{};
        for (unsigned j=0;j<z.size();++j) z[j]=j%12<6 ? .502f : .83f;
        const uint8_t white[]={255,255,255,255},sand[]={156,121,83,255};
        if (i==4) {
          for (int f=0;f<6;++f)
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X+f,0,GL_RGBA16F,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,white);
        } else if (i==2) glTexImage2D(target,0,GL_R32F,12,4,0,GL_RED,GL_FLOAT,z.data());
        else if (i==1) {
          std::array<uint8_t,12*4*4> beach{};
          for (unsigned j=0;j<beach.size();++j) beach[j]=sand[j%4];
          glTexImage2D(target,0,GL_RGBA8,12,4,0,GL_RGBA,GL_UNSIGNED_BYTE,beach.data());
        } else glTexImage2D(target,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,white);
      }
      glActiveTexture(GL_TEXTURE0);
      const uint8_t up[]={128,128,255,255};
      glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,up);
    }
    auto render=[&](float phase) {
      view[52]=phase;
      bind(0,GL_UNIFORM_BUFFER,bank,sizeof(bank));
      bind(1,GL_UNIFORM_BUFFER,view,sizeof(view));
      for (int i=0;i<2;++i) glBindBufferBase(GL_UNIFORM_BUFFER,i,buffers[i]);
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLE_STRIP,0,4);
      std::array<uint8_t,12*4*4> image{};
      glReadPixels(0,0,12,4,GL_RGBA,GL_UNSIGNED_BYTE,image.data());
      require(glGetError()==GL_NO_ERROR,"Coast readback");
      return image;
    };
    if (tracks) {
      glEnable(GL_BLEND);
      glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
      const auto marks=render(0);
      require(marks[0]==255 && marks[44]==255 && std::abs(marks[24]-160)<=1,
              "Track padding, texture, vertex tint or alpha");
      glBlendFunc(GL_ZERO,GL_SRC_COLOR);
      require(std::abs(render(0)[24]-64)<=1,"Multiply tracks");
      view[11]=2.2f;
      require(std::abs(render(0)[24]-28)<=1,"Track gamma before vertex tint");
      std::array<uint8_t,32*32*4> tread{};
      for (unsigned i=0;i<32*32;++i) {
        const auto x=i%32;
        tread[i*4]=x<16 ? 115 : 94;
        tread[i*4+1]=x<16 ? 91 : 79;
        tread[i*4+2]=65;
        tread[i*4+3]=x<8 || x>19 ? 170 : 0;
      }
      glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,32,32,0,GL_RGBA,GL_UNSIGNED_BYTE,tread.data());
      glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
      const auto pair=render(0);
      require(pair[24]==255 && pair[4]<200 && std::equal(pair.begin()+4,pair.begin()+7,pair.begin()+40),
              "Tread color mismatch or covered gap");
      for (int x=0;x<6;++x)
        require(pair[x*4]==pair[(11-x)*4],"Tread widths differ");
      require(pair[8]<200 && pair[12]==255 && pair[32]==255,"Left tread width changed");
      std::puts("PASS: translated tread strip, transparent edges, vertex fade and multiply.");
    } else {
      const auto first=render(0);
      require(first!=render(.7f),"Stationary water");
      for (size_t i=0;i<first.size();i+=4)
        require(std::abs(first[i+3]-(coast ? 250 : 212))<=1,"Water coverage and transparency");
      if (coast) {
        require(first[4]>first[40]+45 && first[42]>first[40],"Shore and open sea should differ");
        // Use a sloping beach. A moving breaker must brighten intermediate
        // depths and recede again, without covering the deep end in foam.
        glActiveTexture(GL_TEXTURE3);
        std::array<float,48> ramp{};
        for (unsigned j=0;j<48;++j) ramp[j]=.5f+float(j%12)*.005f;
        glTexImage2D(GL_TEXTURE_2D,0,GL_R32F,12,4,0,GL_RED,GL_FLOAT,ramp.data());
        glActiveTexture(GL_TEXTURE0);
        int peak=0,trough=255,deep=0;
        for (int j=0;j<32;++j) {
          auto waves=render(j*.015f);
          peak=std::max(peak,int(waves[16]));
          trough=std::min(trough,int(waves[16]));
          deep=std::max(deep,int(waves[44]));
        }
        require(peak-trough>42 && peak>deep+42,"Breaking surf should pulse only in shallow water");
        // Identical RGB and depth. Only the model tag should suppress the wash.
        glActiveTexture(GL_TEXTURE2);
        const uint8_t hull[]={156,121,83,1},sand[]={156,121,83,255};
        const auto dry=render(0);
        glTexSubImage2D(GL_TEXTURE_2D,0,1,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,hull);
        const auto wet=render(0);
        require(wet[4]+30<dry[4] && wet[5]+15<dry[5] && wet[8]==dry[8],
                "Water must shade submerged hulls without whitening them or hiding adjacent foam");
        glTexSubImage2D(GL_TEXTURE_2D,0,1,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,sand);
        for (unsigned j=0;j<48;++j) ramp[j]=j%12<6 ? .502f : .83f;
        glActiveTexture(GL_TEXTURE3);
        glTexImage2D(GL_TEXTURE_2D,0,GL_R32F,12,4,0,GL_RED,GL_FLOAT,ramp.data());
        glActiveTexture(GL_TEXTURE0);
        view[53]=0;
        require(first!=render(0),"Ocean foam was ignored");
        if (sky) {
          glActiveTexture(GL_TEXTURE5);
          const uint8_t black[4]{};
          for (int f=0;f<6;++f)
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X+f,0,GL_RGBA16F,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,black);
          view[53]=1;
          require(render(0)[40]<first[40],"Reflected cubemap was ignored");
          GLuint layers[2]{};
          glGenTextures(2,layers);
          const uint8_t red[]={255,0,0,255}, crest[]={0,0,255,255};
          for (unsigned i=0;i<2;++i) {
            glActiveTexture(GL_TEXTURE6+i);
            glBindTexture(GL_TEXTURE_2D,layers[i]);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,i ? crest : red);
            const auto c=4*(90+i*3);
            bank[c+3]=bank[c+7]=.5f;
            bank[c+11]=1;
          }
          const auto calm=render(0);
          view[55]=1;
          require(render(0)[40]>calm[40]+60,"Mirror image missing");
          view[55]=2;
          require(render(0)[41]>calm[41]+50,"Wake foam missing");
          view[55]=3;
          bank[90*4+3]=bank[93*4+3]=1.1f;
          require(render(0)==calm,"Offscreen water layers wrapped around");
          view[55]=0;
          bank[90*4+3]=.5f;
          glActiveTexture(GL_TEXTURE6);
          const uint8_t clear[]={0,0,0,0};
          glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,clear);
          // Use the Switch viewport convention. A red object above the
          // waterline should reflect downwards only when its depth matches.
          glClipControl(GL_UPPER_LEFT,GL_ZERO_TO_ONE);
          std::array<uint8_t,12*4*4> pier{};
          for (unsigned j=0;j<48;++j) pier[4*j]=j<24 ? 255 : 0;
          glActiveTexture(GL_TEXTURE2);
          glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,12,4,0,GL_RGBA,GL_UNSIGNED_BYTE,pier.data());
          bank[120*4+2]=.010f;
          bank[121*4+3]=.5f;
          bank[122*4+2]=-.005f;
          for (bool reversed:{false,true}) {
            bank[121*4+2]=reversed ? 0.f : -.005f;
            auto sample=[&](float z) {
              for (unsigned j=0;j<48;++j) {
                float d=j<24 ? z : .95f;
                ramp[j]=reversed ? 1.f-d : d;
              }
              glActiveTexture(GL_TEXTURE3);
              glTexImage2D(GL_TEXTURE_2D,0,GL_R32F,12,4,0,GL_RED,GL_FLOAT,ramp.data());
              return int(render(0)[4*(2*12+9)]);
            };
            const int open=sample(.95f);
            require(sample(.43f)>open+14,"Missing projected reflection");
            require(sample(.03f)==open,"Foreground leaked into reflection");
            view[55]=1;
            require(sample(.43f)>open+14,"Empty mirror suppressed shoreline reflection");
            require(sample(.03f)==open,"Empty mirror leaked foreground");
            view[55]=0;
          }
          glClipControl(GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE);
          bank[120*4+2]=bank[121*4+3]=bank[122*4+2]=0;
          glActiveTexture(GL_TEXTURE0);
        }
        bank[121*4+2]=1;
      }
      bank[(base+2)*4+3]=2;
      const auto clipped=render(0);
      require(clipped[0]==255 && clipped[24]==255,"Ocean plane ignored map height");
      std::printf("PASS: %s %s animated ocean strip, coverage and height clipping.\n",argv[3],argv[2]);
    }
  } else if (std::string(argv[3])=="--native") {
    namespace t=ra3::gpu::terrain;
    // Coordinates measured on the first Switch patch. Alternate diagonals
    // and sample a continuous test pattern across all 256 material cells.
    std::vector<uint32_t> grid(t::tableWords);
    std::vector<uint16_t> indices;
    for (unsigned i=0;i<t::cells;++i) {
      unsigned flip=i%2;
      grid[5*i]=((i%16*469)<<16) | ((15-i/16+flip)*469);
      grid[5*i+4]=(flip<<16) | 1u;
      for (unsigned v:{0,1,2,0,2,3}) indices.push_back(i*4+v);
    }
    for (unsigned i=0;i<t::corners;++i) {
      grid[t::cellWords+3*i]=((20+10*(i%17))<<16) | (660+10*(i/17));
      grid[t::cellWords+3*i+1]=210u<<16;
    }
    require(t::expand(grid,indices) && grid.size()==12*1024,"Native grid expansion");
    for (unsigned i=0;i<1024;++i) {
      unsigned c=i/4,k=(i+c%2)%4;
      auto f=[&](unsigned a){return std::bit_cast<float>(grid[12*i+a]);};
      require(f(0)==20+10*(c%16+(k>=2)) && f(1)==660+10*(c/16+(k==0 || k==3)) &&
              f(2)==210 && f(3)==1,"World coordinates");
    }
    float bank[1024]{},view[64]={1,1,-1,0,0,0,1};
    bank[119*4]=1.f/80; bank[119*4+3]=-1.25f;
    bank[120*4+1]=1.f/80; bank[120*4+3]=-9.25f;
    bank[121*4+2]=1.f/420; bank[122*4+3]=1;
    bind(0,GL_UNIFORM_BUFFER,bank,sizeof(bank));
    bind(1,GL_UNIFORM_BUFFER,view,sizeof(view));
    for (int i=0;i<2;++i) glBindBufferBase(GL_UNIFORM_BUFFER,i,buffers[i]);
    bind(2,GL_ARRAY_BUFFER,grid.data(),grid.size()*4);
    bind(3,GL_ELEMENT_ARRAY_BUFFER,indices.data(),indices.size()*2);
    for (unsigned i=0;i<3;++i) {
      glEnableVertexAttribArray(i);
      glVertexAttribPointer(i,4,GL_FLOAT,GL_FALSE,sizeof(t::Vertex),reinterpret_cast<void*>(uintptr_t(i*16)));
    }
    glGenTextures(2,textures);
    glGenFramebuffers(1,&fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glBindTexture(GL_TEXTURE_2D,textures[1]);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,512,512,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[1],0);
    require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Native terrain target");
    std::vector<uint32_t> atlas(2048*2048);
    auto pixel=[](unsigned x,unsigned y){return 0xff7f0000u | (x&255) | ((y&255)<<8);};
    for (unsigned y=0;y<512;++y) for (unsigned x=0;x<512;++x) atlas[2048*y+x]=pixel(x,y);
    glBindTexture(GL_TEXTURE_2D,textures[0]);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,2048,2048,0,GL_RGBA,GL_UNSIGNED_BYTE,atlas.data());
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glViewport(0,0,512,512);
    glDisable(GL_DITHER);
    glEnable(GL_CULL_FACE);
    glClearColor(0,0,0,0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawElements(GL_TRIANGLES,GLsizei(indices.size()),GL_UNSIGNED_SHORT,nullptr);
    std::vector<uint32_t> result(512*512);
    glReadPixels(0,0,512,512,GL_RGBA,GL_UNSIGNED_BYTE,result.data());
    require(glGetError()==GL_NO_ERROR,"Native terrain readback");
    for (unsigned y=0;y<512;++y) for (unsigned x=0;x<512;++x)
      require(result[512*y+x]==pixel(x,511-y),"Native ground coverage or texture coordinates");
    std::puts("PASS: native grid projection, 512 triangles, both diagonals and 262144 exact texels.");
    // A synthetic light matrix maps half the patch under a caster and half
    // over a cleared texel. Check the ground color on both sides.
    GLuint light;
    glGenTextures(1,&light);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D,light);
    std::vector<float> depth(1024*1024,1.f);
    for (unsigned i=0;i<depth.size();++i) if (i%1024>=512) depth[i]=.2f;
    glTexImage2D(GL_TEXTURE_2D,0,GL_R32F,1024,1024,0,GL_RED,GL_FLOAT,depth.data());
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    bank[113*4]=bank[114*4+1]=1.f/160;
    bank[113*4+3]=-20.f/160; bank[114*4+3]=-660.f/160;
    bank[115*4+3]=.5f; bank[116*4+3]=1;
    view[11]=1;
    bind(0,GL_UNIFORM_BUFFER,bank,sizeof(bank));
    bind(1,GL_UNIFORM_BUFFER,view,sizeof(view));
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawElements(GL_TRIANGLES,GLsizei(indices.size()),GL_UNSIGNED_SHORT,nullptr);
    glReadPixels(0,0,512,512,GL_RGBA,GL_UNSIGNED_BYTE,result.data());
    require(glGetError()==GL_NO_ERROR,"Shadow receiver readback");
    for (unsigned y=0;y<512;++y) for (unsigned x=0;x<512;++x) {
      const int blue=(result[512*y+x]>>16)&255;
      require(std::abs(blue-(x<256 ? 127 : 72))<=1,"Wrong lit or shadowed ground");
    }
    std::puts("PASS: projected light depth, cleared map and shadowed half of the grid.");
    // Each screen pixel samples two columns at 1024. Adjacent half-covered
    // casters on different maps must produce a single fully dark pixel.
    std::array<float,1024> column{};
    column.fill(.2f);
    glTexSubImage2D(GL_TEXTURE_2D,0,220,0,1,1024,GL_RED,GL_FLOAT,column.data());
    GLuint moving;
    glGenTextures(1,&moving);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D,moving);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    view[11]=3;
    bind(1,GL_UNIFORM_BUFFER,view,sizeof(view));
    for (unsigned frame=0;frame<2;++frame) {
      std::vector<float> dynamicDepth(1024*1024,1.f);
      const unsigned left=32+128*frame;
      for (unsigned i=0;i<dynamicDepth.size();++i) {
        const unsigned x=i%1024;
        if ((x>=2*left && x<2*(left+64)) || x>768 || x==221 || x==225) dynamicDepth[i]=.2f;
      }
      glTexImage2D(GL_TEXTURE_2D,0,GL_R32F,1024,1024,0,GL_RED,GL_FLOAT,dynamicDepth.data());
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawElements(GL_TRIANGLES,GLsizei(indices.size()),GL_UNSIGNED_SHORT,nullptr);
      glReadPixels(0,0,512,512,GL_RGBA,GL_UNSIGNED_BYTE,result.data());
      require(glGetError()==GL_NO_ERROR,"Moving shadow readback");
      auto blue=[&](unsigned x){return int((result[512*256+x]>>16)&255);};
      require(std::abs(blue(110)-72)<=1 && std::abs(blue(112)-100)<=1 && blue(113)==127,
              "Full-resolution adjacent or single-texel caster coverage");
      for (unsigned x:{64u,192u,312u,410u}) {
        const bool dark=x>=256 || (x>=left && x<left+64);
        require(std::abs(int((result[512*256+x]>>16)&255)-(dark ? 72 : 127))<=1,
                "Stale, missing or double-dark moving shadow");
      }
    }
    std::puts("PASS: 1024-square moving shadow, single-texel edges, adjacent casters and no stale position.");
  } else if (std::string(argv[3])=="--infantry" || std::string(argv[3])=="--team") {
    const bool infantry=std::string(argv[3])=="--infantry";
    glGenTextures(2,textures);
    glGenFramebuffers(1,&fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glBindTexture(GL_TEXTURE_2D,textures[1]);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,3,1,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[1],0);
    require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Faction target");
    auto texture=[&](GLuint name,const uint8_t* pixels) {
      glBindTexture(GL_TEXTURE_2D,name);
      glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,3,1,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    };
    uint8_t diffuse[]={96,96,96,0, 96,96,96,128, 96,96,96,255};
    if (!infantry) diffuse[3]=diffuse[7]=255;
    texture(textures[0],diffuse);
    GLuint mask;
    glGenTextures(1,&mask);
    glActiveTexture(GL_TEXTURE1);
    const uint8_t channels[]={255,128,0,255, 0,255,128,255, 0,0,255,0};
    texture(mask,channels);
    glViewport(0,0,3,1);
    glDisable(GL_DITHER);
    glClearColor(0,0,0,0);
    for (unsigned test=0;test<5;++test) {
      const bool enabled=test!=0 && (infantry || test!=4);
      float view[64]{};
      view[8]=1; view[9]=6; view[10]=.376471f; view[11]=test==4 ? 0.f : 1.f;
      view[16]=std::bit_cast<float>(test==0 ? 2u : 3u);
      view[52+test%3]=1.f;
      bind(1,GL_UNIFORM_BUFFER,view,sizeof(view));
      glBindBufferBase(GL_UNIFORM_BUFFER,1,buffers[1]);
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES,0,9);
      uint8_t result[12]{};
      glReadPixels(0,0,3,1,GL_RGBA,GL_UNSIGNED_BYTE,result);
      require(glGetError()==GL_NO_ERROR,"Faction readback");
      for (unsigned x=0;x<3;++x) {
        const bool hole=infantry && !enabled && !x;
        require(result[4*x+3]==(hole ? 0 : infantry && !enabled && x==1 ? 128 : 255),"Faction alpha coverage");
        for (unsigned ch=0;ch<3;++ch) {
          const int expected=hole ? 0 : 96+(enabled ? int(x)*48*(ch==test%3 ? 1 : -1) : 0);
          require(std::abs(result[4*x+ch]-expected)<=1,"Incorrect faction tint or mask");
        }
      }
    }
    if (infantry) {
      for (int alphaTest:{0,1}) {
        float view[64]{};
        view[8]=float(alphaTest); view[9]=6; view[10]=.376471f;
        view[16]=std::bit_cast<float>(1u);
        view[54]=1.f;
        bind(1,GL_UNIFORM_BUFFER,view,sizeof(view));
        glBindBufferBase(GL_UNIFORM_BUFFER,1,buffers[1]);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES,9,9);
        uint8_t result[12]{};
        glReadPixels(0,0,3,1,GL_RGBA,GL_UNSIGNED_BYTE,result);
        require(glGetError()==GL_NO_ERROR && result[0]==0 && result[3]==0,"Hidden attachment");
        require((alphaTest ? result[7]==0 : std::abs(int(result[7])-64)<=1) &&
                std::abs(int(result[11])-128)<=1 && result[10]==192,"Animated team alpha");
      }
      std::puts("PASS: skinned attachment hidden at zero opacity, partial visibility and faction mask.");
    }
    std::printf("PASS: %s three team colors, neutral pixels, partial masks, alpha testing and disabled recolor.\n",argv[3]);
  } else if (std::string(argv[3])=="--effect" || std::string(argv[3])=="--caster" || std::string(argv[3])=="--solid") {
    const bool solid=std::string(argv[3])=="--solid";
    const bool caster=solid || std::string(argv[3])=="--caster";
    float view[64]{};
    view[8]=caster; view[10]=.45f;
    bind(1,GL_UNIFORM_BUFFER,view,sizeof(view));
    glBindBufferBase(GL_UNIFORM_BUFFER,1,buffers[1]);
    glGenTextures(2,textures);
    glGenFramebuffers(1,&fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glBindTexture(GL_TEXTURE_2D,textures[1]);
    glTexImage2D(GL_TEXTURE_2D,0,caster ? GL_R32F : GL_RGBA8,3,1,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[1],0);
    require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Effects target");
    glBindTexture(GL_TEXTURE_2D,textures[0]);
    const bool wake=std::string(argv[2]).find("wake.frag")!=std::string::npos;
    const uint8_t source[]={0,0,0,uint8_t(caster || wake ? 0 : 255), 128,0,0,128, 255,255,255,255};
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,3,1,0,GL_RGBA,GL_UNSIGNED_BYTE,source);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D,textures[0]);
    glActiveTexture(GL_TEXTURE0);
    glViewport(0,0,3,1);
    glDisable(GL_DITHER);
    if (caster) {
      glClearColor(1.f,1.f,1.f,1.f);
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES,0,9);
      float depth[3]{};
      glReadPixels(0,0,3,1,GL_RED,GL_FLOAT,depth);
      require(glGetError()==GL_NO_ERROR && depth[0]==(solid ? .25f : 1.f) && depth[1]==.25f && depth[2]==.25f,
              "Light depth or foliage alpha mask");
      std::puts(solid ? "PASS: solid caster ignores diffuse alpha." : "PASS: caster Z/W and transparent foliage in the floating-point light target.");
    } else if (wake) {
      glClearColor(0,0,0,0);
      glClear(GL_COLOR_BUFFER_BIT);
      glDrawArrays(GL_TRIANGLES,0,9);
      uint8_t result[12]{};
      glReadPixels(0,0,3,1,GL_RGBA,GL_UNSIGNED_BYTE,result);
      require(!glGetError() && !result[0] && result[4]==128 && result[10]==255 && !result[11],
              "Wake displacement and foam channels");
    } else {
      glEnable(GL_BLEND);
      for (bool additive:{true,false}) {
        glBlendFunc(additive ? GL_ONE : GL_SRC_ALPHA,additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
        glClearColor(0.f,.25f,.5f,1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        uint8_t background[4]{};
        glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,background);
        glDrawArrays(GL_TRIANGLES,0,9);
        uint8_t result[12]{};
        glReadPixels(0,0,3,1,GL_RGBA,GL_UNSIGNED_BYTE,result);
        require(glGetError()==GL_NO_ERROR && std::equal(result,result+3,background),
                "Effect padding replaced the background");
        require(std::abs(result[4]-(additive ? 64 : 32))<=1 &&
                std::abs(result[6]-(additive ? 128 : 64))<=1,"Wrong effect tint or opacity");
      }
      if (std::string(argv[2]).find("particle.frag")!=std::string::npos ||
          std::string(argv[2]).find("distort.frag")!=std::string::npos) {
        // Mix a red frame with a distinct green frame. An opaque black
        // margin in either frame should contribute zero coverage.
        glDisable(GL_BLEND);
        glActiveTexture(GL_TEXTURE1);
        GLuint next{};
        glGenTextures(1,&next);
        glBindTexture(GL_TEXTURE_2D,next);
        const uint8_t green[]={0,128,0,128};
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,green);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glDrawArrays(GL_TRIANGLES,0,9);
        uint8_t result[12]{};
        glReadPixels(0,0,3,1,GL_RGBA,GL_UNSIGNED_BYTE,result);
        require(!glGetError() && result[1]==64 && result[3]==64 && result[4]==32 &&
                result[5]==64 && result[7]==128,"Particle frame blending or black matte");
      }
      std::printf("PASS: %s black padding, tinted additive fire and alpha blending.\n",argv[2]);
    }
  } else if (std::string(argv[3])=="--detail") {
    // The three pixels have partial alpha, transparent green padding, and
    // full texture opacity with zero vertex opacity respectively.
    float view[64]{};
    bind(1,GL_UNIFORM_BUFFER,view,sizeof(view));
    glBindBufferBase(GL_UNIFORM_BUFFER,1,buffers[1]);
    glGenTextures(2,textures);
    glGenFramebuffers(1,&fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glBindTexture(GL_TEXTURE_2D,textures[1]);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,3,1,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[1],0);
    require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Detail target");
    glBindTexture(GL_TEXTURE_2D,textures[0]);
    const uint8_t source[]={255,0,0,128, 0,255,0,0, 255,255,255,255};
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,3,1,0,GL_RGBA,GL_UNSIGNED_BYTE,source);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glViewport(0,0,3,1);
    glDisable(GL_DITHER);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(0,0,1,1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES,0,9);
    uint8_t result[12]{};
    glReadPixels(0,0,3,1,GL_RGBA,GL_UNSIGNED_BYTE,result);
    require(glGetError()==GL_NO_ERROR,"Detail readback");
    require(std::abs(result[0]-64)<=1 && !result[1] && std::abs(result[2]-191)<=1,"Combined opacity");
    for (unsigned i:{4u,8u}) require(!result[i] && !result[i+1] && result[i+2]==255,"Transparent detail");
    std::puts("PASS: terrain texture and vertex opacity, including green padding.");
  }
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
#endif
#ifdef RA3_BOOT_TEST
  // The disc program passes through XY, UV and tint. Feed a test declaration
  // with the same three destinations. This is not captured game geometry.
  struct BootVertex { Vertex base; std::array<float,4> tint; };
  std::array<BootVertex,4> input{};
  for (size_t i=0;i<input.size();++i) input[i]={vertices[i],{2,1,1,1}};
  bind(0,GL_ARRAY_BUFFER,input.data(),sizeof(input));
  bind(1,GL_ELEMENT_ARRAY_BUFFER,indices,sizeof(indices));
  bind(2,GL_UNIFORM_BUFFER,constants.data(),sizeof(constants));
  using ra3::gpu::GenericVertex;
  std::ifstream words(argv[3],std::ios::binary|std::ios::ate), map(argv[4],std::ios::binary);
  auto size=words.tellg();
  require(size>0 && size<=65535*4 && size%12==0,"Invalid vertex byte count");
  std::vector<uint32_t> code(size/4);
  require(bool(words.seekg(0).read(reinterpret_cast<char*>(code.data()),size)),"Short vertex program");
  const auto programLayout=GenericVertex::parse(code);
  std::vector<uint8_t> layout(std::istreambuf_iterator<char>{map},{});
  std::array<GenericVertex::Fetch,3> order;
  require(programLayout && programLayout->match(layout,order),"Unmatched boot input layout");
  require(layout==std::vector<uint8_t>{1,12,1,3,0,15},"Unexpected boot attribute order");
  std::array<std::array<int32_t,4>,GenericVertex::capacity> swizzle{};
  for (size_t i=0;i<order.size();++i) swizzle[i]=order[i].swizzle;
  bind(4,GL_UNIFORM_BUFFER,swizzle.data(),sizeof(swizzle));
  glBindBufferBase(GL_UNIFORM_BUFFER,2,buffers[4]);
  constexpr int attributes=3, stride=sizeof(BootVertex);
#elif defined(RA3_XENOS_TEST)
#ifdef RA3_PIPELINE_TEST
  XboxFixture source;
  replay::CommandProcessor processor(source);
  const auto upload = processor.run(replay::streamFor(source));
#else
  const auto upload = XboxFixture{}.decode();
#endif
  if (!upload) require(false,upload.error());
  bind(0,GL_ARRAY_BUFFER,upload->vertices.data(),sizeof(vertices));
  bind(1,GL_ELEMENT_ARRAY_BUFFER,upload->indices.data(),sizeof(indices));
  bind(2,GL_UNIFORM_BUFFER,upload->pixelConstants.data(),sizeof(constants));
#else
  bind(0,GL_ARRAY_BUFFER,vertices,sizeof(vertices));
  bind(1,GL_ELEMENT_ARRAY_BUFFER,indices,sizeof(indices));
  bind(2,GL_UNIFORM_BUFFER,constants.data(),sizeof(constants));
#endif
  bind(3,GL_UNIFORM_BUFFER,sys.data(),sizeof(sys));
  for (int i=0;i<2;i++) glBindBufferBase(GL_UNIFORM_BUFFER,i,buffers[i+2]);
#ifndef RA3_BOOT_TEST
  constexpr int attributes=2, stride=sizeof(Vertex);
#endif
  for (int i=0;i<attributes;i++) {
    glVertexAttribPointer(i,4,GL_FLOAT,GL_FALSE,stride,reinterpret_cast<void*>(uintptr_t(i*16)));
    glEnableVertexAttribArray(i);
  }
  glGenTextures(2,textures);
  glBindTexture(GL_TEXTURE_2D,textures[0]);
  glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,W,H,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
  glGenFramebuffers(1,&fbo);
  glBindFramebuffer(GL_FRAMEBUFFER,fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[0],0);
  require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE, "Offscreen target");
  glBindTexture(GL_TEXTURE_2D,textures[1]);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
#ifdef RA3_BOOT_TEST
  if (argc == 6) {
    // Private disc images stay in memory. The EN/ES files are bottom-up 24-bit
    // TGA. Upload in top-down order, then compare GL's bottom-up readback directly
    // against the original BGR rows. The quad and vertex declaration are test inputs.
#ifdef _WIN32
    require(_setmode(_fileno(stdin), _O_BINARY) != -1, "Binary input");
#endif
    constexpr int width = 1280, height = 720, row = width * 3;
    constexpr std::array<uint8_t,18> header{0,0,2,0,0,0,0,0,0,0,0,0,0,5,208,2,24,0};
    std::array<uint8_t,18> actual{};
    std::vector<uint8_t> source(row*height), upload(row*height), readback(width*height*4);
    require(std::fread(actual.data(),1,actual.size(),stdin)==actual.size() && actual==header, "Unexpected boot TGA");
    require(std::fread(source.data(),1,source.size(),stdin)==source.size(), "Truncated boot TGA");
    for (int y=0;y<height;++y)
      std::copy_n(source.data()+y*row,row,upload.data()+(height-1-y)*row);
    for (auto& v : input) v.tint={1,1,1,1};
    bind(0,GL_ARRAY_BUFFER,input.data(),sizeof(input));
    glBindTexture(GL_TEXTURE_2D,textures[0]);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Boot target");
    glBindTexture(GL_TEXTURE_2D,textures[1]);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_BGR,GL_UNSIGNED_BYTE,upload.data());
    glViewport(0,0,width,height);
    glDisable(GL_DITHER);
    glDrawElements(GL_TRIANGLES,6,GL_UNSIGNED_SHORT,nullptr);
    glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,readback.data());
    require(glGetError()==GL_NO_ERROR,"Boot draw or readback");
    unsigned bad=0;
    for (int i=0;i<width*height;++i)
      bad += readback[i*4]!=source[i*3+2] || readback[i*4+1]!=source[i*3+1] ||
             readback[i*4+2]!=source[i*3] || readback[i*4+3]!=255;
    std::printf("Boot TGA: %u / %d pixels differ\n",bad,width*height);
    require(!bad,"Boot screen mismatch");
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
  }
#endif
  std::vector<uint32_t> pixels(W*H);
#ifdef RA3_XENOS_TEST
  std::copy(upload->rgba.begin(),upload->rgba.end(),pixels.begin());
#else
  for (unsigned y = 0; y < TH; ++y)
    for (unsigned x = 0; x < TW; ++x) pixels[y*TW+x] = texel(x,y);
#endif
  glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,TW,TH,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
  glViewport(0,0,W,H);
  glDisable(GL_DITHER);
  glDrawElements(GL_TRIANGLES,6,GL_UNSIGNED_SHORT,nullptr);
  glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
  require(glGetError()==GL_NO_ERROR,"Draw or readback error");
  auto bad = mismatches(pixels.data(),true);
  std::printf("Indexed textured draw: %u / %u pixels differ\n",bad,W*H);
  require(!bad,"Reference mismatch");
#ifdef RA3_BOOT_TEST
  // A second draw with a different tint catches a shader ignoring the third input.
  for (auto& v : input) v.tint={1,1,1,1};
  bind(0,GL_ARRAY_BUFFER,input.data(),sizeof(input));
  std::vector<uint32_t> untinted(W*H);
  glDrawElements(GL_TRIANGLES,6,GL_UNSIGNED_SHORT,nullptr);
  glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,untinted.data());
  require(glGetError()==GL_NO_ERROR,"Tint readback error");
  for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x)
    require(untinted[(H-1-y)*W+x]==texel(x/4,y/4),"Tint was ignored");
  std::puts("Untinted draw matched every texel.");
#endif
#ifdef RA3_PIPELINE_TEST
  for (Frame frame : sequence) {
    if (frame==Frame::Normal) continue;
    prepareFrame(source,frame);
    const auto next=processor.run(replay::streamFor(source));
    if (!next) require(false,next.error());
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,TW,TH,0,GL_RGBA,GL_UNSIGNED_BYTE,next->rgba.data());
    glDrawElements(GL_TRIANGLES,6,GL_UNSIGNED_SHORT,nullptr);
    glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    require(glGetError()==GL_NO_ERROR,"Repeated draw or readback error");
    unsigned errors=0;
    for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
      const auto expected=framePixel(frame,x,y);
      errors+=pixels[(H-1-y)*W+x]!=expected;
    }
    std::printf("%s: %u / %u pixels differ\n",frameName(frame),errors,W*H);
    require(!errors,"Guest texture update was lost");
  }
#endif
  require(checkReadback(pixels.data(),false)=="Vertical flip.","Flipped image not detected");
  for (unsigned y=0;y<H/2;++y)
    std::swap_ranges(pixels.begin()+y*W,pixels.begin()+(y+1)*W,pixels.begin()+(H-1-y)*W);
  require(checkReadback(pixels.data(),false).empty(),"Top-down reference rejected");
  pixels[0] ^= 1;
  require(checkReadback(pixels.data(),false).starts_with("1/147456 differ. (0,0)"),"Single-pixel error not detected");
  std::fill(pixels.begin(),pixels.end(),untouched);
  require(checkReadback(pixels.data(),true).find("untouched")!=std::string::npos,"Missed absent transfer");
  std::fill(pixels.begin(),pixels.end(),0);
  require(checkReadback(pixels.data(),true).find("zero")!=std::string::npos,"Missed zero transfer");
  std::fill(pixels.begin(),pixels.end(),clearColor);
  require(checkReadback(pixels.data(),true).empty(),"Clear rejected");
  require(checkReadback(pixels.data(),false).find("No visible draw")!=std::string::npos,"Missed absent draw");
  std::fill(pixels.begin()+(H-1)*W,pixels.end(),untouched);
  require(checkReadback(pixels.data(),true).starts_with("512/147456 differ. (0,287)"),"Missed short transfer");
  SDL_GL_DeleteContext(ctx);
  SDL_DestroyWindow(win);
  SDL_Quit();
}
