// Exercise the buffer ABI with the host SHA-1 provider and known-answer tests.
#include "guest_sha.h"
#include <cassert>
#include <cstdio>
#include <openssl/evp.h>

namespace {
struct HostSha {
  EVP_MD_CTX* ctx = EVP_MD_CTX_new();
  HostSha() { assert(ctx && EVP_DigestInit_ex(ctx, EVP_sha1(), nullptr) == 1); }
  ~HostSha() { EVP_MD_CTX_free(ctx); }
  void Update(const void* data, uint32_t n) { assert(EVP_DigestUpdate(ctx, data, n) == 1); }
  void Final(uint8_t* target) {
    unsigned length = 0;
    assert(EVP_DigestFinal_ex(ctx, target, &length) == 1 && length == 20);
  }
};
}

int main() {
  constexpr std::array<uint8_t, 20> abc = {0xa9,0x99,0x3e,0x36,0x47,0x06,0x81,0x6a,0xba,0x3e,
                                            0x25,0x71,0x78,0x50,0xc2,0x6c,0x9c,0xd0,0xd8,0x9d};
  constexpr std::array<uint8_t, 20> empty = {0xda,0x39,0xa3,0xee,0x5e,0x6b,0x4b,0x0d,0x32,0x55,
                                              0xbf,0xef,0x95,0x60,0x18,0x90,0xaf,0xd8,0x07,0x09};
  for (uint32_t n : {0, 1, 13, 20, 28}) {
    HostSha sha;
    std::array<uint8_t, 32> out;
    out.fill(0xcc);
    HashBuffers(sha, "a", 1, "b", 1, "c", 1, out.data() + 1, n);
    assert(out.front() == 0xcc);
    for (size_t i = 0; i < out.size()-1; ++i)
      assert(out[i+1] == (i < std::min(n, 20u) ? abc[i] : 0xcc));
  }
  HostSha sha;
  std::array<uint8_t, 20> test = {'a', 'b', 'c'};
  HashBuffers(sha, test.data(), 3, nullptr, 6, "", 0, test.data(), 20);
  assert(test == abc);
  HostSha no_input;
  HashBuffers(no_input, nullptr, 0, nullptr, 0, nullptr, 0, test.data(), 20);
  assert(test == empty);
  std::puts("PASS: SHA-1 empty and abc vectors, three inputs, in-place output, truncation and bounds.");
}
