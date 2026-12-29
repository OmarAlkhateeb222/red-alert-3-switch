// Native tests of the Switch hooks against the SDK's real context and memory ABI.
// Observers below inspect the calls at the guest boundary. They perform no guest work.
#include "ra3_resolution.h"
#include "ra3_save.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
std::array<uint8_t, 2048> memory;
constexpr uint32_t kStack = 1536, kFrame = kStack - 256, kTitle = 64;
int phase;

void CheckConstruct(PPCContext& ctx, uint8_t* base) {
  assert(phase++ == 0 && base == memory.data());
  assert(ctx.r1.u64 == kFrame && ctx.r13.u64 == 0x1234);
  assert(ctx.r3.u64 == kFrame + 80 && ctx.r4.u64 == kFrame + 96);
  assert(base[kFrame] == 0 && base[kFrame + 1] == 0 && base[kFrame + 2] == 6 && base[kFrame + 3] == 0);
  // A, ñ, supplementary character and terminator in big-endian order.
  const uint8_t bytes[] = {0, 65, 0, 0xf1, 0xd8, 0x3d, 0xde, 0x80, 0, 0};
  assert(!std::memcmp(base + ctx.r4.u32, bytes, sizeof(bytes)));
  assert(base[ctx.r4.u32 + sizeof(bytes)] == 0xa5);
  ctx.r3.u64 = ctx.r4.u64 = ctx.r5.u64 = 42;
}

void CheckAssign(PPCContext& ctx, uint8_t*) {
  assert(phase++ == 1 && ctx.r3.u64 == kTitle && ctx.r4.u64 == kFrame + 80);
  ctx.r3.u64 = 99;
}

void CheckRelease(PPCContext& ctx, uint8_t*) {
  assert(phase++ == 2 && ctx.r3.u64 == kFrame + 80);
  ctx.r3.u64 = 0;
}
}  // namespace

int main() {
  using namespace ra3::save;
  PPCContext ctx{};
  for (auto [w, h] : {std::pair{1280, 720}, {960, 544}, {800, 448}, {640, 360}}) {
    ctx.r4.u64 = 1280;
    ra3::SetDimension(ctx, 1280, w);
    assert(ctx.r4.u64 == unsigned(w));
    ctx.r4.u64 = 720;
    ra3::SetDimension(ctx, 720, h);
    assert(ctx.r4.u64 == unsigned(h));
  }
  ctx.r4.u64 = 0x123400000002ull;
  ra3::SetDimension(ctx, 720, 360);
  assert(ctx.r4.u64 == 0x123400000002ull);
  ctx.r4.u64 = 720;
  ra3::SetDimension(ctx, 720, 543);
  assert(ctx.r4.u64 == 536);
  ctx.r4.u64 = 1280;
  ra3::SetDimension(ctx, 1280, -1);
  assert(ctx.r4.u64 == 640);

  memory.fill(0xa5);
  auto* base = memory.data();
  const uint8_t ptr[] = {0, 0, 1, 0};
  std::memcpy(base + kTitle, ptr, sizeof(ptr));
  memory[252] = 0;
  memory[253] = 13;
  std::memcpy(base + 256, "RA3_SAVE2.sav", 13);
  assert(ReadFile(base, kTitle) == "RA3_SAVE2.sav");
  assert(Manual(ReadFile(base, kTitle)));
  assert(!Manual("RA3_CHECKPOINT_SAVE_1.sav") && !Manual(""));
  assert(ReadFile(base, 0).empty() && ReadTitle(base, UINT32_MAX).empty());
  memory[253] = 3;
  const uint8_t wide[] = {0, 0x41, 0, 0xf1, 0, 0x6f};
  std::memcpy(base + 256, wide, sizeof(wide));
  assert(ReadTitle(base, kTitle) == u"Año");
  const auto full = std::u16string(30, u'a') + u"\U0001f680";
  const auto split = std::u16string(31, u'a') + u"\U0001f680";
  assert(Title(full) == full && Title(split).size() == 31);
  assert(Title(std::u16string(34, u'é')).size() == kMaxUnits);
  assert(Title(std::u16string{u'a', 0, u'b'}) == u"a");
  assert(Title(std::u16string{0xdc00}).empty());
  assert(!Replace(u"", full, true) && !Replace(full, full, false));
  assert(Replace(full, full, true) && Replace(u"Partida", full, false));

  ctx.r1.u64 = kStack;
  ctx.r13.u64 = 0x1234;
  ctx.r3.u64 = kTitle;
  ctx.r4.u64 = 15;
  ctx.r5.u64 = 16;
  assert(WriteTitle(ctx, base, kTitle, u"Añ\U0001f680", CheckConstruct, CheckAssign, CheckRelease));
  assert(phase == 3 && ctx.r1.u64 == kStack && ctx.r3.u64 == kTitle && ctx.r4.u64 == 15 && ctx.r5.u64 == 16);
  assert(memory[kFrame - 1] == 0xa5 && memory[kStack] == 0xa5);
  ctx.r1.u64 = 128;
  assert(!WriteTitle(ctx, base, kTitle, u"A", CheckConstruct, CheckAssign, CheckRelease));
  assert(phase == 3);
  std::puts("PASS: display presets, manual save filtering, Unicode, guest memory, arguments and register isolation.");
}
