#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace ra3::gpu {
// IDs describe shader code in Xbox byte order. These are lookup keys only.
struct ShaderId {
  uint64_t value = 1469598103934665603ULL;
  void byte(uint8_t b) { value = (value ^ b) * 1099511628211ULL; }
  void word(uint32_t w) {
    byte(w >> 24); byte(w >> 16); byte(w >> 8); byte(w);
  }
};

// D3D fills the vertex fetches at bind time. Identify the rest of the
// program and match each translated input by destination register and mask.
struct GenericVertex {
  struct Fetch {
    uint16_t instruction;
    uint8_t reg, mask;
    std::array<int32_t,4> swizzle;
  };
  static constexpr unsigned capacity = 32;
  using Swizzles = std::array<std::array<int32_t,4>,capacity>;
  std::array<Fetch,capacity> fetches{};
  unsigned count = 0;
  uint64_t key = 0;

  static std::optional<GenericVertex> parse(std::span<const uint32_t> words) {
    if (words.empty() || words.size()%3 || words.size()>65535) return {};
    GenericVertex result;
    const unsigned instructions = words.size()/3;
    unsigned limit = instructions;
    for (unsigned i=0; i<limit; ++i) {
      // Two packed 48-bit control instructions per group of three words.
      auto w = words.subspan(i*3,3);
      uint64_t pair[] = {w[0] | (uint64_t(w[1]&65535)<<32), (w[1]>>16) | (uint64_t(w[2])<<16)};
      for (auto cf : pair) {
        const unsigned op=cf>>44;
        if (!((op>=1 && op<=6) || op==13 || op==14)) continue;
        const unsigned first=cf&4095, n=(cf>>12)&7;
        if (!n) continue;
        if (n>6 || first<=i || first+n>instructions) return {};
        limit=std::min(limit,first);
        for (unsigned j=0; j<n; ++j) {
          const unsigned at=first+j;
          if (!(cf & (1ULL << (16+2*j))) || (words[at*3]&31)) continue;
          auto begin=result.fetches.begin(), end=begin+result.count;
          if (std::any_of(begin,end,[&](auto& f){return f.instruction==at;})) continue;
          if (result.count==capacity) return {};
          auto& f=result.fetches[result.count++];
          f.instruction=uint16_t(at);
          f.reg=(words[at*3]>>12)&63;
          for (unsigned k=0;k<4;++k) {
            unsigned s=(words[at*3+1]>>(3*k))&7;
            if (s==6) return {};
            if (s!=7) f.mask|=1u<<k;
            f.swizzle[k]=s==7 ? 4 : int32_t(s);
          }
          if (!f.mask) return {};
        }
      }
    }
    if (!result.count) return {};
    auto begin=result.fetches.begin(), end=begin+result.count;
    std::sort(begin,end,[](auto& a,auto& b){return a.instruction<b.instruction;});
    ShaderId hash;
    auto it=begin;
    for (unsigned i=0;i<instructions;++i) {
      bool fetch=it!=end && it->instruction==i;
      for (unsigned j=0;j<3;++j) hash.word(fetch ? 0 : words[i*3+j]);
      if (fetch) ++it;
    }
    std::sort(begin,end,[](auto& a,auto& b){
      return a.reg==b.reg ? a.mask<b.mask : a.reg<b.reg;
    });
    for (auto f=begin;f!=end;++f) {
      if (f!=begin && f[-1].reg==f->reg && f[-1].mask==f->mask) return {};
      hash.byte(f->reg);
      hash.byte(f->mask);
    }
    result.key=hash.value;
    return result;
  }

  // Return fetches in the compiled shader's input order. Reject missing,
  // ambiguous or repeated entries even when the file name matches.
  bool match(std::span<const uint8_t> map,std::span<Fetch> ordered) const {
    if (!count || count>capacity || map.size()!=count*2 || ordered.size()!=count) return false;
    uint32_t used=0;
    for (unsigned i=0;i<count;++i) {
      unsigned j=0;
      while (j<count && (fetches[j].reg!=map[2*i] || fetches[j].mask!=map[2*i+1])) ++j;
      if (j==count || (used & (1u<<j))) return false;
      used|=1u<<j;
      ordered[i]=fetches[j];
    }
    return true;
  }
};
}  // namespace ra3::gpu
