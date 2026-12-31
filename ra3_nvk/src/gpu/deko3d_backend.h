#pragma once

#include "xenos_processor.h"
#include "indexed_output.h"
#include "screen_draw.h"
#include "ui_draw.h"
#include <map>
#include <set>
#include "../../switch/host/include/rex/ra3_overlay.h"

namespace ra3::gpu {
class DekoIndexedProcessor final : public IndexedDrawProcessor {
  std::vector<ProgramPair> programs;
  IndexedOutput output;
  IndexedStream stream;
  screen::Frame pending;
  screen::MovieHistory video;
  screen::Inset inset;
  std::array<LiveTexture,3> insetTextures{};
  uint32_t insetDraws=0,insetMisses=0,gammaDraws=0;
  terrain::Cache grids;
  world::MeshCache meshes;
  ui::IndexCache indices;
  ui::TextureScan textureScan;
  uint32_t gpuControl=0,loadSum=0,loadPeak=0,loadSamples=0;
  bool monitorGpu=false;
  void sampleResources(bool world);
  uint32_t indexHits=0,indexMisses=0;
  uint64_t indexBytes=0;
  screen::IntroTiming intro;
  uint32_t repeats=0,padding=0,movieChanges=0,heldCopies=0;
  uint32_t masked=0,details=0;
  uint32_t clipWrites=0,clipTests=0;
  uint32_t propDraws=0,cliffDraws=0;
  uint32_t rejectedGrids=0,effects=0,shadowDraws=0;
  uint32_t waterDraws=0,waterFallbacks=0,trackDraws=0;
  uint32_t bolts=0,lasers=0,lines=0,beamFallbacks=0,beamMisses=0;
  uint32_t uploads=0,lightUpdates=0,infantry=0,colored=0,maskMisses=0;
  world::LightHistory light;
  uint32_t movingCasters=0,movingFrames=0,hullDraws=0;
  uint32_t samplerReuses=0;
  uint64_t directBytes=0;
  bool movingDrawn=false;
  world::Outlines outlines;
  world::WaterView mirror,wakes;
  unsigned mirrorProbes=0;
  bool probeMirror=false;
  world::Visibility fog;
  LiveTexture shroud;
  std::vector<uint32_t> visibility,uploadedVisibility;
  bool fogReady=false,fogChecked=false;
  uint32_t fogFrames=0,mirrorDraws=0,wakeDraws=0,waterMirrors=0,waterWakes=0,underwater=0;
  uint32_t marks=0,highlightTests=0,outlined=0,reflected=0;
  void compositeOutlines();
  world::Pacing pacing;
  world::Reports reports;
  bool viewChanged=false;
  bool traceLayers=false;
  // Each patched fetch layout needs its own declaration, even for a shared program.
  struct Layout {
    std::vector<uint32_t> words;
    const IndexedOutput::WorldProgram* program;
    world::Declaration declaration;
  };
  std::map<uint64_t,Layout> layouts;
  IndexedUpload scratch{};
  std::array<std::array<uint32_t,5>,48> teamColors{};
  unsigned colorCount=0,infantryFrames=0;
  bool haveInfantry=false;
  std::vector<uint32_t> gridTrace;
  bool haveWriteMask=false,haveDetails=false,haveModels=false;
  overlay::SceneView scene=overlay::SceneView::All;
  bool sampled=false,reportedGrid=false;
  std::array<LiveTexture,192> atlases{};
  std::array<uint8_t,512> recentAtlas{};
  std::array<uint64_t,256> seen{};
  std::set<std::pair<uint64_t,uint64_t>> skipped;
  void logSkip(const char* reason,unsigned primitive);
  uint32_t uiDraws=0,uiFrames=0,cacheHits=0,uiMiss=0;
  uint64_t lastTick=0;
  bool haveUi=false;
  uint32_t terrainDraws=0,modelDraws=0,worldFrames=0;
  bool haveWorld=false;
  const char* DrawLayer(const std::optional<world::Material>& material);
  size_t seenCount=0;
  uint32_t swaps=0,images=0,movies=0;
  bool CaptureScreen(rex::graphics::xenos::PrimitiveType,uint32_t,bool,bool) override;
  bool opened = false;
  bool reportedSwapError = false;
  bool reportedDraw = false;
  bool reportedPresent = false;
 public:
  DekoIndexedProcessor(rex::graphics::GraphicsSystem* system,rex::system::KernelState* kernel,
                       IndexedShaders&& shaders,std::vector<ProgramPair>&& names);
  bool SetupContext() override;
  void ShutdownContext() override;
  bool SubmitIndexed(uint32_t id,IndexedUpload&& upload) override;
  bool IssueCopy() override;
  void IssueSwap(uint32_t front,uint32_t width,uint32_t height) override;
};
}  // namespace ra3::gpu
