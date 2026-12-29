#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>
#include <GL/glcorearb.h>
#include "xenos_fixture.h"
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace fixture;
namespace util=rex::graphics::texture_util;
using Format=xe::TextureFormat;

static void check(bool ok,const char* reason) {
  if (!ok) {
    std::fprintf(stderr,"FAIL: %s\n",reason);
    std::exit(1);
  }
}

int main() {
  SDL_SetMainReady();
  check(SDL_Init(SDL_INIT_VIDEO)==0,"SDL startup");
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,6);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
  auto* win=SDL_CreateWindow("Surface comparison",0,0,16,16,SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  check(win,"hidden window");
  auto context=SDL_GL_CreateContext(win);
  check(context,"OpenGL context");
#define LOAD(T,name) auto name=reinterpret_cast<T>(SDL_GL_GetProcAddress(#name)); check(name,#name)
  LOAD(PFNGLGENTEXTURESPROC,glGenTextures);
  LOAD(PFNGLBINDTEXTUREPROC,glBindTexture);
  LOAD(PFNGLCOMPRESSEDTEXIMAGE2DPROC,glCompressedTexImage2D);
  LOAD(PFNGLGETTEXIMAGEPROC,glGetTexImage);
  LOAD(PFNGLGETERRORPROC,glGetError);
#undef LOAD
  GLuint texture;
  glGenTextures(1,&texture);
  glBindTexture(GL_TEXTURE_2D,texture);
  auto regs=std::make_unique<sdk::RegisterFile>();
  XboxFixture source;
  check(source.replay(*regs),"fixture startup");
  auto tf=regs->GetTextureFetch(0);
  auto decode=[&] {
    std::memcpy(&(*regs)[sdk::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0],&tf,sizeof(tf));
    return ra3::gpu::decodeIndexedDraw(*regs,3,0,
        [&](uint32_t address,size_t bytes){return source.map(address,bytes);});
  };
  // Known byte positions across a row, within a tile and at tile boundaries.
  check(util::GetTiledOffset2D(4,0,64,2)==32 && util::GetTiledOffset2D(0,1,64,2)==16 &&
        util::GetTiledOffset2D(32,0,64,2)==4096 && util::GetTiledOffset2D(0,32,64,2)==8192,
        "unexpected 32x32 tile layout");
  std::mt19937 random(0x517U);
  constexpr unsigned w=131,h=133,pitchPixels=256;
  tf.size_2d.width=w-1;
  tf.size_2d.height=h-1;
  tf.pitch=pitchPixels/32;
  struct Case { Format format; const char* name; unsigned blockSize,bytes; GLenum glFormat; };
  for (auto c : {Case{Format::k_8_8_8_8,"RGBA8",1,4,0},
                 Case{Format::k_DXT1,"BC1",4,8,0x83f1},
                 Case{Format::k_DXT2_3,"BC2",4,16,0x83f2},
                 Case{Format::k_DXT4_5,"BC3",4,16,0x83f3}}) {
    tf.format=c.format;
    const unsigned cols=(w+c.blockSize-1)/c.blockSize, rows=(h+c.blockSize-1)/c.blockSize;
    const unsigned pitch=pitchPixels/c.blockSize;
    std::vector<uint32_t> blocks(cols*rows*c.bytes/4),reference(w*h);
    for (auto& value:blocks) value=random();
    if (c.glFormat) {
      glCompressedTexImage2D(GL_TEXTURE_2D,0,c.glFormat,w,h,0,blocks.size()*4,blocks.data());
      glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,reference.data());
      check(glGetError()==GL_NO_ERROR,"S3TC reference decode");
    } else {
      reference=blocks;
    }
    unsigned maxError=0;
    for (bool tiled : {false,true}) for (unsigned mode=0;mode<4;++mode) {
      tf.tiled=tiled;
      tf.endianness=xe::Endian(mode);
      // Allocate exactly through the last occupied row or macro tile.
      unsigned size=tiled ? (((rows-1)/32)*(pitch/32)+(cols+31)/32)*1024*c.bytes
                          : ((rows-1)*pitch+cols)*c.bytes;
      const unsigned start=source.tex-source.base;
      source.memory.resize(start+size);
      std::fill(source.memory.begin()+start,source.memory.end(),std::byte{0xa5});
      for (unsigned y=0;y<rows;++y) for (unsigned x=0;x<cols;++x) {
        const unsigned offset=tiled ? util::GetTiledOffset2D(x,y,pitch,std::countr_zero(c.bytes))
                                    : (y*pitch+x)*c.bytes;
        check(offset+c.bytes<=size,"tile outside reference storage");
        for (unsigned i=0;i<c.bytes/4;++i) {
          auto word=blocks[(y*cols+x)*(c.bytes/4)+i];
          if (mode==1) word=std::rotl(std::byteswap(word),16);
          if (mode==2) word=std::byteswap(word);
          if (mode==3) word=std::rotl(word,16);
          std::memcpy(source.memory.data()+start+offset+i*4,&word,4);
        }
      }
      auto result=decode();
      if (!result) check(false,result.error());
      check(result->rgba.size()==reference.size(),"decoded size");
      for (size_t i=0;i<reference.size();++i) for (unsigned shift=0;shift<32;shift+=8) {
        const int got=(result->rgba[i]>>shift)&255, want=(reference[i]>>shift)&255;
        maxError=std::max(maxError,unsigned(std::abs(got-want)));
      }
      source.memory.pop_back();
      check(!decode(),"truncated texture accepted");
    }
    std::printf("%s: %u pixels x 8 layouts, maximum channel difference %u\n",c.name,w*h,maxError);
    check(maxError<=(c.glFormat ? 1u : 0u),"OpenGL pixel mismatch");
  }
  // One packed 8x8 base level starts 16 pixels into the first tile.
  tf.format=Format::k_8_8_8_8;
  tf.tiled=true;
  tf.packed_mips=true;
  tf.size_2d.width=tf.size_2d.height=7;
  tf.pitch=1;
  tf.endianness=xe::Endian::k8in32;
  source.memory.resize(source.tex-source.base+4096);
  for (int y=0;y<8;++y) for (int x=0;x<8;++x)
    source.store(source.tex+util::GetTiledOffset2D(x+16,y,32,2),uint32_t(y*8+x));
  auto packed=decode();
  check(packed && packed->rgba.size()==64,"packed base level");
  for (unsigned i=0;i<64;++i) check(packed->rgba[i]==i,"packed texture offset");
  SDL_GL_DeleteContext(context);
  SDL_DestroyWindow(win);
  SDL_Quit();
  std::puts("PASS: padded linear, tiled, partial blocks, four endian modes, short mappings and packed base.");
}
