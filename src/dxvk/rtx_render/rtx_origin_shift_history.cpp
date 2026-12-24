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
// Moves what the GPU keeps in render positions from the last frame when the render origin moves (rtx_render_origin.h).
// The world-space caches need no move, because they are keyed in cache space (render_origin.slangh). The froxel and
// denoiser histories are reprojected with the previous camera, which SceneManager::applyRenderOriginShift moves.

#include "rtx_context.h"
#include "rtx_dust_particles.h"
#include "rtx_light_manager.h"
#include "rtx_particle_system.h"
#include "rtx_raster_particles.h"
#include "rtx_restir_gi_rayquery.h"
#include "rtx_scene_manager.h"
#include "rtx_shader_manager.h"
#include "dxvk_scoped_annotation.h"

#include "rtx/pass/origin_shift/origin_shift_history.h"
#include "rtx/pass/particles/raster_particles_common.h"
#include <rtxdi/RtxdiParameters.h>

#include <rtx_shaders/origin_shift_history_buffer.h>
#include <rtx_shaders/origin_shift_history_texture.h>

namespace dxvk {
  namespace {
    class OriginShiftHistoryTextureShader : public ManagedShader {
      SHADER_SOURCE(OriginShiftHistoryTextureShader, VK_SHADER_STAGE_COMPUTE_BIT, origin_shift_history_texture)

      PUSH_CONSTANTS(OriginShiftHistoryArgs)

      BEGIN_PARAMETER()
        RW_TEXTURE2D(ORIGIN_SHIFT_HISTORY_BINDING_POSITIONS)
      END_PARAMETER()
    };
    PREWARM_SHADER_PIPELINE(OriginShiftHistoryTextureShader);

    class OriginShiftHistoryBufferShader : public ManagedShader {
      SHADER_SOURCE(OriginShiftHistoryBufferShader, VK_SHADER_STAGE_COMPUTE_BIT, origin_shift_history_buffer)

      PUSH_CONSTANTS(OriginShiftHistoryArgs)

      BEGIN_PARAMETER()
        RW_STRUCTURED_BUFFER(ORIGIN_SHIFT_HISTORY_BINDING_POSITIONS)
      END_PARAMETER()
    };
    PREWARM_SHADER_PIPELINE(OriginShiftHistoryBufferShader);

    static_assert(offsetof(ReSTIRGI_PackedReservoir, hitGeometry) == 0 && offsetof(GpuParticle, position) == 0 &&
                  offsetof(GpuDustParticle, position) == 0 && offsetof(RasterParticle, positionAge) == 0,
                  "origin_shift_history_buffer.comp.slang moves the position at the start of an element.");
  }

  void RtxContext::dispatchOriginShiftHistory() {
    Vector3d delta;
    if (!getSceneManager().takeOriginShiftHistory(delta)) {
      return;
    }
    ScopedGpuProfileZone(this, "Origin Shift History");

    getSceneManager().getLightManager().shiftUploadedLights(this, delta);

    OriginShiftHistoryArgs args = {};
    args.delta = Vector3 { delta };
    // Nothing has selected this bank yet in the frame, and the other one holds the values of the game's own draws.
    setPushConstantBank(DxvkPushConstantBank::RTX);

    const Resources::AliasedResource& positions =
      getResourceManager().getRaytracingOutput().getPreviousPrimaryWorldPositionWorldTriangleNormal();
    if (!positions.empty() && positions.matchesWriteFrameIdx(m_device->getCurrentFrameId() - 1)) {
      const VkExtent3D extent = positions.imageInfo().extent;
      args.extent = { extent.width, extent.height };
      // Bound as a read, because a write would take the page for this frame.
      bindResourceView(ORIGIN_SHIFT_HISTORY_BINDING_POSITIONS, positions.view(Resources::AccessType::Read), nullptr);
      bindShader(VK_SHADER_STAGE_COMPUTE_BIT, OriginShiftHistoryTextureShader::getShader());
      pushConstants(0, sizeof(args), &args);
      const VkExtent3D groups = util::computeBlockCount(extent, VkExtent3D { 16, 8, 1 });
      dispatch(groups.width, groups.height, groups.depth);
    }

    const auto shiftBuffer = [&](const Rc<DxvkBuffer>& buffer, size_t elementSize) {
      if (buffer == nullptr) {
        return;
      }
      assert(elementSize % 16 == 0);
      args.stride = uint32_t(elementSize / 16);
      args.count = uint32_t(buffer->info().size / elementSize);
      bindResourceBuffer(ORIGIN_SHIFT_HISTORY_BINDING_POSITIONS, DxvkBufferSlice(buffer));
      bindShader(VK_SHADER_STAGE_COMPUTE_BIT, OriginShiftHistoryBufferShader::getShader());
      pushConstants(0, sizeof(args), &args);
      const uint32_t groups = (args.count + ORIGIN_SHIFT_HISTORY_GROUP_SIZE - 1) / ORIGIN_SHIFT_HISTORY_GROUP_SIZE;
      const uint32_t rows = (groups + ORIGIN_SHIFT_HISTORY_GROUPS_PER_ROW - 1) / ORIGIN_SHIFT_HISTORY_GROUPS_PER_ROW;
      dispatch(std::min<uint32_t>(groups, ORIGIN_SHIFT_HISTORY_GROUPS_PER_ROW), rows, 1);
    };
    shiftBuffer(m_common->metaReSTIRGIRayQuery().getReservoirBuffer(), sizeof(ReSTIRGI_PackedReservoir));
    m_common->metaParticleSystem().forEachParticleBuffer([&](const Rc<DxvkBuffer>& particles) {
      shiftBuffer(particles, sizeof(GpuParticle));
    });
    shiftBuffer(m_common->metaDustParticles().getParticleBuffer(), sizeof(GpuDustParticle));
    shiftBuffer(m_common->metaRasterParticles().shiftOrigin(delta), sizeof(RasterParticle));
  }
} // namespace dxvk
