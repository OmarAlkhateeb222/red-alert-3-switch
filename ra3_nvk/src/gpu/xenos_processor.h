#pragma once

#include <rex/graphics/command_processor.h>
#include "indexed_shaders.h"

namespace ra3::gpu {
// Shared entry point for a deko3D backend. The shader owner selects a layout
// only for a known position/UV shader pair and compatible render state.
class IndexedDrawProcessor : public rex::graphics::CommandProcessor {
  unsigned reportedShaderMisses_ = 0;
 protected:
  using CommandProcessor::CommandProcessor;
  IndexedShaders shaders_;
  struct Binding {
    std::vector<uint32_t> guest,native;
    rex::graphics::Shader* shader=nullptr;
    uint64_t key=0;
  };
  std::array<std::array<Binding,32>,2> bindings_{};
  uint64_t vertexKey_=0,pixelKey_=0;
  std::vector<uint32_t> vertexWords_;
  virtual bool CaptureScreen(rex::graphics::xenos::PrimitiveType,uint32_t,bool,bool) { return false; }
  rex::graphics::Shader* LoadShader(rex::graphics::xenos::ShaderType type,uint32_t address,
                                    const uint32_t* guest,uint32_t words) override;
  virtual bool SubmitIndexed(uint32_t id,IndexedUpload&& upload) = 0;
  bool IssueDraw(rex::graphics::xenos::PrimitiveType primitive,uint32_t count,
                 IndexBufferInfo* info,bool explicitMode) override;
};
}  // namespace ra3::gpu
