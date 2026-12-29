#pragma once

#include <optional>

#include "ra3_sprache.h"

namespace ra3 {

// ReXApp calls OnConfigurePaths before loading ra3.toml. Only read the two string
// preferences needed to choose the game data and localize a startup error.
inline std::string StartupSetting(const std::filesystem::path& config, std::string_view key) {
  std::ifstream input(config);
  std::string value;
  for (std::string line; std::getline(input, line);) {
    std::string_view text(line);
    const auto trim = [&] { text.remove_prefix(std::min(text.size(), text.find_first_not_of(" \t\r"))); };
    trim();
    if (!text.starts_with(key)) continue;
    text.remove_prefix(key.size());
    trim();
    if (!text.starts_with('=')) continue;
    text.remove_prefix(1);
    trim();
    if (!text.starts_with('"') && !text.starts_with('\'')) continue;
    const auto end = text.find(text.front(), 1);
    if (end == std::string_view::npos) continue;
    const auto word = text.substr(1, end - 1);
    text.remove_prefix(end + 1);
    trim();
    if (text.empty() || text.starts_with('#')) value = word;
  }
  return value;
}

struct StartupData {
  std::optional<LanguageData> selected;
  std::string error;
};

inline StartupData ResolveStartup(const std::filesystem::path& program, const std::filesystem::path& config,
                                  const std::filesystem::path& explicit_root = {}) {
  SetMenuLanguage(StartupSetting(config, "ra3_menuesprache"));
  const auto preferred = StartupSetting(config, "ra3_sprache");
  const auto languages = FindLanguages(program, explicit_root);
  StartupData result;
  for (const auto& data : languages) {
    if (data.state != DataState::kReady) continue;
    if (!result.selected || preferred == data.language->id) result.selected = data;
  }
  if (!result.selected) {
    result.error = MissingDataMessage(languages, program);
    if (!explicit_root.empty()) result.error += "\n--game_data_root " + explicit_root.string();
  }
  return result;
}

}  // namespace ra3
