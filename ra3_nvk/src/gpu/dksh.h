#pragma once
#include <deko3d.hpp>
#include "dksh_file.h"
#include <cstdint>
#include <cstdio>
#include <string>

namespace ra3::gpu {
// Count each owned GPU allocation once, regardless of the number of views
// or GPU addresses that refer to it. Driver-private memory is excluded.
template<class... Blocks>
size_t blockBytes(Blocks&... blocks) {
  return (size_t{0} + ... + (blocks ? blocks.getSize() : 0));
}

// One UAM program in a code allocation kept alive for the duration of GPU use.
// The DKSH file uses program kind 0 for vertex and 1 for fragment.
struct Program {
  dk::UniqueMemBlock code;
  dk::Shader shader{};

  bool load(dk::Device device, const std::string& path, uint32_t kind) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    static_assert(programAlignment==DK_SHADER_CODE_ALIGNMENT);
    const uint32_t n=programBytes(f,kind);
    if (!n) { std::fclose(f); return false; }
    const uint32_t size = (n + DK_SHADER_CODE_UNUSABLE_SIZE + DK_MEMBLOCK_ALIGNMENT-1) & ~(DK_MEMBLOCK_ALIGNMENT-1);
    code = dk::MemBlockMaker(device, size)
        .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code).create();
    bool ok = code && std::fread(code.getCpuAddr(), 1, n, f) == size_t(n);
    std::fclose(f);
    if (!ok) return false;
    dk::ShaderMaker(code, 0).initialize(shader);
    return shader.isValid();
  }
};
}  // namespace ra3::gpu
