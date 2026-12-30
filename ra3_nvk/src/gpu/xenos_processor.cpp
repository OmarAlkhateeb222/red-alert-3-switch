#include "xenos_processor.h"
#include "framebuffer.h"
#include <cstdio>

namespace ra3::gpu {
rex::graphics::Shader* IndexedDrawProcessor::LoadShader(rex::graphics::xenos::ShaderType type,
                                                        uint32_t address,const uint32_t* guest,
                                                        uint32_t words) {
  using Stage=rex::graphics::xenos::ShaderType;
  auto& key=type==Stage::kVertex ? vertexKey_ : pixelKey_;
  key=0;
  if (type==Stage::kVertex) vertexBinding_=nullptr;
  BindingBank::Entry* binding=nullptr;
  if (guest && words && words<=4096) {
    if (type==Stage::kVertex || type==Stage::kPixel) {
      bool hit=false;
      binding=&bindings_[type==Stage::kPixel].probe({guest,words},hit);
      if (type==Stage::kVertex) vertexBinding_=binding;
      if (hit) {
        key=binding->key;
        return binding->shader;
      }
      guest=binding->guest.data();
    }
    ShaderId hash;
    for (auto b:std::as_bytes(std::span(guest,words))) hash.byte(std::to_integer<uint8_t>(b));
    key=hash.value;
  }
  auto* shader=shaders_.load(type,address,guest,words);
  if (binding) {
    if (type==Stage::kVertex) {
      binding->native=binding->guest;
      if constexpr (std::endian::native==std::endian::little)
        for (auto& word:binding->native) word=std::byteswap(word);
    }
    binding->key=key;
    binding->shader=shader;
  }
  if (!shader) {
    // Keep startup logs bounded even if a missing program is bound every frame.
    const unsigned bit=type==Stage::kVertex ? 1u : type==Stage::kPixel ? 2u : 0u;
    if (bit && !(reportedShaderMisses_ & bit)) {
      reportedShaderMisses_ |= bit;
      std::fprintf(stderr,"[RA3 boot] first rejected %s shader, %u words at %08x\n",
                   bit==1 ? "vertex" : "pixel",unsigned(words),unsigned(address));
    }
  }
  return shader;
}

bool IndexedDrawProcessor::IssueDraw(rex::graphics::xenos::PrimitiveType primitive,uint32_t count,
                                     IndexBufferInfo* info,bool explicitMode) {
  if (!memory_ || !register_file_) return false;
  if (CaptureScreen(primitive,count,info!=nullptr,explicitMode)) return true;
  return frame::route(*register_file_,primitive,count,info!=nullptr,explicitMode,[&] {
    return dispatchIndexed(shaders_,active_vertex_shader(),active_pixel_shader(),*register_file_,
        primitive,count,info,explicitMode,
        [this](uint32_t address,size_t bytes){return mapPhysicalRead(*memory_,address,bytes);},
        [this](uint32_t id,IndexedUpload&& upload){return SubmitIndexed(id,std::move(upload));});
  },[this]{return IssueCopy();});
}
}  // namespace ra3::gpu
