// Check the native shader lookup against the builder's independently computed filenames.
#include "generic_vertex.h"
#include "dksh_file.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <set>
#include <vector>

using namespace ra3::gpu;
namespace fs = std::filesystem;
static std::string stem(uint64_t id) {
  char name[32];
  std::snprintf(name,sizeof(name),"shader_%016llX",static_cast<unsigned long long>(id));
  return name;
}

static void synthetic() {
  // Two reads into the low and high halves of r1. Disjoint masks keep
  // them distinct even if the runtime reverses their instruction order.
  std::array<uint32_t,9> words={0x52001,0x1000,0, 4096,0xfc8,0, 4096,0x23f,0};
  auto first=GenericVertex::parse(words);
  assert(first && first->count==2);
  std::array<GenericVertex::Fetch,2> order;
  constexpr std::array<uint8_t,4> map{1,3,1,12};
  assert(first->match(map,order) && order[0].instruction==1);
  std::swap_ranges(words.begin()+3,words.begin()+6,words.begin()+6);
  words[5]=8;
  words[7]=0xfc1;
  auto second=GenericVertex::parse(words);
  assert(second && second->key==first->key && second->match(map,order));
  assert(order[0].instruction==2 && order[0].swizzle[0]==1 && order[0].swizzle[1]==0);
  assert(!second->match(std::array<uint8_t,4>{1,3,1,3},order));
  assert(!second->match(std::span(map).first(2),order));
  words[6]=8192;
  auto changed=GenericVertex::parse(words);
  assert(changed && changed->key!=first->key && !changed->match(map,order));
  words[6]=4096;
  words[7]=words[4];
  assert(!GenericVertex::parse(words));
  words[7]=0xfc6;
  assert(!GenericVertex::parse(words));
  words[7]=0xfc8;
  assert(!GenericVertex::parse(std::span(words).first(6)));
  words[0]=0x52000;
  assert(!GenericVertex::parse(words));
}

int main(int argc,char** argv) {
  synthetic();
  if (argc==1) return 0;
  assert(argc==3);
  const fs::path root(argv[1]), rom(argv[2]);
  std::set<uint64_t> keys;
  unsigned vs=0,ps=0;
  for (const auto& folder:{"vs_g","ps_n"}) {
    for (const auto& item:fs::directory_iterator(root/folder)) {
      auto name=item.path().filename().string();
      if (name.find(".ucode.bin.")==std::string::npos) continue;
      const auto bytes=item.file_size();
      assert(bytes && bytes%12==0 && bytes<=65535*4);
      std::vector<uint32_t> words(bytes/4);
      std::ifstream file(item.path(),std::ios::binary);
      assert(file.read(reinterpret_cast<char*>(words.data()),bytes));
      ShaderId id;
      for (auto w:words) id.word(w);
      assert(name.starts_with(stem(id.value)+".ucode.bin."));
      if (name.ends_with(".frag")) {
        for (auto ext:{".frag.dksh",".fast.frag.dksh"})
          assert(programAvailable((rom/(stem(id.value)+ext)).string(),1));
        ++ps;
        continue;
      }
      auto vertex=GenericVertex::parse(words);
      if (!vertex) { std::fprintf(stderr,"Failed to parse %s\n",name.c_str()); return 1; }
      const auto code=stem(vertex->key);
      assert(programAvailable((rom/(code+".gvert.dksh")).string(),0));
      assert(programAvailable((rom/(code+".ggeom.dksh")).string(),2));
      std::ifstream map(rom/(code+".gmap"),std::ios::binary);
      std::vector<uint8_t> layout(std::istreambuf_iterator<char>{map},{});
      std::vector<GenericVertex::Fetch> order(vertex->count);
      assert(vertex->match(layout,order));
      keys.insert(vertex->key);
      ++vs;
    }
  }
  assert(vs && ps);
  std::printf("PASS %u vertex programs, %zu generic keys, %u pixel programs and their DKSH variants.\n",
              vs,keys.size(),ps);
}
