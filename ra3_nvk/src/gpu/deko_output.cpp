#include "indexed_output.h"
#include "presentation.h"
#include <switch.h>
#include <map>
#include <cstdio>

extern "C" const char* RexSwitchLogDir(void);

namespace ra3::gpu {
namespace {
constexpr uint32_t width=1280,height=720;
constexpr auto directory="romfs:/shaders/";
constexpr auto imageFlags=DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;

struct Programs {
  Program vertex,pixel,fast;
  bool hasFast=false;
  bool generic=false;
};
}  // namespace

struct IndexedOutput::Context {
  dk::UniqueDevice device;
  Presentation presentation;
  std::unique_ptr<Programs[]> programs;
  size_t count=0;
  dk::UniqueMemBlock commands,displays,render,depthStorage,readback,upload;
  dk::UniqueCmdBuf cmd;
  dk::Fence movieDone{};
  bool moviePending=false;
  dk::Image buffers[2],target,depth;
  dk::UniqueSwapchain chain;
  dk::UniqueQueue queue;
  LiveBatch batch;
  std::map<uint64_t,WorldProgram> worldShaders;
  std::map<uint64_t,Program> effectShaders;
  std::array<Program,size_t(world::Pass::Direct)> worldPixels;
  Program solidShadow,waterDetail,waterCoast,waterSky,insetPixel,gammaPixel,clipPixel;
  Program outlineVertex,outlinePixel;
  bool outlineReady=false;
  dk::UniqueMemBlock sceneStorage,floorStorage;
  dk::Image scene,floor;
  dk::ImageDescriptor sceneView{},floorView{};
  dk::UniqueMemBlock mirrorStorage,mirrorZStorage,wakeStorage;
  dk::Image mirror,mirrorZ,wakes;
  dk::ImageDescriptor mirrorView{},wakeView{};
  bool snapshotReady=false,reportedOcean=false;
  dk::UniqueMemBlock clipStorage;
  dk::Image clip;
  bool clipStarted=false;
  struct LightMap {
    dk::UniqueMemBlock storage,depthStorage;
    dk::Image image,depth;
    dk::ImageDescriptor view{};
    bool ready=false;
  };
  LightMap scenery,moving;
  bool worldReady=false;
  std::optional<frame::Target> current,depthKey;

  ~Context() {
    if (healthy()) queue.waitIdle();
  }
  bool healthy() { return queue && !queue.isInErrorState(); }
  // Let the CPU decode the next frame immediately. Only wait when a caller
  // needs the command memory, descriptors or upload buffer again.
  bool retireMovie() {
    if (!moviePending) return true;
    if (!healthy() || movieDone.wait()!=DkResult_Success) return false;
    moviePending=false;
    return true;
  }
  bool begin() {
    if (!batch.retire() || !retireMovie()) return false;
    cmd.clear();
    cmd.addMemory(commands,0,commands.getSize());
    return true;
  }
  bool finish() {
    queue.submitCommands(cmd.finishList());
    queue.waitIdle();
    return healthy();
  }
  bool reserve(dk::UniqueMemBlock& block,uint32_t bytes) {
    if (!block || block.getSize()<bytes)
      block=dk::MemBlockMaker(device,Presentation::aligned(bytes)).create();
    return bool(block);
  }
  bool init(const std::vector<ProgramPair>& names) {
    device=dk::DeviceMaker{}.create();
    if (!device || names.empty() || !presentation.init(device,width,height,directory)) return false;
    presentation.loadMovie(device,directory);
    outlineReady=outlinePixel.load(device,std::string(directory)+"outline.frag.dksh",1) &&
                 outlineVertex.load(device,std::string(directory)+"present.vert.dksh",0);
    if (!solidShadow.load(device,std::string(directory)+"shadow_solid.frag.dksh",1)) return false;
    if (!waterDetail.load(device,std::string(directory)+"water_detail.frag.dksh",1)) return false;
    if (!waterCoast.load(device,std::string(directory)+"water_coast.frag.dksh",1) ||
        !waterSky.load(device,std::string(directory)+"water_sky.frag.dksh",1)) return false;
    constexpr const char* passes[]={"surface","terrain","terrain_overlay","shadow","infantry","team","water","tracks","sprite",
                                    "trail","flash","particle","distort","wake","beam"};
    static_assert(std::size(passes)==size_t(world::Pass::Direct));
    for (size_t i=0;i<std::size(passes);++i)
      if (!worldPixels[i].load(device,std::string(directory)+passes[i]+".frag.dksh",1)) return false;
    worldReady=true;
    count=names.size();
    programs=std::make_unique<Programs[]>(count);
    for (size_t i=0;i<count;++i) {
      auto& item=programs[i];
      const auto& pair=names[i];
      item.generic=pair.generic;
      if (!item.vertex.load(device,directory+pair.vertexFile(),0) ||
          !item.pixel.load(device,directory+ProgramPair::file(pair.pixel,".frag"),1)) return false;
      item.hasFast=item.fast.load(device,directory+ProgramPair::file(pair.pixel,".fast.frag"),1);
    }
    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setDimensions(width,height).setFormat(DkImageFormat_RGBA8_Unorm)
        .setFlags(DkImageFlags_UsageRender|DkImageFlags_UsagePresent|DkImageFlags_Usage2DEngine).initialize(layout);
    const uint32_t stride=(layout.getSize()+layout.getAlignment()-1)&~(layout.getAlignment()-1);
    displays=dk::MemBlockMaker(device,Presentation::aligned(2*stride)).setFlags(imageFlags).create();
    if (!displays) return false;
    for (unsigned i=0;i<2;++i) buffers[i].initialize(layout,displays,i*stride);
    const DkImage* ptrs[]={&buffers[0],&buffers[1]};
    chain=dk::SwapchainMaker(device,nwindowGetDefault(),ptrs,2).create();
    if (!chain || !reserve(commands,65536)) return false;
    cmd=dk::CmdBufMaker(device).create();
    queue=dk::QueueMaker(device).create();
    return cmd && healthy();
  }
  // The light map remains valid until the processor retires its matching matrix.
  bool captureOcean() {
    if (snapshotReady) return true;
    auto allocate=[&](dk::UniqueMemBlock& storage,dk::Image& image,dk::ImageDescriptor& descriptor,DkImageFormat format) {
      if (storage) return true;
      dk::ImageLayout layout;
      dk::ImageLayoutMaker(device).setDimensions(width,height).setFormat(format)
          .setFlags(DkImageFlags_UsageRender).initialize(layout);
      storage=dk::MemBlockMaker(device,Presentation::aligned(layout.getSize())).setFlags(imageFlags).create();
      if (!storage) return false;
      image.initialize(layout,storage,0);
      descriptor.initialize(dk::ImageView(image));
      return true;
    };
    if (!allocate(sceneStorage,scene,sceneView,DkImageFormat_RGBA8_Unorm) ||
        !allocate(floorStorage,floor,floorView,DkImageFormat_Z24S8)) return false;
    snapshotReady=batch.snapshot(target,depth,scene,floor);
    return snapshotReady;
  }
  bool prepareWaterView(bool wake) {
    auto allocate=[&](dk::UniqueMemBlock& storage,dk::Image& image,DkImageFormat format) {
      if (storage) return true;
      dk::ImageLayout layout;
      dk::ImageLayoutMaker(device).setDimensions(world::oceanResolution,world::oceanResolution)
          .setFormat(format).setFlags(DkImageFlags_UsageRender).initialize(layout);
      storage=dk::MemBlockMaker(device,Presentation::aligned(layout.getSize())).setFlags(imageFlags).create();
      if (!storage) return false;
      image.initialize(layout,storage,0);
      return true;
    };
    if (wake) {
      if (!allocate(wakeStorage,wakes,DkImageFormat_RGBA8_Unorm)) return false;
      wakeView.initialize(dk::ImageView(wakes));
    } else {
      if (!allocate(mirrorStorage,mirror,DkImageFormat_RGBA8_Unorm) ||
          !allocate(mirrorZStorage,mirrorZ,DkImageFormat_Z24S8)) return false;
      mirrorView.initialize(dk::ImageView(mirror));
    }
    return true;
  }
  bool prepareLight(LightMap& map,unsigned size) {
    auto allocate=[&](dk::UniqueMemBlock& storage,dk::Image& image,DkImageFormat format) {
      if (storage) return true;
      dk::ImageLayout layout;
      dk::ImageLayoutMaker(device).setDimensions(size,size).setFormat(format)
          .setFlags(DkImageFlags_UsageRender).initialize(layout);
      storage=dk::MemBlockMaker(device,Presentation::aligned(layout.getSize())).setFlags(imageFlags).create();
      if (!storage) return false;
      image.initialize(layout,storage,0);
      return true;
    };
    if (!allocate(map.storage,map.image,DkImageFormat_R32_Float) ||
        !allocate(map.depthStorage,map.depth,DkImageFormat_Z24S8)) return false;
    map.view.initialize(dk::ImageView(map.image));
    return true;
  }
  bool prepareClip() {
    if (clipStorage) return true;
    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setDimensions(width,height).setFormat(DkImageFormat_Z24S8)
        .setFlags(DkImageFlags_UsageRender).initialize(layout);
    clipStorage=dk::MemBlockMaker(device,Presentation::aligned(layout.getSize())).setFlags(imageFlags).create();
    if (!clipStorage) return false;
    clip.initialize(layout,clipStorage,0);
    return true;
  }
  bool clearDepth(float value) {
    if (!current || !depthStorage) return false;
    if (!begin()) return false;
    dk::ImageView color(target),z(depth);
    cmd.bindRenderTargets({&color},&z);
    cmd.setViewports(0,{DkViewport{0,0,float(current->width),float(current->height),0,1}});
    cmd.setScissors(0,{DkScissor{0,0,current->width,current->height}});
    cmd.bindDepthStencilState(dk::DepthStencilState{}.setDepthWriteEnable(true));
    cmd.clearDepthStencil(true,value,0,0);
    return finish();
  }
  bool selectDepth(frame::Target key,bool inBatch=false) {
    if (depthKey==key) return true;
    depthKey.reset();
    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setDimensions(key.width,key.height).setFormat(DkImageFormat_Z24S8)
        .setFlags(DkImageFlags_UsageRender).initialize(layout);
    const uint32_t bytes=Presentation::aligned(layout.getSize());
    if (!depthStorage || depthStorage.getSize()<bytes) {
      if (!batch.retire()) return false;
      depthStorage=dk::MemBlockMaker(device,bytes).setFlags(imageFlags).create();
    }
    if (!depthStorage) return false;
    depth.initialize(layout,depthStorage,0);
    if (!inBatch && !clearDepth(1.f)) return false;
    depthKey=key;
    return true;
  }
  bool select(frame::Target key,bool inBatch=false) {
    if (current==key) {
      if (inBatch) depthKey.reset();
      return true;
    }
    // Until EDRAM aliasing is implemented, start each new target at transparent
    // black. A different tile base must never inherit the last image's pixels.
    current.reset();
    depthKey.reset();
    dk::ImageLayout layout;
    dk::ImageLayoutMaker(device).setDimensions(key.width,key.height).setFormat(DkImageFormat_RGBA8_Unorm)
        .setFlags(DkImageFlags_UsageRender|DkImageFlags_Usage2DEngine).initialize(layout);
    if (!render || render.getSize()<layout.getSize()) {
      if (!batch.retire()) return false;
      render=dk::MemBlockMaker(device,Presentation::aligned(layout.getSize())).setFlags(imageFlags).create();
    }
    if (!render) return false;
    target.initialize(layout,render,0);
    if (inBatch) {
      current=key;
      return true;
    }
    if (!begin()) return false;
    dk::ImageView view(target);
    cmd.bindRenderTargets({&view});
    cmd.setViewports(0,{DkViewport{0,0,float(key.width),float(key.height),0,1}});
    cmd.setScissors(0,{DkScissor{0,0,key.width,key.height}});
    cmd.bindColorWriteState(dk::ColorWriteState{});
    cmd.clearColor(0,DkColorMask_RGBA,0.f,0.f,0.f,0.f);
    if (!finish()) return false;
    current=key;
    return true;
  }
};

IndexedOutput::IndexedOutput()=default;
IndexedOutput::~IndexedOutput()=default;

bool IndexedOutput::Open(const std::vector<ProgramPair>& programs,IndexedStream& stream) {
  if (ctx) return false;
  ctx=std::make_unique<Context>();
  BeginFrame(0);
  return ctx->init(programs) && stream.open(ctx->device,ctx->queue);
}

void IndexedOutput::BeginFrame(uint32_t swaps) {
  // Snapshot once per frame. The settings getter takes the overlay mutex.
  const bool enabled=ra3_setting_short_shaders();
  if (!swaps || shortShaders!=enabled)
    std::fprintf(stderr,"[RA3 options] swaps=%u short_shaders=%u\n",swaps,unsigned(enabled));
  shortShaders=enabled;
}

void IndexedOutput::Close() { ctx.reset(); }
bool IndexedOutput::Healthy() const { return ctx && ctx->healthy(); }
bool IndexedOutput::HasFast(uint32_t id) const {
  return ctx && ctx->programs && id && id<=ctx->count && ctx->programs[id-1].hasFast;
}
std::optional<frame::Target> IndexedOutput::Current() const {
  return Healthy() ? ctx->current : std::nullopt;
}
std::optional<frame::Target> IndexedOutput::CurrentDepth() const {
  return Healthy() ? ctx->depthKey : std::nullopt;
}
bool IndexedOutput::ClearDepth(float value) {
  return Healthy() && ctx->depthKey && ctx->clearDepth(value);
}

bool IndexedOutput::Draw(IndexedStream& stream,uint32_t id,const rex::graphics::RegisterFile& regs,
                         const IndexedUpload& src) {
  if (!ctx || !ctx->healthy() || !id || id>ctx->count) return false;
  if (ctx->programs[id-1].generic!=src.fetch.has_value()) return false;
  auto state=frame::drawState(regs);
  if (!state || !ctx->select(state->target)) return false;
  if (state->depth && !ctx->selectDepth(*state->depth)) return false;
  const auto& shaders=ctx->programs[id-1];
  const bool fast=shaders.hasFast && shortShaders && !state->system[8];
  if (!stream.submit(src,{shaders.vertex,fast ? shaders.fast : shaders.pixel,ctx->target,
                          state->target.width,state->target.height,state->system,state->raster,
                          state->depth ? &ctx->depth : nullptr})) {
    ctx->current.reset();
    return false;
  }
  return true;
}

const IndexedOutput::WorldProgram* IndexedOutput::LookupWorld(const GenericVertex& vs) {
  if (!Healthy() || !ctx->worldReady || !vs.count || vs.count>world::maxAttributes) return nullptr;
  auto& shaders=ctx->worldShaders;
  auto found=shaders.find(vs.key);
  if (found==shaders.end()) {
    if (shaders.size()>=128) return nullptr;
    auto& entry=shaders[vs.key];
    const auto file=directory+ProgramPair::file(vs.key,".gvert");
    const auto mapping=file.substr(0,file.size()-11)+".gmap";
    std::unique_ptr<FILE,decltype(&std::fclose)> f(std::fopen(mapping.c_str(),"rb"),&std::fclose);
    if (!f || std::fread(entry.map.data(),1,vs.count*2,f.get())!=vs.count*2) return nullptr;
    uint8_t tail[7];
    const auto pages=world::NativeBank::pageMask({tail,std::fread(tail,1,sizeof(tail),f.get())});
    if (!pages || std::ferror(f.get()) || !entry.vertex.load(ctx->device,file,0)) return nullptr;
    entry.pages=*pages;
    entry.count=vs.count;
    return &entry;
  }
  return found->second.count==vs.count ? &found->second : nullptr;
}

bool IndexedOutput::Flush() { return Healthy() && ctx->batch.flush(); }
void IndexedOutput::EndShadowFrame(bool keep) {
  if (!ctx) return;
  ctx->moving.ready=false;
  if (!keep) ctx->scenery.ready=false;
}
bool IndexedOutput::Upload(LiveTexture& texture,std::span<const uint32_t> data,bool moviePlane) {
  return Healthy() && ctx->batch.open(ctx->device,ctx->queue) && ctx->batch.upload(texture,data,moviePlane);
}
uint32_t IndexedOutput::Batches() const { return ctx ? ctx->batch.batches() : 0; }
BatchStats IndexedOutput::BatchCounters() const { return ctx ? ctx->batch.counters() : BatchStats{}; }
uint64_t IndexedOutput::SavedVertexBytes() const { return ctx ? ctx->batch.savedBytes() : 0; }
const terrain::UploadCache& IndexedOutput::GridUploads() const {
  static const terrain::UploadCache empty;
  return ctx ? ctx->batch.gridUploads() : empty;
}
uint32_t IndexedOutput::Pipelined() const { return ctx ? ctx->batch.pipelined() : 0; }
uint32_t IndexedOutput::Splits() const { return ctx ? ctx->batch.splitCount() : 0; }
uint32_t IndexedOutput::KeptImages() const { return ctx ? ctx->batch.keptCount() : 0; }
uint32_t IndexedOutput::ReusedStates() const { return ctx ? ctx->batch.reuseCount() : 0; }
uint32_t IndexedOutput::ReusedImages() const { return ctx ? ctx->batch.imageReuses() : 0; }
size_t IndexedOutput::StorageBytes() const {
  if (!ctx) return 0;
  auto& c=*ctx;
  size_t total=c.batch.storageBytes()+c.presentation.storageBytes()+
    blockBytes(c.commands,c.displays,c.render,c.depthStorage,c.readback,c.upload,
               c.sceneStorage,c.floorStorage,c.mirrorStorage,c.mirrorZStorage,c.wakeStorage,c.clipStorage,
               c.scenery.storage,c.scenery.depthStorage,c.moving.storage,c.moving.depthStorage,
               c.solidShadow.code,c.waterDetail.code,c.waterCoast.code,c.waterSky.code,c.insetPixel.code,
               c.gammaPixel.code,c.clipPixel.code,c.outlineVertex.code,c.outlinePixel.code);
  for (auto& item:c.worldShaders) total+=blockBytes(item.second.vertex.code);
  for (auto& item:c.effectShaders) total+=blockBytes(item.second.code);
  for (auto& pixel:c.worldPixels) total+=blockBytes(pixel.code);
  for (size_t i=0;i<c.count;++i) {
    auto& p=c.programs[i];
    total+=blockBytes(p.vertex.code,p.pixel.code,p.fast.code);
  }
  return total;
}
uint32_t IndexedOutput::ReusedLayouts() const { return ctx ? ctx->batch.layoutReuses() : 0; }
uint32_t IndexedOutput::ReusedSystems() const { return ctx ? ctx->batch.systemReuses() : 0; }
bool IndexedOutput::CacheIndices() const { return ctx && ctx->batch.cacheIndices(); }
bool IndexedOutput::RetireTexture(LiveTexture& texture) {
  return Healthy() && ctx->batch.retireTexture(texture);
}

bool IndexedOutput::DrawLayer(uint32_t id,const frame::State& state,const IndexedUpload& src,
                              LiveTexture* atlas,LiveTexture* mask,bool first,const WorldProgram* program,
                              const world::Declaration* declaration,const world::Material* material,LiveTexture* sky,
                              const terrain::Patch* grid,uint64_t pixelKey) {
  if (!Healthy() || !src.fetch || !ctx->batch.open(ctx->device,ctx->queue)) return false;
  if (!program && (!id || id>ctx->count || !ctx->programs[id-1].generic)) return false;
  using Clear=TranslatedDraw::Clear;
  if (material && program && state.target.width==world::oceanTarget &&
      state.target.height==world::oceanTarget && (material->reflects() || material->pass==world::Pass::Wake)) {
    const bool wake=material->pass==world::Pass::Wake;
    if (!atlas || !declaration || !ctx->prepareWaterView(wake)) return false;
    auto system=state.system;
    if (material->pass==world::Pass::Team) system[11]=mask ? 1.f : 0.f;
    const auto& pixel=ctx->worldPixels[size_t(material->pass)];
    return ctx->batch.submit(src,{program->vertex,pixel,wake ? ctx->wakes : ctx->mirror,
      world::oceanResolution,world::oceanResolution,system,state.raster,wake ? nullptr : &ctx->mirrorZ},
      atlas,declaration,first ? (wake ? Clear::Color : Clear::ColorDepth) : Clear::None,
      mask ? &mask->descriptor : nullptr);
  }
  if (program && material && material->shadow()) {
    const bool mobile=state.system[11]>.5f;
    auto& map=mobile ? ctx->moving : ctx->scenery;
    constexpr unsigned size=world::shadowSize;
    if (!declaration || (!map.ready && !ctx->prepareLight(map,size))) return false;
    const auto& pixel=material->solidShadow() ? ctx->solidShadow : ctx->worldPixels[size_t(material->pass)];
    if (!ctx->batch.submit(src,{program->vertex,pixel,map.image,size,size,state.system,state.raster,&map.depth},
            atlas,declaration,map.ready ? Clear::None : Clear::Light)) return false;
    map.ready=true;
    return true;
  }
  const bool solidClip=!material && pixelKey!=screen::videoPixel && ui::solidClip(state);
  if (!atlas && !solidClip && !(program && material && material->water())) return false;
  // A shadow pass writes its own attachments. On a stable main target,
  // the render-target transition barrier orders those writes before sampling.
  if (first && ctx->current==state.target && ctx->moving.ready && !ctx->batch.finishShadows()) return false;
  if (first && ((ctx->current!=state.target && !Flush()) || !ctx->select(state.target,true))) return false;
  if (first) ctx->snapshotReady=ctx->clipStarted=false;
  if (!ctx->current) return false;
  const dk::Image* uiDepth=nullptr;
  auto uiClear=first ? Clear::Color : Clear::None;
  // Leave the UI attachment bound across ordinary text and icon draws.
  // Only masked draws test it. No depth test or target switch per label.
  if (state.raster.uiLayer && (state.raster.uiStencil || ctx->clipStarted)) {
    if (!ctx->prepareClip()) return false;
    uiDepth=&ctx->clip;
    if (!ctx->clipStarted) uiClear=first ? Clear::ColorDepth : Clear::Depth;
  }
  auto submitted=[&](bool ok) {
    if (ok && uiDepth) ctx->clipStarted=true;
    return ok;
  };
  if (solidClip) {
    if (!ctx->clipPixel.shader.isValid() &&
        !ctx->clipPixel.load(ctx->device,std::string(directory)+"empty.frag.dksh",1)) return false;
    const auto& vertex=program ? program->vertex : ctx->programs[id-1].vertex;
    return submitted(ctx->batch.submit(src,{vertex,ctx->clipPixel,ctx->target,width,height,state.system,state.raster,uiDepth},
                                       nullptr,nullptr,uiClear));
  }
  if (program && !material) {
    const bool movie=pixelKey==screen::videoPixel;
    if (movie ? (!mask || !sky) : pixelKey!=ui::gammaPixel) return false;
    auto& pixel=movie ? ctx->insetPixel : ctx->gammaPixel;
    if (!pixel.shader.isValid() && !pixel.load(ctx->device,directory+ProgramPair::file(pixelKey,".frag"),1)) return false;
    const dk::ImageDescriptor* v=movie ? &sky->descriptor : nullptr;
    return submitted(ctx->batch.submit(src,{program->vertex,pixel,ctx->target,width,height,state.system,state.raster,uiDepth},
                             atlas,nullptr,uiClear,movie ? &mask->descriptor : nullptr,
                             std::span(&v,movie ? 1u : 0u),{},true));
  }
  if (program) {
    const bool startDepth=!ctx->depthKey;
    if (!material || !declaration || (startDepth &&
        ((!first && !Flush()) || !ctx->selectDepth(*ctx->current,true)))) return false;
    const auto* pixel=material->pass==world::Pass::Direct ? nullptr : &ctx->worldPixels[size_t(material->pass)];
    auto system=state.system;
    const dk::ImageDescriptor* second=nullptr;
    const dk::ImageDescriptor* extras[7]{};
    const unsigned shadows=unsigned(ctx->scenery.ready)+2*unsigned(ctx->moving.ready);
    unsigned extraCount=0;
    if (material->translated()) {
      // Use the packaged translation, including the game's noise map,
      // opacity mask and separate pixel constants. Some maps reference
      // unresolved auxiliary targets, so retain a diffuse-only path.
      if ((material->textures<2 || mask) && (material->textures<3 || sky)) {
        auto& shader=ctx->effectShaders[pixelKey];
        if (!shader.shader.isValid() && !shader.load(ctx->device,directory+ProgramPair::file(pixelKey,".frag"),1))
          return false;
        pixel=&shader;
        if (mask) second=&mask->descriptor;
        if (sky) extras[extraCount++]=&sky->descriptor;
      } else {
        if (!material->beam()) return false;
        system[11]=pixelKey==0x155F139ECD1FF2A4ull ? 1.f :
                   pixelKey==0x46AF263D2218EAF7ull ? 2.f :
                   pixelKey==0xFDB04BDA9791E827ull || pixelKey==0x6E30F1CF74416B19ull ? 3.f : 0.f;
      }
    } else if (material->terrain()) {
      system[11]=float(shadows);
      second=ctx->scenery.ready ? &ctx->scenery.view : &atlas->descriptor;
      extras[extraCount++]=ctx->moving.ready ? &ctx->moving.view : &atlas->descriptor;
    } else if (material->water() && atlas) {
      pixel=&ctx->waterDetail;
      if (!startDepth && ctx->current->width==width && ctx->current->height==height && ctx->captureOcean()) {
        pixel=sky ? &ctx->waterSky : &ctx->waterCoast;
        second=mask ? &mask->descriptor : &atlas->descriptor;
        system[53]=mask ? 1.f : 0.f;
        system[54]=float(sky ? shadows : shadows&1u);
        extras[0]=&ctx->sceneView;
        extras[1]=&ctx->floorView;
        extras[2]=ctx->scenery.ready ? &ctx->scenery.view : &atlas->descriptor;
        extraCount=3;
        if (sky) {
          extras[extraCount++]=&sky->descriptor;
          extras[extraCount++]=(unsigned(system[55])&1) ? &ctx->mirrorView : &ctx->sceneView;
          extras[extraCount++]=(unsigned(system[55])&2) ? &ctx->wakeView : &ctx->sceneView;
          extras[extraCount++]=ctx->moving.ready ? &ctx->moving.view : &ctx->sceneView;
        }
      }
      if (!ctx->reportedOcean) {
        std::fprintf(stderr,"[RA3 ocean] scene=%u foam=%u sky=%u shadows=%u\n",
            unsigned(extraCount!=0),unsigned(mask!=nullptr),unsigned(extraCount==7),shadows);
        ctx->reportedOcean=true;
      }
    } else if (material->pass==world::Pass::Particle || material->pass==world::Pass::Distort) {
      second=mask ? &mask->descriptor : &atlas->descriptor;
    } else if (material->pass==world::Pass::Team) {
      system[11]=mask ? 1.f : 0.f;
      second=mask ? &mask->descriptor : &atlas->descriptor;
    }
    const auto clear=first ? Clear::ColorDepth : startDepth ? Clear::Depth : Clear::None;
    const bool ok=ctx->batch.submit(src,{program->vertex,*pixel,ctx->target,
                              width,height,system,state.raster,&ctx->depth},atlas,declaration,clear,second,
                              std::span(extras,extraCount),grid,material->translated(),second ? mask : nullptr,
                              material->translated() && extraCount ? sky : nullptr);
    if (!ok && startDepth) ctx->depthKey.reset();
    return ok;
  }
  const auto& p=ctx->programs[id-1];
  const auto& pixel=p.hasFast && !state.system[8] && shortShaders ? p.fast : p.pixel;
  return submitted(ctx->batch.submit(src,{p.vertex,pixel,ctx->target,width,height,state.system,state.raster,uiDepth},
                           atlas,nullptr,uiClear,nullptr,{},{},pixelKey!=screen::bootPixel));
}

bool IndexedOutput::Outline(const world::Outlines& selection,const world::Visibility& fog,LiveTexture* shroud) {
  return Healthy() && ctx->outlineReady && ctx->depthKey && ctx->current &&
         ctx->depthKey->width==width && ctx->depthKey->height==height &&
         ctx->current->width==width && ctx->current->height==height &&
         ctx->batch.outline(ctx->target,ctx->depth,ctx->outlineVertex,ctx->outlinePixel,selection,fog,shroud);
}

bool IndexedOutput::PresentUi(bool gameplay) {
  if (!Healthy()) return false;
  if (!ctx->current || ctx->current->width!=width || ctx->current->height!=height) {
    Flush();
    return false;
  }
  const int slot=ctx->queue.acquireImage(ctx->chain);
  if (slot<0 || slot>=2) { Flush(); return false; }
  // Retire the prior frame before reusing the display list. During play
  // the CPU can then prepare the following frame in a spare arena.
  if (!ctx->batch.flush(false)) { ctx->queue.waitIdle(); return false; }
  if (!ctx->begin()) { ctx->queue.waitIdle(); return false; }
  ctx->presentation.draw(ctx->cmd,slot,ctx->target,ctx->buffers[slot]);
  ctx->queue.submitCommands(ctx->cmd.finishList());
  const bool overlap=(gameplay || ctx->clipStarted) && ctx->batch.deferFrame();
  ctx->queue.presentImage(ctx->chain,slot);
  if (!overlap) ctx->queue.waitIdle();
  return ctx->healthy();
}

std::span<const uint32_t> IndexedOutput::Readback() {
  const auto w=ctx->current->width,h=ctx->current->height;
  if (!ctx->reserve(ctx->readback,w*h*4)) return {};
  if (!ctx->begin()) return {};
  ctx->cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
  ctx->cmd.copyImageToBuffer(dk::ImageView(ctx->target),{0,0,0,w,h,1},{ctx->readback.getGpuAddr(),0,0});
  if (!ctx->finish()) return {};
  return {static_cast<const uint32_t*>(ctx->readback.getCpuAddr()),w*h};
}

// Count the actual pixels of two small offscreen targets per launch. Do
// this outside the hot draw path. No display readback or image file.
void IndexedOutput::InspectMirror(uint32_t frame) {
  constexpr unsigned n=world::oceanResolution;
  if (!Healthy() || !ctx->mirrorStorage || !Flush() ||
      !ctx->reserve(ctx->readback,n*n*4) || !ctx->begin()) return;
  ctx->cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
  ctx->cmd.copyImageToBuffer(dk::ImageView(ctx->mirror),{0,0,0,n,n,1},{ctx->readback.getGpuAddr(),0,0});
  if (!ctx->finish()) return;
  auto* pixels=static_cast<const uint32_t*>(ctx->readback.getCpuAddr());
  unsigned lit=0,covered=0,center=0;
  for (unsigned i=0;i<n*n;++i) {
    const auto p=pixels[i];
    if (p&0xf8f8f8u) {
      ++lit;
      if (i%n>=n/4 && i%n<3*n/4 && i/n>=n/4 && i/n<3*n/4) ++center;
    }
    covered+=(p>>24)>0;
  }
  std::fprintf(stderr,"[RA3 mirror] frame=%u pixels=%u lit=%u covered=%u center_lit=%u\n",
               frame,n*n,lit,covered,center);
}

void IndexedOutput::SampleLayer(const char* layer,uint32_t frame) {
  if (!Flush() || !ctx->current) return;
  auto pixels=Readback();
  if (pixels.empty()) return;
  unsigned lit=0,opaque=0,green=0,changed=0;
  for (auto p:pixels) {
    unsigned r=p&255,g=(p>>8)&255,b=(p>>16)&255;
    lit+=std::max({r,g,b})>8;
    opaque+=(p>>24)==255;
    green+=g>r+60 && g>b+60;
    changed+=(p&0xffffff)!=(pixels[0]&0xffffff);
  }
  std::fprintf(stderr,"[RA3 pixels] %s frame=%u count=%u lit=%u opaque=%u green=%u varied=%u\n",
               layer,frame,unsigned(pixels.size()),lit,opaque,green,changed);
  // Only the game's offscreen render target, at fixed frame numbers. Never
  // read display buffers, movie frames or the system UI. Reuse bounded names.
  const char* dir=RexSwitchLogDir();
  if (!dir || !*dir || ctx->current->width!=width || ctx->current->height!=height ||
      (frame!=320 && frame!=1500 && frame!=300 && frame!=800 && frame!=90 && frame!=450)) return;
  std::vector<uint8_t> rgb(width/4*height/4*3);
  size_t at=0;
  for (unsigned y=2;y<height;y+=4) for (unsigned x=2;x<width;x+=4) {
    const auto p=pixels[y*width+x];
    for (unsigned shift:{0u,8u,16u}) rgb[at++]=uint8_t(p>>shift);
  }
  const auto path=std::string(dir)+"ra3-layer-"+std::to_string(frame)+"-"+layer+".ppm";
  if (auto* f=std::fopen(path.c_str(),"wb")) {
    std::fprintf(f,"P6\n%u %u\n255\n",width/4,height/4);
    const bool wrote=std::fwrite(rgb.data(),1,rgb.size(),f)==rgb.size();
    if (std::fclose(f) || !wrote) std::fprintf(stderr,"[RA3 pixels] incomplete layer sample\n");
  }
}

bool IndexedOutput::BeforeMovie() {
  return Healthy() && ctx->batch.beforeMovie();
}

bool IndexedOutput::PresentMovie(screen::Frame& frame) {
  if (!Healthy() || frame.source!=screen::Source::Video || frame.yuv.size()!=width*height*3/2) return false;
  if (!ctx->presentation.hasMovie()) {
    frame.convert();
    return Present(frame.pixels,width,height);
  }
  dk::ImageLayout layouts[2];
  for (unsigned i=0;i<2;++i)
    dk::ImageLayoutMaker(ctx->device).setDimensions(width>>i,height>>i).setFormat(DkImageFormat_R8_Unorm)
        .setFlags(DkImageFlags_PitchLinear).setPitchStride(width>>i).initialize(layouts[i]);
  const auto ySize=Presentation::aligned(layouts[0].getSize()),uvSize=Presentation::aligned(layouts[1].getSize());
  if (!ctx->retireMovie() || !ctx->reserve(ctx->upload,ySize+2*uvSize)) return false;
  auto* dst=static_cast<uint8_t*>(ctx->upload.getCpuAddr());
  constexpr unsigned n=width*height;
  std::memcpy(dst,frame.yuv.data(),n);
  std::memcpy(dst+ySize,frame.yuv.data()+n,n/4);
  std::memcpy(dst+ySize+uvSize,frame.yuv.data()+n+n/4,n/4);
  dk::Image y;
  Presentation::Movie planes{};
  y.initialize(layouts[0],ctx->upload,0);
  planes.u.initialize(layouts[1],ctx->upload,ySize);
  planes.v.initialize(layouts[1],ctx->upload,ySize+uvSize);
  planes.conversion=frame.matrix.normalized();
  const int slot=ctx->queue.acquireImage(ctx->chain);
  if (slot<0 || slot>=2) return false;
  if (!ctx->begin() ||
      !ctx->presentation.drawPass(ctx->cmd,slot,y,ctx->buffers[slot],width,height,Presentation::Filter::Linear,true,&planes))
    return false;
  ctx->queue.submitCommands(ctx->cmd.finishList());
  ctx->queue.signalFence(ctx->movieDone,true);
  ctx->moviePending=true;
  ctx->queue.presentImage(ctx->chain,slot);
  return ctx->healthy();
}

bool IndexedOutput::Present(std::span<const uint32_t> pixels,uint32_t w,uint32_t h,
                            std::span<uint32_t> capture,int* slotOut) {
  if (!Healthy() || !w || !h || w>1920 || h>1080 || pixels.size()!=w*h) return false;
  if (!capture.empty() && (capture.size()!=width*height ||
      !ctx->reserve(ctx->readback,width*height*4))) return false;
  constexpr uint32_t align=DK_IMAGE_LINEAR_STRIDE_ALIGNMENT;
  const uint32_t pitch=(w*4+align-1)&~(align-1);
  dk::ImageLayout layout;
  dk::ImageLayoutMaker(ctx->device).setDimensions(w,h).setFormat(DkImageFormat_RGBA8_Unorm)
      .setFlags(DkImageFlags_PitchLinear).setPitchStride(pitch).initialize(layout);
  if (!ctx->retireMovie() || !ctx->reserve(ctx->upload,layout.getSize())) return false;
  auto* rows=static_cast<std::byte*>(ctx->upload.getCpuAddr());
  for (uint32_t y=0;y<h;++y) std::memcpy(rows+y*pitch,pixels.data()+y*w,w*4);
  dk::Image image;
  image.initialize(layout,ctx->upload,0);
  const int slot=ctx->queue.acquireImage(ctx->chain);
  if (slot<0 || slot>=2) return false;
  if (!ctx->begin()) return false;
  ctx->presentation.draw(ctx->cmd,slot,image,ctx->buffers[slot]);
  // Optional diagnostic readback before the window takes ownership. The
  // normal swap path never requests this extra copy.
  if (!capture.empty()) {
    ctx->cmd.barrier(DkBarrier_Full,DkInvalidateFlags_Image);
    ctx->cmd.copyImageToBuffer(dk::ImageView(ctx->buffers[slot]),{0,0,0,width,height,1},
                               {ctx->readback.getGpuAddr(),0,0});
  }
  ctx->queue.submitCommands(ctx->cmd.finishList());
  ctx->queue.presentImage(ctx->chain,slot);
  // Serial until the project has per-frame fences for every borrowed upload.
  ctx->queue.waitIdle();
  if (!ctx->healthy()) return false;
  if (slotOut) *slotOut=slot;
  if (!capture.empty()) std::memcpy(capture.data(),ctx->readback.getCpuAddr(),capture.size_bytes());
  return true;
}
}  // namespace ra3::gpu
