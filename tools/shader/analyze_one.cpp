// One Xbox shader per process. The caller supplies only big-endian code words.
#include <rex/graphics/pipeline/shader/shader.h>
#include <rex/string/buffer.h>
#include <bit>
#include <iostream>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

int main(int argc,char** argv) {
#ifdef _WIN32
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  _setmode(_fileno(stdin),_O_BINARY);
  _setmode(_fileno(stdout),_O_BINARY);
#endif
  using namespace rex::graphics;
  if (argc!=2) return 2;
  const std::string stage=argv[1];
  if (stage!="vert" && stage!="frag") return 2;
  std::vector<uint32_t> words(65536);
  std::cin.read(reinterpret_cast<char*>(words.data()),words.size()*4);
  const auto bytes=std::cin.gcount();
  if (!std::cin.eof() || bytes<12 || bytes%12) return 3;
  words.resize(bytes/4);
  if constexpr (std::endian::native==std::endian::little)
    for (auto& word:words) word=std::byteswap(word);
  Shader shader(stage=="vert" ? xenos::ShaderType::kVertex : xenos::ShaderType::kPixel,
                0,words.data(),words.size(),std::endian::native);
  rex::string::StringBuffer buffer;
  shader.AnalyzeUcode(buffer);
  if (!shader.is_ucode_analyzed() || shader.ucode_disassembly().empty()) return 4;
  std::cout<<shader.ucode_disassembly();
  return std::cout.good() ? 0 : 5;
}
