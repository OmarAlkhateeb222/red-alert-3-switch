// Eigene Namen für Spielstände. Das Spiel vergibt den Namen beim Speichern selbst ("Gefecht - Battlebase Beta 24.12.26
// 9:17:03am"), sub_822201E0 setzt ihn zusammen. Hier fragt danach die Bildschirmtastatur nach einem eigenen Namen, der
// wie der alte im Spielstand steht und in den Listen erscheint. Automatische Spielstände fragen nicht.
#include "ra3_save.h"

#include <cstdint>
#include <map>
#include <mutex>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/kernel/xam/private.h>
#include <rex/logging.h>
#include <rex/string.h>

#include "../switch/host/include/rex/ra3_texte.h"

REXCVAR_DECLARE(bool, ra3_spielstandname);

REX_EXTERN(__imp__sub_822221F8);
REX_EXTERN(__imp__sub_822201E0);
REX_EXTERN(__imp__sub_827D0E58);
REX_EXTERN(__imp__sub_827CFE98);
REX_EXTERN(__imp__sub_827CFB70);

namespace {

thread_local uint32_t t_auftrag = 0;  // der laufende Speicherauftrag: +8 der Dateiname

}  // namespace

// Speichert ein Spiel: r4 = der Auftrag. Ein leerer Dateiname darin ist ein neuer Spielstand, das Spiel trägt dann vor
// dem Zusammensetzen des Namens die nächste freie Datei ein (RA3_SAVE0.sav, ...).
REX_HOOK_RAW(sub_822221F8) {
  const uint32_t vorher = t_auftrag;
  t_auftrag = ctx.r4.u32;
  __imp__sub_822221F8(ctx, base);
  t_auftrag = vorher;
}

// r3 = die Zeichenkette für den Namen, auch der Rückgabewert.
REX_HOOK_RAW(sub_822201E0) {
  const uint32_t ziel = ctx.r3.u32;
  __imp__sub_822201E0(ctx, base);
  if (!ziel || !t_auftrag || t_auftrag > UINT32_MAX - 11 || !REXCVAR_GET(ra3_spielstandname) ||
      !rex::kernel::xam::xeXamHasKeyboard()) return;
  const std::string datei = ra3::save::ReadFile(base, t_auftrag + 8);
  if (!ra3::save::Manual(datei)) return;
  // Der zuletzt vergebene Name dieser Datei ist der Vorschlag, wenn sie überschrieben wird.
  static std::map<std::string, std::u16string> namen;
  static std::mutex namen_mutex;
  std::u16string vorschlag;
  {
    std::lock_guard lock(namen_mutex);
    const auto alt = namen.find(datei);
    if (alt != namen.end()) vorschlag = alt->second;
  }
  const bool custom = !vorschlag.empty();
  if (!custom) vorschlag = ra3::save::Title(ra3::save::ReadTitle(base, ziel));
  std::string text;
  if (!rex::kernel::xam::xeXamShowKeyboard(ra3::Tr("Name des Spielstands"), "", rex::string::to_utf8(vorschlag),
                                         ra3::save::kMaxUnits, text)) return;
  const auto eingegeben = rex::string::to_utf16(text);
  const auto name = ra3::save::Title(eingegeben);
  if (!ra3::save::Replace(name, vorschlag, custom)) return;
  if (!ra3::save::WriteTitle(ctx, base, ziel, name, __imp__sub_827D0E58, __imp__sub_827CFE98,
                            __imp__sub_827CFB70)) return;
  {
    std::lock_guard lock(namen_mutex);
    namen[datei] = name;
  }
  REXLOG_INFO("[spielstand] {} renamed", datei);
}
