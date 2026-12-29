#pragma once

#include "indexed_shaders.h"
#include "dksh_file.h"
#include <cstdio>
#include <string>

namespace ra3::gpu {
struct ProgramPair {
  uint64_t vertex,pixel;
  bool generic=false;
  std::string vertexFile() const { return file(vertex,generic ? ".gvert" : ".vert"); }
  static std::string file(uint64_t key,const char* suffix) {
    char name[32];
    std::snprintf(name,sizeof(name),"shader_%016llX",static_cast<unsigned long long>(key));
    return name+std::string(suffix)+".dksh";
  }
};

// The SDK treats a failure during worker setup as fatal. Check mandatory
// programs on the main thread, where the app can report setup failure.
inline bool programsAvailable(const std::string& dir,std::span<const ProgramPair> pairs) {
  if (pairs.empty() || !programAvailable(dir+"present.vert.dksh",0)) return false;
  for (const auto name:{"present.frag.dksh","present_fxaa.frag.dksh","menu.frag.dksh"})
    if (!programAvailable(dir+name,1)) return false;
  for (auto pair:pairs) {
    if (!programAvailable(dir+pair.vertexFile(),0) ||
        !programAvailable(dir+ProgramPair::file(pair.pixel,".frag"),1)) return false;
  }
  return true;
}

// Written by build_shaders.py. Read integers individually to avoid alignment
// assumptions about the consecutive, variable-sized records in the file.
inline bool readCatalog(const std::string& path,IndexedShaders& shaders,std::vector<ProgramPair>& pairs) {
  static_assert(std::endian::native==std::endian::little);
  std::unique_ptr<FILE,decltype(&std::fclose)> file(std::fopen(path.c_str(),"rb"),&std::fclose);
  if (!file || std::fseek(file.get(),0,SEEK_END)) return false;
  const auto size=std::ftell(file.get());
  if (size<8 || size>4*1024*1024 || std::fseek(file.get(),0,SEEK_SET)) return false;
  auto read=[&](auto& value){return std::fread(&value,sizeof(value),1,file.get())==1;};
  uint32_t tag,count;
  if (!read(tag) || (tag!=0x31493352 && tag!=0x32493352) || !read(count) || !count || count>64) return false;
  IndexedShaders next;
  std::vector<ProgramPair> names;
  for (uint32_t id=1;id<=count;++id) {
    ProgramPair pair;
    uint32_t slot,nv,np;
    if (!read(pair.vertex) || !read(pair.pixel) || !read(slot) || !read(nv) || !read(np) ||
        !nv || !np || nv>65535 || np>65535) return false;
    pair.generic=tag==0x32493352 && slot==0xffffffffu;
    if (!pair.generic && (slot<3 || slot>=96)) return false;
    std::vector<uint32_t> v(nv),p(np);
    if (std::fread(v.data(),4,nv,file.get())!=nv || std::fread(p.data(),4,np,file.get())!=np) return false;
    if (pair.generic) {
      std::array<uint8_t,6> map;
      if (!read(map) || !next.addGeneric(id,pair.vertex,v,pair.pixel,p,map)) return false;
    } else if (!next.add({id,slot,0},pair.vertex,v,pair.pixel,p)) return false;
    names.push_back(pair);
  }
  if (std::ftell(file.get())!=size) return false;
  shaders=std::move(next);
  pairs=std::move(names);
  return true;
}
}  // namespace ra3::gpu
