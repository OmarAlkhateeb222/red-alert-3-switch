#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

#include <rex/hook.h>
#include <rex/system/xmemory.h>

namespace ra3::save {

// The guest string and the keyboard use UTF-16 code units. Leave a spare unit
// for the terminator and never split a surrogate pair at the limit.
inline constexpr uint32_t kMaxUnits = 32;

inline std::u16string_view Title(std::u16string_view text) {
  size_t i = 0;
  while (i < text.size() && i < kMaxUnits && text[i]) {
    const auto first = text[i];
    if (first >= 0xd800 && first <= 0xdbff) {
      if (i + 1 >= text.size() || i + 1 >= kMaxUnits || text[i + 1] < 0xdc00 || text[i + 1] > 0xdfff) break;
      i += 2;
    } else if (first >= 0xdc00 && first <= 0xdfff) {
      break;
    } else {
      ++i;
    }
  }
  return text.substr(0, i);
}

inline bool Manual(std::string_view file) {
  return file.starts_with("RA3_SAVE");
}

// Accepting the unedited game-generated title should preserve the full name,
// even if the keyboard only had space to display the first 32 units.
inline bool Replace(std::u16string_view entered, std::u16string_view suggested, bool custom) {
  return !entered.empty() && (custom || entered != suggested);
}

using rex::memory::GuestPtr;
using rex::memory::load_and_swap;
using rex::memory::store_and_swap;

// Die Zeichenkette des Spiels: ein Zeiger auf UTF-16 (Big Endian), davor steht die Länge.
inline std::u16string ReadTitle(uint8_t* base, uint32_t zeichenkette) {
  if (!zeichenkette || zeichenkette > UINT32_MAX - 3) return {};
  const uint32_t text = load_and_swap<uint32_t>(GuestPtr(base, zeichenkette));
  std::u16string out;
  if (text < 4 || text > UINT32_MAX - (2 * kMaxUnits - 1)) return out;
  const uint32_t laenge = std::min<uint32_t>(load_and_swap<uint16_t>(GuestPtr(base, text - 4)), kMaxUnits);
  for (uint32_t i = 0; i < laenge; i++) out += char16_t(load_and_swap<uint16_t>(GuestPtr(base, text + i * 2)));
  return out;
}

// Dateinamen hält das Spiel in einer Zeichenkette mit einem Byte je Zeichen.
inline std::string ReadFile(uint8_t* base, uint32_t zeichenkette) {
  if (!zeichenkette || zeichenkette > UINT32_MAX - 3) return {};
  const uint32_t text = load_and_swap<uint32_t>(GuestPtr(base, zeichenkette));
  if (text < 4) return {};
  const uint32_t laenge = load_and_swap<uint16_t>(GuestPtr(base, text - 4));
  if (uint64_t(text) + laenge > (1ull << 32)) return {};
  return {GuestPtr<const char*>(base, text), laenge};
}

// Zuweisen mit den Funktionen des Spiels: aus dem Text auf dem Stapel wird eine Zeichenkette, die das Ziel übernimmt.
inline bool WriteTitle(PPCContext& parent, uint8_t* base, uint32_t zeichenkette, std::u16string_view text,
                       PPCFunc& construct, PPCFunc& assign, PPCFunc& release) {
  constexpr uint32_t kRahmen = 256, kZeichenkette = 80, kText = 96;
  static_assert(kText + (kMaxUnits + 1) * 2 <= kRahmen);
  text = Title(text);
  if (!zeichenkette || text.empty() || parent.r1.u32 <= kRahmen) return false;
  // The three extra guest calls must not clobber registers returned by the game.
  rex::CallFrame frame(parent);
  auto& ctx = frame.ctx;
  const uint32_t r1 = ctx.r1.u32;
  store_and_swap<uint32_t>(GuestPtr(base, r1 - kRahmen), r1);
  ctx.r1.u64 = r1 - kRahmen;
  auto* buffer = GuestPtr(base, ctx.r1.u32 + kText);
  store_and_swap(buffer, text);
  store_and_swap<uint16_t>(buffer + text.size() * 2, 0);
  ctx.r3.u64 = ctx.r1.u32 + kZeichenkette;
  ctx.r4.u64 = ctx.r1.u32 + kText;
  construct(ctx, base);
  ctx.r3.u64 = zeichenkette;
  ctx.r4.u64 = ctx.r1.u32 + kZeichenkette;
  assign(ctx, base);
  ctx.r3.u64 = ctx.r1.u32 + kZeichenkette;
  release(ctx, base);
  return true;
}

}  // namespace ra3::save
