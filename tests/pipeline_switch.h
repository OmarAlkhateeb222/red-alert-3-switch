#pragma once

#include "pipeline_replay.h"
#include "pipeline_frames.h"
#include "indexed_stream.h"
#include "presentation.h"

namespace fixture {
class TextureCheck {
  dk::UniqueMemBlock image, readback;
  ra3::gpu::Program vs, normal, fast;
 public:
  dk::Image target;
  std::string failure;

  int run(dk::Device device,dk::CmdBuf cmd,dk::MemBlock commands,dk::Queue queue) {
    using namespace ra3::gpu;
    if (!vs.load(device,"romfs:/shaders/quad.vert.dksh",0) ||
        !normal.load(device,"romfs:/shaders/quad.frag.dksh",1) ||
        !fast.load(device,"romfs:/shaders/quad.fast.frag.dksh",1)) return 10;
    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setDimensions(W,H).setFormat(DkImageFormat_RGBA8_Unorm)
        .setFlags(DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine).initialize(layout);
    image=dk::MemBlockMaker(device,Presentation::aligned(layout.getSize()))
        .setFlags(DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image).create();
    if (!image) return 11;
    target.initialize(layout,image,0);
    readback=dk::MemBlockMaker(device,Presentation::aligned(W*H*4)).create();
    IndexedStream stream;
    if (!readback || !stream.open(device,queue)) return 12;

    XboxFixture source;
    replay::CommandProcessor processor(source);
    // Keep the same stream and shader catalog across all texture changes.
    for (unsigned pass=0;pass<=std::size(sequence);++pass) {
      const Frame frame=pass ? sequence[pass-1] : Frame::Normal;
      failure=pass ? frameName(frame) : "Clear";
      if (pass) {
        prepareFrame(source,frame);
        auto upload=processor.run(replay::streamFor(source));
        if (!upload) {
          failure+=". ";
          failure+=upload.error();
          return 18;
        }
        if (!stream.submit(*upload,{vs,pass==1 ? normal : fast,target,W,H,sys}))
          return queue.isInErrorState() ? 17 : 19;
      }
      std::memset(readback.getCpuAddr(),untouched&255,W*H*4);
      cmd.clear();
      cmd.addMemory(commands,0,commands.getSize());
      dk::ImageView view(target);
      if (!pass) {
        cmd.bindRenderTargets({&view});
        cmd.setViewports(0,{DkViewport{0,0,float(W),float(H),0,1}});
        cmd.setScissors(0,{DkScissor{0,0,W,H}});
        cmd.bindColorWriteState(dk::ColorWriteState{});
        cmd.clearColor(0,DkColorMask_RGBA,1.f,0.f,1.f,1.f);
      }
      cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
      cmd.copyImageToBuffer(view,{0,0,0,W,H,1},{readback.getGpuAddr(),0,0});
      queue.submitCommands(cmd.finishList());
      queue.waitIdle();
      if (queue.isInErrorState()) return 17;
      auto* pixels=static_cast<const uint32_t*>(readback.getCpuAddr());
      if (pass && frame!=Frame::Normal && frame!=Frame::Restored) {
        for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
          const auto expected=framePixel(frame,x,y);
          if (pixels[y*W+x]!=expected) {
            failure+=". Mismatch at "+std::to_string(x)+", "+std::to_string(y)+".";
            return frame==Frame::Changed ? 20 : 21;
          }
        }
      } else {
        auto result=checkReadback(pixels,!pass);
        if (!result.empty()) {
          failure+=". "+result;
          return !pass ? 16 : pass==1 ? 14 : 15;
        }
      }
    }
    return 0;
  }
};
}  // namespace fixture
