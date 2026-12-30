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
  Binding* binding=nullptr;
  if (guest && words && words<=4096) {
    if (type==Stage::kVertex || type==Stage::kPixel) {
      // The guest frequently rebinds the same program. Address and length
      // select a candidate only. Compare every byte, including fetch patches.
      auto& bank=bindings_[type==Stage::kPixel];
      binding=&bank[(((address>>2)^words)*2654435761u)>>27];
      if (binding->guest.size()==words && !std::memcmp(binding->guest.data(),guest,4*words)) {
        key=binding->key;
        if (type==Stage::kVertex) vertexWords_=binding->native;
        return binding->shader;
      }
    }
    ShaderId hash;
    for (auto b:std::as_bytes(std::span(guest,words))) hash.byte(std::to_integer<uint8_t>(b));
    key=hash.value;
  }
  auto* shader=shaders_.load(type,address,guest,words);
  if (type==Stage::kVertex) {
    vertexWords_.clear();
    if (guest && words && words<=4096) {
      vertexWords_.resize(words);
      std::memcpy(vertexWords_.data(),guest,words*4);
      if constexpr (std::endian::native==std::endian::little)
        for (auto& word:vertexWords_) word=std::byteswap(word);
    }
  }
  if (binding) {
    binding->guest.resize(words);
    std::memcpy(binding->guest.data(),guest,words*4);
    if (type==Stage::kVertex) binding->native=vertexWords_;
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
