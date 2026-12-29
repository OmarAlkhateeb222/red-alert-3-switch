// Views used by the private EN/ES build and its host test. The image is
// already flat. Its entire contents must match before using any fixed offsets.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace ra3::program {
using Bytes = std::span<const uint8_t>;
using Digest = std::array<uint8_t, 32>;
constexpr Digest expected = {
    0xfe,0xf8,0x67,0xd5,0xf6,0xc0,0xf0,0x21,0x88,0xaa,0x29,0xdf,0x56,0x3a,0xea,0x95,
    0x29,0x83,0xa7,0x3d,0x27,0x47,0x8f,0xb1,0x2c,0x9b,0x72,0x8b,0xaa,0x00,0x34,0x62};
constexpr uint32_t header_size = 0x3000, image_size = 0xc30000, base = 0x82000000;
constexpr uint32_t entry = 0x821cb3a8, exports_rva = 0xa8091c;
constexpr uint32_t export_count = 494;
inline uint32_t be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}
inline uint32_t le32(const uint8_t* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24);
}
template<class Hash>
bool matches(Bytes file, Hash sha256) {
  return file.size() == header_size + image_size &&
         std::memcmp(file.data(), "XEX2", 4) == 0 &&
         be32(file.data() + 8) == header_size && be32(file.data() + 0xa8) == 0 &&
         std::memcmp(file.data() + header_size, "MZ", 2) == 0 && sha256(file) == expected;
}

// Inline values occupy a word in the directory. Other entries hold offsets.
inline const uint8_t* field(Bytes header, uint32_t key) {
  if (header.size() != header_size || be32(header.data() + 8) != header_size) return nullptr;
  auto count = be32(header.data() + 20);
  if (count != 15) return nullptr;
  for (uint32_t i = 0; i < count; ++i) {
    auto row = header.data() + 24 + i * 8;
    if (be32(row) != key) continue;
    uint32_t words = key & 255;
    if (words <= 1) return row + 4;
    auto off = be32(row + 4);
    if (off > header_size - 4) return nullptr;
    auto length = words == 255 ? be32(header.data() + off) : words * 4;
    return length >= 4 && length <= header_size - off ? header.data() + off : nullptr;
  }
  return nullptr;
}

struct Import {
  std::string_view library;
  uint16_t ordinal;
  uint32_t slot, thunk;
};
template<class Visitor>
bool imports(Bytes header, Bytes image, Visitor visit) {
  auto first = field(header, 0x103ff);
  if (!first || image.size() != image_size || be32(first) < 36 || be32(first + 4) != 24 ||
      be32(first + 8) != 2 || std::memcmp(first + 12, "xam.xex\0xboxkrnl.exe", 21)) return false;
  auto end = first + be32(first);
  auto lib = first + 36;
  unsigned functions = 0, variables = 0;
  for (uint32_t i = 0; i < 2; ++i) {
    if (end - lib < 40) return false;
    uint32_t info = be32(lib + 36), count = info & 0xffff;
    if ((info >> 16) != i || be32(lib) != 40 + 4 * count || end - lib < be32(lib)) return false;
    auto address = [&](uint32_t n) { return be32(lib + 40 + 4 * n); };
    auto record = [&](uint32_t addr) {
      return addr - base <= image.size() - 4 && !(addr & 3)
                 ? be32(image.data() + (addr - base)) : UINT32_MAX;
    };
    for (uint32_t n = 0; n < count; ++n) {
      uint32_t slot = address(n), word = record(slot);
      if (word >> 24) return false;
      Import binding{i ? "xboxkrnl.exe" : "xam.xex", uint16_t(word), slot, 0};
      if (n + 1 < count && (record(address(n + 1)) >> 24) == 1) {
        binding.thunk = address(++n);
        if (uint16_t(record(binding.thunk)) != binding.ordinal) return false;
        ++functions;
      } else {
        ++variables;
      }
      if (!visit(binding)) return false;
    }
    lib += be32(lib);
  }
  return lib == end && functions == 291 && variables == 13;
}

inline uint32_t lookup(Bytes image, uint16_t ordinal) {
  if (image.size() != image_size || !ordinal || ordinal > export_count) return 0;
  auto table = image.data() + exports_rva;
  uint32_t rva = be32(table + 44 + (ordinal - 1) * 4);
  return rva && rva < image.size() ? base + rva : 0;
}

template<class Visitor>
void sections(Bytes image, Visitor visit) {
  // Fixed section table of the pinned mapped image. The last (.reloc)
  // section is discardable and isn't part of the supplied memory image.
  for (unsigned i = 0; i < 13; ++i) {
    auto row = image.data() + 0x1f8 + i * 40;
    char name[9]{};
    std::memcpy(name, row, 8);
    visit(name, le32(row + 12), le32(row + 8), le32(row + 36));
  }
}
}  // namespace ra3::program
