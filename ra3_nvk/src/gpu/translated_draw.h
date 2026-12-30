#pragma once
#include "dksh.h"
#include "batch_state.h"
#include "raster_options.h"
#include <array>

namespace ra3::gpu {
struct NativeVertices {
  std::array<DkVtxAttribState,16> attributes{};
  std::array<DkVtxBufferState,16> buffers{};
  std::array<DkBufExtents,16> ranges{};
  unsigned count=0,streams=0;
};
// Interleaved position/UV stream with optional tint, 16-bit
// indices, RGBA8 sampler 0, common translated constants and optional D24S8.
// Input and target allocations must survive until the caller's fence completes.
struct TranslatedDraw {
  enum class Clear { None,Color,Depth,ColorDepth,Light };
  struct Table {
    static constexpr unsigned count=BatchLimits::slots;
    static constexpr unsigned images=9;
    static constexpr unsigned samplers=10;
    unsigned slot;
    bool sameTarget,textured;
    Clear clear;
    std::array<unsigned,3> sampler{};
    bool sameState=false,sameLayout=false,sameSystem=false;
    bool pixelBank=true;
    DrawBindings::Reuse reuse{};
  };
  DkBufExtents vertices, indices;
  std::array<DkBufExtents,2> uniforms; // c[256], Sys
  DkGpuAddr textureSet, samplerSet;
  uint32_t width, height;
  DkBufExtents vertexConstants{};
  DkBufExtents fetch{};
  RasterOptions raster{};
  bool secondTexture=false;
  unsigned textureCount=0;

  bool submit(dk::CmdBuf cmd, const Program& vs, const Program& ps, const dk::Image& target,
              const dk::Image* depth=nullptr,const NativeVertices* native=nullptr,
              const Table* table=nullptr) const {
    const uint32_t attributes=fetch.size ? 3 : 2, stride=attributes*16;
    if (fetch.size && (fetch.size!=512 || fetch.addr%DK_UNIFORM_BUF_ALIGNMENT)) return false;
    if (!width || !height || !vertices.size || (!native && vertices.size % stride) ||
        indices.size<(raster.lines ? 4u : 6u) || indices.size % (raster.strip ? 2 : raster.lines ? 4 : 6) ||
        vertexConstants.size!=4096 || vertexConstants.addr%DK_UNIFORM_BUF_ALIGNMENT ||
        uniforms[0].size != 4096 || uniforms[1].size != 256 ||
        (uniforms[0].addr | uniforms[1].addr) % DK_UNIFORM_BUF_ALIGNMENT ||
        textureSet % DK_IMAGE_DESCRIPTOR_ALIGNMENT || samplerSet % DK_SAMPLER_DESCRIPTOR_ALIGNMENT)
      return false;
    const auto& sc=raster;
    if (sc.width || sc.height) {
      if (!sc.width || !sc.height || sc.x>=width || sc.y>=height ||
          sc.width>width-sc.x || sc.height>height-sc.y) return false;
    }
    constexpr DkCompareOp compare[]={DkCompareOp_Never,DkCompareOp_Less,DkCompareOp_Equal,
      DkCompareOp_Lequal,DkCompareOp_Greater,DkCompareOp_NotEqual,DkCompareOp_Gequal,DkCompareOp_Always};
    if (sc.depthFunc>=std::size(compare) || (sc.depthWrite && !depth)) return false;
    const auto clear=table ? table->clear : Clear::None;
    if (table && table->slot>=Table::count) return false;
    if (!depth && clear!=Clear::None && clear!=Clear::Color) return false;
    if (!table || !table->sameTarget) {
      dk::ImageView view(target);
      cmd.barrier(clear==Clear::ColorDepth ? DkBarrier_Full : DkBarrier_Fragments,
                  DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
      if (depth) {
        dk::ImageView z(*depth);
        cmd.bindRenderTargets({&view},&z);
      } else cmd.bindRenderTargets({&view});
      cmd.setViewports(0, {DkViewport{0,0,float(width),float(height),0,1}});
      if (table) {
        cmd.bindImageDescriptorSet(textureSet,Table::images*Table::count);
        cmd.bindSamplerDescriptorSet(samplerSet,Table::samplers);
      }
    }
    // Clear once at the start of a pass, before applying per-draw clipping.
    // A batch split or texture upload by itself never starts a new pass.
    if (clear!=Clear::None) {
      cmd.setScissors(0,{DkScissor{0,0,width,height}});
      if (clear!=Clear::Depth) {
        const float fill=clear==Clear::Light ? 1.f : 0.f;
        cmd.bindColorWriteState(dk::ColorWriteState{});
        cmd.clearColor(0,DkColorMask_RGBA,fill,fill,fill,fill);
      }
      if (clear!=Clear::Color) {
        cmd.bindDepthStencilState(dk::DepthStencilState{}.setDepthWriteEnable(true));
        cmd.setStencil(DkFace_FrontAndBack,255,0,255);
        cmd.clearDepthStencil(true,sc.depthFunc==6 ? 0.f : 1.f,255,0);
      }
    }
    // Consecutive casters often use identical program and fixed-function
    // state. Their model transforms, input streams and bindings stay live.
    if (!table || !table->sameState) {
      cmd.setScissors(0, {sc.width ? DkScissor{sc.x,sc.y,sc.width,sc.height} : DkScissor{0,0,width,height}});
      using Cull=RasterOptions::Cull;
      const auto cull=sc.cull==Cull::Back ? DkFace_Back : sc.cull==Cull::Front ? DkFace_Front : DkFace_None;
      cmd.bindRasterizerState(dk::RasterizerState{}.setCullMode(cull)
                              .setFrontFace(sc.clockwise ? DkFrontFace_CW : DkFrontFace_CCW));
      dk::DepthStencilState depthState{};
      depthState.setDepthTestEnable(depth!=nullptr && !sc.uiLayer).setDepthWriteEnable(sc.depthWrite)
                .setDepthCompareOp(compare[sc.depthFunc]);
      if (depth && (sc.uiStencil || sc.stencilWrite)) {
        constexpr DkStencilOp ops[]={DkStencilOp_Keep,DkStencilOp_Zero,DkStencilOp_Replace,DkStencilOp_Incr,
                                    DkStencilOp_Decr,DkStencilOp_Invert,DkStencilOp_IncrWrap,DkStencilOp_DecrWrap};
        if (sc.stencilFail>=8 || sc.stencilPass>=8 || sc.stencilFunc>=8) return false;
        depthState.setStencilTestEnable(true).setStencilFrontPassOp(ops[sc.stencilPass])
                  .setStencilBackPassOp(ops[sc.stencilPass]).setStencilFrontFailOp(ops[sc.stencilFail])
                  .setStencilBackFailOp(ops[sc.stencilFail]).setStencilFrontCompareOp(compare[sc.stencilFunc])
                  .setStencilBackCompareOp(compare[sc.stencilFunc]);
        cmd.setStencil(DkFace_FrontAndBack,sc.stencilWrite,sc.stencilRef,sc.stencilRead);
      }
      cmd.bindDepthStencilState(depthState);
      cmd.bindColorWriteState(dk::ColorWriteState{}.setMask(0,sc.writeMask));
      using Blend=RasterOptions::Blend;
      cmd.bindColorState(dk::ColorState{}.setBlendEnable(0,sc.blend!=Blend::Replace));
      if (sc.blend==Blend::Multiply) {
        cmd.bindBlendStates(0,{dk::BlendState{}.setFactors(DkBlendFactor_Zero,DkBlendFactor_SrcColor,
                                                          DkBlendFactor_Zero,DkBlendFactor_One)});
      } else if (sc.blend==Blend::Additive || sc.blend==Blend::AlphaAdditive) {
        const auto src=sc.blend==Blend::AlphaAdditive ? DkBlendFactor_SrcAlpha : DkBlendFactor_One;
        cmd.bindBlendStates(0,{dk::BlendState{}.setFactors(src,DkBlendFactor_One,
                                                         DkBlendFactor_Zero,DkBlendFactor_One)});
      } else if (sc.blend!=Blend::Replace) {
        const auto src=sc.blend==Blend::Straight ? DkBlendFactor_SrcAlpha : DkBlendFactor_One;
        cmd.bindBlendStates(0,{dk::BlendState{}.setFactors(src,DkBlendFactor_InvSrcAlpha,
                                                         DkBlendFactor_One,DkBlendFactor_InvSrcAlpha)});
      }
      cmd.bindShaders(DkStageFlag_GraphicsMask, {&vs.shader,&ps.shader});
    }
    if (table && table->sameSystem) {
      cmd.bindUniformBuffers(DkStage_Vertex,0,{vertexConstants});
      if (table->pixelBank) cmd.bindUniformBuffers(DkStage_Fragment,0,{uniforms[0]});
    } else {
      cmd.bindUniformBuffers(DkStage_Vertex,0,{vertexConstants,uniforms[1]});
      // Native scene fragments use only Sys at binding 1. UI and translated
      // effects retain the full pixel bank at binding 0.
      if (table && !table->pixelBank) cmd.bindUniformBuffers(DkStage_Fragment,1,{uniforms[1]});
      else cmd.bindUniformBuffers(DkStage_Fragment,0,uniforms);
    }
    if (fetch.size && !(table && table->sameLayout)) cmd.bindUniformBuffers(DkStage_Vertex,2,{fetch});
    if (table && table->textured && !table->reuse.images) {
      const auto i=table->slot;
      const auto handle=[&](unsigned n){
        return dkMakeTextureHandle(Table::images*i+n,n<3 ? table->sampler[n] : 0u);
      };
      if (textureCount==9) cmd.bindTextures(DkStage_Fragment,0,{handle(0),handle(1),handle(2),handle(3),handle(4),handle(5),handle(6),handle(7),handle(8)});
      else if (textureCount==5) cmd.bindTextures(DkStage_Fragment,0,{handle(0),handle(1),handle(2),handle(3),handle(4)});
      else if (textureCount==3) cmd.bindTextures(DkStage_Fragment,0,{handle(0),handle(1),handle(2)});
      else if (secondTexture) cmd.bindTextures(DkStage_Fragment,0,{handle(0),handle(1)});
      else cmd.bindTextures(DkStage_Fragment,0,{handle(0)});
    } else if (!table && textureSet) {
      cmd.bindImageDescriptorSet(textureSet,secondTexture ? 2 : 1);
      cmd.bindSamplerDescriptorSet(samplerSet,1);
      if (secondTexture) cmd.bindTextures(DkStage_Fragment,0,{dkMakeTextureHandle(0,0),dkMakeTextureHandle(1,0)});
      else cmd.bindTextures(DkStage_Fragment,0,{dkMakeTextureHandle(0,0)});
    }
    std::array<DkVtxAttribState,3> attrs{};
    for (unsigned i=0;i<attributes;++i) {
      attrs[i].offset = i*16;
      attrs[i].size = DkVtxAttribSize_4x32;
      attrs[i].type = DkVtxAttribType_Float;
    }
    if (native) {
      if (!(table && table->sameLayout)) {
        cmd.bindVtxAttribState({native->count,native->attributes.data()});
        cmd.bindVtxBufferState({native->streams,native->buffers.data()});
      }
      if (!table || !table->reuse.vertices) {
        for (unsigned i=0;i<native->streams;++i)
          cmd.bindVtxBuffer(i,native->ranges[i].addr,native->ranges[i].size);
      }
    } else {
      cmd.bindVtxAttribState({attributes,attrs.data()});
      cmd.bindVtxBufferState({DkVtxBufferState{stride,0}});
      cmd.bindVtxBuffer(0,vertices.addr,vertices.size);
    }
    if (!table || !table->reuse.indices) cmd.bindIdxBuffer(DkIdxFormat_Uint16,indices.addr);
    if (sc.restart) cmd.setPrimitiveRestart(true,0xffffu);
    const auto type=sc.lines ? (sc.strip ? DkPrimitive_LineStrip : DkPrimitive_Lines)
                             : (sc.strip ? DkPrimitive_TriangleStrip : DkPrimitive_Triangles);
    cmd.drawIndexed(type,indices.size/2,1,0,0,0);
    if (sc.restart) cmd.setPrimitiveRestart(false,0);
    return true;
  }
};
}  // namespace ra3::gpu
