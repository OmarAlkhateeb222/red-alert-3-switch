#pragma once
#include "renderer_checks.h"
#include "indexed_output.h"

namespace renderer {
class SwitchBackend {
  ra3::gpu::IndexedOutput output;
  ra3::gpu::IndexedStream stream;
  std::array<uint32_t,32*32> background{};
 public:
  ~SwitchBackend() { stream.close(); output.Close(); }
  bool open(const std::vector<ra3::gpu::ProgramPair>& names) {
    background.fill(0xff362519u);
    return output.Open(names,stream);
  }
  bool fast() const { return output.HasFast(1); }
  bool bootFast() const { return output.HasFast(2); }
  bool uiFast() const { return output.HasFast(3) && output.HasFast(4) && output.HasFast(5); }
  bool depthFast() const { return output.HasFast(6) && output.HasFast(7); }
  bool healthy() const { return output.Healthy(); }
  bool status() { return output.Present(background,32,32); }
  bool draw(const RegisterFile& regs,const IndexedUpload& src,uint32_t id) {
    return output.Draw(stream,id,regs,src);
  }
  bool copy(const RegisterFile& regs,Memory& mem) {
    return output.Copy(regs,mem);
  }
  bool swap(const RegisterFile& regs,Memory& mem,uint32_t address,uint32_t w,uint32_t h,
            std::span<uint32_t> pixels,int& slot) {
    return output.Swap(regs,mem,address,w,h,pixels,&slot);
  }
  bool display(Sweep<SwitchBackend>& sweep,[[maybe_unused]] bool layers,[[maybe_unused]] bool scene) {
    if (ra3::overlay::IsOpen()) return status();
#ifdef RA3_EFFECT_TEST
    if (scene && sweep.report.scene) return output.Present(sweep.scene,W,H);
    if (layers && sweep.report.layers) return output.Present(sweep.panels,W,H);
#endif
    if (!sweep.report.pattern) return status();
    // Animate a small marker in the same tiled front buffer. The rest of the
    // picture remains the last verified GPU resolve, including the white ring.
    unsigned x0=(armTicksToNs(armGetSystemTick())/6000000)%(W-16);
    for (unsigned y=H-20;y<H-10;++y) for (unsigned x=0;x<W;++x) {
      const auto word=std::byteswap(x>=x0 && x<x0+16 ? 0xffffffffu : expectedPixel(x,y));
      const auto offset=texture_util::GetTiledOffset2D(x,y,W+64,2);
      std::memcpy(sweep.memory.bytes.data()+offset,&word,4);
    }
    return output.Swap(sweep.r,sweep.memory,Memory::base,W,H);
  }
};
}  // namespace renderer
