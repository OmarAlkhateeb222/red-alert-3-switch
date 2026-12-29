#pragma once

#include <rex/graphics/register_file.h>
#include "guest_texture.h"
#include "vertex_declaration.h"
#include <optional>
#include <array>
#include <cstring>
#include <expected>
#include <span>
#include <vector>

namespace ra3::gpu {

// Guest draws use either the fixed pair of float4s or a decoded three-input
// vertex declaration with a VFetch uniform for the generic shader.
struct IndexedUpload {
  std::vector<uint32_t> vertices;
  std::vector<uint16_t> indices;
  std::array<uint32_t,1024> pixelConstants{};
  std::array<uint32_t,1024> vertexConstants{};
  std::vector<uint32_t> rgba;
  uint32_t width, height;
  std::optional<GenericVertex::Swizzles> fetch{};
};

// Read the SDK's post-packet register state. Map takes a physical byte address
// and byte count and must return an empty span if the full range isn't mapped.
template<class Map>
std::expected<IndexedUpload, const char*> decodeIndexedDraw(
    const rex::graphics::RegisterFile& regs, unsigned vertexSlot, unsigned textureSlot,
    Map&& map, const VertexDeclaration* declaration=nullptr) {
  using namespace rex::graphics;
  using namespace rex::graphics::xenos;
  if (textureSlot >= kTextureFetchConstantCount ||
      (!declaration && (vertexSlot >= kVertexFetchConstantCount || vertexSlot/3 == textureSlot)))
    return std::unexpected("Invalid or overlapping fetch slots");
  const auto draw = regs.Get<reg::VGT_DRAW_INITIATOR>();
  const auto dma = regs.Get<reg::VGT_DMA_SIZE>();
  const uint32_t indexBase = regs[XE_GPU_REG_VGT_DMA_BASE];
  if (draw.prim_type != PrimitiveType::kTriangleList || draw.source_select != SourceSelect::kDMA ||
      draw.index_size != IndexFormat::kInt16 || draw.major_mode != MajorMode::kImplicit ||
      draw.not_eop || !draw.num_indices || draw.num_indices%3 || regs.Get<reg::VGT_INDX_OFFSET>().indx_offset)
    return std::unexpected("Expected a 16-bit indexed triangle list with zero base vertex");
  if (indexBase%2 || dma.num_words < draw.num_indices ||
      (dma.swap_mode != Endian::kNone && dma.swap_mode != Endian::k8in16))
    return std::unexpected("Unsupported index buffer");
  const auto vf = declaration ? xe_gpu_vertex_fetch_t{} : regs.GetVertexFetch(vertexSlot);
  const auto tf = regs.GetTextureFetch(textureSlot);
  if (!declaration && (vf.type != FetchConstantType::kVertex || !vf.size || vf.size%8 || vf.size > 65536*8))
    return std::unexpected("Expected interleaved 32-byte vertices");
  if (tf.type != FetchConstantType::kTexture ||
      tf.sign_x != TextureSign::kUnsigned || tf.sign_y != TextureSign::kUnsigned ||
      tf.sign_z != TextureSign::kUnsigned || tf.sign_w != TextureSign::kUnsigned ||
      tf.swizzle != XE_GPU_TEXTURE_SWIZZLE_RGBA || tf.num_format || tf.exp_adjust)
    return std::unexpected("Expected unsigned normalized RGBA");
  if (tf.clamp_x != ClampMode::kClampToEdge || tf.clamp_y != ClampMode::kClampToEdge ||
      tf.min_filter != TextureFilter::kPoint || tf.mag_filter != TextureFilter::kPoint ||
      tf.mip_filter != TextureFilter::kBaseMap || tf.mip_min_level || tf.mip_max_level ||
      tf.aniso_filter != AnisoFilter::kDisabled || tf.border_size)
    return std::unexpected("Expected nearest sampling without mipmaps");
  const uint32_t width = tf.size_2d.width+1, height = tf.size_2d.height+1;
  const auto vs = regs.Get<reg::SQ_VS_CONST>();
  if (vs.base + vs.size + 1 > 512 || vs.size >= 256)
    return std::unexpected("Invalid vertex constant range");
  const auto ps = regs.Get<reg::SQ_PS_CONST>();
  if (ps.base + ps.size + 1 > 512 || ps.size >= 256)
    return std::unexpected("Invalid pixel constant range");

  auto read = [&](uint32_t address, size_t size) -> std::span<const std::byte> {
    if (uint64_t(address) + size > (uint64_t{1} << 32)) return {};
    auto bytes = map(address,size);
    if (bytes.size() != size) return {};
    return bytes;
  };
  const auto ib = read(indexBase,draw.num_indices*2);
  if (ib.empty()) return std::unexpected("Unmapped index buffer");

  IndexedUpload upload{};
  upload.indices.resize(draw.num_indices);
  for (size_t i=0;i<upload.indices.size();++i) {
    uint16_t value;
    std::memcpy(&value,ib.data()+i*2,2);
    value = GpuSwap(value,dma.swap_mode);
    if (!declaration && value >= vf.size/8) return std::unexpected("Vertex index out of range");
    upload.indices[i] = value;
  }
  if (declaration) {
    if (!declaration->unpack(regs,upload.indices,read,upload.vertices,upload.fetch.emplace()))
      return std::unexpected("Invalid generic vertex range");
  } else {
    const auto vb = read(uint32_t(vf.address)<<2,vf.size*4);
    if (vb.empty()) return std::unexpected("Unmapped vertex buffer");
    upload.vertices.resize(vf.size);
    for (size_t i=0;i<vf.size;++i) {
      uint32_t v;
      std::memcpy(&v,vb.data()+i*4,4);
      upload.vertices[i] = GpuSwap(v,vf.endian);
    }
  }
  upload.width = width;
  upload.height = height;
  auto tex=texture::decode(tf,read);
  if (!tex) return std::unexpected(tex.error());
  upload.rgba=std::move(*tex);
  std::memcpy(upload.vertexConstants.data(),&regs[XE_GPU_REG_SHADER_CONSTANT_000_X + 4*vs.base],
              16*(vs.size+1));
  std::memcpy(upload.pixelConstants.data(),&regs[XE_GPU_REG_SHADER_CONSTANT_000_X + 4*ps.base],
              16*(ps.size+1));
  return upload;
}

// Match the protected CommandProcessor::IndexBufferInfo against the register
// state used by the decoder. Unsupported immediate and auto-index draws have
// no usable DMA descriptor.
template<class IndexInfo>
bool matchesIndexedDraw(const rex::graphics::RegisterFile& regs,
                        rex::graphics::xenos::PrimitiveType primitive, uint32_t count,
                        const IndexInfo* info, bool explicitMode) {
  using namespace rex::graphics;
  const auto draw = regs.Get<reg::VGT_DRAW_INITIATOR>();
  const auto dma = regs.Get<reg::VGT_DMA_SIZE>();
  return info && !explicitMode && primitive == draw.prim_type && count == draw.num_indices &&
         info->count == count && info->format == xenos::IndexFormat::kInt16 &&
         info->format == draw.index_size && info->endianness == dma.swap_mode &&
         info->guest_base == regs[XE_GPU_REG_VGT_DMA_BASE] &&
         info->length >= size_t(count)*2 && info->length == size_t(dma.num_words)*2;
}

// ReXGlue aliases physical addresses into a 512 MiB window. Check the whole
// inclusive byte range before translating the first byte to a host pointer.
template<class Memory>
std::span<const std::byte> mapPhysicalRead(Memory& memory,uint32_t address,size_t bytes) {
  constexpr uint32_t window = 0x20000000;
  const uint32_t first = address & (window-1);
  if (!bytes || bytes > window-first || !memory.physical_membase()) return {};
  auto* heap = memory.GetPhysicalHeap();
  if (!heap || heap->QueryRangeAccess(first,first+uint32_t(bytes)-1) == rex::memory::PageAccess::kNoAccess)
    return {};
  return {memory.template TranslatePhysical<const std::byte*>(first),bytes};
}
}  // namespace ra3::gpu
