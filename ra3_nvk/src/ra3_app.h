// ra3 - ReXGlue Recompiled Project
//
// Customize your app by overriding virtual hooks from rex::ReXApp.

#pragma once

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <rex/filesystem.h>
#include <rex/rex_app.h>
#include <rex/ui/overlay/debug_overlay.h>


#include <rex/cvar.h>

#if RA3_DEKO3D
REXCVAR_DECLARE(bool, deko_compilar_solo_en_fondo);
#endif
#include <rex/filesystem/first_launch.h>
#include <rex/logging.h>

#if REX_PLATFORM_SWITCH
#include <rex/ui/switch_apm.h>
#include <rex/ui/switch_keyboard.h>
#include <switch.h>
#include "../switch/host/include/rex/ra3_overlay.h"
extern "C" bool Ra3SpeicherPruefen(void);
extern "C" void RexSwitchPerfReport(int on);
#endif

#include "ra3_image.h"
#include "ra3_optionen.h"
#include "../switch/host/include/rex/ra3_startup.h"
#include <rex/system/gpu_plugin.h>

REXCVAR_DEFINE_STRING(ra3_grafik, "deko3d", "RA3", "Bildausgabe: deko3d oder any (Xbox-Nachbildung ueber NVK)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

class Ra3App : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;
#if REX_PLATFORM_SWITCH
  // OnShutdown runs before ReXApp::OnDestroy joins the guest and stops rendering.
  // Keep the hook targets and the last RGBA image alive until both are finished.
  ~Ra3App() override {
    if (overlay_attached_) ra3::overlay::Detach();
  }
#endif

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<Ra3App>(new Ra3App(ctx, "ra3", Ra3Image()));
  }

  bool SetupEnvironment() override {
#if REX_PLATFORM_SWITCH
    if (!Ra3SpeicherPruefen()) return false;
#endif
    BootStep("01 game folder");
    if (!rex::ReXApp::SetupEnvironment()) return BootFailure();
    // OnConfigurePaths already displayed the localized installation error.
    return sprache_ != nullptr;
  }

  bool SetupPresentation() override {
    BootStep("03 graphics and shader catalog");
    return rex::ReXApp::SetupPresentation() || BootFailure();
  }

  bool ConstructRuntime(const rex::PathConfig& paths) override {
    BootStep("04 Xbox runtime");
    return rex::ReXApp::ConstructRuntime(paths) || BootFailure();
  }

  void OnLoadXexImage(std::string&) override { BootStep("05 game executable"); }
  void OnPostLoadXexImage() override { BootStep("06 game heap"); }
  void OnPostSetup() override { BootStep("07 runtime ready"); }
  void OnPreLaunchModule() override {
    BootStep("08 main thread preparation");
    preparing_thread_ = true;
  }
  void OnPostLaunchModule(rex::system::XThread*) override {
    // The SDK calls Resume() after this hook. This does not confirm execution.
    preparing_thread_ = false;
    BootStep("09 main thread prepared");
  }

  // Optionsmenü des Spiels: Minus + Plus (Select + Start) halten, auf dem PC F2.
  // Die deko3D-Ausgabe zeichnet ihr eigenes Menü (switch/host/ra3_menue.cpp).
  void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
    if (REXCVAR_GET(ra3_grafik) == "deko3d") return;
    optionen_ = std::make_unique<Ra3Optionen>(drawer, app_context(), config_path());
    rex::ui::RegisterBind("bind_ra3_optionen", "F2", "RA3-Optionen",
                          [this] { optionen_->MenueUmschalten(); });
  }
  bool IsAppMenuOpen() const override { return optionen_ && optionen_->MenueOffen(); }
  void OnShutdown() override {
    // The SDK quits the UI loop on a failed deferred PrepareModuleLaunch().
    if (preparing_thread_) BootFailure();
    rex::ui::UnregisterBind("bind_ra3_optionen");
    optionen_.reset();
  }

  // Grafik: das Xenos-Plugin des SDK (Vulkan über NVK), derselbe Weg wie im Linux-Testbuild.
  void OnPostInitLogging() override {
    if (!sprache_) {
      REXLOG_ERROR("{}", daten_fehlen_);
      return;
    }
    BootStep("02 profile and settings");
    if (!rex::cvar::HasNonDefaultValue("gpu_plugin")) {
      rex::cvar::SetFlagByName("gpu_plugin", "xenos");
    }
    // Das Spiel und seine Erfolge richten sich nach der Sprache des Xbox-Profils. Ein früher gespeicherter Wert in
    // ra3.toml darf der gewählten Fassung nicht widersprechen.
    rex::cvar::SetFlagByName("user_language", std::to_string(sprache_->xbox));
    setenv("RA3_SPRACHE_AKTIV", sprache_->id, 1);  // für das Menü (ra3_menue.cpp)
    REXLOG_INFO("Sprache: {}", sprache_->id);
#if REX_PLATFORM_SWITCH
    RexSwitchPerfReport(REXCVAR_GET(log_enabled));  // rex_perfil.log
    // Sparsame Vorgaben für die Switch; ra3.toml kann sie überschreiben.
    for (const auto& [name, wert] : {std::pair{"anisotropic_override", "0"},
                                     std::pair{"gamma_render_target_as_unorm16", "false"},
                                     std::pair{"debug_overlay_at_boot", "false"},
                                     // Zeichen- und Audio-Thread vor den übrigen Threads des Spiels: sonst warten sie
                                     // bis zu 10 ms hinter einem davon (Idee aus fh1-nx).
                                     std::pair{"switch_hilos_audio_juego", "RenderThread,RWAudioCore Dac"}}) {
      if (!rex::cvar::HasNonDefaultValue(name)) {
        rex::cvar::SetFlagByName(name, wert);
      }
    }
    // Das Switch-Profil gibt dem Xbox-Profil seinen Namen (Spielerliste, Spielstände). Die Spielstände selbst bleiben für
    // alle Profile dieselben.
    if (const std::string name = rex::ui::SelectSwitchProfile(); !name.empty()) {
      rex::cvar::SetFlagByName("user_name", name);
    }
    // Handheld: GPU 460,8 statt 307,2 MHz (ein Profil, das auch Verkaufsspiele nutzen). Am Dock ohne Wirkung.
    RexSwitchApmPedirGpuMhz(460);
    RexSwitchApmAplicar();
#endif
    if (!rex::filesystem::first_launch::Summary().empty()) {
      REXLOG_INFO("[first launch] {}", rex::filesystem::first_launch::Summary());
    }
  }

  // Die Bildausgabe steckt im GPU-Plugin; hier geladen, damit ihr Name mitgegeben werden kann.
  void OnPreSetup(rex::RuntimeConfig& config) override {
    // Eine früher gespeicherte kleinere Auflösung gilt nur für NVK: die deko3D-Ausgabe zeichnet immer 1280 x 720.
    if (REXCVAR_GET(ra3_grafik) == "deko3d") {
#if REX_PLATFORM_SWITCH
      overlay_attached_ = ra3::overlay::Attach(config_path(), rex::filesystem::GetExecutableFolder());
      if (!overlay_attached_) REXLOG_ERROR("Display menu unavailable, check the shared font and input hooks");
#endif
      rex::cvar::SetFlagByName("ra3_breite", "1280");
      rex::cvar::SetFlagByName("ra3_hoehe", "720");
    }
    if (!config.graphics && !config.gpu_plugin.empty()) {
      const std::string grafik = REXCVAR_GET(ra3_grafik);
      config.graphics = rex::system::LoadGpuPlugin(config.gpu_plugin, grafik);
      REXLOG_INFO("Bildausgabe '{}': {}", grafik, config.graphics ? "geladen" : "FEHLER");
    }
  }

  // Validate a requested root in isolation. Otherwise prefer a complete installed
  // language before offering to extract a local disc on the Switch.
  void OnConfigurePaths(rex::PathConfig& paths) override {
    // No shader compiled on the spot (it held the ring thread for seconds): before the config file is read, so
    // ra3.toml can still change it.
#if RA3_DEKO3D
    REXCVAR_SET(deko_compilar_solo_en_fondo, true);
#endif
    REXCVAR_SET(log_single_file, true);  // jeder Start überschreibt die Protokolle, der vorige bleibt als _vorher
    const auto folder = rex::filesystem::GetExecutableFolder();
    auto startup = ra3::ResolveStartup(folder, paths.config_path, paths.game_data_root);
#if REX_PLATFORM_SWITCH
    std::error_code ec;
    if (!startup.selected && paths.game_data_root.empty() && std::filesystem::is_directory(folder, ec)) {
      static constexpr std::string_view kSkip[] = {"$SystemUpdate"};
      const rex::filesystem::first_launch::Options first_launch{"RED ALERT 3", "game", kSkip};
      const auto extracted = rex::filesystem::first_launch::ExtractIfNeeded(folder, first_launch);
      if (!extracted.empty()) startup = ra3::ResolveStartup(folder, paths.config_path, extracted);
    }
#endif
    if (startup.selected) {
      sprache_ = startup.selected->language;
      paths.game_data_root = startup.selected->folder;
      return;
    }
    paths.game_data_root.clear();
    daten_fehlen_ = std::move(startup.error);
#if REX_PLATFORM_SWITCH
    ErrorApplicationConfig meldung;
    if (R_SUCCEEDED(errorApplicationCreate(&meldung, daten_fehlen_.c_str(), nullptr))) errorApplicationShow(&meldung);
#endif
  }

 private:
  // The SDK opens rex_stderr.log before constructing the app. Keep a short
  // record even if startup stops before the standard logger is initialized.
  void BootStep(const char* step) {
    boot_step_ = step;
    std::fprintf(stderr, "[RA3 boot] %s\n", step);
    std::fflush(stderr);
  }
  bool BootFailure() const {
    std::fprintf(stderr, "[RA3 boot] failed at %s\n", boot_step_);
    std::fflush(stderr);
#if REX_PLATFORM_SWITCH
    const auto text = ra3::Tr("Start fehlgeschlagen bei {}", {boot_step_});
    ErrorApplicationConfig error;
    if (R_SUCCEEDED(errorApplicationCreate(&error, text.c_str(), "logs/rex/rex_stderr.log"))) {
      errorApplicationShow(&error);
    }
#endif
    return false;
  }

  const char* boot_step_ = "01 game folder";
  bool preparing_thread_ = false;
  const ra3::Language* sprache_ = nullptr;
#if REX_PLATFORM_SWITCH
  bool overlay_attached_ = false;
#endif
  std::string daten_fehlen_;
  std::unique_ptr<Ra3Optionen> optionen_;
};
