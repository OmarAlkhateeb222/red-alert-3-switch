#pragma once

#include "xenos_draw.h"
#include "translated_draw.h"
#include <cstring>

namespace ra3::gpu {
struct DrawSurface {
  const Program& vertex;
  const Program& pixel;
  const dk::Image& target;
  uint32_t width, height;
  std::array<float,64> system;
  RasterOptions raster{};
  const dk::Image* depth=nullptr;
};

// Serial submission of prepared draws. Device and queue belong to
// the caller. A completed submit never leaves any borrowed resource in flight.
class IndexedStream {
  dk::Device device{};
  dk::Queue queue{};
  dk::UniqueMemBlock commands, data, texture;
  dk::UniqueCmdBuf cmd;

  static uint32_t aligned(uint32_t bytes,uint32_t alignment) {
    return (bytes+alignment-1) & ~(alignment-1);
  }
  bool reserve(dk::UniqueMemBlock& block,uint32_t bytes) {
    if (block && block.getSize()>=bytes) return true;
    auto next=dk::MemBlockMaker(device,aligned(bytes,DK_MEMBLOCK_ALIGNMENT)).create();
    if (!next) return false;
    block=std::move(next);
    return true;
  }

 public:
  size_t storageBytes() { return blockBytes(commands,data,texture); }
  bool open(dk::Device d,dk::Queue q) {
    if (!d || !q || cmd) return false;
    device=d;
    queue=q;
    if (!reserve(commands,65536)) return false;
    cmd=dk::CmdBufMaker(device).create();
    return bool(cmd);
  }
  void close() {
    cmd={};
    commands={};
    data={};
    texture={};
    device={};
    queue={};
  }

  bool submit(const IndexedUpload& src,const DrawSurface& dst,dk::UniqueMemBlock* atlas=nullptr) {
    const unsigned words=src.fetch ? 12 : 8;
    const bool reuse=atlas && *atlas && src.rgba.empty();
    if (!cmd || queue.isInErrorState() || !dst.width || !dst.height ||
        !src.width || src.width>(atlas ? 4096u : 2048u) || !src.height || src.height>2048 ||
        src.width*src.height>2048*2048 || (!reuse && src.rgba.size()!=src.width*src.height) ||
        src.vertices.empty() ||
        src.vertices.size()>65536*words || src.vertices.size()%words ||
        src.indices.empty() || src.indices.size()>65535 || src.indices.size()%3 ||
        !dst.vertex.shader.isValid() || !dst.pixel.shader.isValid()) return false;
    if (src.fetch) {
      for (auto index:src.indices) if (index>=src.vertices.size()/words) return false;
      for (auto& attr:*src.fetch) for (int component:attr)
        if (component<0 || component>5) return false;
    }
    const uint32_t pitch=aligned(src.width*4,DK_IMAGE_LINEAR_STRIDE_ALIGNMENT);
    dk::ImageLayout texLayout;
    dk::ImageLayoutMaker(device).setDimensions(src.width,src.height).setFormat(DkImageFormat_RGBA8_Unorm)
        .setFlags(DkImageFlags_PitchLinear).setPitchStride(pitch).initialize(texLayout);
    const uint32_t vbSize=uint32_t(src.vertices.size())*4, ibSize=uint32_t(src.indices.size())*2;
    constexpr uint32_t systemOffset=4096, imageOffset=4352, samplerOffset=4608, vsOffset=4864,
                       fetchOffset=vsOffset+4096, vertexOffset=fetchOffset+sizeof(GenericVertex::Swizzles);
    static_assert(sizeof(GenericVertex::Swizzles)==512 && fetchOffset%DK_UNIFORM_BUF_ALIGNMENT==0);
    static_assert(systemOffset%DK_UNIFORM_BUF_ALIGNMENT==0 && imageOffset%DK_IMAGE_DESCRIPTOR_ALIGNMENT==0 &&
                  samplerOffset%DK_SAMPLER_DESCRIPTOR_ALIGNMENT==0 && sizeof(dk::ImageDescriptor)<=256 &&
                  sizeof(dk::SamplerDescriptor)<=256);
    const uint32_t indexOffset=aligned(vertexOffset+vbSize,256);
    auto& storage=atlas ? *atlas : texture;
    if (!reserve(data,indexOffset+ibSize)) return false;
    if (reuse) {
      if (storage.getSize()<texLayout.getSize()) return false;
    } else {
      if (!reserve(storage,texLayout.getSize())) return false;
      auto* texels=static_cast<std::byte*>(storage.getCpuAddr());
      for (uint32_t y=0;y<src.height;++y)
        std::memcpy(texels+y*pitch,src.rgba.data()+y*src.width,src.width*4);
    }
    dk::Image image;
    image.initialize(texLayout,storage,0);
    dk::ImageDescriptor descriptor{};
    descriptor.initialize(dk::ImageView(image));
    dk::SamplerDescriptor sampler{};
    const auto filter=atlas ? DkFilter_Linear : DkFilter_Nearest;
    sampler.initialize(dk::Sampler{}.setFilter(filter,filter)
                        .setWrapMode(DkWrapMode_ClampToEdge,DkWrapMode_ClampToEdge));
    auto put=[&](uint32_t offset,const void* value,uint32_t bytes) {
      std::memcpy(static_cast<std::byte*>(data.getCpuAddr())+offset,value,bytes);
      return DkBufExtents{data.getGpuAddr()+offset,bytes};
    };
    TranslatedDraw draw{
      put(vertexOffset,src.vertices.data(),vbSize), put(indexOffset,src.indices.data(),ibSize),
      {put(0,src.pixelConstants.data(),sizeof(src.pixelConstants)),
       put(systemOffset,dst.system.data(),sizeof(dst.system))},
      put(imageOffset,&descriptor,sizeof(descriptor)).addr,put(samplerOffset,&sampler,sizeof(sampler)).addr,
      dst.width,dst.height,put(vsOffset,src.vertexConstants.data(),sizeof(src.vertexConstants))};
    if (src.fetch) draw.fetch=put(fetchOffset,src.fetch->data(),sizeof(*src.fetch));
    cmd.clear();
    cmd.addMemory(commands,0,commands.getSize());
    draw.raster=dst.raster;
    if (!draw.submit(cmd,dst.vertex,dst.pixel,dst.target,dst.depth)) return false;
    cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
    queue.submitCommands(cmd.finishList());
    queue.waitIdle();
    return !queue.isInErrorState();
  }
};
}  // namespace ra3::gpu
