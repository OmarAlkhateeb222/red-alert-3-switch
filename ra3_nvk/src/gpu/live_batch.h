#pragma once
#include "indexed_stream.h"
#include "image_pool.h"
#include "world_draw.h"

namespace ra3::gpu {
// The texture storage can be shared by all draws in a batch. Retire all
// references before replacing a cached image or reusing the upload arena.
struct LiveTexture {
  ui::Atlas source;
  uint32_t checked=0,lastBatch=~0u;
  bool cleaned=false;
  dk::UniqueMemBlock storage;
  dk::ImageDescriptor descriptor{};
  size_t cost() {
    return source.bytes.capacity()+(storage ? storage.getSize() : 0);
  }
};

class LiveBatch {
  static constexpr uint32_t capacity=BatchLimits::capacity;
  using Table=TranslatedDraw::Table;
  // Descriptors have unique indices for the entire command list and are all
  // populated before submit. Never overwrite a slot until the queue retires it.
  static constexpr unsigned samplerOffset=Table::images*Table::count*sizeof(dk::ImageDescriptor);
  static constexpr unsigned reserved=(samplerOffset+Table::samplers*sizeof(dk::SamplerDescriptor)+255u)&~255u;
  static_assert(samplerOffset%DK_SAMPLER_DESCRIPTOR_ALIGNMENT==0 && reserved%256==0);
  static_assert(reserved<capacity && Table::images*Table::count<=(1u<<20));
  const dk::Image *color=nullptr,*depth=nullptr;
  dk::Device device{};
  dk::Queue queue{};
  dk::UniqueMemBlock commands,data;
  dk::UniqueMemBlock meshStorage;
  bool triedMeshStorage=false;
  dk::UniqueMemBlock indexStorage;
  bool triedIndexStorage=false;
  dk::UniqueMemBlock gridStorage;
  bool triedGridStorage=false;
  terrain::UploadCache gridCache;
  uint64_t savedVertexBytes=0;
  dk::UniqueCmdBuf cmd;
  dk::UniqueMemBlock spareCommands,spareData;
  dk::UniqueCmdBuf spareCmd;
  dk::Fence frameDone{};
  bool pending=false,triedSpare=false;
  uint32_t overlaps=0,splits=0,heldImages=0,reusedStates=0;
  ImagePool<dk::UniqueMemBlock> spareImages;
  uint32_t reusedImages=0;
  // Replacing a texture need not stall every draw that already sampled it.
  // The two lists track exactly the same lifetime as their recording arenas.
  struct Retained {
    std::vector<dk::UniqueMemBlock> images;
    unsigned bytes=0;
    void clear() { images.clear(); bytes=0; }
    void recycle(ImagePool<dk::UniqueMemBlock>& pool) {
      for (auto& image:images) pool.release(image);
      clear();
    }
    bool keep(dk::UniqueMemBlock& image) {
      if (images.size()>=64 || image.getSize()>8*1024*1024-bytes) return false;
      bytes+=image.getSize();
      images.push_back(std::move(image));
      return true;
    }
  } recorded,submitted;
  const Program *lastVS=nullptr,*lastPS=nullptr;
  const world::Declaration* lastLayout=nullptr;
  DkBufExtents lastFetch{},lastSystem{};
  DrawBindings lastBindings{};
  BatchStats stats{};
  std::array<float,64> systemBytes{};
  uint32_t reusedLayouts=0,reusedSystems=0;
  RasterOptions lastRaster{};
  uint8_t* arena=nullptr;
  DkGpuAddr arenaGpu=0;
  unsigned used=0,draws=0;
  uint32_t submissions=0;
  bool uiOnly=true;

  static uint32_t align(uint32_t n) { return (n+255u)&~255u; }
  // Samplers are immutable within an arena. Images may wrap independently,
  // particularly the beam noise texture and the clamped visibility mask.
  static void samplers(dk::MemBlock storage) {
    constexpr DkWrapMode wrap[]={DkWrapMode_ClampToEdge,DkWrapMode_Repeat,DkWrapMode_MirroredRepeat};
    auto* base=static_cast<uint8_t*>(storage.getCpuAddr())+samplerOffset;
    for (unsigned i=0;i<Table::samplers;++i) {
      dk::SamplerDescriptor sampler{};
      const auto filter=i==9 ? DkFilter_Nearest : DkFilter_Linear;
      sampler.initialize(dk::Sampler{}.setFilter(filter,filter).setWrapMode(wrap[i%3],wrap[(i/3)%3]));
      std::memcpy(base+i*sizeof(sampler),&sampler,sizeof(sampler));
    }
  }
  static unsigned samplerIndex(const LiveTexture* tex) {
    if (!tex) return 0;
    auto axis=[](screen::xe::ClampMode mode) {
      return mode==screen::xe::ClampMode::kRepeat ? 1u : mode==screen::xe::ClampMode::kMirroredRepeat ? 2u : 0u;
    };
    const auto& tf=tex->source.descriptor;
    return axis(tf.clamp_x)+3*axis(tf.clamp_y);
  }
  DkBufExtents put(const void* src,uint32_t size) {
    const unsigned offset=used;
    std::memcpy(arena+offset,src,size);
    used+=align(size);
    return {arenaGpu+offset,size};
  }
  bool begin(unsigned bytes) {
    if (bytes>capacity-reserved) return false;
    if (BatchLimits::full(draws,used,bytes)) {
      if (draws>=Table::count) ++stats.drawLimit;
      else ++stats.byteLimit;
      if (!split()) return false;
    }
    if (!draws) {
      // deferFrame swaps both arenas. Resolve their addresses once per list.
      arena=static_cast<uint8_t*>(data.getCpuAddr());
      arenaGpu=data.getGpuAddr();
      recorded.clear();
      used=reserved;
      uiOnly=true;
      color=depth=nullptr;
      cmd.clear();
      cmd.addMemory(commands,0,commands.getSize());
    }
    return true;
  }
  static bool vertexLayout(const world::Declaration& decl,DkGpuAddr base,NativeVertices& out,bool reuse) {
    using F=world::Format;
    out.count=decl.count;
    out.streams=decl.buffers;
    for (unsigned i=0;i<decl.buffers;++i) {
      auto& b=decl.streams[i];
      out.buffers[i]={4*b.stride,0};
      out.ranges[i]={base+4*b.start,4*b.words};
    }
    if (reuse) return true;
    for (unsigned i=0;i<decl.count;++i) {
      auto& a=decl.attr[i];
      auto& v=out.attributes[i];
      v.bufferId=a.stream;
      v.offset=a.offset*4;
      v.type=a.normalized ? (a.sign ? DkVtxAttribType_Snorm : DkVtxAttribType_Unorm)
                          : (a.sign ? DkVtxAttribType_Sscaled : DkVtxAttribType_Uscaled);
      switch (a.format) {
        case F::k_8_8_8_8: v.size=DkVtxAttribSize_4x8; break;
        case F::k_10_11_11: case F::k_11_11_10:
        case F::k_2_10_10_10: v.size=DkVtxAttribSize_10_10_10_2; break;
        case F::k_16_16_FLOAT: v.type=DkVtxAttribType_Float; [[fallthrough]];
        case F::k_16_16: v.size=DkVtxAttribSize_2x16; break;
        case F::k_16_16_16_16_FLOAT: v.type=DkVtxAttribType_Float; [[fallthrough]];
        case F::k_16_16_16_16: v.size=DkVtxAttribSize_4x16; break;
        case F::k_32_FLOAT: v.type=DkVtxAttribType_Float; [[fallthrough]];
        case F::k_32: v.size=DkVtxAttribSize_1x32; break;
        case F::k_32_32_FLOAT: v.type=DkVtxAttribType_Float; [[fallthrough]];
        case F::k_32_32: v.size=DkVtxAttribSize_2x32; break;
        case F::k_32_32_32_FLOAT: v.type=DkVtxAttribType_Float; v.size=DkVtxAttribSize_3x32; break;
        case F::k_32_32_32_32_FLOAT: v.type=DkVtxAttribType_Float; [[fallthrough]];
        case F::k_32_32_32_32: v.size=DkVtxAttribSize_4x32; break;
        default:return false;
      }
    }
    return true;
  }
 public:
  bool open(dk::Device d,dk::Queue q) {
    if (cmd) return true;
    device=d;
    queue=q;
    data=dk::MemBlockMaker(d,capacity).create();
    commands=dk::MemBlockMaker(d,3*1024*1024).create();
    if (!data || !commands) return false;
    samplers(data);
    cmd=dk::CmdBufMaker(d).create();
    return bool(cmd);
  }
  uint32_t batches() const { return submissions; }
  BatchStats counters() const { return stats; }
  uint64_t savedBytes() const { return savedVertexBytes; }
  const terrain::UploadCache& gridUploads() const { return gridCache; }
  uint32_t pipelined() const { return overlaps; }
  uint32_t splitCount() const { return splits; }
  uint32_t keptCount() const { return heldImages; }
  uint32_t reuseCount() const { return reusedStates; }
  uint32_t imageReuses() const { return reusedImages; }
  size_t storageBytes() {
    return blockBytes(commands,data,meshStorage,indexStorage,gridStorage,spareCommands,spareData)
           +recorded.bytes+submitted.bytes+spareImages.storageBytes();
  }
  uint32_t layoutReuses() const { return reusedLayouts; }
  uint32_t systemReuses() const { return reusedSystems; }
  bool cacheIndices() const { return !triedIndexStorage || bool(indexStorage); }
  bool retire() {
    if (!pending) return true;
    if (queue.isInErrorState() || frameDone.wait()!=DkResult_Success) return false;
    pending=false;
    submitted.recycle(spareImages);
    return true;
  }
  bool retireTexture(LiveTexture& tex) {
    if (!tex.storage) return true;
    return spareImages.retire(tex.storage,tex.lastBatch==submissions,pending && tex.lastBatch+1==submissions,
      [&](auto& image,bool current) {
        if ((current && !draws) || !(current ? recorded : submitted).keep(image)) return false;
        ++heldImages;
        return true;
      },
      [&](bool current) { return current ? flush() : retire(); });
  }
  // Only one list may be in flight. The next submit retires its fence before
  // the arena, mesh slices, display list or retained textures can be recycled.
  bool deferFrame(bool display=true) {
    if (!cmd || draws || pending) return false;
    if (!triedSpare) {
      triedSpare=true;
      spareCommands=dk::MemBlockMaker(device,commands.getSize()).create();
      spareData=dk::MemBlockMaker(device,capacity).create();
      if (spareCommands && spareData) spareCmd=dk::CmdBufMaker(device).create();
      if (spareCmd) samplers(spareData);
      else { spareData=nullptr; spareCommands=nullptr; }
    }
    if (!spareCmd) return false;
    queue.signalFence(frameDone,true);
    pending=true;
    std::swap(cmd,spareCmd);
    std::swap(commands,spareCommands);
    std::swap(data,spareData);
    std::swap(recorded,submitted);
    if (display) ++overlaps;
    else {
      queue.flush();
      ++splits;
    }
    return true;
  }
  bool split() {
    if (!draws || uiOnly || !spareCmd) return flush();
    if (!flush(false)) return false;
    if (!deferFrame(false)) queue.waitIdle();
    return !queue.isInErrorState();
  }
  // Start a substantial light pass early. The CPU can prepare the main
  // camera in the other arena while the GPU draws the casters.
  bool finishShadows() {
    return draws<BatchLimits::shadowStart || !spareCmd || split();
  }
  // A full-screen movie replaces the offscreen UI. Drop only an unfinished
  // UI list. Uploads, depth draws and scene copies must still be submitted.
  bool beforeMovie() {
    if (!retire()) return false;
    if (!draws || !uiOnly) return flush();
    cmd.clear();
    used=draws=0;
    color=depth=nullptr;
    return true;
  }
  // When presenting, the caller appends the display pass on the same queue
  // and either waits or fences the entire recording arena before reuse.
  bool flush(bool wait=true) {
    if (!retire()) return false;
    if (!draws) return true;
    cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
    queue.submitCommands(cmd.finishList());
    if (wait) {
      queue.waitIdle();
      if (queue.isInErrorState()) return false;
      recorded.recycle(spareImages);
    }
    ++submissions;
    draws=used=0;
    return !queue.isInErrorState();
  }

  // The stencil attachment becomes read-only for this draw. Keep the
  // silhouette in the existing list, before HUD geometry can cover it.
  bool outline(const dk::Image& target,const dk::Image& z,const Program& vertex,
               const Program& pixel,const world::Outlines& selection,const world::Visibility& fog,LiveTexture* shroud) {
    if (!begin(align(sizeof(selection.palette))+256)) return false;
    uiOnly=false;
    const auto colors=put(selection.palette.data(),sizeof(selection.palette));
    auto rows=fog.rows;
    rows[12]=selection.ready() ? 1.f : 0.f;
    rows[13]=shroud ? 1.f : 0.f;
    const auto camera=put(rows.data(),sizeof(rows));
    dk::ImageDescriptor ids{};
    ids.initialize(dk::ImageView(z).setDsSource(DkDsSource_Stencil));
    auto* base=arena;
    const auto imageIndex=draws*Table::images;
    std::memcpy(base+imageIndex*sizeof(ids),&ids,sizeof(ids));
    dk::ImageDescriptor sceneDepth{};
    sceneDepth.initialize(dk::ImageView(z));
    std::memcpy(base+(imageIndex+1)*sizeof(ids),&sceneDepth,sizeof(ids));
    std::memcpy(base+(imageIndex+2)*sizeof(ids),shroud ? &shroud->descriptor : &sceneDepth,sizeof(ids));
    if (shroud) shroud->lastBatch=submissions;
    dk::ImageView dst(target);
    cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image|DkInvalidateFlags_Descriptors);
    cmd.bindRenderTargets({&dst});
    cmd.setViewports(0,{DkViewport{0,0,float(screen::width),float(screen::height),0,1}});
    cmd.setScissors(0,{DkScissor{0,0,screen::width,screen::height}});
    cmd.bindRasterizerState(dk::RasterizerState{}.setCullMode(DkFace_None));
    cmd.bindDepthStencilState(dk::DepthStencilState{}.setDepthTestEnable(false).setDepthWriteEnable(false));
    cmd.bindColorWriteState(dk::ColorWriteState{});
    cmd.bindColorState(dk::ColorState{}.setBlendEnable(0,true));
    cmd.bindBlendStates(0,{dk::BlendState{}.setFactors(DkBlendFactor_SrcAlpha,DkBlendFactor_InvSrcAlpha,
                                                     DkBlendFactor_Zero,DkBlendFactor_One)});
    cmd.bindVtxAttribState(nullptr);
    cmd.bindVtxBufferState(nullptr);
    cmd.bindImageDescriptorSet(arenaGpu,Table::images*Table::count);
    cmd.bindSamplerDescriptorSet(arenaGpu+samplerOffset,Table::samplers);
    cmd.bindShaders(DkStageFlag_GraphicsMask,{&vertex.shader,&pixel.shader});
    cmd.bindUniformBuffers(DkStage_Fragment,0,{colors,camera});
    cmd.bindTextures(DkStage_Fragment,0,{dkMakeTextureHandle(imageIndex,9),dkMakeTextureHandle(imageIndex+1,9),
                                         dkMakeTextureHandle(imageIndex+2,0)});
    cmd.draw(DkPrimitive_Triangles,3,1,0,0);
    color=depth=nullptr;
    ++draws;
    return true;
  }

  // Capture the scene once before the first ocean patch. The following
  // patches must never refract water drawn by an earlier patch.
  bool snapshot(const dk::Image& target,const dk::Image& z,dk::Image& scene,dk::Image& floor) {
    if (!begin(0)) return false;
    uiOnly=false;
    const DkImageRect rect{0,0,0,screen::width,screen::height,1};
    cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
    cmd.copyImage(dk::ImageView(target),rect,dk::ImageView(scene),rect);
    cmd.copyImage(dk::ImageView(z),rect,dk::ImageView(floor),rect);
    cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
    color=depth=nullptr;
    ++draws;
    return true;
  }

  bool upload(LiveTexture& tex,std::span<const uint32_t> pixels,bool moviePlane=false) {
    using F=screen::Format;
    const auto& tf=tex.source.descriptor;
    const unsigned w=tf.size_2d.width+1,h=tf.size_2d.height+1;
    if (pixels.empty() || pixels.size_bytes()>capacity || !begin(align(pixels.size_bytes()))) return false;
    uiOnly=false;
    const unsigned imageBytes=pixels.size_bytes();
    DkImageFormat format=DkImageFormat_RGBA8_Unorm;
    unsigned expected=w*h*4;
    const bool cube=tf.dimension==screen::xe::DataDimension::kCube;
    if (moviePlane) {
      if (cube || tf.format!=F::k_8) return false;
      format=DkImageFormat_R8_Unorm;
      expected=w*h;
    } else if (cube) {
      if (tf.format!=F::k_16_16_16_16_FLOAT || w!=128 || h!=128) return false;
      format=DkImageFormat_RGBA16_Float;
      expected=w*h*8*6;
    } else if (tf.format==F::k_DXT1 || tf.format==F::k_DXT2_3 || tf.format==F::k_DXT4_5) {
      format=tf.format==F::k_DXT1 ? DkImageFormat_RGBA_BC1 :
             tf.format==F::k_DXT2_3 ? DkImageFormat_RGBA_BC2 : DkImageFormat_RGBA_BC3;
      expected=((w+3)/4)*((h+3)/4)*(tf.format==F::k_DXT1 ? 8 : 16);
    }
    if (expected!=imageBytes || (tex.storage && !moviePlane)) return false;
    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setType(cube ? DkImageType_Cubemap : DkImageType_2D)
        .setDimensions(w,h).setFormat(format).initialize(layout);
    const auto size=(layout.getSize()+DK_MEMBLOCK_ALIGNMENT-1)&~(DK_MEMBLOCK_ALIGNMENT-1);
    if (!tex.storage) {
      tex.storage=spareImages.take(size);
      if (tex.storage) ++reusedImages;
      else {
        const auto flags=DkMemBlockFlags_Image|DkMemBlockFlags_GpuCached;
        tex.storage=dk::MemBlockMaker(device,size).setFlags(flags).create();
        if (!tex.storage) {
          spareImages.clear();
          tex.storage=dk::MemBlockMaker(device,size).setFlags(flags).create();
        }
      }
    } else if (tex.storage.getSize()!=size) return false;
    else if (tex.lastBatch==submissions) cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
    if (!tex.storage) return false;
    dk::Image image;
    image.initialize(layout,tex.storage,0);
    const auto payload=put(pixels.data(),imageBytes);
    cmd.copyBufferToImage({payload.addr,0,0},dk::ImageView(image),{0,0,0,w,h,cube ? 6u : 1u});
    cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
    dk::ImageView view(image);
    if (!moviePlane && !cube && format!=DkImageFormat_RGBA8_Unorm && (tf.swizzle>>9)==5)
      view.setSwizzle(DkImageSwizzle_Red,DkImageSwizzle_Green,DkImageSwizzle_Blue,DkImageSwizzle_One);
    tex.descriptor.initialize(view);
    color=depth=nullptr;
    tex.lastBatch=submissions;
    ++draws;
    return true;
  }

  bool submit(const IndexedUpload& src,const DrawSurface& dst,LiveTexture* tex,
              const world::Declaration* decl,TranslatedDraw::Clear clear,
              const dk::ImageDescriptor* second=nullptr,
              std::span<const dk::ImageDescriptor* const> extra={},
              const terrain::Patch* grid=nullptr,bool pixelBank=false,
              const LiveTexture* aux1=nullptr,const LiveTexture* aux2=nullptr) {
    if (!extra.empty() && (!second || (extra.size()!=1 && extra.size()!=3 && extra.size()!=7))) return false;
    auto* mesh=decl ? decl->cached : nullptr;
    const auto* direct=decl && decl->direct && decl->direct->words ? decl->direct : nullptr;
    if ((direct && mesh) || (grid && (direct || mesh || !decl || !decl->tileGrid || decl->indices))) return false;
    const auto& vertices=grid ? grid->vertices : mesh ? mesh->packed : src.vertices;
    const size_t words=direct ? direct->words : vertices.size();
    auto* list=decl ? decl->indices : nullptr;
    const bool resident=list && list->resident;
    const size_t count=resident ? list->source.size()/2 : src.indices.size();
    if (!src.fetch || !words || !count ||
        words>2*1024*1024 || count>65535 ||
        !dst.vertex.shader.isValid() || !dst.pixel.shader.isValid() ||
        (!tex && second) || (tex && !tex->storage)) return false;
    const unsigned vb=words*4, ib=count*2;
    if (!begin((mesh && mesh->resident ? 0 : align(vb))+(resident ? 0 : align(ib))+
               4096+768+(pixelBank ? 4096 : 0))) return false;
    if (decl || (dst.depth && !dst.raster.uiLayer)) uiOnly=false;
    const auto imageSet=arenaGpu,samplerSet=imageSet+samplerOffset;
    DkBufExtents vertexBank{};
    if (decl && decl->bank.source) {
      vertexBank={arenaGpu+used,4096};
      decl->bank.upload(arena+used);
      if (decl->bank.pages!=0xffff) stats.savedPages+=16-std::popcount(decl->bank.pages);
      used+=4096;
    } else vertexBank=put(src.vertexConstants.data(),4096);
    // A flush in begin() invalidates all offsets, so check the batch here.
    DkBufExtents geometry{};
    DkBufExtents indexRange{};
    if (grid && !triedGridStorage) {
      triedGridStorage=true;
      gridStorage=dk::MemBlockMaker(device,terrain::UploadCache::storageBytes).create();
    }
    const bool boundGrid=grid && gridCache.bind(*grid,gridStorage ? gridStorage.getCpuAddr() : nullptr,
                                                submissions,pending);
    if (mesh && !triedMeshStorage) {
      triedMeshStorage=true;
      meshStorage=dk::MemBlockMaker(device,world::MeshCache::storageBytes).create();
    }
    if (boundGrid) {
      const auto address=gridStorage.getGpuAddr()+grid->slot*terrain::UploadCache::stride;
      geometry={address,vb};
      indexRange={address+terrain::UploadCache::vertexBytes,ib};
    } else if (direct) {
      geometry={arenaGpu+used,vb};
      direct->upload(reinterpret_cast<uint32_t*>(arena+used));
      used+=align(vb);
    } else if (mesh && mesh->resident) {
      geometry={mesh->gpu,vb};
      mesh->lastReader=submissions;
      savedVertexBytes+=vb;
    } else if (mesh && mesh->gpu && mesh->batch==submissions) {
      geometry={mesh->gpu,vb};
    } else if (mesh && meshStorage && mesh->writable(submissions,pending)) {
      // The command list being recorded and the single fenced list may
      // still reference an evicted mesh. In that case use the arena below.
      std::memcpy(static_cast<uint8_t*>(meshStorage.getCpuAddr())+mesh->offset,vertices.data(),vb);
      mesh->gpu=meshStorage.getGpuAddr()+mesh->offset;
      mesh->lastReader=submissions;
      mesh->occupied=mesh->resident=true;
      geometry={mesh->gpu,vb};
    } else {
      geometry=put(vertices.data(),vb);
      if (mesh) { mesh->gpu=geometry.addr; mesh->batch=submissions; }
    }
    if (list && !triedIndexStorage) {
      triedIndexStorage=true;
      indexStorage=dk::MemBlockMaker(device,ui::IndexCache::storageBytes).create();
    }
    if (list && indexStorage && (resident || list->writable(submissions,pending))) {
      if (!resident) {
        std::memcpy(static_cast<uint8_t*>(indexStorage.getCpuAddr())+list->offset,src.indices.data(),ib);
        list->occupied=list->resident=true;
      }
      list->reader=submissions;
      indexRange={indexStorage.getGpuAddr()+list->offset,ib};
    } else if (!boundGrid) {
      if (resident) return false;
      indexRange=put(src.indices.data(),ib);
    }
    // begin() may have started a new list. Only share bindings within a
    // continuous run on the same render target, programs and fixed state.
    const bool sameTarget=color==&dst.target && depth==dst.depth;
    const bool sameState=sameTarget && clear==TranslatedDraw::Clear::None &&
                         lastVS==&dst.vertex && lastPS==&dst.pixel && lastRaster==dst.raster;
    const bool packed=decl && !decl->tileGrid;
    const auto* layout=packed ? decl->layout : nullptr;
    const bool sameLayout=sameState && layout && layout==lastLayout;
    const bool sameSystem=sameState && !std::memcmp(systemBytes.data(),dst.system.data(),256);
    const auto primary=decl ? samplerIndex(tex) : 0u;
    const std::array<unsigned,3> samplers{primary,aux1 ? samplerIndex(aux1) : primary,samplerIndex(aux2)};
    // Descriptor objects are stable between uploads. Extra images and
    // multistream ranges need their complete bindings on every draw.
    const DrawBindings bindings{{extra.empty() ? tex : nullptr,second,samplers},
                                packed && decl->buffers==1 ? geometry.addr : 0,indexRange.addr,vb};
    const auto reuse=bindings.reuse(lastBindings,sameState,sameLayout);
    if (tex && !reuse.images) {
      auto* images=arena+draws*Table::images*sizeof(dk::ImageDescriptor);
      auto store=[&](size_t n,const dk::ImageDescriptor& view) {
        std::memcpy(images+n*sizeof(view),&view,sizeof(view));
      };
      store(0,tex->descriptor);
      if (second) store(1,*second);
      for (size_t i=0;i<extra.size();++i) store(2+i,*extra[i]);
    }
    if (tex) tex->lastBatch=submissions;
    NativeVertices native{};
    if (packed && !reuse.vertices && !vertexLayout(*decl,geometry.addr,native,sameLayout)) return false;
    TranslatedDraw draw{
      geometry,indexRange,
      {pixelBank ? put(src.pixelConstants.data(),4096) : vertexBank,
       sameSystem ? lastSystem : put(dst.system.data(),256)},
      imageSet,samplerSet,
      dst.width,dst.height,vertexBank,sameLayout ? lastFetch : put(src.fetch->data(),512),
      dst.raster,second!=nullptr,extra.empty() ? 0u : unsigned(2+extra.size())};
    const Table table{draws,sameTarget,tex!=nullptr,clear,samplers,sameState,sameLayout,sameSystem,
                      !decl || pixelBank,reuse};
    if (!draw.submit(cmd,dst.vertex,dst.pixel,dst.target,dst.depth,packed ? &native : nullptr,&table)) {
      color=depth=nullptr;
      return false;
    }
    if (sameState) ++reusedStates;
    else { lastVS=&dst.vertex; lastPS=&dst.pixel; lastRaster=dst.raster; }
    if (sameLayout) ++reusedLayouts;
    if (sameSystem) ++reusedSystems;
    else std::memcpy(systemBytes.data(),dst.system.data(),256);
    lastLayout=layout;
    lastBindings=bindings;
    stats.imageHits+=reuse.images;
    stats.vertexHits+=reuse.vertices;
    stats.indexHits+=reuse.indices;
    lastSystem=draw.uniforms[1];
    lastFetch=draw.fetch;
    color=&dst.target;
    depth=dst.depth;
    ++draws;
    return true;
  }
};
}  // namespace ra3::gpu
