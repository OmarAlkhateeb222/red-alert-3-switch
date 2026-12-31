#pragma once
#include <deko3d.hpp>
#include <array>
#include "dksh.h"
#include <cstring>
#include <string>
#include "../../switch/host/include/rex/ra3_menue.h"

namespace ra3::gpu {
// Owns only the presentation resources. The caller owns the guest texture, queue and
// render target. Do not reuse a frame slot until its earlier submission completes.
class Presentation {
  static constexpr unsigned kCount = 2;
  static constexpr uint32_t kHost = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
  static constexpr uint32_t kSamplerOffset = 256;
  struct Slot {
    dk::UniqueMemBlock descriptors, rgba;
    dk::Image overlay;
    uint64_t version = 0;
  };
  std::array<Slot,kCount> slots;
  std::array<Program,4> shaders;
  Program copy,movie;
  bool movieReady = false;
  bool copyReady = false;
  uint64_t version = 0;
  uint32_t w = 0, h = 0;

 public:
  size_t storageBytes() {
    size_t total=blockBytes(copy.code,movie.code);
    for (auto& shader:shaders) total+=blockBytes(shader.code);
    for (auto& slot:slots) total+=blockBytes(slot.descriptors,slot.rgba);
    return total;
  }
  static constexpr uint32_t aligned(uint32_t n) {
    return (n + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1);
  }

  bool init(dk::Device device, uint32_t width, uint32_t height, const std::string& dir) {
    if (width < 320 || height < 180 || width > 1920 || height > 1080 || width % 8) return false;
    w = width; h = height; version = 0;
    const char* files[] = {"present.vert", "present.frag", "present_fxaa.frag", "menu.frag"};
    for (int i = 0; i < 4; ++i)
      if (!shaders[i].load(device, dir + files[i] + ".dksh", i == 0 ? 0 : 1)) return false;
    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setFormat(DkImageFormat_RGBA8_Unorm).setDimensions(w,h)
      .setFlags(DkImageFlags_PitchLinear).setPitchStride(w*4).initialize(layout);
    for (auto& slot : slots) {
      slot.version = 0;
      slot.rgba = dk::MemBlockMaker(device, aligned(layout.getSize())).setFlags(kHost).create();
      slot.descriptors = dk::MemBlockMaker(device, DK_MEMBLOCK_ALIGNMENT).setFlags(kHost).create();
      if (!slot.rgba || !slot.descriptors) return false;
      slot.overlay.initialize(layout, slot.rgba, 0);
      auto* ptr = static_cast<uint8_t*>(slot.descriptors.getCpuAddr());
      dk::ImageDescriptor menu{};
      menu.initialize(dk::ImageView(slot.overlay));
      std::memcpy(ptr + sizeof(menu), &menu, sizeof(menu));
      dk::SamplerDescriptor sampler{};
      sampler.initialize(dk::Sampler{}.setFilter(DkFilter_Linear, DkFilter_Linear)
                         .setWrapMode(DkWrapMode_ClampToEdge, DkWrapMode_ClampToEdge));
      std::memcpy(ptr + kSamplerOffset, &sampler, sizeof(sampler));
    }
    return true;
  }

  enum class Filter { Linear, Fxaa, Nearest };
  struct Movie {
    dk::Image u,v;
    std::array<float,12> conversion;
  };
  bool loadMovie(dk::Device device,const std::string& dir) {
    return movieReady=movie.load(device,dir+"movie.frag.dksh",1);
  }
  bool hasMovie() const { return movieReady; }
  bool loadCopy(dk::Device device,const std::string& dir) {
    copyReady=copy.load(device,dir+"resolve.frag.dksh",1);
    return copyReady;
  }

  // Frame and destination must be distinct. Only composite the menu at its
  // configured dimensions. The caller fences each descriptor slot before reuse.
  bool drawPass(dk::CmdBuf cmd,unsigned index,const dk::Image& frame,const dk::Image& target,
                uint32_t width,uint32_t height,Filter filter,bool overlay=false,const Movie* planes=nullptr) {
    if (&frame==&target || !width || !height || (overlay && (width!=w || height!=h)) ||
        (filter==Filter::Nearest && !copyReady) || (planes && !movieReady)) return false;
    auto& slot = slots[index % kCount];
    int changed = 0;
    const auto* pixels = overlay ? ra3_menu_picture(w, h, &changed) : nullptr;
    if (changed) ++version;
    if (pixels && (slot.version == 0 || slot.version != version)) {
      std::memcpy(slot.rgba.getCpuAddr(), pixels, w*h*4);
      slot.version = version;
    }
    dk::ImageDescriptor input{};
    input.initialize(dk::ImageView(frame));
    std::memcpy(slot.descriptors.getCpuAddr(), &input, sizeof(input));
    const auto addr = slot.descriptors.getGpuAddr();
    constexpr uint32_t matrixOffset=512;
    if (planes) {
      static_assert(4*sizeof(input)<=kSamplerOffset && kSamplerOffset+sizeof(dk::SamplerDescriptor)<=matrixOffset);
      static_assert(matrixOffset%DK_UNIFORM_BUF_ALIGNMENT==0 && matrixOffset+256<=DK_MEMBLOCK_ALIGNMENT);
      auto* base=static_cast<uint8_t*>(slot.descriptors.getCpuAddr());
      input.initialize(dk::ImageView(planes->u));
      std::memcpy(base+2*sizeof(input),&input,sizeof(input));
      input.initialize(dk::ImageView(planes->v));
      std::memcpy(base+3*sizeof(input),&input,sizeof(input));
      std::memcpy(base+matrixOffset,planes->conversion.data(),sizeof(planes->conversion));
    }
    cmd.barrier(DkBarrier_Fragments, DkInvalidateFlags_Descriptors | DkInvalidateFlags_Image);
    cmd.bindImageDescriptorSet(addr, planes ? 4 : 2);
    cmd.bindSamplerDescriptorSet(addr + kSamplerOffset, 1);
    dk::ImageView dst(target);
    cmd.bindRenderTargets({&dst});
    cmd.setViewports(0, {DkViewport{0,0,float(width),float(height),0,1}});
    cmd.setScissors(0, {DkScissor{0,0,width,height}});
    cmd.bindRasterizerState(dk::RasterizerState{}.setCullMode(DkFace_None));
    cmd.bindDepthStencilState(dk::DepthStencilState{}.setDepthTestEnable(false).setDepthWriteEnable(false));
    cmd.bindColorWriteState(dk::ColorWriteState{});
    cmd.bindColorState(dk::ColorState{});
    // The fullscreen triangle uses only the vertex ID, even after an indexed draw.
    cmd.bindVtxAttribState(nullptr);
    cmd.bindVtxBufferState(nullptr);
    const auto& fragment=planes ? movie : filter==Filter::Nearest ? copy : shaders[filter==Filter::Fxaa ? 2 : 1];
    cmd.bindShaders(DkStageFlag_GraphicsMask, {&shaders[0].shader, &fragment.shader});
    if (planes) {
      cmd.bindUniformBuffers(DkStage_Fragment,0,{DkBufExtents{addr+matrixOffset,256}});
      cmd.bindTextures(DkStage_Fragment,0,{dkMakeTextureHandle(0,0),dkMakeTextureHandle(2,0),dkMakeTextureHandle(3,0)});
    } else cmd.bindTextures(DkStage_Fragment, 0, {dkMakeTextureHandle(0, 0)});
    cmd.draw(DkPrimitive_Triangles, 3, 1, 0, 0);
    if (pixels) {
      cmd.bindColorState(dk::ColorState{}.setBlendEnable(0, true));
      cmd.bindBlendStates(0, {dk::BlendState{}.setFactors(DkBlendFactor_One, DkBlendFactor_InvSrcAlpha,
                                                         DkBlendFactor_One, DkBlendFactor_InvSrcAlpha)});
      cmd.bindShaders(DkStageFlag_Fragment, {&shaders[3].shader});
      cmd.bindTextures(DkStage_Fragment, 0, {dkMakeTextureHandle(1, 0)});
      cmd.draw(DkPrimitive_Triangles, 3, 1, 0, 0);
    }
    return true;
  }

  void draw(dk::CmdBuf cmd, unsigned index, const dk::Image& frame, const dk::Image& target) {
    drawPass(cmd,index,frame,target,w,h,ra3_setting_fxaa() ? Filter::Fxaa : Filter::Linear,true);
  }
};
}  // namespace ra3::gpu
