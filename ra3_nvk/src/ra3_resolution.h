#pragma once

#include <algorithm>
#include <cstdint>
#include <rex/ppc/context.h>

namespace ra3 {

// Other callers use these setters too. Only replace the game's initial
// dimensions, keeping the buffer alignment and the launcher's valid range.
inline void SetDimension(PPCContext& ctx, int32_t original, int32_t requested) {
  if (ctx.r4.u32 == uint32_t(original)) {
    ctx.r4.u64 = uint32_t(std::clamp(requested, original / 2, original)) & ~7u;
  }
}

}  // namespace ra3
