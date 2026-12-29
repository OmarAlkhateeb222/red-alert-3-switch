#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

namespace ra3::gpu {
constexpr uint32_t programAlignment=256;

// A single UAM program. The DKSH kinds for vertex and fragment are 0 and 1.
// Return the file length with the cursor back at byte 0 on success.
inline uint32_t programBytes(FILE* f,uint32_t kind) {
  if (!f || std::fseek(f,0,SEEK_END)) return 0;
  const long n=std::ftell(f);
  uint32_t hdr[6],stage;
  if (n<256 || n>1024*1024 || std::fseek(f,0,SEEK_SET) || std::fread(hdr,sizeof(hdr),1,f)!=1 ||
      hdr[0]!=0x48534b44 || hdr[1]!=sizeof(hdr) || hdr[5]!=1 ||
      hdr[2]+uint64_t(hdr[3])!=size_t(n) || hdr[2]%programAlignment ||
      !hdr[3] || hdr[3]%programAlignment || hdr[4]<sizeof(hdr) ||
      hdr[4]+uint64_t(4)>hdr[2] || std::fseek(f,hdr[4],SEEK_SET) ||
      std::fread(&stage,sizeof(stage),1,f)!=1 || stage!=kind || std::fseek(f,0,SEEK_SET)) return 0;
  return uint32_t(n);
}

inline bool programAvailable(const std::string& path,uint32_t kind) {
  FILE* f=std::fopen(path.c_str(),"rb");
  if (!f) return false;
  const auto n=programBytes(f,kind);
  std::fclose(f);
  return n!=0;
}
}  // namespace ra3::gpu
