#pragma once
#include "texture_fixture.h"
#include "translated_draw.h"
#ifdef RA3_XENOS_TEST
#include "xenos_fixture.h"
#endif
#include <cstring>

namespace fixture {
// Load the same translated programs as check_texture.py. Neither the texture nor
// the CPU reference passes through a file or a pre-rendered fallback.
class TextureCheck {
  dk::UniqueMemBlock image, texture, stream, readback;
  dk::Image source;
  ra3::gpu::Program vs, normal, fast;
 public:
  dk::Image target;
  std::string failure;
  int run(dk::Device device,dk::CmdBuf cmd,dk::MemBlock commands,dk::Queue queue) {
    using ra3::gpu::Presentation;
    if (!vs.load(device,"romfs:/shaders/quad.vert.dksh",0) ||
        !normal.load(device,"romfs:/shaders/quad.frag.dksh",1) ||
        !fast.load(device,"romfs:/shaders/quad.fast.frag.dksh",1)) return 10;

    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setDimensions(W,H).setFormat(DkImageFormat_RGBA8_Unorm)
        .setFlags(DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine).initialize(layout);
    image = dk::MemBlockMaker(device,Presentation::aligned(layout.getSize()))
        .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image).create();
    if (!image) return 11;
    target.initialize(layout,image,0);
    dk::ImageLayoutMaker(device).setDimensions(TW,TH).setFormat(DkImageFormat_RGBA8_Unorm)
        .setFlags(DkImageFlags_PitchLinear).setPitchStride(TW*4).initialize(layout);
    texture = dk::MemBlockMaker(device,Presentation::aligned(layout.getSize())).create();
    stream = dk::MemBlockMaker(device,8192).create();
    readback = dk::MemBlockMaker(device,Presentation::aligned(W*H*4)).create();
    if (!texture || !stream || !readback) return 12;
    source.initialize(layout,texture,0);
    auto* rgb = static_cast<uint32_t*>(texture.getCpuAddr());
#ifdef RA3_XENOS_TEST
    const auto upload = XboxFixture{}.decode();
    if (!upload) {
      failure = upload.error();
      return 18;
    }
    std::memcpy(rgb,upload->rgba.data(),TW*TH*4);
#else
    for (unsigned y=0;y<TH;++y)
      for (unsigned x=0;x<TW;++x) rgb[y*TW+x] = texel(x,y);
#endif

    dk::ImageDescriptor tex{};
    tex.initialize(dk::ImageView(source));
    dk::SamplerDescriptor nearest{};
    nearest.initialize(dk::Sampler{}.setFilter(DkFilter_Nearest,DkFilter_Nearest)
                       .setWrapMode(DkWrapMode_ClampToEdge,DkWrapMode_ClampToEdge));
    auto put = [&](uint32_t offset,const auto& data) {
      std::memcpy(static_cast<uint8_t*>(stream.getCpuAddr()) + offset,&data,sizeof(data));
      return DkBufExtents{stream.getGpuAddr() + offset,sizeof(data)};
    };
#ifdef RA3_XENOS_TEST
    const auto c0 = put(0,upload->pixelConstants);
    std::memcpy(static_cast<uint8_t*>(stream.getCpuAddr())+4352,upload->vertices.data(),sizeof(vertices));
    std::memcpy(static_cast<uint8_t*>(stream.getCpuAddr())+4608,upload->indices.data(),sizeof(indices));
    const DkBufExtents vb{stream.getGpuAddr()+4352,sizeof(vertices)}, ib{stream.getGpuAddr()+4608,sizeof(indices)};
#else
    const auto c0 = put(0,constants);
    const auto vb = put(4352,vertices), ib = put(4608,indices);
#endif
    ra3::gpu::TranslatedDraw draw{vb,ib,{c0,put(4096,sys)},
                                  put(4864,tex).addr,put(5120,nearest).addr,W,H,c0};
    // Verify the copy independently, then test each shader against a fresh clear.
    for (int pass = 0; pass < 3; ++pass) {
      const bool clearOnly = pass == 0;
      const char* label = clearOnly ? "Clear/copy" : pass == 1 ? "Normal shader" : "Fast shader";
      std::memset(readback.getCpuAddr(),untouched & 255,W*H*4);
      cmd.clear();
      cmd.addMemory(commands,0,commands.getSize());
      dk::ImageView view(target);
      cmd.bindRenderTargets({&view});
      cmd.setViewports(0,{DkViewport{0,0,float(W),float(H),0,1}});
      cmd.setScissors(0,{DkScissor{0,0,W,H}});
      cmd.bindColorWriteState(dk::ColorWriteState{});
      cmd.clearColor(0,DkColorMask_RGBA,1.f,0.f,1.f,1.f);
      if (!clearOnly && !draw.submit(cmd,vs,pass == 1 ? normal : fast,target)) return 13;
      cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
      // Zero asks deko3D to compute tightly packed byte strides (W*4 and W*H*4).
      cmd.copyImageToBuffer(view,{0,0,0,W,H,1},{readback.getGpuAddr(),0,0});
      queue.submitCommands(cmd.finishList());
      queue.waitIdle();
      if (queue.isInErrorState()) {
        failure = std::string(label) + " GPU queue error.";
        return 17;
      }
      const auto result = checkReadback(static_cast<const uint32_t*>(readback.getCpuAddr()),clearOnly);
      if (!result.empty()) {
        failure = std::string(label) + ". " + result;
        return clearOnly ? 16 : 13+pass;
      }
    }
    return 0;
  }
};
}  // namespace fixture
