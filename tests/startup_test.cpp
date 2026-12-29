#include <iostream>
#include "ra3_startup.h"

int main(int argc, char** argv) {
  if (argc != 3 && argc != 4) return 2;
  const auto startup = ra3::ResolveStartup(argv[1], argv[2], argc == 4 ? argv[3] : "");
  if (!startup.selected) {
    std::cerr << startup.error << '\n';
    return 1;
  }
  const auto& data = *startup.selected;
  if (data.state != ra3::DataState::kReady || !startup.error.empty()) return 3;
  std::cout << data.language->id << " " << data.language->xbox << " "
            << (data.speech ? data.speech->id : data.language->id) << '\n'
            << data.folder.string() << '\n';
}
