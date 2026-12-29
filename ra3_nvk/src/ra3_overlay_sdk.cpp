// Adapter for the two input callbacks added by sdk-nvk.patch.
// Installed before the input workers start, removed during application shutdown.
#include "../switch/host/include/rex/ra3_overlay.h"
#include <chrono>
#include <rex/cvar.h>

extern "C" {
extern int (*rex_menu_input_hook)(uint16_t, int16_t, int16_t);
extern void (*rex_pad_remap_hook)(uint16_t*, uint8_t*, uint8_t*, int16_t*);
}

REXCVAR_DEFINE_STRING(ra3_menuesprache, "en", "RA3", "Menu language");
REXCVAR_DEFINE_STRING(ra3_sprache, "", "RA3", "Game language on next launch");
REXCVAR_DEFINE_BOOL(ra3_540p, false, "RA3", "Handheld 540p");
REXCVAR_DEFINE_BOOL(ra3_1080p, false, "RA3", "Docked 1080p");
REXCVAR_DEFINE_BOOL(ra3_fxaa, false, "RA3", "Filter the game before drawing the menu");
REXCVAR_DEFINE_BOOL(ra3_short_shaders, false, "RA3", "Use the optimized shader variants");
REXCVAR_DEFINE_BOOL(ra3_swap_resolves, false, "RA3", "Reduce framebuffer copies");
REXCVAR_DEFINE_BOOL(ra3_swap_sticks, false, "RA3", "Swap controller sticks");
REXCVAR_DEFINE_BOOL(ra3_swap_faces, false, "RA3", "Swap face buttons");
REXCVAR_DEFINE_INT32(ra3_menu_opacity, 92, "RA3", "Menu panel opacity").range(60,100);
REXCVAR_DECLARE(bool, ra3_spielstandname);

namespace ra3::overlay {
namespace {
std::filesystem::path configPath;
int poll(uint16_t buttons, int16_t lx, int16_t ly) {
  using namespace std::chrono;
  return Input(buttons, lx, ly, duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void commit(const Settings& s) {
  using rex::cvar::SetFlagByName;
  SetFlagByName("ra3_menuesprache", s.language);
  SetFlagByName("ra3_sprache", s.gameLanguage);
  SetFlagByName("ra3_menu_opacity", std::to_string(s.opacity));
  auto flag = [](const char* name, bool b) { rex::cvar::SetFlagByName(name, b ? "true" : "false"); };
  flag("ra3_540p", s.handheld540);
  flag("ra3_1080p", s.tv1080);
  flag("ra3_fxaa", s.fxaa);
  flag("ra3_short_shaders", s.shortShaders);
  flag("ra3_swap_resolves", s.fewerCopies);
  flag("ra3_spielstandname", s.promptSave);
  flag("ra3_swap_faces", s.swapFaces);
  flag("ra3_swap_sticks", s.swapSticks);
  if (!configPath.empty()) rex::cvar::SaveConfig(configPath);
}
}  // namespace

bool Attach(const std::filesystem::path& config, const std::filesystem::path& folder) {
  if (rex_menu_input_hook || rex_pad_remap_hook) return false;
  Settings s;
  s.language = REXCVAR_GET(ra3_menuesprache);
  s.gameLanguage = REXCVAR_GET(ra3_sprache);
  s.opacity = REXCVAR_GET(ra3_menu_opacity);
  s.handheld540 = REXCVAR_GET(ra3_540p);
  s.tv1080 = REXCVAR_GET(ra3_1080p);
  s.fxaa = REXCVAR_GET(ra3_fxaa);
  s.shortShaders = REXCVAR_GET(ra3_short_shaders);
  s.fewerCopies = REXCVAR_GET(ra3_swap_resolves);
  s.promptSave = REXCVAR_GET(ra3_spielstandname);
  s.swapFaces = REXCVAR_GET(ra3_swap_faces);
  s.swapSticks = REXCVAR_GET(ra3_swap_sticks);
  if (!Init(std::move(s), FindLanguages(folder), commit)) {
    Shutdown();
    return false;
  }
  configPath = config;
  rex_menu_input_hook = poll;
  rex_pad_remap_hook = Remap;
  return true;
}

void Detach() {
  if (rex_menu_input_hook == poll) rex_menu_input_hook = nullptr;
  if (rex_pad_remap_hook == Remap) rex_pad_remap_hook = nullptr;
  Shutdown();
}
}  // namespace ra3::overlay
