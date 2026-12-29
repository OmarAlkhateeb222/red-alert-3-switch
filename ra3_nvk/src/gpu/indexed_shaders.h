#pragma once

#include "shader_addresses.h"
#include "xenos_draw.h"
#include <rex/graphics/pipeline/shader/shader.h>
#include <bit>
#include <memory>
#include <optional>
#include <vector>

namespace ra3::gpu {
// One explicitly supported pair of precompiled shaders. The ID selects the
// matching native programs and system transform in the backend.
struct IndexedLayout {
  uint32_t id;
  unsigned vertex, texture;
  std::optional<VertexDeclaration> declaration{};
  bool operator==(const IndexedLayout&) const = default;
};

class IndexedShaders {
  using Stage = rex::graphics::xenos::ShaderType;
  using Shader = rex::graphics::Shader;
  struct Pair { Shader* vs; Shader* ps; IndexedLayout layout; };
  struct Template {
    uint32_t id;
    uint64_t key;
    unsigned first;
    std::array<uint8_t,6> map;
    std::vector<uint32_t> code;
    Shader* pixel;
  };
  struct Bank {
    ShaderAddresses<Shader> cache;
    std::vector<std::unique_ptr<Shader>> shaders;
    size_t longest = 0;

    Shader* find(std::span<const uint32_t> code) const {
      for (auto& shader : shaders)
        if (shader->ucode_dword_count()==code.size() &&
            !std::memcmp(shader->ucode_dwords(),code.data(),code.size_bytes())) return shader.get();
      return nullptr;
    }
    Shader* add(Stage type,uint64_t key,std::span<const uint32_t> code) {
      if (auto* existing=find(code)) return existing;
      longest = std::max(longest,code.size());
      shaders.push_back(std::make_unique<Shader>(type,key,code.data(),code.size(),std::endian::native));
      return shaders.back().get();
    }
  };
  // Address tables are too large for a homebrew thread's stack.
  std::unique_ptr<Bank> vs = std::make_unique<Bank>(), ps = std::make_unique<Bank>();
  std::vector<Pair> pairs;
  std::vector<Template> templates;
  unsigned boundCount=0;
  std::vector<uint32_t> scratch;

  Shader* bindGeneric() {
    // Keep SDK object addresses stable. Bound the number of distinct
    // declarations accepted from the command stream for this catalog.
    if (templates.empty() || boundCount>=64) return nullptr;
    const auto parsed=GenericVertex::parse(scratch);
    if (!parsed) return nullptr;
    for (const auto& entry:templates) {
      if (entry.key!=parsed->key || scratch.size()!=entry.code.size() ||
          VertexDeclaration::firstFetch(*parsed)!=entry.first) continue;
      auto split=entry.first*3;
      if (!std::equal(scratch.begin(),scratch.begin()+split,entry.code.begin()) ||
          !std::equal(scratch.begin()+split+9,scratch.end(),entry.code.begin()+split+9)) continue;
      const auto declaration=VertexDeclaration::bind(scratch,*parsed,entry.map,0);
      if (!declaration) return nullptr;
      auto* shader=vs->add(Stage::kVertex,entry.key,scratch);
      // One vertex declaration may be used by several explicitly registered
      // effects. Install the entire set before the address cache can hit.
      for (const auto& approved:templates)
        if (approved.key==entry.key)
          pairs.push_back({shader,approved.pixel,{approved.id,0,0,declaration}});
      ++boundCount;
      return shader;
    }
    return nullptr;
  }

 public:
  // Register once on the command processor thread. The catalog owns stable
  // SDK Shader objects. Unknown guest code never grows the catalog.
  bool add(IndexedLayout layout,uint64_t vsKey,std::span<const uint32_t> vertex,
           uint64_t psKey,std::span<const uint32_t> pixel) {
    if (layout.declaration || vertex.empty() || pixel.empty() || vertex.size()>65535 || pixel.size()>65535 ||
        layout.vertex>=96 || layout.texture>=32 || layout.vertex/3==layout.texture) return false;
    auto* v = vs->find(vertex);
    auto* p = ps->find(pixel);
    for (const auto& entry:templates)
      if (entry.id==layout.id || entry.key==vsKey ||
          (p!=entry.pixel && entry.pixel->ucode_data_hash()==psKey)) return false;
    if ((v && v->ucode_data_hash()!=vsKey) || (p && p->ucode_data_hash()!=psKey)) return false;
    for (auto& pair : pairs) {
      if (v==pair.vs && p==pair.ps) return pair.layout==layout;
      if (pair.layout.id==layout.id || (v!=pair.vs && vsKey==pair.vs->ucode_data_hash()) ||
          (p!=pair.ps && psKey==pair.ps->ucode_data_hash())) return false;
    }
    pairs.push_back({vs->add(Stage::kVertex,vsKey,vertex),ps->add(Stage::kPixel,psKey,pixel),layout});
    return true;
  }

  // Shared vertex keys require identical disc instructions and input order.
  // Only approved pixel programs can be paired with the resulting shader.
  bool addGeneric(uint32_t id,uint64_t key,std::span<const uint32_t> vertex,
                  uint64_t psKey,std::span<const uint32_t> pixel,std::array<uint8_t,6> map) {
    if (!id || boundCount || templates.size()>=64 || pixel.empty() || pixel.size()>65535) return false;
    auto parsed=GenericVertex::parse(vertex);
    std::array<GenericVertex::Fetch,3> order;
    if (!parsed || parsed->key!=key || !parsed->match(map,order)) return false;
    const auto first=VertexDeclaration::firstFetch(*parsed);
    if (!first) return false;
    ShaderId hash;
    for (auto word:pixel) hash.word(word);
    if (hash.value!=psKey) return false;
    auto* p=ps->find(pixel);
    if (p && p->ucode_data_hash()!=psKey) return false;
    for (const auto& pair:pairs)
      if (pair.layout.id==id || pair.vs->ucode_data_hash()==key ||
          (p!=pair.ps && pair.ps->ucode_data_hash()==psKey)) return false;
    for (const auto& entry:templates) {
      if (entry.id==id || (p!=entry.pixel && entry.pixel->ucode_data_hash()==psKey)) return false;
      if (entry.key==key && (entry.pixel==p || entry.map!=map ||
          !std::equal(entry.code.begin(),entry.code.end(),vertex.begin(),vertex.end()))) return false;
    }
    templates.push_back({id,key,*first,map,{vertex.begin(),vertex.end()},ps->add(Stage::kPixel,psKey,pixel)});
    vs->longest=std::max(vs->longest,vertex.size());
    return true;
  }

  struct Sources { std::span<const uint32_t> vertex,pixel; };
  Sources sources(uint32_t id) const {
    for (const auto& entry:templates)
      if (entry.id==id) return {entry.code,entry.pixel->ucode_data()};
    return {};
  }

  Shader* load(Stage type,uint32_t address,const uint32_t* guest,uint32_t words) {
    auto* bank = type==Stage::kVertex ? vs.get() : type==Stage::kPixel ? ps.get() : nullptr;
    if (!bank || !guest || !words || words>bank->longest) return nullptr;
    scratch.resize(words);
    std::memcpy(scratch.data(),guest,words*sizeof(uint32_t));
    if constexpr (std::endian::native==std::endian::little)
      for (auto& word : scratch) word=std::byteswap(word);
    if (auto* cached=bank->cache.lookup(address,scratch)) return cached;
    auto* shader=bank->find(scratch);
    if (!shader && type==Stage::kVertex) shader=bindGeneric();
    if (shader) bank->cache.remember(address,*shader);
    return shader;
  }

  std::optional<IndexedLayout> match(const Shader* vertex,const Shader* pixel) const {
    for (auto& pair : pairs)
      if (vertex==pair.vs && pixel==pair.ps) return pair.layout;
    return std::nullopt;
  }
  void invalidateAddresses() { vs->cache.clear(); ps->cache.clear(); }
};

// Shared by the SDK callback and the offline packet replay. Resolve the shader
// pair before reading any guest resource, then validate the DMA description.
template<class IndexInfo,class Map,class Submit>
bool dispatchIndexed(const IndexedShaders& shaders,const rex::graphics::Shader* vs,
                     const rex::graphics::Shader* ps,const rex::graphics::RegisterFile& regs,
                     rex::graphics::xenos::PrimitiveType primitive,uint32_t count,
                     const IndexInfo* indices,bool explicitMode,Map&& map,Submit&& submit) {
  const auto layout=shaders.match(vs,ps);
  if (!layout || !matchesIndexedDraw(regs,primitive,count,indices,explicitMode)) return false;
  auto upload=decodeIndexedDraw(regs,layout->vertex,layout->texture,map,
                                layout->declaration ? &*layout->declaration : nullptr);
  return upload && submit(layout->id,std::move(*upload));
}
}  // namespace ra3::gpu
