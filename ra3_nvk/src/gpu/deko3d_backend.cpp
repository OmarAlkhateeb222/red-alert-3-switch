#include "deko3d_backend.h"
#include <cstdio>
#include <chrono>
#include <malloc.h>
#include <switch.h>

extern "C" const char* RexSwitchLogDir(void);
extern "C" {
extern char* fake_heap_start;
extern char* fake_heap_end;
}

namespace ra3::gpu {
static_assert(!std::is_abstract_v<DekoIndexedProcessor>);

// Two bounded samples alongside the layer images. Only keep the mesh inputs
// and projection needed for a PC replay. No texture or movie data.
static void traceGrid(std::vector<uint32_t>& trace,const IndexedUpload& src,const frame::State& state) {
  if (trace.size()>128*1024 || src.indices.size()>1536) return;
  auto append=[&](const void* data,size_t bytes) {
    const size_t pos=trace.size();
    trace.resize(pos+(bytes+3)/4,0);
    std::memcpy(trace.data()+pos,data,bytes);
  };
  trace.push_back(0x31473352u);
  trace.push_back(uint32_t(src.indices.size()));
  append(state.system.data(),8*4);
  append(src.vertexConstants.data()+119*4,16*4);
  append(src.vertices.data(),src.vertices.size()*4);
  append(src.indices.data(),src.indices.size()*2);
}

static void saveTrace(std::vector<uint32_t>& trace,unsigned frame) {
  if (trace.empty()) return;
  const char* dir=RexSwitchLogDir();
  if (dir && *dir) {
    const auto path=std::string(dir)+"ra3-grid-"+std::to_string(frame)+".bin";
    if (auto* f=std::fopen(path.c_str(),"wb")) {
      const bool ok=std::fwrite(trace.data(),4,trace.size(),f)==trace.size();
      if (std::fclose(f) || !ok) std::fprintf(stderr,"[RA3 grid] incomplete sample\n");
    }
  }
  trace.clear();
}

static void saveIntro(const screen::IntroTiming& intro) {
  const char* dir=RexSwitchLogDir();
  if (!dir || !*dir) return;
  if (auto* f=std::fopen((std::string(dir)+"ra3-intro.log").c_str(),"wb")) {
    std::fprintf(f,"elapsed_ms=%llu\nsecond flips changed\n",(unsigned long long)intro.elapsed);
    for (size_t i=0;i<intro.seconds.size() && i<=intro.elapsed/1000;++i)
      std::fprintf(f,"%zu %u %u\n",i,intro.seconds[i].flips,intro.seconds[i].changes);
    std::fclose(f);
  }
}

static void saveReports(world::Reports& reports) {
  const char* dir=RexSwitchLogDir();
  if (dir && *dir && !reports.pending.empty()) {
    const auto path=std::string(dir)+"ra3-scene.log";
    if (auto* f=std::fopen(path.c_str(),reports.fresh ? "wb" : "ab")) {
      const auto written=std::fwrite(reports.pending.data(),1,reports.pending.size(),f);
      if (!std::fclose(f) && written==reports.pending.size()) {
        reports.saved();
        return;
      }
    }
  }
  // Don't accumulate unbounded output or repeatedly retry a full SD card.
  reports.pending.clear();
  reports.count=world::Reports::limit;
}

DekoIndexedProcessor::DekoIndexedProcessor(rex::graphics::GraphicsSystem* system,
                                           rex::system::KernelState* kernel,IndexedShaders&& shaders,
                                           std::vector<ProgramPair>&& names)
    : IndexedDrawProcessor(system,kernel),programs(std::move(names)) {
  shaders_=std::move(shaders);
}

bool DekoIndexedProcessor::SetupContext() {
  if (opened) return false;
  reportedSwapError=false;
  reportedDraw=reportedPresent=false;
  swaps=images=movies=seenCount=0;
  skipped.clear();
  intro={};
  reports={};
  viewChanged=false;
  insetDraws=insetMisses=gammaDraws=0;
  video.reset();
  repeats=padding=movieChanges=heldCopies=0;
  masked=details=0;
  clipWrites=clipTests=0;
  propDraws=cliffDraws=0;
  rejectedGrids=0;
  light={};
  pacing={};
  // Full target readbacks and SD writes can stall the render thread.
  // Check once per launch, outside the drawing loop.
  traceLayers=false;
  if (const char* dir=RexSwitchLogDir();dir && *dir) {
    if (auto* f=std::fopen((std::string(dir)+"ra3-layers.flag").c_str(),"rb")) {
      traceLayers=true;
      std::fclose(f);
    }
  }
  std::fprintf(stderr,"[RA3 boot] layer tracing=%u\n",unsigned(traceLayers));
  uploads=lightUpdates=infantry=colored=maskMisses=0;
  colorCount=infantryFrames=0;
  haveInfantry=false;
  gridTrace.clear();
  haveWriteMask=haveDetails=haveModels=false;
  scene=overlay::SceneView::All;
  reportedGrid=sampled=false;
  uiDraws=uiFrames=cacheHits=uiMiss=0;
  haveUi=haveWorld=false;
  lastTick=0;
  terrainDraws=modelDraws=worldFrames=shadowDraws=effects=0;
  waterDraws=waterFallbacks=trackDraws=0;
  bolts=lasers=lines=beamFallbacks=beamMisses=0;
  marks=highlightTests=outlined=reflected=0;
  fogFrames=mirrorDraws=wakeDraws=waterMirrors=waterWakes=underwater=0;
  movingCasters=movingFrames=hullDraws=0;
  samplerReuses=0;
  directBytes=0;
  indexHits=indexMisses=0;
  indexBytes=0;
  movingDrawn=false;
  fogReady=fogChecked=false;
  mirror=wakes={};
  mirrorProbes=0;
  probeMirror=false;
  visibility.clear();
  uploadedVisibility.clear();
  outlines={};
  pending.reset();
  opened=output.Open(programs,stream);
  if (opened) {
    // Deko owns the nv service. Borrow it only while the device is alive.
    loadSum=loadPeak=loadSamples=0;
    monitorGpu=R_SUCCEEDED(nvOpen(&gpuControl,"/dev/nvhost-ctrl-gpu"));
    std::fprintf(stderr,"[RA3 boot] texture worker=%u\n",unsigned(textureScan.start()));
  } else {
    std::fprintf(stderr,"[RA3 boot] GPU context failed to open\n");
    stream.close();
    output.Close();
  }
  return opened;
}

void DekoIndexedProcessor::ShutdownContext() {
  if (!opened) return;
  opened=false;
  if (monitorGpu) {
    nvClose(gpuControl);
    monitorGpu=false;
  }
  textureScan.stop();
  if (!reports.pending.empty()) saveReports(reports);
  pending.reset();
  active_vertex_shader_=nullptr;
  active_pixel_shader_=nullptr;
  shaders_.invalidateAddresses();
  vertexBinding_=nullptr;
  bindings_={};
  layouts.clear();
  scratch={};
  output.Flush();
  for (auto& atlas:atlases) atlas={};
  for (auto& plane:insetTextures) plane={};
  shroud={};
  grids={};
  meshes={};
  indices={};
  stream.close();
  output.Close();
}

void DekoIndexedProcessor::compositeOutlines() {
  if (!haveWorld || !(outlines.ready() || fogReady)) return;
  if (output.Outline(outlines,fog,fogReady ? &shroud : nullptr)) {
    outlined+=outlines.ready();
    fogFrames+=fogReady;
  }
  fogReady=false;
  outlines={};
}

void DekoIndexedProcessor::sampleResources(bool world) {
  // Offset the samples from the 60-swap log and the periodic lighting pass.
  // A failed read disables the probe. No GPU waits, clock changes or retries.
  if (world && monitorGpu && swaps%7==3) {
    constexpr uint32_t getLoad=0x80044715;  // NVGPU_GPU_IOCTL_PMU_GET_GPU_LOAD, per mille
    uint32_t load=0;
    if (R_SUCCEEDED(nvIoctl(gpuControl,getLoad,&load)) && load<=1000) {
      loadSum+=load;
      loadPeak=std::max(loadPeak,load);
      ++loadSamples;
    } else {
      nvClose(gpuControl);
      monitorGpu=false;
    }
  }
  if (swaps%60) return;
  if (world || loadSamples)
    std::fprintf(stderr,"[RA3 gpu] swaps=%u samples=%u sum_permille=%u peak_permille=%u active=%u\n",
                 swaps,loadSamples,loadSum,loadPeak,unsigned(monitorGpu));
  loadSum=loadPeak=loadSamples=0;
  if (!world || swaps%240) return;
  size_t textures=blockBytes(shroud.storage);
  for (auto& t:atlases) textures+=blockBytes(t.storage);
  for (auto& t:insetTextures) textures+=blockBytes(t.storage);
  const auto graphics=textures+output.StorageBytes()+stream.storageBytes();
  // hbloader reserves almost the whole process allowance before launch.
  // Report newlib's live allocation separately. Graphics is a subset.
  const auto heap=mallinfo();
  const auto base=reinterpret_cast<uintptr_t>(fake_heap_start);
  const auto end=reinterpret_cast<uintptr_t>(fake_heap_end);
  const size_t limit=base && end>base ? end-base : 0;
  std::fprintf(stderr,"[RA3 memory] swaps=%u heap_kib=%zu arena_kib=%zu limit_kib=%zu graphics_kib=%zu texture_kib=%zu\n",
               swaps,heap.uordblks/1024,heap.arena/1024,limit/1024,graphics/1024,textures/1024);
}

const char* DekoIndexedProcessor::DrawLayer(const std::optional<world::Material>& material) {
  const auto& vertexWords_=vertexWords();
  const auto& regs=*register_file_;
  auto read=[&](uint32_t a,size_t n){return mapPhysicalRead(*memory_,a,n);};
  const IndexedOutput::WorldProgram* program=nullptr;
  world::Declaration native;
  world::DirectVertices direct;
  std::optional<frame::State> state;
  const terrain::Patch* grid=nullptr;
  const bool movie=pixelKey_==screen::videoPixel;
  uint32_t id=0;
  // LiveBatch copies the input before returning. Retain vector capacity.
  auto& src=scratch;
  const auto window=regs.Get<screen::reg::PA_SC_WINDOW_SCISSOR_BR>();
  const bool reflect=material && material->reflects() &&
                     window.br_x==world::oceanTarget && window.br_y==world::oceanTarget;
  const bool wake=material && material->pass==world::Pass::Wake;
  auto& view=wake ? wakes : mirror;
  if (reflect) {
    // Skip unrelated 512-square cameras before decoding or copying a model.
    const unsigned base=regs.Get<screen::reg::SQ_VS_CONST>().base;
    if (base>256) return "water-camera";
    const auto z=regs.Get<float>(rex::graphics::XE_GPU_REG_SHADER_CONSTANT_000_X+4*(base+122)+2);
    if (!(z>.001f && z<1.1f)) return "water-camera";
    if (mirror.reuse) { mirror.seen=true; return "hidden"; }
  }
  if (material) {
    using View=overlay::SceneView;
    if ((scene==View::NoEffects && material->effect()) ||
        (scene==View::ModelsOnly && material->terrain()) ||
        (scene==View::GroundOnly && !(material->pass==world::Pass::Ground)) ||
        (scene==View::NoDetails && material->overlay()) ||
        (scene==View::NoFoliage && (material->cutout || pixelKey_==0xF4CDD1BFDF1562D9ull))) return "hidden";
    state=world::camera(regs,material->pass,reflect);
    if (!state) return "offscreen";
    if (reflect && !state->raster.writeMask) return "hidden";
    if (scene==View::DoubleSided) state->raster.cull=RasterOptions::Cull::None;
    if (scene==View::NoGroundDepth && material->terrain()) state->raster.depthWrite=false;
    auto found=layouts.find(vertexKey_);
    if (found!=layouts.end() && found->second.words==vertexWords_) {
      program=found->second.program;
      native=found->second.declaration;
      native.layout=&found->second.declaration;
    } else {
      const auto vs=GenericVertex::parse(vertexWords_);
      if (!vs) return "parse";
      program=output.LookupWorld(*vs);
      if (!program) return "shader";
      if (!native.bind(vertexWords_,*vs,std::span(program->map).first(2*program->count))) return "layout";
      native.tileGrid=vs->key==world::tileShader;
      native.vertexProgram=vs->key;
      if (layouts.size()<128) layouts.emplace(vertexKey_,Layout{vertexWords_,program,native});
    }
    if (native.tileGrid!=(material->pass==world::Pass::Ground)) return "terrain-pair";
    native.bank.pages=program->pages;
    const bool ocean=native.vertexProgram==world::oceanVertex || native.vertexProgram==world::oceanNoFetch;
    if (ocean!=material->water()) return "water-pair";
    if (ocean) {
      state->system[52]=float(worldFrames%1800)*0.0034906585f;
      const unsigned ps=regs.Get<screen::reg::SQ_PS_CONST>().base;
      if (ps<=256) {
        using namespace rex::graphics;
        const auto* c=&regs[XE_GPU_REG_SHADER_CONSTANT_000_X+4*ps];
        std::memcpy(state->system.data()+56,c+4*123,16);  // eye position
        std::memcpy(state->system.data()+60,c+4*5,16);    // directional light
      }
    } else if (material->pass==world::Pass::Tracks) {
      // Only the sRGB track variant raises sampled RGB to pixel c255.x.
      state->system[11]=pixelKey_==world::spritePixel ? 2.2f : 1.f;
    }
    if (!material->effect() && !material->terrain() && !ocean) native.cache=&meshes;
    native.direct=&direct;
    const bool borrow=!material->terrain() && !ocean && !reflect && !wake && !traceLayers;
    if (!ui::geometry(regs,native,read,src,material->effect() || ocean,material->translated(),
                      material->strips(),material->beam(),
                      borrow || material->shadow() ? &native.bank.source : nullptr,
                      native.cache && !native.tileGrid && output.CacheIndices() ? &indices : nullptr,
                      &native.indices)) return "mesh";
    if (material->terrain() || (ocean && light.reuse())) light.terrain(src.vertexConstants);
    if (material->shadow()) {
      light.caster(native.bank);
      if (scene!=View::FullShadows && world::mobileCaster(pixelKey_)) state->system[11]=1.f;
    }
    if ((reflect || wake) && !view.ready && !view.project(src.vertexConstants,*state,wake))
      return "water-camera";
    if (ocean) {
      const bool reflectedView=mirror.supply(src.vertexConstants,90);
      const bool turbulence=wakes.supply(src.vertexConstants,93);
      state->system[55]=float(unsigned(reflectedView)+2*unsigned(turbulence));
    }
    if (native.tileGrid && !fogChecked) {
      fogChecked=true;
      auto tf=regs.GetTextureFetch(3);
      const bool valid=fog.projection(src.vertexConstants,*state);
      if (valid && world::visibilityPixels(tf,read,visibility)) {
        if (shroud.storage && shroud.source.descriptor.dword_2!=tf.dword_2) {
          if (!output.RetireTexture(shroud)) return "shroud-retire";
          shroud.storage={};
          uploadedVisibility.clear();
        }
        tf.format=screen::Format::k_8;
        shroud.source.descriptor=tf;
        // The game can hold one visibility map for several presentations.
        // Skip the upload and GPU barrier only for exactly matching pixels.
        if (shroud.storage && uploadedVisibility==visibility) fogReady=true;
        else if (output.Upload(shroud,visibility,true)) {
          visibility.swap(uploadedVisibility);
          fogReady=true;
        } else uploadedVisibility.clear();
      }
      if (worldFrames==0 || worldFrames==320 || worldFrames==1500)
        std::fprintf(stderr,"[RA3 fog] map=%ux%u fmt=%u camera=%u ready=%u\n",
                     tf.size_2d.width+1u,tf.size_2d.height+1u,unsigned(regs.GetTextureFetch(3).format),
                     unsigned(valid),unsigned(fogReady));
    }
    if (native.tileGrid && !reportedGrid) {
      const auto c=[&](unsigned n,unsigned lane){return std::bit_cast<float>(src.vertexConstants[4*n+lane]);};
      std::fprintf(stderr,"[RA3 grid] first=%u span=%u c86=%g,%g c108=%g,%g c127=%g z=%g,%g func=%u write=%u\n",
          src.vertices.back(),unsigned(*std::max_element(src.indices.begin(),src.indices.end())),
          c(86,0),c(86,3),c(108,2),c(108,3),c(127,0),state->system[2],state->system[6],
          unsigned(state->raster.depthFunc),unsigned(state->raster.depthWrite));
      reportedGrid=true;
      for (unsigned i:{0u,1u,17u,288u}) {
        const auto* pos=src.vertices.data()+world::cellWords+3*i;
        std::fprintf(stderr,"[RA3 corner] id=%u xyh=%d,%d,%d scale=%d swizzle=%d,%d,%d\n",
                     i,int(int16_t(pos[0]>>16)),int(int16_t(pos[0])),int(int16_t(pos[1]>>16)),
                     int(int16_t(src.vertices[4])),native.attr[5].swizzle[0],native.attr[5].swizzle[1],
                     native.attr[5].swizzle[2]);
      }
    }
    if (native.tileGrid) {
      if (traceLayers && (worldFrames==320 || worldFrames==1500)) traceGrid(gridTrace,src,*state);
      grid=grids.get(src.vertices,src.indices);
      if (!grid && !terrain::expand(src.vertices,src.indices)) {
        if (!rejectedGrids++) std::fprintf(stderr,"[RA3 grid] invalid topology first=%u indices=%u first six=%u,%u,%u,%u,%u,%u\n",
            src.vertices.back(),unsigned(src.indices.size()),src.indices[0],src.indices[1],src.indices[2],
            src.indices.size()>=6 ? src.indices[3] : 0u,src.indices.size()>=6 ? src.indices[4] : 0u,
            src.indices.size()>=6 ? src.indices[5] : 0u);
        return "grid";
      }
    }
    if (material->shadow() && !material->cutout) state->system[8]=0.f;
    if (material->cutout && !state->system[8]) {
      state->system[8]=1.f; state->system[9]=6.f; state->system[10]=.45f;
    }
  } else if (movie || pixelKey_==ui::gammaPixel) {
    const auto vs=GenericVertex::parse(vertexWords_);
    if (!vs || (vs->key!=ui::render2D && !(movie && vs->key==ui::movieVertex))) return "hud-pair";
    program=output.LookupWorld(*vs);
    if (!program || program->count!=3) return "hud-program";
    const auto decl=VertexDeclaration::bind(vertexWords_,*vs,std::span(program->map).first(6),0);
    if (!decl) return "hud-layout";
    if (movie) for (const auto& a:decl->inputs) if (a.slot/3<3) return "hud-input";
    state=ui::state(regs);
    if (!state) return "hud-viewport";
    const bool strip=movie && regs.Get<screen::reg::VGT_DRAW_INITIATOR>().prim_type==
                               screen::xe::PrimitiveType::kTriangleStrip;
    state->raster.strip=strip;
    if (!ui::geometry(regs,*decl,read,src,movie,true,strip)) return "hud-vertices";
  } else {
    auto layout=shaders_.match(active_vertex_shader(),active_pixel_shader());
    if (!layout || !layout->id || layout->id>programs.size() || !layout->declaration ||
        programs[layout->id-1].vertex!=ui::render2D) return "pair";
    id=layout->id;
    state=ui::state(regs);
    if (!state) return "viewport";
    // The texture times diffuse program never reads fragment constants.
    if (!ui::geometry(regs,*layout->declaration,read,src,false,pixelKey_!=screen::bootPixel)) return "vertices";
  }
  // Colour-disabled draws push and pop clip shapes in the Render2D stream.
  if (!material) ui::stencil(regs,state->raster);
  if (state->raster.writeMask) {
    if (!reflect && !wake) haveWriteMask=true;
  } else if (state->raster.uiStencil) {
    if (!state->raster.stencilWrite || !(state->raster.stencilPass || state->raster.stencilFail)) {
      ++masked;
      return "masked";
    }
  } else if (!haveWriteMask) state->raster.writeMask=15;
  else if (!material) { ++masked; return "masked"; }
  // In particular, an opaque depth draw must not evict a color map by
  // fetching its unused t0. Keep both color and team mask pinned for the draw.
  auto acquire=[&](unsigned index,LiveTexture* pinned,LiveTexture* other=nullptr)->LiveTexture* {
    const auto tf=ui::atlasKey(regs.GetTextureFetch(index));
    using F=screen::Format;
    const bool bc=tf.format==F::k_DXT1 || tf.format==F::k_DXT2_3 || tf.format==F::k_DXT4_5;
    if (!tf.base_address || tf.type!=screen::xe::FetchConstantType::kTexture) return nullptr;
    const bool clean=!material && tf.format==F::k_DXT4_5 &&
                     tf.swizzle==screen::xe::XE_GPU_TEXTURE_SWIZZLE_RGBA;
    auto& hint=recentAtlas[(tf.base_address*2654435761u)>>23];
    auto* slot=ui::atlasSlot(atlases,hint,tf,clean,pinned,other);
    if (!slot) return nullptr;
    src.rgba.clear();
    const bool cube=index==4 && material && material->water();
    const bool resident=slot->storage && slot->cleaned==clean;
    if (!((bc || cube) && resident && slot->checked==swaps+1 &&
          !std::memcmp(&tf,&slot->source.descriptor,sizeof(tf)))) {
      const bool stableWorld=bc && material && !material->effect() && !material->water();
      const bool rebound=resident && !cube && ui::sameImage(tf,slot->source.descriptor) &&
                         std::memcmp(&tf,&slot->source.descriptor,sizeof(tf));
      if (cube ? !slot->source.oceanCube(tf,read,src,resident,&textureScan)
               : !slot->source.prepare(tf,read,src,resident,bc,stableWorld ? swaps+1 : 0,&textureScan)) return nullptr;
      samplerReuses+=rebound && src.rgba.empty();
    }
    if (!src.rgba.empty()) {
      if (cube && !waterDraws) {
        unsigned lit=0,peak=0;
        for (size_t i=0;i<src.rgba.size();i+=2) {
          const auto rg=src.rgba[i];
          const unsigned high=std::max({rg&65535u,rg>>16,src.rgba[i+1]&65535u});
          if (high>=0x2400 && high<0x7c00) { ++lit; peak=std::max(peak,high); }
        }
        std::fprintf(stderr,"[RA3 sky] lit=%u peak_fp16=%04x\n",lit,peak);
      }
      if (clean) padding+=ui::clearPadding(src.rgba);
      auto retire=[&](LiveTexture& entry) {
        if (entry.storage && !output.RetireTexture(entry)) return false;
        entry.storage={};
        return true;
      };
      if (!retire(*slot)) return nullptr;
      size_t total=src.rgba.size()*4;
      for (auto& e:atlases) total+=e.cost();
      while (total>128u*1024*1024) {
        LiveTexture* oldest=nullptr;
        for (auto& e:atlases)
          if (&e!=slot && &e!=pinned && &e!=other && e.source.used && (!oldest || e.source.used<oldest->source.used)) oldest=&e;
        if (!oldest) return nullptr;
        total-=oldest->cost();
        if (!retire(*oldest)) return nullptr;
        *oldest={};
      }
      if (!output.Upload(*slot,src.rgba)) { *slot={}; return nullptr; }
      slot->cleaned=clean;
      ++uploads;
    }
    slot->checked=swaps+1;
    slot->source.used=uiDraws+1;
    return slot;
  };
  LiveTexture *slot=nullptr,*mask=nullptr,*sky=nullptr;
  const auto beforeUploads=uploads;
  if (movie) {
    if (!inset.capture(regs,read)) return "hud-planes";
    for (unsigned i=0;i<3;++i) {
      auto& plane=insetTextures[i];
      auto tf=regs.GetTextureFetch(i);
      tf.format=screen::Format::k_8;
      tf.size_2d.height=(i ? 144u : 288u)-1;
      if (plane.storage && plane.source.descriptor.dword_2!=tf.dword_2) {
        if (!output.RetireTexture(plane)) return "hud-flush";
        plane.storage={};
      }
      plane.source.descriptor=tf;
      if (!output.Upload(plane,inset.planes[i],true)) return "hud-upload";
    }
    slot=&insetTextures[0];
    mask=&insetTextures[1];
    sky=&insetTextures[2];
    uploads+=3;
  } else if (material ? !material->solidShadow() : !ui::solidClip(*state)) {
    slot=acquire(material ? material->texture : 0,nullptr);
    if (!slot && !(material && material->water())) return "atlas";
  }
  const bool soldier=material && material->pass==world::Pass::Infantry;
  const bool team=material && material->pass==world::Pass::Team;
  const bool recolor=(soldier || team) && world::recolor(*state);
  if (team && recolor) {
    mask=acquire(5,slot);
    if (!mask) ++maskMisses;
  } else if (material && (material->pass==world::Pass::Particle || material->pass==world::Pass::Distort)) {
    const auto next=regs.GetTextureFetch(material->texture+1);
    const auto& current=slot->source.descriptor;
    if (next.base_address!=current.base_address && next.format==current.format &&
        next.size_2d.width==current.size_2d.width && next.size_2d.height==current.size_2d.height)
      mask=acquire(material->texture+1,slot);
  } else if (material && material->translated()) {
    if (material->textures>=2) mask=acquire(1,slot);
    if (material->textures==3 && mask) sky=acquire(2,slot,mask);
    if (!material->beam() && ((material->textures>=2 && !mask) || (material->textures==3 && !sky)))
      return "aux-texture";
  } else if (material && material->water() && slot) {
    mask=acquire(6,slot);
    sky=acquire(4,slot,mask);
    if (!waterDraws) for (unsigned index:{4u,6u,16u}) {
      const auto t=regs.GetTextureFetch(index);
      std::fprintf(stderr,"[RA3 ocean] t%u %08x %08x %08x %08x %08x %08x\n",
          index,t.dword_0,t.dword_1,t.dword_2,t.dword_3,t.dword_4,t.dword_5);
    }
  }
  if (traceLayers && (soldier || team) && colorCount<teamColors.size()) {
    const auto* c=state->system.data()+52;
    const auto texture=uint32_t(slot->source.descriptor.base_address);
    std::array<uint32_t,5> key{texture,unsigned(soldier)*2+unsigned(recolor)};
    if (recolor) std::memcpy(key.data()+2,c,12);
    const auto end=teamColors.begin()+colorCount;
    if (std::find(teamColors.begin(),end,key)==end) {
      teamColors[colorCount++]=key;
      std::fprintf(stderr,"[RA3 color] frame=%u infantry=%u b128=%u c0=%.3f,%.3f,%.3f diffuse=%x mask=%x skin=%g\n",
          worldFrames,unsigned(soldier),unsigned(recolor),c[0],c[1],c[2],texture,
          mask ? unsigned(mask->source.descriptor.base_address) : 0u,std::bit_cast<float>(src.vertexConstants[127*4]));
    }
  }
  const bool inspect=!reflect && !wake && traceLayers && (worldFrames==320 || worldFrames==1500);
  if (inspect && material && !material->shadow() && light.ground && !haveDetails && !haveModels && !(material->pass==world::Pass::Ground))
    output.SampleLayer("base",worldFrames);
  if (inspect && material && !material->shadow() && haveDetails && !haveModels && !material->terrain())
    output.SampleLayer("detail",worldFrames);
  if (!material && haveWorld && !sampled && inspect) {
    output.SampleLayer("before-ui",worldFrames);
    sampled=true;
  }
  if (!material) compositeOutlines();
  // The pre-water RGBA8 snapshot otherwise contains no way to distinguish
  // shallow hulls from sand. Reserve one alpha value on opaque unit pixels.
  // Leave blended draws, reflections, terrain and selection stencil intact.
  const bool hull=material && pixelKey_==0x82E78FD6D37E0C68ull && !reflect &&
                  state->raster.blend==RasterOptions::Blend::Replace && (state->raster.writeMask&7)==7;
  if (hull) {
    state->system[57]=1.f;
    state->raster.writeMask|=8;
  }
  const bool first=reflect || wake ? !view.ready : !haveUi;
  const bool reusedIndices=native.indices && native.indices->resident;
  if (!output.DrawLayer(id,*state,src,slot,mask,first,program,material ? &native : nullptr,
                       material ? &*material : nullptr,sky,grid,pixelKey_)) {
    output.Flush();
    return "submit";
  }
  if (mask) mask->lastBatch=output.Batches();
  directBytes+=uint64_t(direct.words)*4;
  if (reusedIndices) {
    ++indexHits;
    indexBytes+=native.indices->source.size();
  } else if (native.indices) ++indexMisses;
  if (sky) sky->lastBatch=output.Batches();
  ++uiDraws;
  if (beforeUploads==uploads) ++cacheHits;
  if (reflect || wake) {
    view.ready=view.seen=true;
    if (wake) ++wakeDraws;
    else ++mirrorDraws;
    return wake ? "wake" : "reflection";
  }
  if (pixelKey_==world::underwaterPixel) ++underwater;
  hullDraws+=hull;
  if (material && material->shadow()) {
    if (state->system[11]>.5f) {
      ++movingCasters;
      if (!movingDrawn) ++movingFrames;
      movingDrawn=true;
    } else {
      if (!light.rendered) ++lightUpdates;
      light.rendered=true;
    }
    ++shadowDraws;
    return "shadow";
  }
  if (soldier) { ++infantry; haveInfantry=true; }
  if (recolor && (soldier || mask)) ++colored;
  haveUi=true;
  if (state->raster.uiStencil) {
    if (!state->raster.writeMask) ++clipWrites;
    else ++clipTests;
  }
  if (movie) { ++insetDraws; return "inset"; }
  if (!material && pixelKey_==ui::gammaPixel) ++gammaDraws;
  if (!material) return "ui";
  propDraws+=pixelKey_==world::normalMappedPixel;
  cliffDraws+=pixelKey_==world::terrainObjectPixel;
  if (material->beam()) {
    ++effects;
    if (pixelKey_==0x46AF263D2218EAF7ull || pixelKey_==0x155F139ECD1FF2A4ull) ++bolts;
    else if (material->textures==3 && pixelKey_!=0xE254776EDA8ED657ull) ++lasers;
    else ++lines;
    if ((material->textures>=2 && !mask) || (material->textures==3 && !sky)) {
      ++beamFallbacks;
      return "beam-fallback";
    }
    return "beam";
  }
  if (material->pass==world::Pass::Tracks) { ++trackDraws; return "tracks"; }
  if (material->water()) {
    haveWorld=true;
    if (sky) ++reflected;
    if (sky && (unsigned(state->system[55])&1)) {
      ++waterMirrors;
      if (!probeMirror && !mirror.reuse && mirrorProbes<2 && worldFrames>=(mirrorProbes ? 1500u : 320u)) {
        probeMirror=true;
        const auto& m=mirror.rows;
        const auto& s=state->system;
        std::fprintf(stderr,"[RA3 mirror] eye=%g,%g,%g uvw=%g,%g,%g,%g/%g,%g,%g,%g/%g,%g,%g,%g\n",
                     s[56],s[57],s[58],m[0],m[1],m[2],m[3],m[4],m[5],m[6],m[7],m[8],m[9],m[10],m[11]);
      }
    }
    if (sky && (unsigned(state->system[55])&2)) ++waterWakes;
    ++waterDraws;
    if (!slot) ++waterFallbacks;
    return slot ? "ocean" : "ocean-fallback";
  }
  if (material->effect()) { ++effects; return "effect"; }
  haveWorld=true;
  light.ground|=(material->pass==world::Pass::Ground);
  haveDetails|=material->overlay();
  haveModels|=!material->terrain();
  if (material->overlay()) ++details;
  if (material->terrain()) { ++terrainDraws; return "terrain"; }
  if (state->raster.stencilRef&state->raster.stencilWrite) {
    outlines.mark(state->raster);
    ++marks;
  }
  ++modelDraws;
  return "model";
}

// Save one example per unhandled shader pair. No texture data or GPU
// readbacks, and no extra SD writes between normal performance reports.
void DekoIndexedProcessor::logSkip(const char* reason,unsigned primitive) {
  if (!pixelKey_ || skipped.size()>=128 || reports.count>=world::Reports::limit ||
      !skipped.insert({pixelKey_,vertexKey_}).second) return;
  const auto& regs=*register_file_;
  const auto window=regs.Get<screen::reg::PA_SC_WINDOW_SCISSOR_BR>();
  char line[192];
  const int n=std::snprintf(line,sizeof(line),
      "[RA3 skip] ps=%016llx vs=%016llx result=%s primitive=%u window=%ux%u mask=%x\n",
      (unsigned long long)pixelKey_,(unsigned long long)vertexKey_,reason,primitive,
      unsigned(window.br_x),unsigned(window.br_y),regs.Get<screen::reg::RB_COLOR_MASK>().value&15u);
  if (n>0 && size_t(n)<sizeof(line)) reports.pending.append(line,n);
}

bool DekoIndexedProcessor::CaptureScreen(rex::graphics::xenos::PrimitiveType primitive,
                                         uint32_t count,bool indexed,bool explicitMode) {
  if (!opened) return false;
  const auto& regs=*register_file_;
  const auto& vertexWords_=vertexWords();
  const bool full=screen::candidate(regs,primitive,count,indexed,explicitMode);
  uint64_t vsKey=0;
  if (pixelKey_==world::spritePixel || pixelKey_==screen::bootPixel || pixelKey_==ui::gammaPixel) {
    const auto it=layouts.find(vertexKey_);
    if (it!=layouts.end() && it->second.words==vertexWords_) vsKey=it->second.declaration.vertexProgram;
    else if (const auto vs=GenericVertex::parse(vertexWords_)) vsKey=vs->key;
  }
  const auto material=world::material(pixelKey_,vsKey);
  const bool strips=material && material->strips();
  const bool smallMovie=pixelKey_==screen::videoPixel &&
                        regs.GetTextureFetch(0).size_2d.width+1u!=screen::width;
  const bool extended=strips || pixelKey_==world::spritePixel || smallMovie;
  const bool beam=material && material->beam();
  const bool triangles=ui::candidate(regs,primitive,count,indexed,explicitMode,extended,strips || smallMovie,beam);
  if (!full && !triangles && !strips) {
    if (regs.Get<screen::reg::RB_MODECONTROL>().edram_mode==screen::xe::EdramMode::kColorDepth)
      logSkip("primitive",unsigned(primitive));
    return false;
  }
  if (triangles && !indexed && count==3 && pending.source==screen::Source::None &&
      outlines.color(regs,pixelKey_)) {
    ++highlightTests;
    return true;
  }
  bool captured=false;
  const char* result="other";
  if (full && !extended && (pixelKey_==screen::videoPixel || primitive==screen::xe::PrimitiveType::kQuadList)) {
    captured=pending.capture(regs,pixelKey_,[&](uint32_t a,size_t n) {
      return mapPhysicalRead(*memory_,a,n);
    },video.last);
    result=captured ? "screen" : "texture";
  } else if (triangles && pending.source==screen::Source::None) {
    // Don't decode meshes, textures or diagnostic signatures for redundant
    // shadow draws. The main camera rebuilds its own depth from color draws.
    if (material && material->shadow()) {
      const auto br=regs.Get<screen::reg::PA_SC_WINDOW_SCISSOR_BR>();
      if ((light.reuse() && !world::mobileCaster(pixelKey_)) || scene==overlay::SceneView::NoShadows ||
          br.br_x!=world::shadowSize || br.br_y!=world::shadowSize) return true;
    }
    const auto before=uiDraws;
    result=DrawLayer(material);
    captured=uiDraws!=before || !std::strcmp(result,"hidden") || !std::strcmp(result,"masked");
    if (!captured) ++uiMiss;
    if (smallMovie && !captured) ++insetMisses;
    if (smallMovie && (captured ? insetDraws==1 : insetMisses<=3)) {
      std::fprintf(stderr,"[RA3 inset] result=%s vs=%016llx count=%u win=%08x\n",result,
                   (unsigned long long)vertexKey_,unsigned(count),regs.Get<screen::reg::PA_SC_WINDOW_SCISSOR_BR>().value);
      for (unsigned i=0;i<3;++i) {
        const auto t=regs.GetTextureFetch(i);
        std::fprintf(stderr,"[RA3 inset] t%u %ux%u pitch=%u fmt=%u\n",i,t.size_2d.width+1u,
                     t.size_2d.height+1u,unsigned(t.pitch)*32,unsigned(t.format));
      }
    }
  } else if (strips) result=triangles ? "pending" : "primitive";
  else return false;
  if (!captured && pending.source==screen::Source::None) {
    // Reflection and resolve operations can retain the prior pixel shader.
    // Count only actual scene draws as missing visible weapon effects.
    if (beam && triangles) {
      const auto window=regs.Get<screen::reg::PA_SC_WINDOW_SCISSOR_BR>();
      if (window.br_x==screen::width && window.br_y==screen::height) ++beamMisses;
    }
    logSkip(result,unsigned(primitive));
  }
  if (!traceLayers && !strips) return captured;
  const auto tf=regs.GetTextureFetch(0);
  const auto signature=pixelKey_^std::rotl(vertexKey_,17)^(uint64_t(tf.dword_2)<<16)^
                       (uint64_t(tf.format)<<4)^uint64_t(indexed)^(uint64_t(captured)<<63)^(uint64_t(primitive)<<8);
  auto end=seen.begin()+seenCount;
  if (seenCount<seen.size() && std::find(seen.begin(),end,signature)==end) {
    seen[seenCount++]=signature;
    const auto parsed=GenericVertex::parse(vertexWords_);
    std::fprintf(stderr,"[RA3 draw] %s %u vs=%016llx key=%016llx ps=%016llx result=%s\n",
                 indexed ? "dma" : "auto",unsigned(count),(unsigned long long)vertexKey_,
                 (unsigned long long)(parsed ? parsed->key : 0),(unsigned long long)pixelKey_,result);
    std::fprintf(stderr,"[RA3 draw] t0 %08x %08x %08x %08x %08x %08x\n",
                 tf.dword_0,tf.dword_1,tf.dword_2,tf.dword_3,tf.dword_4,tf.dword_5);
    if (const auto& m=material) {
      const auto t=regs.GetTextureFetch(m->texture);
      std::fprintf(stderr,"[RA3 material] t%u %08x %08x %08x %08x %08x %08x z=%x\n",
                   unsigned(m->texture),t.dword_0,t.dword_1,t.dword_2,t.dword_3,t.dword_4,t.dword_5,
                   regs.Get<screen::reg::RB_DEPTHCONTROL>().value);
      if (strips) std::fprintf(stderr,"[RA3 %s] primitive=%u count=%u result=%s\n",
          m->water() ? "water" : beam ? "beam" : m->translated() ? "effect" : "tracks",unsigned(primitive),count,result);
      if (beam) for (unsigned i=1;i<m->textures;++i) {
        const auto aux=regs.GetTextureFetch(i);
        std::fprintf(stderr,"[RA3 beam] t%u %ux%u fmt=%u swizzle=%x\n",i,aux.size_2d.width+1u,
                     aux.size_2d.height+1u,unsigned(aux.format),unsigned(aux.swizzle));
      }
    }
    if (triangles && pixelKey_!=screen::videoPixel) {
      using namespace rex::graphics;
      std::fprintf(stderr,"[RA3 raster] mask=%x cull=%x depth=%x alpha=%x ref=%g\n",
          regs.Get<reg::RB_COLOR_MASK>().value,regs.Get<reg::PA_SU_SC_MODE_CNTL>().value,
          regs.Get<reg::RB_DEPTHCONTROL>().value,regs.Get<reg::RB_COLORCONTROL>().value,
          regs.Get<float>(XE_GPU_REG_RB_ALPHA_REF));
      std::fprintf(stderr,"[RA3 state] sc=%08x/%08x win=%08x/%08x vp=%.1f,%.1f,%.1f,%.1f blend=%08x base=%x dma=%08x\n",
        regs.Get<reg::PA_SC_SCREEN_SCISSOR_TL>().value,regs.Get<reg::PA_SC_SCREEN_SCISSOR_BR>().value,
        regs.Get<reg::PA_SC_WINDOW_SCISSOR_TL>().value,regs.Get<reg::PA_SC_WINDOW_SCISSOR_BR>().value,
        regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_XSCALE),regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_YSCALE),
        regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_XOFFSET),regs.Get<float>(XE_GPU_REG_PA_CL_VPORT_YOFFSET),
        regs.Get<reg::RB_BLENDCONTROL>().value,regs.Get<reg::VGT_INDX_OFFSET>().value,regs.Get<reg::VGT_DMA_SIZE>().value);
      if (parsed) for (unsigned i=0;i<parsed->count;++i) {
        const unsigned at=3*parsed->fetches[i].instruction;
        const auto f=std::bit_cast<ucode::VertexFetchInstruction>(
            std::array<uint32_t,3>{vertexWords_[at],vertexWords_[at+1],vertexWords_[at+2]});
        const unsigned slot=f.fetch_constant_index();
        const auto vf=regs.GetVertexFetch(slot);
        std::fprintf(stderr,"[RA3 input] r%u mask=%x slot=%u type=%u words=%u fetch=%08x %08x %08x\n",
            unsigned(f.dest()),unsigned(parsed->fetches[i].mask),slot,unsigned(vf.type),unsigned(vf.size),
            vertexWords_[at],vertexWords_[at+1],vertexWords_[at+2]);
      }
    }
    std::fflush(stderr);
  }
  return captured;
}

bool DekoIndexedProcessor::SubmitIndexed(uint32_t id,IndexedUpload&& upload) {
  if (!opened || !register_file_) return false;
  if (haveUi || !output.Draw(stream,id,*register_file_,upload)) return false;
  if (!reportedDraw) {
    std::fprintf(stderr,"[RA3 boot] first indexed draw, program %u\n",unsigned(id));
    reportedDraw=true;
  }
  return true;
}

bool DekoIndexedProcessor::IssueCopy() {
  return !haveUi && opened && register_file_ && memory_ && output.Copy(*register_file_,*memory_);
}

void DekoIndexedProcessor::IssueSwap(uint32_t front,uint32_t width,uint32_t height) {
  if (!opened || !register_file_ || !memory_) return;
  if (!gridTrace.empty()) saveTrace(gridTrace,worldFrames);
  const bool presentUi=pending.source==screen::Source::None && haveUi &&
                       width==screen::width && height==screen::height;
  const bool fullMovie=pending.source==screen::Source::Video && !haveWorld &&
                       width==screen::width && height==screen::height;
  if (!presentUi && !(fullMovie ? output.BeforeMovie() : output.Flush())) {
    outlines={};
    light={};
    mirror=wakes={};
    fogChecked=fogReady=false;
    pacing.reset();
    output.EndShadowFrame();
    std::fprintf(stderr,"[RA3 boot] batch flush failed\n");
    pending.reset();
    sampled=haveInfantry=haveDetails=haveModels=false;
    video.reset();
    haveUi=haveWorld=false;
    return;
  }
  const auto kind=pending.source;
  using namespace std::chrono;
  bool presentedWorld=false;
  if (kind!=screen::Source::Video) video.reset();
  bool ok=false;
  if (kind!=screen::Source::None && width==screen::width && height==screen::height) {
    if (kind==screen::Source::Video) {
      const bool menu=ra3::overlay::IsOpen();
      const bool changed=!video.matches(pending);
      heldCopies+=pending.repeated;
      if (!menu && !changed && video.held<4) {
        ++video.held;
        ++repeats;
        ok=true;
      } else {
        video.restore(pending);
        ok=output.PresentMovie(pending);
        if (ok && changed && !menu) ++movieChanges;
        if (ok && !menu) video.remember(pending);
        else video.reset();
      }
      if (ok && !menu && !intro.saved)
        intro.frame(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count(),changed);
    } else ok=output.Present(pending.pixels,width,height);
    if (ok && kind==screen::Source::Image && !images++)
      std::fprintf(stderr,"[RA3 boot] first 720p image presented\n");
    if (ok && kind==screen::Source::Video && !movies++)
      std::fprintf(stderr,"[RA3 boot] first three-plane movie frame presented\n");
  } else if (presentUi) {
    compositeOutlines();
    if (probeMirror) {
      output.InspectMirror(worldFrames);
      ++mirrorProbes;
    }
    if (traceLayers) {
      if (haveInfantry && (++infantryFrames==90 || infantryFrames==450))
        output.SampleLayer("infantry",infantryFrames);
      if (sampled || (haveWorld && (worldFrames==320 || worldFrames==1500)))
        output.SampleLayer("world+ui",worldFrames);
      else if (!haveWorld && (uiFrames==300 || uiFrames==800 || uiFrames==1200))
        output.SampleLayer("menu",uiFrames);
    }
    ok=output.PresentUi(haveWorld);
    if (ok && !haveWorld && intro.menu()) saveIntro(intro);
    presentedWorld=ok && haveWorld;
    if (presentedWorld) ++worldFrames;
    if (ok && !uiFrames++) std::fprintf(stderr,"[RA3 boot] first Render2D frame presented\n");
  } else {
    video.reset();
    ok=output.Swap(*register_file_,*memory_,front,width,height);
  }
  if (presentedWorld)
    pacing.presented(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count(),light.rendered);
  else pacing.reset();
  pending.reset();
  sampled=false;
  probeMirror=false;
  outlines={};
  haveInfantry=haveDetails=haveModels=false;
  const auto choice=overlay::CurrentScene();
  if (presentedWorld && choice==scene) mirror.advance(pacing.busy);
  else mirror={};
  wakes={};
  fogChecked=fogReady=false;
  movingDrawn=false;
  const bool keep=light.advance(ok && haveWorld && choice==scene &&
                     scene!=overlay::SceneView::NoShadows && scene!=overlay::SceneView::FullShadows,pacing.busy);
  output.EndShadowFrame(keep);
  if (choice!=scene) {
    pacing.reset();
    scene=choice;
    viewChanged=true;
    std::fprintf(stderr,"[RA3 view] scene=%u at frame=%u\n",unsigned(scene),worldFrames);
  }
  haveUi=haveWorld=false;
  ++swaps;
  output.BeginFrame(swaps);
  sampleResources(presentedWorld);
  if ((swaps%60)==0 || swaps==1) {
    const uint64_t now=duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    const auto& w=pacing.window;
    const auto& tiles=output.GridUploads();
    const auto batch=output.BatchCounters();
    char row[2048];
    const auto n=std::snprintf(row,sizeof(row),
                 "[RA3 layers] frames=%u draws=%u hits=%u missed=%u interval_ms=%llu "
                 "grid_hits=%u insets=%u inset_miss=%u gamma=%u marks=%u highlight_tests=%u outlines=%u sky=%u\n"
                 "[RA3 scene] frames=%u terrain=%u models=%u batches=%u padding=%u repeats=%u masked=%u details=%u bad_grid=%u effects=%u shadow=%u water=%u fallback=%u tracks=%u\n"
                 "[RA3 perf] uploads=%u lights=%u infantry=%u recolor=%u missing_masks=%u "
                 "bolts=%u lasers=%u lines=%u beam_fallback=%u beam_miss=%u "
                 "clip_writes=%u clip_tests=%u pipelined=%u props=%u cliffs=%u "
                 "video=%u changes=%u held_copies_saved=%u busy=%u mesh_hits=%u "
                 "large_hits=%u mesh_misses=%u resident_kib=%llu "
                 "moving_casters=%u moving_frames=%u hull_draws=%u "
                 "splits=%u kept_images=%u reused_states=%u "
                 "draw_limit=%u byte_limit=%u same_tex=%u same_vb=%u same_ib=%u const_kib=%llu "
                 "sampler_reuses=%u image_reuses=%u direct_kib=%llu "
                 "index_hits=%u index_misses=%u index_bypass=%u index_kib=%llu layout_hits=%u system_hits=%u "
                 "shader_hits=%u shader_misses=%u "
                 "grid_reuses=%u grid_uploads=%u grid_bypasses=%u grid_kib=%llu "
                 "fog=%u mirror=%u wakes=%u water_mirror=%u water_wakes=%u underwater=%u "
                 "max_us=%llu ge50=%u ge100=%u light_n=%u light_us=%llu other_n=%u other_us=%llu\n",
                 uiFrames,uiDraws,cacheHits,uiMiss,(unsigned long long)(lastTick ? now-lastTick : 0),
                 grids.hits,insetDraws,insetMisses,gammaDraws,marks,highlightTests,outlined,reflected,
                 worldFrames,terrainDraws,modelDraws,output.Batches(),padding,repeats,masked,details,rejectedGrids,effects,shadowDraws,
                 waterDraws,waterFallbacks,trackDraws,
                 uploads,lightUpdates,infantry,colored,maskMisses,
                 bolts,lasers,lines,beamFallbacks,beamMisses,
                 clipWrites,clipTests,output.Pipelined(),propDraws,cliffDraws,
                 movies,movieChanges,heldCopies,unsigned(pacing.busy),meshes.hits,
                 meshes.largeHits,meshes.misses,(unsigned long long)(output.SavedVertexBytes()/1024),
                 movingCasters,movingFrames,hullDraws,
                 output.Splits(),output.KeptImages(),output.ReusedStates(),
                 batch.drawLimit,batch.byteLimit,batch.imageHits,batch.vertexHits,batch.indexHits,
                 (unsigned long long)(batch.savedPages/4),
                 samplerReuses,output.ReusedImages(),(unsigned long long)(directBytes/1024),
                 indexHits,indexMisses,indices.bypasses,(unsigned long long)(indexBytes/1024),
                 output.ReusedLayouts(),output.ReusedSystems(),
                 bindings_[0].hits+bindings_[1].hits,bindings_[0].misses+bindings_[1].misses,
                 tiles.hits,tiles.uploads,tiles.bypasses,(unsigned long long)(tiles.savedBytes/1024),
                 fogFrames,mirrorDraws,wakeDraws,waterMirrors,waterWakes,underwater,
                 (unsigned long long)w.longest,w.over50,w.over100,w.lights,(unsigned long long)w.lightUs,
                 w.others,(unsigned long long)w.otherUs);
    if (n>0 && size_t(n)<sizeof(row)) {
      std::fputs(row,stderr);
      if (viewChanged && reports.count<world::Reports::limit)
        reports.pending+="[RA3 view] scene="+std::to_string(unsigned(scene))+"\n";
      viewChanged=false;
      if (reports.push({row,size_t(n)})) saveReports(reports);
    }
    pacing.window={};
    lastTick=now;
    const auto f=register_file_->GetTextureFetch(0);
    const auto& scans=textureScan.stats;
    std::fprintf(stderr,"[RA3 parallel] swaps=%u assisted=%llu reclaimed=%llu splitKiB=%llu splitUs=%llu serialKiB=%llu serialUs=%llu\n",
                 swaps,(unsigned long long)scans.assisted,(unsigned long long)scans.reclaimed,
                 (unsigned long long)(scans.splitBytes/1024),(unsigned long long)scans.splitUs,
                 (unsigned long long)(scans.serialBytes/1024),(unsigned long long)scans.serialUs);
    std::fprintf(stderr,"[RA3 flip] swaps=%u images=%u video=%u front=%08x %08x %08x %08x %08x %08x\n",
                 swaps,images,movies,f.dword_0,f.dword_1,f.dword_2,f.dword_3,f.dword_4,f.dword_5);
    std::fflush(stderr);
  }
  if (ok && !reportedPresent) {
    std::fprintf(stderr,"[RA3 boot] first front buffer presented (%ux%u)\n",unsigned(width),unsigned(height));
    reportedPresent=true;
  }
  if (!ok && !reportedSwapError)
    std::fprintf(stderr,"deko3d: failed front buffer %08x (%ux%u)\n",unsigned(front),unsigned(width),unsigned(height));
  reportedSwapError=!ok;
}
}  // namespace ra3::gpu
