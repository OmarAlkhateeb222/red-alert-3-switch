#pragma once
#include <array>
#include <cstdint>

namespace ra3::gpu {
// Size the command list for combat bursts independently of the threshold
// for starting a large shadow pass while the CPU prepares the main scene.
struct BatchLimits {
  static constexpr unsigned slots=1024,shadowStart=384;
  static constexpr uint32_t capacity=16*1024*1024;
  static constexpr bool full(unsigned draws,unsigned used,unsigned bytes) {
    return draws>=slots || bytes>capacity-used;
  }
};

struct BatchStats {
  uint32_t drawLimit=0,byteLimit=0,imageHits=0,vertexHits=0,indexHits=0;
  uint64_t savedPages=0;
};

// Only adjacent draws in the same list, target and pipeline can inherit a
// binding. The caller invalidates that continuity on uploads and barriers.
struct DrawBindings {
  struct Images {
    const void *first=nullptr,*second=nullptr;
    std::array<unsigned,3> samplers{};
    bool operator==(const Images&) const=default;
  } images;
  uint64_t vertices=0,indices=0;
  uint32_t bytes=0;
  struct Reuse { bool images,vertices,indices; };
  Reuse reuse(const DrawBindings& previous,bool sameState,bool sameLayout) const {
    if (!sameState) return {};
    return {images.first && images==previous.images,
            sameLayout && vertices && vertices==previous.vertices && bytes==previous.bytes,
            indices && indices==previous.indices};
  }
};
}  // namespace ra3::gpu
