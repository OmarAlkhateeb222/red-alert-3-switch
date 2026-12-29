// Sprachfassungen von Red Alert 3: sucht die Ordner mit Spieldaten und sagt, welche Sprachen darin vollständig sind.
// Der Start (ra3_app.h) wählt damit den Datenordner, das Menü (ra3_menue.cpp) zeigt die Liste.
//
// Gesucht wird neben dem Programm (game_root/, game/, games/<Name>/) und in games/<Name>/ eine Ebene höher, auf der Switch
// also auch in /switch/games/<Name>/. Liegen die Daten dort eine Ebene tiefer oder in einem anderen Ordner neben dem
// Programm, finden sie sich auch. Der Ordnername ist frei. Welche Sprachen ein Ordner enthält, sagen seine Dateien
// german.cfg, english.cfg und so weiter; jede nennt die .big-Dateien, die das Spiel für diese Sprache öffnet.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "ra3_texte.h"

namespace ra3 {

struct Language {
  const char* id;      // Name der .cfg-Datei, zugleich der Wert von ra3_sprache
  const char* name;
  const char* folder;  // vorgeschlagener Ordnername
  uint32_t xbox;       // Sprache des Xbox-Profils (XLanguage)
  bool always;         // auch ohne Daten in der Liste zeigen
};
inline constexpr Language kLanguages[] = {
    {"english", "Englisch", "en-es", 1, true},     {"german", "Deutsch", "de", 3, true},
    {"spanish", "Spanisch", "en-es", 5, true},     {"french", "Französisch", "fra-can", 4, true},
    {"italian", "Italienisch", "ita", 6, true},    {"russian", "Russisch", "rus", 12, true},
    {"polish", "Polnisch", "pol", 11, false},      {"czech", "Tschechisch", "cze", 1, false},
    {"hungarian", "Ungarisch", "hun", 1, false},   {"korean", "Koreanisch", "kor", 7, false},
    {"chinese_t", "Chinesisch", "chi", 8, false},  {"japanese", "Japanisch", "jap", 2, false},
};
inline const Language* FindLanguage(std::string_view id) {
  for (const Language& l : kLanguages)
    if (id == l.id) return &l;
  return nullptr;
}

enum class DataState { kMissing, kOtherVersion, kIncomplete, kReady };
struct LanguageData {
  const Language* language = nullptr;
  DataState state = DataState::kMissing;
  std::filesystem::path folder;
  std::string missing;        // erste fehlende Datei; leer, wenn eine Kopie abgebrochen ist
  const Language* speech = nullptr;  // Sprachausgabe, wenn sie eine andere Sprache hat
};

// Der übersetzte Spielcode passt nur zu genau diesem Programm. Die Fassungen unterscheiden sich im Kopf der default.xex
// (Region, Unterschrift), die Prüfsumme des Programms selbst (image_hash) ist bei passenden gleich.
inline uint32_t ReadBigEndian(const uint8_t* bytes) {
  return uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 | uint32_t(bytes[2]) << 8 | bytes[3];
}

inline bool SameProgram(const std::filesystem::path& xex) {
  static constexpr uint8_t kImageHash[20] = {0xb6, 0xe4, 0x5f, 0x16, 0x54, 0x11, 0x7e, 0x43, 0x7c, 0x70,
                                             0x8d, 0x29, 0x81, 0x01, 0xc5, 0xec, 0x2d, 0x01, 0x36, 0x1a};
  std::ifstream file(xex, std::ios::binary);
  uint8_t head[24];
  if (!file.read(reinterpret_cast<char*>(head), sizeof(head)) || std::memcmp(head, "XEX2", 4) != 0) return false;
  const uint32_t header_size = ReadBigEndian(head + 8), security = ReadBigEndian(head + 16);
  std::error_code ec;
  if (std::filesystem::file_size(xex, ec) <= header_size || ec || security < sizeof(head) ||
      uint64_t(security) + 0x114 + sizeof(kImageHash) > header_size) return false;
  uint8_t hash[sizeof(kImageHash)];
  return file.seekg(std::streamoff(security) + 0x114) && file.read(reinterpret_cast<char*>(hash), sizeof(hash)) &&
         std::memcmp(hash, kImageHash, sizeof(hash)) == 0;
}

inline std::string LowerName(std::string name) {
  std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return name;
}

// Only inspect the archive header here. Full byte verification runs on the PC before transfer.
inline bool ValidBig(const std::filesystem::path& file) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(file, ec)) return false;
  uint8_t header[16];
  std::ifstream stream(file, std::ios::binary);
  if (!stream.read(reinterpret_cast<char*>(header), sizeof(header)) || std::memcmp(header, "BIG4", 4)) return false;
  const uint32_t size = uint32_t(header[4]) | uint32_t(header[5]) << 8 | uint32_t(header[6]) << 16 |
                        uint32_t(header[7]) << 24;
  const uint32_t count = ReadBigEndian(header + 8), index = ReadBigEndian(header + 12);
  return index >= sizeof(header) && index < size && count && count <= (index - sizeof(header)) / 9 &&
         std::filesystem::file_size(file, ec) == size && !ec;
}

inline bool HasMovie(const std::filesystem::path& folder) {
  std::error_code ec;
  for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code entry_ec;
    if (LowerName(it->path().extension().string()) == ".vp6" && it->is_regular_file(entry_ec) &&
        it->file_size(entry_ec) > 0 && !entry_ec) return true;
  }
  return false;
}

inline LanguageData CheckLanguage(const std::filesystem::path& folder, const Language& language, bool same_program) {
  LanguageData data{&language, DataState::kIncomplete, folder, {}, nullptr};
  std::error_code ec;
  if (std::filesystem::exists(folder / ".extracting", ec) || ec) return data;
  if (!same_program) {
    data.state = DataState::kOtherVersion;
    return data;
  }
  data.missing = std::string(language.id) + ".cfg";
  const auto path = folder / data.missing;
  if (!std::filesystem::is_regular_file(path, ec) || std::filesystem::file_size(path, ec) > 65536) return data;
  std::ifstream cfg(path);
  std::vector<std::string> archives;
  for (std::string line; std::getline(cfg, line);) {
    std::istringstream fields(line);
    std::string command, name, extra;
    if (!(fields >> command) || LowerName(command) != "add-big") continue;
    if (!(fields >> name) || (fields >> extra)) return data;
    std::replace(name.begin(), name.end(), '\\', '/');
    const std::string key = LowerName(name);
    if (!key.starts_with("data/") || !key.ends_with(".big") || key.size() <= 9 ||
        key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-", 5) != key.size() - 4) return data;
    if (!ValidBig(folder / name)) {
      data.missing = name;
      return data;
    }
    archives.push_back(key);
    if (key.ends_with("audio.big")) {
      const auto speech = key.substr(5, key.size() - 5 - 9);
      if (speech != language.id) data.speech = FindLanguage(speech);
    }
  }
  if (cfg.bad()) return data;
  const auto listed = [&](const std::string& name) {
    return std::find(archives.begin(), archives.end(), name) != archives.end();
  };
  if (!listed("data/system.big") || !listed("data/game.big") || !listed("data/apt.big") ||
      !listed("data/mapsmiscofficial.big")) return data;
  if (std::string_view(language.folder) == "en-es" &&
      (!listed(std::string("data/") + language.id + ".big") || !listed("data/englishaudio.big"))) return data;
  if (!HasMovie(folder / "Data/movies")) {
    data.missing = "Data/movies/*.vp6";
    return data;
  }
  data.missing.clear();
  data.state = DataState::kReady;
  return data;
}

inline std::vector<std::filesystem::path> Subfolders(const std::filesystem::path& folder) {
  std::vector<std::filesystem::path> found;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code entry_ec;
    if (it->is_directory(entry_ec)) found.push_back(it->path());
  }
  std::sort(found.begin(), found.end());
  return found;
}
inline bool HasProgram(const std::filesystem::path& folder) {
  std::error_code ec;
  return std::filesystem::is_regular_file(folder / "default.xex", ec);
}

// Je Sprache der beste Fund, in der Reihenfolge von kLanguages. Sprachen ohne Daten stehen mit kMissing darin.
inline std::vector<LanguageData> FindLanguages(const std::filesystem::path& program_folder,
                                               const std::filesystem::path& explicit_root = {}) {
  std::vector<LanguageData> all;
  for (const Language& l : kLanguages) all.push_back({&l, DataState::kMissing, {}, {}, nullptr});
  if (program_folder.empty() && explicit_root.empty()) return all;
  const auto parent = program_folder.parent_path();
  std::vector<std::filesystem::path> folders;
  const auto add = [&](const std::filesystem::path& folder) {
    if (HasProgram(folder)) {
      folders.push_back(folder);
      return;
    }
    for (const auto& inner : Subfolders(folder))
      if (HasProgram(inner)) folders.push_back(inner);
  };
  if (!explicit_root.empty()) {
    if (HasProgram(explicit_root)) folders.push_back(explicit_root);
  } else {
    add(program_folder / "game_root");
    add(program_folder / "game");
    for (const auto& games : {program_folder / "games", parent / "games"})
      for (const auto& folder : Subfolders(games)) add(folder);
    if (HasProgram(program_folder)) folders.push_back(program_folder);
    // Sonst irgendwo neben dem Programm. Dort liegen auch andere Spiele, daher zählt nur das passende Programm.
    for (const auto& place : {program_folder, parent}) {
      if (place == place.root_path()) continue;
      for (const auto& folder : Subfolders(place))
        if (HasProgram(folder) && SameProgram(folder / "default.xex")) folders.push_back(folder);
    }
  }
  std::vector<std::filesystem::path> checked;
  for (const auto& folder : folders) {
    if (std::find(checked.begin(), checked.end(), folder) != checked.end()) continue;
    checked.push_back(folder);
    std::error_code ec;
    const bool same = SameProgram(folder / "default.xex");
    for (LanguageData& best : all) {
      if (best.state == DataState::kReady) continue;
      if (!std::filesystem::is_regular_file(folder / (std::string(best.language->id) + ".cfg"), ec)) continue;
      LanguageData data = CheckLanguage(folder, *best.language, same);
      if (data.state > best.state) best = std::move(data);
    }
  }
  return all;
}

// Für den Start ohne brauchbare Daten: was gefunden wurde, was fehlt und wohin die Daten gehören.
inline std::string MissingDataMessage(const std::vector<LanguageData>& all, const std::filesystem::path& program_folder) {
  std::string text = std::string(Tr("Red Alert 3 findet keine vollständigen Spieldaten.")) + "\n\n";
  for (const LanguageData& data : all) {
    const std::string name = Tr(data.language->name), folder = data.folder.string();
    if (data.state == DataState::kIncomplete)
      text += (data.missing.empty() ? Tr("{}: In {} ist das Kopieren nicht fertig.", {name, folder})
                                    : Tr("{}: In {} fehlt {}", {name, folder, data.missing})) + "\n";
    else if (data.state == DataState::kOtherVersion)
      text += Tr("{}: Die default.xex in {} gehört zu einer anderen Spielversion.", {name, folder}) + "\n";
  }
  const auto games = program_folder.parent_path() / "games";
  return text + Tr("Die Daten gehören zum Beispiel nach {} oder {}. Direkt darin liegen default.xex, die .cfg-Dateien und der Ordner Data.",
                   {(games / "en-es").string(), (games / "de").string()});
}

}  // namespace ra3
