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
#pragma once

// The D3D9 frontend's raster replays. A D3D9 draw is replayed through
// frontend::RasterService into the sky matte and probe, into the terrain cascades or into the material probe atlas. For each pass the callback
// overrides the draw's D3D9 constants, specialization constants and textures, and issues the draw on the CS thread's
// context. The draw's state is restored after the replay.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "../../dxvk/dxvk_buffer.h"
#include "../../dxvk/dxvk_image.h"
#include "../../dxvk/rtx_render/rtx_frontend_interface.h"

namespace dxvk {
  class RtxContext;
  struct DrawCallState;
  struct MaterialData;
  struct MaterialProbeJob;

  // A D3D9 draw's counts, which the CS thread issues again for each replay pass.
  struct DrawParameters {
    uint32_t vertexCount = 0;
    uint32_t indexCount = 0;
    uint32_t instanceCount = 0;
    uint32_t firstIndex = 0;
    uint32_t vertexOffset = 0;
  };

  namespace frontends {
    namespace d3d9 {

      // Replays a sky-camera draw into the sky matte and probe. Does nothing while the backend renders its own sky.
      void replaySky(RtxContext& ctx, const DrawParameters& params, const DrawCallState& state);

      // A raster draw of the game's own sky, which has no place in the world (documentation/WorldSpaceShaderCapture.md,
      // "The game's sky").
      struct GameSkyReplay {
        // The scene camera.
        Matrix4 worldToView;
        Matrix4 viewToProjection;
        // The matrix that places the draw, and the first of its four constant registers. A draw without one goes into the
        // matte alone.
        std::optional<uint32_t> clipRegister;
        bool transposed = false;
        Matrix4 objectToClip;
        // The viewport's depth range.
        float minDepth = 0.f;
        float maxDepth = 1.f;
        // The vertex capture writes here during the passes.
        DxvkBufferSlice scratch;
      };

      // Replays a sky draw with the game's own clip positions into the sky matte, and with its clip matrix turned to each
      // face into the sky probe. Does nothing while the backend renders its own sky.
      void replayGameSky(RtxContext& ctx, const DrawParameters& params, const GameSkyReplay& replay);

      struct TerrainReplay {
        // The baked material the draw is shaded with, or null when nothing was baked.
        const MaterialData* material = nullptr;
        // The cascade set changed this frame, so the material is described again.
        bool cascadesChanged = false;
        uint32_t channelPasses = 0;  // passes of a material channel other than albedo
      };

      // Replays a Terrain-category draw into the bake cascades. The draw then samples the cascades: its texture
      // transform, texture coordinate generation and legacy material are the bake's.
      TerrainReplay replayTerrain(RtxContext& ctx, const DrawParameters& params, DrawCallState& state);

      struct MaterialProbeReplay {
        std::shared_ptr<const MaterialProbeJob> job;
        // The job's key and candidate count, since the frontend sees the job only through the raster interface.
        uint64_t key = 0;
        uint32_t candidates = 0;
        // The resource slot of each candidate texture, and its forced views by material_probe::Op. The view bound in
        // the slot is the real one.
        std::array<uint32_t, material_probe::kMaxCandidates> slots {};
        std::array<std::array<Rc<DxvkImageView>, 6>, material_probe::kMaxCandidates> views;
        // The resource slots of the kept colour-format textures, and their views forced black.
        std::vector<std::pair<uint32_t, Rc<DxvkImageView>>> keptBlack;
        // The vertex attribute that reads as white during the passes, or UINT32_MAX for none.
        uint32_t whiteAttribute = UINT32_MAX;
        // The vertex capture writes here during the passes, so the draw's own capture stays untouched.
        DxvkBufferSlice scratch;
        // Logs the bound and the forced views of each candidate once, with the candidates' D3D9 formats.
        bool logViews = false;
        std::array<uint32_t, material_probe::kMaxCandidates> formats {};
      };

      // Replays a world-space shader draw into the material probe atlas, one pass per tile, with the candidate
      // textures' colour forced as each pass asks. See documentation/ShaderMaterialProbe.md.
      void replayMaterialProbe(RtxContext& ctx, const DrawParameters& params, const MaterialProbeReplay& replay);

    } // namespace d3d9
  } // namespace frontends
} // namespace dxvk
