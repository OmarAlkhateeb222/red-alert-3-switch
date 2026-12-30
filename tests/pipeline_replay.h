#pragma once

#include "xenos_fixture.h"
#include "indexed_shaders.h"
#include <rex/memory/ring_buffer.h>

namespace fixture::replay {
namespace memory = rex::memory;
using namespace rex::graphics;
using ra3::gpu::IndexedUpload;

// Original tags for the fixture's precompiled GLSL pair. These identify the
// test programs and are never executed as Xenos microcode.
inline constexpr std::array<uint32_t,3> vertex{0x56455254,0x00030008,0x00000004};
inline constexpr std::array<uint32_t,3> pixel{0x5049584c,0x00000000,0x00000001};
inline constexpr ra3::gpu::IndexedLayout layout{1,3,0};

inline std::vector<uint32_t> streamFor(const XboxFixture& source,
                                       std::span<const uint32_t> vs=vertex,
                                       std::span<const uint32_t> ps=pixel) {
  std::vector<uint32_t> stream;
  auto bind = [&](xe::ShaderType type,const auto& code) {
    stream.push_back(std::byteswap(xe::MakePacketType3(xe::PM4_IM_LOAD_IMMEDIATE,2+code.size())));
    stream.push_back(std::byteswap(uint32_t(type)));
    stream.push_back(std::byteswap(uint32_t(code.size())));
    for (auto word:code) stream.push_back(std::byteswap(word));
  };
  bind(xe::ShaderType::kVertex,vs);
  bind(xe::ShaderType::kPixel,ps);
  stream.insert(stream.end(),source.packets.begin(),source.packets.end());
  return stream;
}

// Isolate the pinned SDK's actual packet handlers from the worker, clocks,
// kernel and display. Never compile this harness into the game target.
class CommandProcessor {
  struct IndexBufferInfo {
    xe::IndexFormat format{};
    xe::Endian endianness{};
    uint32_t count=0, guest_base=0;
    size_t length=0;
  };
  std::unique_ptr<RegisterFile> register_file_=std::make_unique<RegisterFile>();
  Shader* active_vertex_shader_=nullptr;
  Shader* active_pixel_shader_=nullptr;
  ra3::gpu::IndexedShaders shaders;
  const XboxFixture& source;
  std::optional<IndexedUpload> uploaded;
  uint32_t selected=0;
  bool fault=false;
#ifdef RA3_CONSTANT_TEST
  bool ExecutePacketType0(memory::RingBuffer*,uint32_t);
  unsigned scalar=0;
#endif
  template<class... Args> void packetError(const Args&...) { fault=true; }

  void WriteRegister(uint32_t reg,uint32_t value) {
#ifdef RA3_CONSTANT_TEST
    ++scalar;
#endif
    if (reg>=RegisterFile::kRegisterCount) fault=true;
    else (*register_file_)[reg]=value;
  }
  Shader* LoadShader(xe::ShaderType type,uint32_t address,const uint32_t* guest,uint32_t words) {
    return shaders.load(type,address,guest,words);
  }
  bool IssueDraw(xe::PrimitiveType primitive,uint32_t count,IndexBufferInfo* info,bool explicitMode) {
    return ra3::gpu::dispatchIndexed(shaders,active_vertex_shader_,active_pixel_shader_,
        *register_file_,primitive,count,info,explicitMode,
        [&](uint32_t address,size_t bytes){return source.map(address,bytes);},
        [&](uint32_t id,IndexedUpload&& upload) {
          if (!id || (id!=layout.id)!=upload.fetch.has_value() || uploaded || upload.width!=TW || upload.height!=TH ||
              upload.vertices.empty() || upload.vertices.size()%(upload.fetch ? 12u : 8u) ||
              upload.indices.empty() || upload.indices.size()!=count) return false;
          selected=id;
          uploaded.emplace(std::move(upload));
          return true;
        });
  }
  void WriteRegistersFromMem(uint32_t,uint32_t*,uint32_t);
  void WriteRegisterRangeFromRing(memory::RingBuffer*,uint32_t,uint32_t);
  void WriteALURangeFromRing(memory::RingBuffer*,uint32_t,uint32_t);
  void WriteFetchRangeFromRing(memory::RingBuffer*,uint32_t,uint32_t);
  void WriteBoolRangeFromRing(memory::RingBuffer*,uint32_t,uint32_t);
  void WriteLoopRangeFromRing(memory::RingBuffer*,uint32_t,uint32_t);
  void WriteREGISTERSRangeFromRing(memory::RingBuffer*,uint32_t,uint32_t);
  bool ExecutePacketType3_SET_CONSTANT(memory::RingBuffer*,uint32_t,uint32_t);
  bool ExecutePacketType3_IM_LOAD_IMMEDIATE(memory::RingBuffer*,uint32_t,uint32_t);
  bool ExecutePacketType3Draw(memory::RingBuffer*,uint32_t,const char*,uint32_t,uint32_t);
  bool ExecutePacketType3_DRAW_INDX(memory::RingBuffer*,uint32_t,uint32_t);

 public:
  explicit CommandProcessor(const XboxFixture& fixture):source(fixture) {
    shaders.add(layout,1,vertex,2,pixel);
  }
  ra3::gpu::IndexedShaders& catalog() {return shaders;}
  RegisterFile& registers() {return *register_file_;}
#ifdef RA3_CONSTANT_TEST
  bool constants(uint32_t start,bool single,unsigned expected) {
    std::array<uint32_t,12> storage{};
    memory::RingBuffer ring(reinterpret_cast<uint8_t*>(storage.data()),sizeof(storage));
    ring.set_read_offset(9*4);
    ring.set_write_offset(9*4);
    std::array<uint32_t,7> input{};
    for (unsigned i=0;i<input.size();++i) input[i]=std::byteswap(0x87654320u+i);
    ring.Write(input.data(),sizeof(input));
    scalar=0;
    const unsigned header=(6u<<16)|(single ? 0x8000u : 0u)|start;
    if (!ExecutePacketType0(&ring,header) || ring.read_count() || scalar!=expected) return false;
    if (single) return registers()[start]==0x87654326u;
    for (unsigned i=0;i<input.size();++i)
      if (registers()[start+i]!=0x87654320u+i) return false;
    return true;
  }
#endif
  uint32_t program() const {return selected;}
  std::expected<IndexedUpload,const char*> run(std::span<const uint32_t> stream) {
    selected=0;
    if (stream.empty() || stream.size()>4096) return std::unexpected("Invalid stream size");
    // Keep one unused word so that a full ring cannot look empty.
    std::vector<uint32_t> storage(stream.size()+1);
    memory::RingBuffer ring(reinterpret_cast<uint8_t*>(storage.data()),storage.size()*4);
    ring.Write(stream.data(),stream.size_bytes());
    active_vertex_shader_=active_pixel_shader_=nullptr;
    uploaded.reset();
    fault=false;
    std::fill_n(register_file_->values,RegisterFile::kRegisterCount,0u);
    while (ring.read_count()) {
      const auto header=ring.ReadAndSwap<uint32_t>();
      const auto count=((header>>16)&0x3fff)+1;
      const auto available=ring.read_count();
      if ((header&0xc00080ffu)!=0xc0000000u || available<count*4)
        return std::unexpected("Invalid or short PM4 packet");
      const auto* p=reinterpret_cast<const uint32_t*>(ring.read_ptr());
      const auto first=std::byteswap(p[0]);
      bool ok=false;
      switch ((header>>8)&127) {
        case xe::PM4_IM_LOAD_IMMEDIATE:
          if (count<3 || first>1 || std::byteswap(p[1])!=count-2) break;
          ok=ExecutePacketType3_IM_LOAD_IMMEDIATE(&ring,header,count);
          break;
        case xe::PM4_SET_CONSTANT: {
          const auto offset=first&0x7ff, bank=first>>16;
          if (count<2 || (first&0xf800) ||
              !((bank==0 && offset+count-1<=2048) || (bank==1 && offset+count-1<=192) ||
                (bank==4 && count==2 && (offset+0x2000==XE_GPU_REG_SQ_PS_CONST ||
                                         offset+0x2000==XE_GPU_REG_SQ_VS_CONST ||
                                         offset+0x2000==XE_GPU_REG_RB_DEPTHCONTROL ||
                                         offset+0x2000==XE_GPU_REG_RB_DEPTH_INFO ||
                                         offset+0x2000==XE_GPU_REG_PA_CL_CLIP_CNTL ||
                                         offset+0x2000==XE_GPU_REG_PA_SU_SC_MODE_CNTL ||
                                         offset+0x2000==XE_GPU_REG_RB_BLENDCONTROL0)) ||
                (bank==4 && count==3 && offset+0x2000==XE_GPU_REG_PA_SC_SCREEN_SCISSOR_TL))) break;
          ok=ExecutePacketType3_SET_CONSTANT(&ring,header,count);
          break;
        }
        case xe::PM4_DRAW_INDX:
          if (count!=4 || available!=16 || first || (std::byteswap(p[1])&0xc0)) break;
          ok=ExecutePacketType3_DRAW_INDX(&ring,header,count);
          break;
      }
      if (!ok || fault || ring.read_count()!=available-count*4)
        return std::unexpected("Rejected SDK packet or draw");
    }
    if (!uploaded) return std::unexpected("No indexed draw");
    return std::move(*uploaded);
  }
};

#define REXGPU_ERROR(...) packetError(__VA_ARGS__)
#define SCOPE_profile_cpu_f(...) ((void)0)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "packet_handlers.inc"
#pragma GCC diagnostic pop
#undef REXGPU_ERROR
#undef SCOPE_profile_cpu_f
}  // namespace fixture::replay
