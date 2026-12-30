#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace ra3::gpu {
// IM_LOAD_IMMEDIATE copies the same shaders into moving command buffers.
// Probe by content so changing the command address doesn't trigger a rehash.
// The sampled words only pick a set. Every hit checks the full guest program.
template<class Shader>
struct ShaderBindings {
  struct Entry {
    std::vector<uint32_t> guest,native;
    Shader* shader=nullptr;
    uint64_t key=0,used=0;
  };
  std::array<std::array<Entry,4>,32> sets{};
  uint64_t clock=0;
  uint32_t hits=0,misses=0;
  Entry& probe(std::span<const uint32_t> words,bool& hit) {
    const auto n=words.size();
    const unsigned hash=(uint32_t(n)^words.front()^(words[n/2]*31u)^words.back())*2654435761u;
    auto& set=sets[hash>>27];
    auto* victim=&set.front();
    for (auto& e:set) {
      if (e.guest.size()==n && !std::memcmp(e.guest.data(),words.data(),words.size_bytes())) {
        e.used=++clock;
        hit=true;
        ++hits;
        return e;
      }
      if (e.used<victim->used) victim=&e;
    }
    hit=false;
    ++misses;
    victim->used=++clock;
    victim->guest.assign(words.begin(),words.end());
    return *victim;
  }
};

// Per-command-processor, per-stage accelerator for IM_LOAD_IMMEDIATE. The owning
// shader library must keep objects stable and clear this table before evictions.
// A moving command buffer never allocates a new copy of a shader or its bytecode.
template<class Shader>
class ShaderAddresses {
  struct Entry {
    uint32_t address = 0;
    Shader* shader = nullptr;
  };
  std::array<Entry, 8192> table{};

  static unsigned slot(uint32_t address) {
    return (uint32_t((address >> 2) * 2654435761u)) >> 19;
  }

 public:
  void clear() { table.fill({}); }
  void remember(uint32_t address, Shader& shader) {
    table[slot(address)] = {address, &shader};
  }
  // Compare complete microcode in the SAME byte order as the shader object.
  Shader* lookup(uint32_t address, std::span<const uint32_t> code) const {
    const auto& e = table[slot(address)];
    if (e.address != address || !e.shader || code.empty()) return nullptr;
    const auto& stored = e.shader->ucode_data();
    if (stored.size() != code.size() || std::memcmp(stored.data(), code.data(), code.size_bytes()) != 0)
      return nullptr;
    return e.shader;
  }
};
}  // namespace ra3::gpu
