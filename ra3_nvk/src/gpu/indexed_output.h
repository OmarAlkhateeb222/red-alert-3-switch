#pragma once
#include "indexed_stream.h"
#include "indexed_catalog.h"
#include "framebuffer.h"
#include "live_batch.h"

namespace ra3::gpu {
// SDK and standalone renderer use the same output. Memory supplies the checked
// physical mappings. The standalone diagnostic maps only its private fixture.
class IndexedOutput {
  struct Context;
  std::unique_ptr<Context> ctx;
  bool shortShaders=false;
  std::optional<frame::Target> Current() const;
  std::optional<frame::Target> CurrentDepth() const;
  bool ClearDepth(float value);
  std::span<const uint32_t> Readback();
 public:
  IndexedOutput();
  ~IndexedOutput();
  bool Open(const std::vector<ProgramPair>& programs,IndexedStream& stream);
  void BeginFrame(uint32_t swaps);
  void Close();
  bool Healthy() const;
  bool PresentMovie(screen::Frame& frame);
  struct WorldProgram {
    std::array<uint8_t,2*world::maxAttributes> map{};
    Program vertex;
    unsigned count=0;
    uint16_t pages=0xffff;
  };
  const WorldProgram* LookupWorld(const GenericVertex& vs);
  void EndShadowFrame(bool keep=false);
  bool Upload(LiveTexture& texture,std::span<const uint32_t> data,bool moviePlane=false);
  bool DrawLayer(uint32_t id,const frame::State& state,const IndexedUpload& src,
                 LiveTexture* atlas,LiveTexture* mask,bool first,const WorldProgram* program,
                 const world::Declaration* declaration,const world::Material* material,LiveTexture* sky,
                 const terrain::Patch* grid,uint64_t pixelKey);
  bool Flush();
  bool BeforeMovie();
  void SampleLayer(const char* layer,uint32_t frame);
  uint32_t Batches() const;
  BatchStats BatchCounters() const;
  uint64_t SavedVertexBytes() const;
  const terrain::UploadCache& GridUploads() const;
  void InspectMirror(uint32_t frame);
  bool RetireTexture(LiveTexture& texture);
  uint32_t Splits() const;
  uint32_t KeptImages() const;
  uint32_t ReusedStates() const;
  uint32_t ReusedImages() const;
  size_t StorageBytes() const;
  uint32_t ReusedLayouts() const;
  uint32_t ReusedSystems() const;
  bool CacheIndices() const;
  bool PresentUi(bool gameplay);
  uint32_t Pipelined() const;
  bool Outline(const world::Outlines& selection,const world::Visibility& fog,LiveTexture* shroud);
  bool HasFast(uint32_t id) const;
  bool Draw(IndexedStream& stream,uint32_t id,const rex::graphics::RegisterFile& regs,const IndexedUpload& src);
  bool Present(std::span<const uint32_t> rgba,uint32_t w,uint32_t h,
               std::span<uint32_t> capture={},int* slot=nullptr);

  template<class Memory>
  bool Copy(const rex::graphics::RegisterFile& regs,Memory& memory) {
    auto target=Current();
    if (!target) return false;
    return frame::resolve(regs,*target,memory,[this]{return Readback();},
                          CurrentDepth(),[this](float z){return ClearDepth(z);});
  }

  template<class Memory>
  bool Swap(const rex::graphics::RegisterFile& regs,Memory& memory,
            uint32_t front,uint32_t w,uint32_t h,std::span<uint32_t> capture={},int* slot=nullptr) {
    if (!Healthy()) return false;
    auto pixels=frame::front(regs,front,w,h,[&](uint32_t a,size_t n){return mapPhysicalRead(memory,a,n);});
    return pixels && Present(*pixels,w,h,capture,slot);
  }
};
}  // namespace ra3::gpu
