#pragma once

#include "ra3_menue.h"
#include "ra3_sprache.h"

namespace ra3::overlay {
// XInput wire values. The SDK supplies merged state before the per-game remap.
enum Button : uint16_t {
  Up = 1, Down = 2, Left = 4, Right = 8, Start = 16, Back = 32,
  LB = 256, RB = 512, A = 4096, B = 8192, X = 16384, Y = 32768
};
struct Settings {
  bool handheld540 = false, tv1080 = false, fxaa = false;
  bool shortShaders = false, fewerCopies = false, promptSave = true;
  bool swapSticks = false, swapFaces = false;
  int opacity = 92;
  std::string language = "en", gameLanguage;
};

using Commit = void (*)(const Settings&);
// Init and Shutdown are called outside the input/render loop. No font data is bundled.
bool Init(Settings settings, const std::vector<LanguageData>& games, Commit save,
          const char* hostFont = nullptr);
void Shutdown();
bool IsOpen();
// A temporary rendering diagnostic. Never persisted with the game's settings.
enum class SceneView { All, NoShadows, NoEffects, NoGroundDepth, NoDetails, ModelsOnly, GroundOnly, DoubleSided, NoFoliage, FullShadows, Count };
SceneView CurrentScene();
void Show();
int Input(uint16_t buttons, int16_t lx, int16_t ly, uint64_t nowMs);
void Remap(uint16_t* buttons, uint8_t* lt, uint8_t* rt, int16_t* sticks);

// ReXGlue entry points, not used by the standalone diagnostic.
bool Attach(const std::filesystem::path& config, const std::filesystem::path& folder);
void Detach();
}  // namespace ra3::overlay
