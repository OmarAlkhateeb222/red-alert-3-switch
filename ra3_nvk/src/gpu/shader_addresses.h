#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace ra3::gpu {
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
