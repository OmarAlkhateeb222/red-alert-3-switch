// Offline ReXGlue front end for the owner's already mapped PowerPC PE.
// Uses only the SDK's in-memory analysis and emission interfaces.
#include <rex/codegen/analyze.h>
#include <rex/codegen/codegen_writer.h>
#include <rex/codegen/manifest.h>
#include <rex/logging.h>
#include <rex/system/export_resolver.h>
#include <rex/system/module.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>

namespace {
using namespace rex::codegen;
using namespace rex::runtime;
using json = nlohmann::json;

class MappedProgram final : public Module {
  std::string title = "ra3";
  std::vector<uint8_t> image;
  uint32_t base, start, pdata, pdataSize;

 public:
  MappedProgram(const json& layout, const char* file) : Module(nullptr) {
    base = layout.at("base");
    start = layout.at("entry");
    pdata = layout.at("pdata");
    pdataSize = layout.at("pdata_size");
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() != 0xc30000) throw std::runtime_error("Wrong image length");
    image.resize(input.tellg());
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(image.data()), image.size()) || image[0] != 'M' || image[1] != 'Z')
      throw std::runtime_error("Invalid PE file");
    for (const auto& row : layout.at("sections")) {
      uint32_t rva = row.at("rva"), size = row.at("size");
      if (rva >= image.size() || size > image.size() - rva) throw std::runtime_error("Invalid section range");
      binary_sections_.push_back({row.at("name"), base + rva, size, image.data() + rva,
                                  row.at("executable"), row.at("writable")});
    }
    for (const auto& row : layout.at("imports")) {
      std::string lib = row.at("lib");
      uint32_t addr = row.at("address");
      binary_symbols_.push_back({lib + "@" + std::to_string(row.at("ordinal").get<uint16_t>()),
                                 addr, 16, BinarySymbolType::Import});
    }
  }
  const std::string& name() const override { return title; }
  bool is_executable() const override { return true; }
  uint32_t base_address() const override { return base; }
  uint32_t image_size() const override { return image.size(); }
  uint32_t entry_point() const override { return start; }
  uint32_t exception_directory_address() const override { return base + pdata; }
  uint32_t exception_directory_rva() const override { return pdata; }
  uint32_t exception_directory_size() const override { return pdataSize; }
};

int run(const char* manifestPath, const char* layoutPath, const char* pe) {
  auto project = ManifestConfig::Load(std::filesystem::absolute(manifestPath));
  if (!project || project->projectName != "ra3" || !project->modules.empty())
    throw std::runtime_error("Expected single-module ra3 manifest");
  std::ifstream file(layoutPath);
  const auto layout = json::parse(file);
  MappedProgram program(layout, pe);
  std::vector<std::unique_ptr<Export>> storage;
  std::map<std::string, std::vector<Export*>> tables;
  for (const auto& row : layout.at("imports")) {
    const auto ordinal = row.at("ordinal").get<uint16_t>();
    auto& table = tables[row.at("lib").get<std::string>()];
    if (table.size() <= ordinal) table.resize(ordinal + 1);
    std::string name = row.at("name");
    storage.emplace_back(std::make_unique<Export>(ordinal, Export::Type::kFunction, name.c_str()));
    table[ordinal] = storage.back().get();
  }
  ExportResolver resolver;
  for (auto& [lib, table] : tables) resolver.RegisterTable(lib, &table);
  auto ctx = CodegenContext::Create(BinaryView::fromModule(program), std::move(project->entrypoint.recompiler));
  ctx.setConfigDir(project->manifestDir);
  ctx.setResolver(&resolver);
  auto& state = ctx.analysisState();
  state.format = "xex";
  state.loadAddress = program.base_address();
  state.entryPoint = program.entry_point();
  state.imageSize = program.image_size();
  auto result = Analyze(ctx);
  if (!result) throw std::runtime_error(result.error().message);
  if (!state.moduleImports.empty()) throw std::runtime_error("Unresolved imports in the function graph");
  CodegenWriter writer(ctx);
  if (!writer.write(false)) throw std::runtime_error("Recompilation failed");
  std::cout << "Generated " << writer.writtenFiles().size() << " files from the mapped PE.\n";
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) return 2;
  rex::InitLogging();
  int status = 1;
  try {
    status = run(argv[1], argv[2], argv[3]);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
  }
  rex::ShutdownLogging();
  return status;
}
