#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

// XeCryptSha ABI. Finish the hash before touching output, which may alias input.
// Digest is backed by libnx on Switch and the platform provider in the PC test.
template <typename Digest>
void HashBuffers(Digest& digest, const void* in1, uint32_t len1, const void* in2, uint32_t len2,
                 const void* in3, uint32_t len3, void* out, uint32_t len) {
  if (!out || !len) return;
  if (in1 && len1) digest.Update(in1, len1);
  if (in2 && len2) digest.Update(in2, len2);
  if (in3 && len3) digest.Update(in3, len3);
  alignas(8) std::array<uint8_t, 20> result{};
  digest.Final(result.data());
  std::copy_n(result.begin(), std::min<size_t>(result.size(), len), static_cast<uint8_t*>(out));
}
