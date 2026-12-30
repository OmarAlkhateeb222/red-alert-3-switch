#pragma once
#include <array>
#include <cstddef>
#include <utility>

namespace ra3::gpu {
// Only accepts retired allocations. Every checkout is reinitialised with its
// new layout and populated in full before an image descriptor is published.
template<class Block>
class ImagePool {
  static constexpr size_t budget=4*1024*1024;
  std::array<Block,16> blocks{};
  size_t bytes=0,count=0;
 public:
  void clear() {
    while (count) blocks[--count]=nullptr;
    bytes=0;
  }
  void release(Block& image) {
    const size_t n=image.getSize();
    if (n>budget || count==blocks.size() || bytes+n>budget) return;
    blocks[count++]=std::move(image);
    bytes+=n;
  }
  Block take(size_t n) {
    for (size_t i=count;i>0;--i) {
      if (blocks[i-1].getSize()!=n) continue;
      Block image=std::move(blocks[i-1]);
      if (i!=count) blocks[i-1]=std::move(blocks[count-1]);
      --count;
      bytes-=n;
      return image;
    }
    return {};
  }
};
}  // namespace ra3::gpu
