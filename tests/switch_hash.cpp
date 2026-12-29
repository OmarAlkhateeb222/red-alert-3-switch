// This adapter is only linked into our partial Switch SDK build.
// The complete ReXGlue SDK supplies its own implementation of this export.
#include <rex/hook.h>
#include "guest_sha.h"
extern "C" {
#include <switch/crypto/sha1.h>
}

namespace {
struct SwitchSha {
  Sha1Context ctx;
  SwitchSha() { sha1ContextCreate(&ctx); }
  void Update(const void* bytes, uint32_t size) { sha1ContextUpdate(&ctx, bytes, size); }
  void Final(uint8_t* out) { sha1ContextGetHash(&ctx, out); }
};
static_assert(SHA1_HASH_SIZE == 20);

void HashEntry(mapped_void first, u32 first_len, mapped_void second, u32 second_len,
               mapped_void third, u32 third_len, mapped_void out, u32 len) {
  SwitchSha sha;
  HashBuffers(sha, first.as<uint8_t*>(), first_len, second.as<uint8_t*>(), second_len,
              third.as<uint8_t*>(), third_len, out.as<uint8_t*>(), len);
}
}  // namespace

REX_EXPORT(__imp__XeCryptSha, HashEntry)
