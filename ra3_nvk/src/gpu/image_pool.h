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
  Block remove(size_t i) {
    Block image=std::move(blocks[i]);
    bytes-=image.getSize();
    for (++i;i<count;++i) blocks[i-1]=std::move(blocks[i]);
    --count;
    return image;
  }
 public:
  size_t storageBytes() const { return bytes; }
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
  // Some images are already idle when the atlas replaces them. Hold onto
  // storage referenced by either live list until its existing fence retires.
  template<class Hold, class Drain>
  bool retire(Block& image,bool current,bool pending,Hold hold,Drain drain) {
    if (current || pending) {
      if (hold(image,current)) return true;
      if (!drain(current)) return false;
    }
    // Menu images can otherwise fill the pool permanently. Admit the new
    // size by evicting the oldest idle blocks, never a retained image.
    const auto n=image.getSize();
    if (n>budget) return true;
    if (count==blocks.size() || bytes+n>budget) {
      for (size_t i=0;i<count;++i)
        if (blocks[i].getSize()==n) return true;
      do { remove(0); } while (bytes+n>budget);
    }
    release(image);
    return true;
  }
  Block take(size_t n) {
    for (size_t i=count;i>0;--i) {
      if (blocks[i-1].getSize()!=n) continue;
      return remove(i-1);
    }
    return {};
  }
};
}  // namespace ra3::gpu
