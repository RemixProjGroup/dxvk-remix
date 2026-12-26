/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#include "d3d9_raster_replay.h"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <optional>

#include "../../d3d9/d3d9_caps.h"
#include "../../d3d9/d3d9_constant_set.h"
#include "../../d3d9/d3d9_rtx.h"
#include "../../d3d9/d3d9_shader_matrix.h"
#include "../../d3d9/d3d9_spec_constants.h"
#include "../../d3d9/d3d9_state.h"
#include "../../d3d9/d3d9_util.h"
#include "../../dxso/dxso_util.h"
#include "../../dxvk/dxvk_buffer.h"
#include "../../dxvk/dxvk_context.h"
#include "../../dxvk/rtx_render/rtx_frontend_interface.h"
#include "../../dxvk/rtx_render/rtx_materials.h"
#include "../../dxvk/rtx_render/rtx_replacement_material_texture_type.h"
#include "../../dxvk/rtx_render/rtx_scene_types.h"
#include "d3d9_draw_call.h"
#include "../../util/log/log.h"
#include "../../util/util_once.h"
#include "../../util/util_string.h"

namespace dxvk {
  namespace frontends {
    namespace d3d9 {

      namespace {
        // The sign of a projection's [2][3] term, as RtCamera's jitter reads it: -1 below zero, else 1.
        float projectionSign(const Matrix4& viewToProjection) {
          return viewToProjection[2][3] < 0.f ? -1.f : 1.f;
        }

        void issue(DxvkContext& ctx, const DrawParameters& params) {
          if (params.indexCount == 0) {
            ctx.DxvkContext::draw(params.vertexCount, params.instanceCount, params.vertexOffset, 0);
          } else {
            ctx.DxvkContext::drawIndexed(params.indexCount, params.instanceCount, params.firstIndex, params.vertexOffset, 0);
          }
        }

        // A D3D9 constant buffer that the replays override. The D3D9 device binds each one at its slot once, when it
        // creates the buffer, so the buffer in the slot is the device's.
        template<typename T>
        class ConstantBuffer {
        public:
          ConstantBuffer(DxvkContext& ctx, DxsoProgramType stage, DxsoConstantBuffers type)
            : m_ctx(ctx)
            , m_buffer(ctx.getShaderResourceSlot(computeResourceSlotId(stage, DxsoBindingType::ConstantBuffer, type)).bufferSlice.buffer()) { }

          // The contents as the last draw set them.
          const T& current() const {
            return *static_cast<const T*>(m_buffer->mapPtr(0));
          }

          // New contents, which the next draw reads.
          T& map() {
            const DxvkBufferSliceHandle slice = m_buffer->allocSlice();
            m_ctx.invalidateBuffer(m_buffer, slice);
            return *static_cast<T*>(slice.mapPtr);
          }

        private:
          DxvkContext& m_ctx;
          Rc<DxvkBuffer> m_buffer;
        };

        ConstantBuffer<D3D9RtxVertexCaptureData> vertexCaptureConstants(DxvkContext& ctx) {
          return ConstantBuffer<D3D9RtxVertexCaptureData>(ctx, DxsoProgramType::VertexShader, DxsoConstantBuffers::VSVertexCaptureData);
        }

        ConstantBuffer<D3D9FixedFunctionVS> fixedFunctionConstants(DxvkContext& ctx) {
          return ConstantBuffer<D3D9FixedFunctionVS>(ctx, DxsoProgramType::VertexShader, DxsoConstantBuffers::VSFixedFunction);
        }

        ConstantBuffer<D3D9SharedPS> sharedPixelConstants(DxvkContext& ctx) {
          return ConstantBuffer<D3D9SharedPS>(ctx, DxsoProgramType::PixelShader, DxsoConstantBuffers::PSShared);
        }
      }

      void replaySky(RtxContext& rtx, const DrawParameters& params, const DrawCallState& state) {
        frontend::RasterService service { rtx };
        if (!service.rendersGameSky()) {
          return;
        }
        DxvkContext& ctx = service.context();
        ConstantBuffer<D3D9RtxVertexCaptureData> vsConstants = vertexCaptureConstants(ctx);
        ConstantBuffer<D3D9FixedFunctionVS> ffConstants = fixedFunctionConstants(ctx);
        // A shader draw takes the passes' matrices through the vertex capture constants, a fixed-function draw through
        // its transform constants.
        const bool vs = state.usesVertexShader;
        std::optional<D3D9RtxVertexCaptureData> prevVs;
        std::optional<D3D9FixedFunctionVS> prevFf;
        if (vs) {
          prevVs.emplace(vsConstants.current());
        } else {
          prevFf.emplace(ffConstants.current());
        }
        const DxvkScInfo& specConstants = ctx.getSpecConstantsInfo(VK_PIPELINE_BIND_POINT_GRAPHICS);
        const uint32_t prevJitter = specConstants.specConstants[D3D9SpecConstantId::ClipSpaceJitterEnabled] ? 1 : 0;
        const uint32_t prevCustomTransform = specConstants.specConstants[D3D9SpecConstantId::CustomVertexTransformEnabled] ? 1 : 0;
        const uint32_t colorSlot = state.getMaterialData().getColorTextureSlot(0);
        Rc<DxvkImageView> prevColorView;

        frontend::RasterDrawInfo info;
        info.materialKey = state.getMaterialData().getHash();
        info.worldToView = vs ? state.getTransformData().worldToView : prevFf->View;
        info.viewToProjection = vs ? state.getTransformData().viewToProjection : prevFf->Projection;
        info.minDepth = state.minZ;
        info.maxDepth = state.maxZ;

        service.replay(frontend::RasterTarget::Sky, info, [&](const frontend::RasterPass& pass) {
          const bool matte = pass.kind == frontend::RasterPassKind::SkyMatte;
          // A replacement texture is bound for the whole replay, in place of a bound colour texture.
          if (matte && pass.texture != nullptr && colorSlot < DxvkLimits::MaxNumResourceSlots &&
              ctx.getShaderResourceSlot(colorSlot).imageView != nullptr) {
            prevColorView = ctx.getShaderResourceSlot(colorSlot).imageView;
            ctx.bindResourceView(colorSlot, pass.texture, nullptr);
          }
          if (vs) {
            ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::ClipSpaceJitterEnabled, matte ? 1 : prevJitter);
            ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::CustomVertexTransformEnabled,
                                matte ? prevCustomTransform : 1);
            D3D9RtxVertexCaptureData constants = *prevVs;
            if (matte) {
              const float sign = projectionSign(state.getTransformData().viewToProjection);
              constants.jitterX = pass.clipJitter.x * sign;
              constants.jitterY = pass.clipJitter.y * sign;
            } else {
              constants.customWorldToProjection = pass.viewToProjection * pass.worldToView;
            }
            vsConstants.map() = constants;
          } else {
            D3D9FixedFunctionVS constants = *prevFf;
            if (matte) {
              const float sign = projectionSign(constants.Projection);
              const Vector2 jitter { pass.clipJitter.x * sign, pass.clipJitter.y * sign };
              if (std::abs(jitter.x) >= std::numeric_limits<float>::min() || std::abs(jitter.y) >= std::numeric_limits<float>::min()) {
                constants.Projection[2][0] += jitter.x;
                constants.Projection[2][1] += jitter.y;
              }
            } else {
              constants.View = pass.worldToView;
              constants.WorldView = pass.worldToView * prevFf->World;
              constants.Projection = pass.viewToProjection;
            }
            ffConstants.map() = constants;
          }
          issue(ctx, params);
        });

        if (vs) {
          ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::ClipSpaceJitterEnabled, prevJitter);
          ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::CustomVertexTransformEnabled, prevCustomTransform);
          vsConstants.map() = *prevVs;
        } else {
          ffConstants.map() = *prevFf;
        }
        if (prevColorView != nullptr) {
          ctx.bindResourceView(colorSlot, prevColorView, nullptr);
        }
      }

      void replayGameSky(RtxContext& rtx, const DrawParameters& params, const GameSkyReplay& replay) {
        frontend::RasterService service { rtx };
        if (!service.rendersGameSky()) {
          return;
        }
        DxvkContext& ctx = service.context();
        const auto bufferAt = [&](DxsoConstantBuffers type) {
          return ctx.getShaderResourceSlot(computeResourceSlotId(DxsoProgramType::VertexShader, DxsoBindingType::ConstantBuffer, type)).bufferSlice.buffer();
        };
        const Rc<DxvkBuffer> constants = bufferAt(DxsoConstantBuffers::VSConstantBuffer);
        const Rc<DxvkBuffer> captureData = bufferAt(DxsoConstantBuffers::VSVertexCaptureData);
        constexpr uint32_t kClipRegisters = 4;
        const size_t clipOffset = offsetof(D3D9ShaderConstantsVSHardware, fConsts) + size_t(replay.clipRegister.value_or(0)) * sizeof(Vector4);
        const bool placed = replay.clipRegister.has_value() && constants != nullptr &&
                            constants->info().size >= clipOffset + kClipRegisters * sizeof(Vector4);
        if (captureData == nullptr) {
          return;
        }

        const uint32_t captureSlot = getVertexCaptureBufferSlot();
        const DxvkBufferSlice prevCapture = ctx.getShaderResourceSlot(captureSlot).bufferSlice;
        ctx.bindResourceBuffer(captureSlot, replay.scratch);
        const DxvkScInfo& specConstants = ctx.getSpecConstantsInfo(VK_PIPELINE_BIND_POINT_GRAPHICS);
        const uint32_t prevJitter = specConstants.specConstants[D3D9SpecConstantId::ClipSpaceJitterEnabled] ? 1 : 0;
        const uint32_t prevCustomTransform = specConstants.specConstants[D3D9SpecConstantId::CustomVertexTransformEnabled] ? 1 : 0;
        ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::CustomVertexTransformEnabled, 0);

        // Only directions count for a sky, so the faces are placed around the origin.
        frontend::RasterDrawInfo info;
        info.worldToView = replay.worldToView;
        info.worldToView[3] = Vector4(0.f, 0.f, 0.f, 1.f);
        info.viewToProjection = replay.viewToProjection;
        info.minDepth = replay.minDepth;
        info.maxDepth = replay.maxDepth;

        service.replay(frontend::RasterTarget::Sky, info, [&](const frontend::RasterPass& pass) {
          const bool matte = pass.kind == frontend::RasterPassKind::SkyMatte;
          ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::ClipSpaceJitterEnabled, matte ? 1 : 0);
          // The previous slices are bound again after the draw, so their contents are read in place.
          if (matte) {
            const DxvkBufferSliceHandle jittered = captureData->allocSlice();
            const DxvkBufferSliceHandle previous = ctx.replaceBufferSlice(captureData, jittered);
            D3D9RtxVertexCaptureData& data = *static_cast<D3D9RtxVertexCaptureData*>(jittered.mapPtr);
            data = *static_cast<const D3D9RtxVertexCaptureData*>(previous.mapPtr);
            const float sign = projectionSign(replay.viewToProjection);
            data.jitterX = pass.clipJitter.x * sign;
            data.jitterY = pass.clipJitter.y * sign;
            data.worldSpace = 0;
            issue(ctx, params);
            ctx.invalidateBuffer(captureData, previous);
          } else if (placed) {
            const Matrix4 clip = skyFaceClip(replay.objectToClip, replay.worldToView, replay.viewToProjection, pass.worldToView);
            const Matrix4 registers = replay.transposed ? transpose(clip) : clip;
            const DxvkBufferSliceHandle turned = constants->allocSlice();
            const DxvkBufferSliceHandle previous = ctx.replaceBufferSlice(constants, turned);
            std::memcpy(turned.mapPtr, previous.mapPtr, size_t(constants->info().size));
            std::memcpy(static_cast<uint8_t*>(turned.mapPtr) + clipOffset, &registers, kClipRegisters * sizeof(Vector4));
            issue(ctx, params);
            ctx.invalidateBuffer(constants, previous);
          }
        });

        ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::ClipSpaceJitterEnabled, prevJitter);
        ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::CustomVertexTransformEnabled, prevCustomTransform);
        ctx.bindResourceBuffer(captureSlot, prevCapture);
      }

      TerrainReplay replayTerrain(RtxContext& rtx, const DrawParameters& params, DrawCallState& state) {
        TerrainReplay replay;
        if (!frontend::terrainBakeActive() || !state.testCategoryFlags(InstanceCategories::Terrain)) {
          return replay;
        }
        if (state.usesVertexShader && !D3D9Rtx::useVertexCapture()) {
          ONCE(Logger::warn(str::format("[RTX Terrain Baker] Terrain texture corresponds to a draw call with programmable Vertex Shader usage. Vertex capture must be enabled to support baking of such draw calls. Ignoring the draw call.")));
          return replay;
        }
        frontend::RasterService service { rtx };
        DxvkContext& ctx = service.context();
        ConstantBuffer<D3D9RtxVertexCaptureData> vsConstants = vertexCaptureConstants(ctx);
        ConstantBuffer<D3D9FixedFunctionVS> ffConstants = fixedFunctionConstants(ctx);
        ConstantBuffer<D3D9SharedPS> psConstants = sharedPixelConstants(ctx);
        const bool vs = state.usesVertexShader;
        const LegacyMaterialData& legacy = state.getMaterialData();
        const uint32_t colorSlot = legacy.getColorTextureSlot(0);
        // A material channel other than albedo reads the albedo replacement through a second texture stage, which the
        // draw must leave unused.
        uint32_t secondarySlot = kInvalidResourceSlot;
        if (legacy.getColorTextureSlot(kTerrainBakerSecondaryTextureStage) == kInvalidResourceSlot) {
          const auto shaderSampler = RemapStateSamplerShader(static_cast<uint8_t>(kTerrainBakerSecondaryTextureStage));
          secondarySlot = computeResourceSlotId(DxsoProgramType::PixelShader, DxsoBindingType::Image, shaderSampler.second);
        }
        Rc<DxvkImageView> prevColorView;
        if (colorSlot < DxvkLimits::MaxNumResourceSlots && ctx.getShaderResourceSlot(colorSlot).imageView != nullptr) {
          prevColorView = ctx.getShaderResourceSlot(colorSlot).imageView;
        }

        frontend::RasterDrawInfo info;
        info.materialKey = legacy.getHash();
        info.objectToWorld = state.getTransformData().objectToWorld;
        info.geometry = &state.getGeometryData();
        info.texcoords = state.hasTextureCoordinates();
        info.secondTexture = legacy.getColorTexture2().isValid();
        info.programmablePixelShader = state.usesPixelShader;
        // Shader model 1 pixel shaders and fixed-function texturing read the replacement texture category.
        info.channelDecode = !state.usesPixelShader || state.programmablePixelShaderInfo.majorVersion() <= 1;
        info.secondTextureSlot = secondarySlot != kInvalidResourceSlot;
        const DrawCallState::GroundRatio& ground = state.groundRatio;
        info.groundRatio = ground.active;
        info.keepsBakedGround = state.keepsBakedGround;
        info.groundMin = ground.minPos;
        info.groundMax = ground.maxPos;
        info.groundSrgb = ground.srgb;
        info.groundPaintsShown = ground.paintsShown;
        info.groundSurface = ground.surface;
        info.bakeInputs = state.bakeInputs;
        std::array<Rc<DxvkImageView>, DrawCallState::GroundRatio::kMaxSlots> groundReal;
        for (uint32_t i = 0; i < ground.count; ++i) {
          groundReal[i] = ctx.getShaderResourceSlot(ground.slots[i]).imageView;
        }
        bool groundForced = false;

        std::optional<D3D9RtxVertexCaptureData> prevVs;
        std::optional<D3D9FixedFunctionVS> prevFf;
        std::optional<D3D9SharedPS> prevShared;
        DxvkScInfo prevSpecConstants {};
        Rc<DxvkSampler> prevSecondarySampler;
        bool replaced = false;
        const frontend::RasterResult result = service.replay(frontend::RasterTarget::TerrainCascades, info,
                                                             [&](const frontend::RasterPass& pass) {
          if (!prevShared.has_value()) {
            if (vs) {
              prevVs.emplace(vsConstants.current());
            } else {
              prevFf.emplace(ffConstants.current());
            }
            prevShared.emplace(psConstants.current());
            prevSpecConstants = ctx.getSpecConstantsInfo(VK_PIPELINE_BIND_POINT_GRAPHICS);
            // The bake writes unfogged texture colour.
            ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::FogEnabled, false);
            ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::VertexFogMode, D3DFOG_NONE);
            ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::PixelFogMode, D3DFOG_NONE);
            if (vs) {
              ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::CustomVertexTransformEnabled, true);
            }
            ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::ReplacementTextureCategory,
                                static_cast<uint32_t>(ReplacementMaterialTextureCategory::AlbedoOpacity));
          }

          // The first pass of a channel binds its textures, which its other cascades keep.
          if (pass.index == 0) {
            if (pass.texture != nullptr) {
              replaced = true;
              ctx.bindResourceView(colorSlot, pass.texture, nullptr);
            }
            ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::ReplacementTextureCategory,
                                static_cast<uint32_t>(pass.channel));
            if (pass.channel != frontend::RasterChannel::Color) {
              ctx.bindResourceView(secondarySlot, pass.secondTexture, nullptr);
              prevSecondarySampler = ctx.getShaderResourceSlot(secondarySlot).sampler;
              ctx.bindResourceSampler(secondarySlot, ctx.getShaderResourceSlot(colorSlot).sampler);
            }
          }

          // A ground pass forces the draw's colour textures white or black, or binds them as they are.
          if (pass.groundPass != frontend::GroundPass::None) {
            for (uint32_t i = 0; i < ground.count; ++i) {
              const Rc<DxvkImageView>& view = pass.groundPass == frontend::GroundPass::White ? ground.white[i]
                                            : pass.groundPass == frontend::GroundPass::Black ? ground.black[i] : groundReal[i];
              ctx.bindResourceView(ground.slots[i], view, nullptr);
            }
            if (ground.colorAttribute != DrawCallState::GroundRatio::kNoAttribute) {
              if (pass.groundPass == frontend::GroundPass::Plain) {
                ctx.restoreVertexAttribute();
              } else {
                ctx.replaceVertexAttribute(ground.colorAttribute, VK_FORMAT_B8G8R8A8_UNORM,
                                           DxvkBufferSlice(rtx.getCommonObjects()->metaMaterialProbe().whiteVertexColor(rtx)));
              }
            }
            groundForced = true;
          }

          // The second texture stage's scale and offsets turn a height sample into the baked height.
          D3D9SharedPS& sharedState = psConstants.map();
          for (int i = 0; i < caps::TextureStageCount; ++i) {
            sharedState.Stages[i] = prevShared->Stages[i];
          }
          sharedState.Stages[kTerrainBakerSecondaryTextureStage].texturePreOffset = pass.preOffset;
          sharedState.Stages[kTerrainBakerSecondaryTextureStage].textureScale = pass.scale;
          sharedState.Stages[kTerrainBakerSecondaryTextureStage].texturePostOffset = pass.postOffset;

          if (vs) {
            D3D9RtxVertexCaptureData& constants = vsConstants.map();
            constants = *prevVs;
            constants.customWorldToProjection = pass.viewToProjection * (pass.worldToView * prevVs->normalTransform);
          } else {
            D3D9FixedFunctionVS& constants = ffConstants.map();
            constants = *prevFf;
            constants.InverseView = pass.viewToWorld;
            constants.View = pass.worldToView;
            constants.WorldView = pass.worldToView * prevFf->World;
            constants.Projection = pass.viewToProjection;
            // The bake writes unlit texture colour.
            for (auto& light : constants.Lights) {
              light.Diffuse = Vector4(0.f);
              light.Specular = Vector4(0.f);
              light.Ambient = Vector4(1.f);
            }
          }
          issue(ctx, params);
        });

        if (prevShared.has_value()) {
          ctx.setSpecConstantsInfo(VK_PIPELINE_BIND_POINT_GRAPHICS, prevSpecConstants);
          psConstants.map() = *prevShared;
          if (vs) {
            vsConstants.map() = *prevVs;
          } else {
            ffConstants.map() = *prevFf;
          }
          if (replaced && secondarySlot != kInvalidResourceSlot) {
            // The second texture stage was unused before the bake, so it gets a null view again.
            ctx.bindResourceView(secondarySlot, nullptr, nullptr);
            if (prevSecondarySampler.ptr()) {
              ctx.bindResourceSampler(secondarySlot, prevSecondarySampler);
            }
          }
        }

        if (groundForced) {
          for (uint32_t i = 0; i < ground.count; ++i) {
            ctx.bindResourceView(ground.slots[i], groundReal[i], nullptr);
          }
          ctx.restoreVertexAttribute();
        }

        if (result.textureTransform.has_value()) {
          state.modifyTransformData().textureTransform = *result.textureTransform;
        }
        if (result.material != nullptr) {
          state.modifyTransformData().texgenMode = TexGenMode::CascadedViewPositions;
          state.modifyMaterialData() = LegacyMaterialData::fromBakedAlbedo(result.material->getOpaqueMaterialData().getAlbedoOpacityTexture(),
                                                                           result.sampler);
        }
        // The draw's colour texture goes back into the colour slot of the material the draw has after the bake.
        if (replaced && result.passes > 0 && prevColorView != nullptr) {
          ctx.bindResourceView(state.getMaterialData().getColorTextureSlot(0), prevColorView, nullptr);
        }
        replay.material = result.material;
        replay.cascadesChanged = result.cascadesChanged;
        replay.channelPasses = result.channelPasses;
        return replay;
      }


      void replayMaterialProbe(RtxContext& rtx, const DrawParameters& params, const MaterialProbeReplay& replay) {
        frontend::RasterService service { rtx };
        DxvkContext& ctx = service.context();
        const uint32_t candidates = replay.job != nullptr ? replay.candidates : 0;
        // A job that only reads the output alpha draws the plain pass of a draw without candidate textures.
        const bool opacityOnly = replay.job != nullptr && replay.job->opacityOnly;
        if ((candidates == 0 && !opacityOnly) || candidates > material_probe::kMaxCandidates) {
          return;
        }
        const uint32_t captureSlot = getVertexCaptureBufferSlot();
        const DxvkBufferSlice prevCapture = ctx.getShaderResourceSlot(captureSlot).bufferSlice;
        ctx.bindResourceBuffer(captureSlot, replay.scratch);

        // The passes render with the game's own projection, so the tile shows what the game's viewport shows.
        // D3D9 fog is off, so a fogged draw can still be proven unlit. Fog a shader computes itself stays and cancels in
        // the ratio.
        const DxvkScInfo prevSpecConstants = ctx.getSpecConstantsInfo(VK_PIPELINE_BIND_POINT_GRAPHICS);
        ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::ClipSpaceJitterEnabled, 0);
        ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::CustomVertexTransformEnabled, 0);
        ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::FogEnabled, false);
        ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::VertexFogMode, D3DFOG_NONE);
        ctx.setSpecConstant(VK_PIPELINE_BIND_POINT_GRAPHICS, D3D9SpecConstantId::PixelFogMode, D3DFOG_NONE);

        std::array<Rc<DxvkImageView>, material_probe::kMaxCandidates> realViews;
        for (uint32_t i = 0; i < candidates; ++i) {
          realViews[i] = ctx.getShaderResourceSlot(replay.slots[i]).imageView;
        }
        if (replay.logViews) {
          const auto swizzle = [](const Rc<DxvkImageView>& view) {
            if (view == nullptr) {
              return std::string("none");
            }
            const VkComponentMapping& m = view->info().swizzle;
            return str::format("format ", uint32_t(view->info().format), " swizzle ", uint32_t(m.r), ",", uint32_t(m.g), ",",
                               uint32_t(m.b), ",", uint32_t(m.a), " image ", static_cast<const void*>(view->image().ptr()));
          };
          std::string line = str::format("[ShaderMaterialProbe] key 0x", std::hex, replay.key, std::dec, " views:");
          for (uint32_t i = 0; i < candidates; ++i) {
            line += str::format(" | candidate ", i, " D3D9 format ", replay.formats[i], " bound ", swizzle(realViews[i]),
                                " forced white ", swizzle(replay.views[i][static_cast<uint32_t>(material_probe::Op::White)]));
          }
          Logger::info(line);
        }
        std::vector<Rc<DxvkImageView>> keptViews;
        for (const auto& [slot, black] : replay.keptBlack) {
          keptViews.push_back(ctx.getShaderResourceSlot(slot).imageView);
        }

        // Constants only ever added to the colour, such as fog's colour, are zero for the passes, so the readings hold the
        // sampled terms alone. The device's contents go back afterwards, since its next draw may not upload them again.
        const std::vector<uint32_t> noConstants;
        const std::vector<uint32_t>& zeroed = replay.job != nullptr && !opacityOnly ? replay.job->zeroedConstants : noConstants;
        const DxvkBufferSlice psConstants = ctx.getShaderResourceSlot(
          computeResourceSlotId(DxsoProgramType::PixelShader, DxsoBindingType::ConstantBuffer, DxsoConstantBuffers::PSConstantBuffer)).bufferSlice;
        std::vector<uint8_t> savedConstants;
        // Writes the saved constants with the zeroed ones set to the value: 0, or 1 for a pass with probeAddedWhite.
        const auto writeConstants = [&](float value) {
          const Rc<DxvkBuffer> buffer = psConstants.buffer();
          const size_t size = savedConstants.size();
          const DxvkBufferSliceHandle slice = buffer->allocSlice();
          ctx.invalidateBuffer(buffer, slice);
          uint8_t* pData = static_cast<uint8_t*>(slice.mapPtr);
          std::memcpy(pData, savedConstants.data(), size);
          const float rgb[3] = { value, value, value };
          for (const uint32_t constant : zeroed) {
            const size_t offset = offsetof(D3D9ShaderConstantsPS, fConsts) + size_t(constant) * sizeof(Vector4);
            if (offset + sizeof(Vector4) <= size && offset + sizeof(Vector4) <= psConstants.offset() + psConstants.length()) {
              // Only r, g and b: the alpha may feed the output's opacity.
              std::memcpy(pData + offset, rgb, sizeof(rgb));
            }
          }
        };
        bool constantsWhite = false;
        if (!zeroed.empty() && psConstants.defined() && psConstants.buffer()->mapPtr(0) != nullptr) {
          const Rc<DxvkBuffer> buffer = psConstants.buffer();
          const size_t size = size_t(buffer->info().size);
          const uint8_t* pCurrent = static_cast<const uint8_t*>(buffer->mapPtr(0));
          savedConstants.assign(pCurrent, pCurrent + size);
          writeConstants(0.f);
        }

        if (replay.whiteAttribute != UINT32_MAX) {
          ctx.replaceVertexAttribute(replay.whiteAttribute, VK_FORMAT_B8G8R8A8_UNORM,
                                     DxvkBufferSlice(rtx.getCommonObjects()->metaMaterialProbe().whiteVertexColor(rtx)));
        }

        frontend::RasterDrawInfo info;
        info.probeJob = replay.job;
        service.replay(frontend::RasterTarget::MaterialProbe, info, [&](const frontend::RasterPass& pass) {
          for (uint32_t i = 0; i < candidates; ++i) {
            const material_probe::Op op = pass.probeOps[i];
            const Rc<DxvkImageView>& view = op == material_probe::Op::Real ? realViews[i] : replay.views[i][static_cast<uint32_t>(op)];
            if (view != nullptr) {
              ctx.bindResourceView(replay.slots[i], view, nullptr);
            }
          }
          for (size_t k = 0; k < replay.keptBlack.size(); ++k) {
            const Rc<DxvkImageView>& view = pass.probeKeptBlack ? replay.keptBlack[k].second : keptViews[k];
            if (view != nullptr) {
              ctx.bindResourceView(replay.keptBlack[k].first, view, nullptr);
            }
          }
          if (!savedConstants.empty() && pass.probeAddedWhite != constantsWhite) {
            constantsWhite = pass.probeAddedWhite;
            writeConstants(constantsWhite ? 1.f : 0.f);
          }
          issue(ctx, params);
        });
        ctx.restoreVertexAttribute();

        for (uint32_t i = 0; i < candidates; ++i) {
          ctx.bindResourceView(replay.slots[i], realViews[i], nullptr);
        }
        for (size_t k = 0; k < replay.keptBlack.size(); ++k) {
          ctx.bindResourceView(replay.keptBlack[k].first, keptViews[k], nullptr);
        }
        if (!savedConstants.empty()) {
          const Rc<DxvkBuffer> buffer = psConstants.buffer();
          const DxvkBufferSliceHandle slice = buffer->allocSlice();
          ctx.invalidateBuffer(buffer, slice);
          std::memcpy(slice.mapPtr, savedConstants.data(), savedConstants.size());
        }
        ctx.setSpecConstantsInfo(VK_PIPELINE_BIND_POINT_GRAPHICS, prevSpecConstants);
        ctx.bindResourceBuffer(captureSlot, prevCapture);
      }

    } // namespace d3d9
  } // namespace frontends
} // namespace dxvk
