// CPU overlay shared by the SDK plugin and the standalone deko3d test program.
#include "include/rex/ra3_overlay.h"
#ifdef RA3_SUITE
#include "suite_report.h"
#endif
#include <array>
#include <mutex>
#include <utility>
#include <ft2build.h>
#include FT_FREETYPE_H
#ifdef __SWITCH__
#include <switch.h>
#endif

namespace ra3::overlay {
namespace {
constexpr int kOpacities[] = {60, 75, 85, 92, 100};
constexpr const char* kTabs[] = {"Einstellungen", "Sprache", "Erweiterungen", "Steuerung"};
constexpr int kCount[] = {4, 2, 4, 3};
constexpr const char* views[] = {"All layers", "No shadows", "No effects", "No ground depth", "No ground detail", "Models only", "Ground only", "Double sided", "No foliage", "Full shadows"};
static_assert(std::size(views)==size_t(SceneView::Count));
constexpr uint16_t kChord = Start | Back;
struct Overlay {
  Settings settings;
  SceneView scene = SceneView::All;
  Commit save = nullptr;
  std::vector<const Language*> games;
  int tab = 0, row = 0, w = 0, h = 0;
  bool open = false, dirty = true, holding = false, fired = false, release = false;
  uint16_t last = 0;
  uint64_t since = 0;
  std::vector<uint32_t> pixels;
  FT_Library ft = nullptr;
  FT_Face face = nullptr;
#ifdef __SWITCH__
  bool pl = false;
#endif
};
Overlay state;
std::mutex guard;

int wrap(int i, int n) { return (i + n) % n; }

void change(int step, bool confirm) {
  auto& s = state.settings;
  switch (state.tab * 10 + state.row) {
    case 0: s.handheld540 = !s.handheld540; break;
    case 1: s.tv1080 = !s.tv1080; break;
    case 2: s.fxaa = !s.fxaa; break;
    case 3: {
      const int i = int(std::find(std::begin(kOpacities), std::end(kOpacities), s.opacity) - kOpacities);
      s.opacity = kOpacities[wrap(i + step, std::size(kOpacities))];
      break;
    }
    case 10:
      s.language = kMenuLanguages[wrap(g_menu_language + step, kMenuLanguageCount)].id;
      SetMenuLanguage(s.language);
      break;
    case 11:
      for (int i = 0, n = int(state.games.size()); i < n; i++) {
        if (s.gameLanguage == state.games[i]->id) {
          s.gameLanguage = state.games[wrap(i + step, n)]->id;
          break;
        }
      }
      break;
    case 20: s.shortShaders = !s.shortShaders; break;
    case 21: s.fewerCopies = !s.fewerCopies; break;
    case 22: s.promptSave = !s.promptSave; break;
    case 23: state.scene=SceneView(wrap(int(state.scene)+step,int(SceneView::Count))); break;
    case 30: s.swapFaces = !s.swapFaces; break;
    case 31: s.swapSticks = !s.swapSticks; break;
    case 32: if (confirm) s.swapFaces = s.swapSticks = false; break;
  }
}

struct Row { const char* label; std::string value; };
Row rowAt(int row) {
  const auto& s = state.settings;
  auto toggle = [](bool b) { return Tr(b ? "An" : "Aus"); };
  switch (state.tab * 10 + row) {
    case 0: return {"Auflösung im Handheld", s.handheld540 ? "960 x 540" : "1280 x 720"};
    case 1: return {"Auflösung am Fernseher", s.tv1080 ? "1920 x 1080" : "1280 x 720"};
    case 2: return {"Kantenglättung (FXAA)", toggle(s.fxaa)};
    case 3: return {"Deckkraft des Hintergrunds", std::to_string(s.opacity) + "%"};
    case 10: return {"Menüsprache", kMenuLanguages[g_menu_language].name};
    case 11: {
      const auto* lang = FindLanguage(s.gameLanguage);
      return {"Spielsprache", state.games.empty() || !lang ? Tr("Nicht vorhanden") : std::string(Tr(lang->name)) + " *"};
    }
    case 20: return {"Kurze Shader", toggle(s.shortShaders)};
    case 21: return {"Bildkopien sparen", std::string(toggle(s.fewerCopies)) + " *"};
    case 22: return {"Name beim Speichern", Tr(s.promptSave ? "Abfragen" : "Automatisch")};
    case 23: return {"Scene layers", views[int(state.scene)]};
    case 30: return {"Xbox-Tastenlayout", toggle(s.swapFaces)};
    case 31: return {"Sticks tauschen", toggle(s.swapSticks)};
    default: return {"Alles zurücksetzen", Tr("A drücken")};
  }
}

// All surfaces are little-endian RGBA8, including transparent edges of glyphs.
uint32_t over(uint32_t dst, uint32_t rgb, unsigned alpha) {
  uint32_t result = 0;
  for (int shift = 0; shift < 32; shift += 8) {
    const unsigned fg = shift == 24 ? 255 : (rgb >> (16 - shift)) & 255;
    const unsigned bg = (dst >> shift) & 255;
    result |= ((fg * alpha + bg * (255 - alpha) + 127) / 255) << shift;
  }
  return result;
}

void paint(int width, int height) {
  state.pixels.assign(size_t(width) * height, 0);
  const float scale = std::min(width / 1280.f, height / 720.f);
  auto px = [scale](int x) { return int(x * scale + 0.5f); };
  const int ox = (width - px(1280)) / 2, oy = (height - px(720)) / 2;
  auto rect = [&](int x, int y, int w, int h, uint32_t color, unsigned a = 255) {
    const uint32_t pixel = over(0, color, a);
    for (int j = oy + px(y); j < oy + px(y + h); ++j) {
      auto* line = state.pixels.data() + j * width + ox;
      std::fill(line + px(x), line + px(x + w), pixel);
    }
  };
  auto text = [&](int x, int y, int size, int limit, uint32_t color, const std::string& t, int align = 0) {
    FT_Face face = state.face;
    const auto run = [&](bool draw, int pos) {
      const auto* str = reinterpret_cast<const unsigned char*>(t.c_str());
      while (*str) {
        uint32_t cp = *str++;
        if (cp >= 0xc0) {
          int left = cp < 0xe0 ? 1 : (cp < 0xf0 ? 2 : 3);
          cp &= (1u << (6 - left)) - 1;
          while (left-- && (*str & 0xc0) == 0x80) cp = cp * 64 + (*str++ & 63);
        }
        if (FT_Load_Char(face, cp, draw ? FT_LOAD_RENDER : FT_LOAD_DEFAULT)) continue;
        auto g = face->glyph;
        if (draw) {
          const auto& bm = g->bitmap;
          for (int j = 0; j < int(bm.rows); ++j) {
            const int yy = oy + px(y) - g->bitmap_top + j;
            if (yy < 0 || yy >= height) continue;
            for (int i = 0; i < int(bm.width); ++i) {
              const int xx = pos + i + g->bitmap_left;
              if (xx < 0 || xx >= width) continue;
              auto& d = state.pixels[yy * width + xx];
              d = over(d, color, bm.buffer[j * bm.pitch + i]);
            }
          }
        }
        pos += int(g->advance.x >> 6);
      }
      return pos;
    };
    int fontSize = px(size), length;
    do {
      if (FT_Set_Pixel_Sizes(face, 0, fontSize)) return;
      length = run(false, 0);
    } while (length > px(limit) && --fontSize > 6);
    run(true, ox + px(x) - (align == 1 ? length / 2 : align == 2 ? length : 0));
  };
  constexpr uint32_t accent = 0x72e3cf, muted = 0xa3b9c7, white = 0xf0f6fb;
#ifdef RA3_SUITE
  if (suite::panel) {
    suite::panel->paint(rect,text);
    return;
  }
#endif
  rect(110, 65, 1060, 590, 0x081722, state.settings.opacity * 255 / 100);
  rect(110, 65, 6, 590, accent);
#if defined(RA3_PIPELINE_TEST)
  text(160, 130, 34, 580, white, "RA3   /   PIPELINE TEST   /   PASS");
#elif defined(RA3_XENOS_TEST)
  text(160, 130, 34, 580, white, "RA3   /   DRAW TEST   /   PASS");
#elif defined(RA3_TEXTURE_TEST)
  text(160, 130, 34, 580, white, "RA3   /   TEXTURE TEST   /   PASS");
#elif defined(RA3_DISPLAY_TEST)
  text(160, 130, 34, 580, white, "RA3   /   DISPLAY TEST");
#else
  text(160, 130, 34, 580, white, "RED ALERT 3");
#endif
  text(1120, 128, 19, 320, accent, "L   /   R     0" + std::to_string(state.tab+1) + "    /    04", 2);
  for (int i = 0; i < 4; i++) {
    const bool active = state.tab == i;
    text(280 + 240*i, 195, 23, 224, active ? accent : muted, Tr(kTabs[i]), 1);
    rect(160 + 240*i, 211, 240, 3, active ? accent : 0x284153);
  }
  for (int i = 0; i < kCount[state.tab]; i++) {
    const Row row = rowAt(i);
    const bool selected = state.row == i;
    const int y = 239 + 68*i;
    if (selected) {
      rect(160, y, 960, 61, 0x174449);
      rect(160, y, 4, 61, accent);
    }
    text(186, y + 40, 24, 600, white, Tr(row.label));
    text(1094, y + 40, 24, 286, selected ? accent : muted, row.value, 2);
  }
  if (state.tab == 2 || (state.tab == 1 && !state.games.empty()))
    text(160, 542, 20, 960, muted, Tr("* gilt erst nach einem Neustart des Spiels"));
  rect(160, 566, 960, 1, 0x345267);
  text(160, 612, 22, 960, muted, Tr("Oben/Unten: wählen   Links/Rechts: ändern   L/R: Reiter   B: schließen"));
#if defined(RA3_TEXTURE_TEST)
  text(160, 640, 17, 960, accent, "2 passes, 147456 pixels each     /     B for pattern     /     ZL + ZR to exit");
#elif defined(RA3_DISPLAY_TEST)
  text(160, 640, 17, 960, accent, "Hold Minus + Plus to reopen     /     ZL + ZR to exit     /     Preview only");
#endif
}
}  // namespace

bool Init(Settings s, const std::vector<LanguageData>& games, Commit save, const char* hostFont) {
  Shutdown();
  state.settings = std::move(s);
  auto& cfg = state.settings;
  if (std::find(std::begin(kOpacities), std::end(kOpacities), cfg.opacity) == std::end(kOpacities))
    cfg.opacity = 92;
  state.save = save;
  SetMenuLanguage(cfg.language);
  cfg.language = kMenuLanguages[g_menu_language].id;
  bool installed = false;
  for (auto& g : games) if (g.language && g.state == DataState::kReady) {
    state.games.push_back(g.language);
    installed |= cfg.gameLanguage == g.language->id;
  }
  if (!installed && !state.games.empty()) cfg.gameLanguage = state.games.front()->id;
  if (FT_Init_FreeType(&state.ft)) return false;
#ifdef __SWITCH__
  (void)hostFont;
  PlFontData font{};
  state.pl = R_SUCCEEDED(plInitialize(PlServiceType_User));
  return state.pl && R_SUCCEEDED(plGetSharedFontByType(&font, PlSharedFontType_Standard)) &&
         !FT_New_Memory_Face(state.ft, static_cast<const FT_Byte*>(font.address), font.size, 0, &state.face);
#else
  return hostFont && !FT_New_Face(state.ft, hostFont, 0, &state.face);
#endif
}

void Shutdown() {
  std::scoped_lock lock(guard);
  if (state.face) FT_Done_Face(state.face);
  if (state.ft) FT_Done_FreeType(state.ft);
#ifdef __SWITCH__
  if (state.pl) plExit();
#endif
  state = {};
}
bool IsOpen() { std::scoped_lock lock(guard); return state.open; }
SceneView CurrentScene() { std::scoped_lock lock(guard); return state.scene; }
void Show() { std::scoped_lock lock(guard); state.dirty = state.open = state.face != nullptr; }

int Input(uint16_t buttons, int16_t lx, int16_t ly, uint64_t nowMs) {
  std::unique_lock lock(guard);
  if (!state.face) return 0;
  if (lx > 18000) buttons |= Right;
  if (lx < -18000) buttons |= Left;
  if (ly > 18000) buttons |= Up;
  if (ly < -18000) buttons |= Down;
  uint16_t pressed = buttons & ~state.last;
  state.last = buttons;
  if (state.release) {
    if (!buttons) state.release = state.fired = state.holding = false;
    return 1;
  }
  bool toggle = false;
  if ((buttons & kChord) == kChord) {
    if (!state.holding) { state.holding = true; state.since = nowMs; }
    if (nowMs - state.since < 500 || state.fired) return 1;
    state.fired = toggle = true;
  } else {
    state.fired = state.holding = false;
  }
  if (!state.open) {
    if (!toggle) return 0;
    state.open = state.dirty = true;
  } else if (toggle || (pressed & B)) {
    state.open = false;
    state.release = true;
    const auto save = state.save;
    const auto copy = state.settings;
    lock.unlock();
    if (save) save(copy);
  } else if (pressed) {
    if (pressed & (LB | RB)) {
      state.tab = wrap(state.tab + (pressed & LB ? -1 : 1), 4);
      state.row = 0;
    } else if (pressed & (Up | Down)) {
      state.row = wrap(state.row + (pressed & Up ? -1 : 1), kCount[state.tab]);
    } else if (pressed & (Left | Right | A)) {
      change(pressed & Left ? -1 : 1, pressed & A);
    }
    state.dirty = true;
  }
  return 1;
}

void Remap(uint16_t* buttons, uint8_t*, uint8_t*, int16_t* sticks) {
  std::scoped_lock lock(guard);
  if (state.settings.swapFaces) {
    const unsigned b = *buttons;
    *buttons = (b & 0xfff) | ((b & (A | X)) << 1) | ((b & (B | Y)) >> 1);
  }
  if (state.settings.swapSticks) {
    std::swap(sticks[0], sticks[2]);
    std::swap(sticks[1], sticks[3]);
  }
}
}  // namespace ra3::overlay

using namespace ra3::overlay;
extern "C" const uint32_t* ra3_menu_picture(int w, int h, int* changed) {
  std::scoped_lock lock(guard);
  if (changed) *changed = 0;
  if (!state.open || !state.face || w < 320 || h < 180 || w > 1920 || h > 1080) return nullptr;
  if (state.dirty || w != state.w || h != state.h) {
    paint(w, h);
    state.w = w;
    state.h = h;
    state.dirty = false;
    if (changed) *changed = 1;
  }
  return state.pixels.data();
}

extern "C" int ra3_setting_1080p() { std::scoped_lock lock(guard); return state.settings.tv1080; }
extern "C" int ra3_setting_handheld_540p() { std::scoped_lock lock(guard); return state.settings.handheld540; }
extern "C" int ra3_setting_fxaa() { std::scoped_lock lock(guard); return state.settings.fxaa; }
extern "C" int ra3_setting_short_shaders() { std::scoped_lock lock(guard); return state.settings.shortShaders; }
extern "C" int ra3_setting_swap_resolves() { std::scoped_lock lock(guard); return state.settings.fewerCopies; }
