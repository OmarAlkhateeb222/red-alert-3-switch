#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace ra3::gpu::terrain {
constexpr unsigned side=16;
constexpr unsigned cells=side*side;
constexpr unsigned corners=(side+1)*(side+1);
constexpr unsigned cellWords=cells*5,cornerWords=corners*3;
constexpr unsigned tableWords=cellWords+cornerWords+1;

struct Vertex {
  std::array<float,4> position,base,detail;
};
static_assert(sizeof(Vertex)==12*sizeof(float));

inline int lo(uint32_t pair) { return int16_t(pair); }
inline int hi(uint32_t pair) { return int16_t(pair>>16); }

// Weights must remain unclamped until after raster interpolation, especially
// where two diagonal blends intersect.
constexpr float weight(int code,int x,int y) {
  switch (code) {
    case 0: return 0;
    case 2: return 1-x;
    case 3: return y;
    case 4: return 1-y;
    case 5: return x+y-1;
    case 6: return x-y;
    case 7: return x+y;
    case 8: return 1+x-y;
    case 9: return y-x;
    case 10: return 1-x-y;
    case 11: return 1+y-x;
    case 12: return 2-x-y;
    default: return x;
  }
}

// Cell data holds three UV origins, two blend codes and the diagonal.
// Shared positions in stream 95 are already in map units. Never interpolate
// the origin, or multiply a shared XY coordinate by per-cell material data.
inline Vertex vertex(const uint32_t* tables,unsigned id) {
  const unsigned cell=id/4;
  const auto* mat=tables+cell*5;
  const bool rotate=hi(mat[4])!=0;
  const unsigned corner=(id+unsigned(rotate))&3;
  const int x=corner>=2, y=corner==0 || corner==3;
  const unsigned shared=(cell/side+y)*(side+1)+cell%side+x;
  const auto* pos=tables+cellWords+shared*3;
  // The title's terrain program uses 30,000 subunits for the full atlas.
  // Each tile covers 469 subunits (about 32 texels at 2048 pixels).
  constexpr float unit=1.f/30000.f;
  const int du=x*469,dv=(1-y-int(rotate))*469;
  auto u=[&](unsigned k){ return float(hi(mat[k])+du)*unit; };
  auto v=[&](unsigned k){ return float(lo(mat[k])+dv)*unit; };
  return {{float(hi(pos[0])),float(lo(pos[0])),float(hi(pos[1])),1.f},
          {u(0),v(0),weight(lo(mat[3]),x,y),weight(hi(mat[3]),x,y)},
          {u(1),v(1),v(2),u(2)}};
}

// Keep the compacted index base for partial patches. Each submitted triangle
// must belong to a single cell, even when a patch omits some cells.
inline bool expand(std::vector<uint32_t>& words,std::span<const uint16_t> indices) {
  if (words.size()!=tableWords || indices.empty() || indices.size()%3) return false;
  const unsigned first=words.back();
  const unsigned last=*std::max_element(indices.begin(),indices.end());
  if (first>=cells*4 || last>=cells*4-first) return false;
  for (size_t i=0;i<indices.size();i+=3) {
    const unsigned cell=(first+indices[i])/4;
    if ((first+indices[i+1])/4!=cell || (first+indices[i+2])/4!=cell) return false;
  }
  std::vector<uint32_t> packed((last+1)*12);
  for (unsigned i=0;i<=last;++i) {
    const auto result=vertex(words.data(),first+i);
    std::memcpy(packed.data()+12*i,&result,sizeof(result));
  }
  words.swap(packed);
  return true;
}

// Camera and lighting constants change independently of the tile tables.
// Cache only the expanded attributes. Match the entire table and topology,
// including the compacted base, before bypassing validation and expansion.
class Cache {
  struct Entry {
    std::vector<uint32_t> table,vertices;
    std::vector<uint16_t> faces;
    uint64_t used=0;
    uint32_t origin=0;
  };
  std::array<Entry,96> entries{};
  uint64_t clock=0;
 public:
  unsigned hits=0;
  std::span<const uint32_t> get(std::span<const uint32_t> table,std::span<const uint16_t> faces) {
    if (table.size()!=tableWords || faces.empty() || faces.size()>cells*6) return {};
    Entry* next=&entries.front();
    for (auto& e:entries) {
      if (e.used && e.origin==table[cellWords] && e.faces.size()==faces.size() &&
          !std::memcmp(e.table.data(),table.data(),table.size_bytes()) &&
          !std::memcmp(e.faces.data(),faces.data(),faces.size_bytes())) {
        e.used=++clock;
        ++hits;
        return e.vertices;
      }
      if (e.used<next->used) next=&e;
    }
    std::vector<uint32_t> vertices(table.begin(),table.end());
    if (!expand(vertices,faces)) return {};
    next->table.assign(table.begin(),table.end());
    next->faces.assign(faces.begin(),faces.end());
    next->vertices=std::move(vertices);
    next->origin=table[cellWords];
    next->used=++clock;
    return next->vertices;
  }
};
}  // namespace ra3::gpu::terrain
