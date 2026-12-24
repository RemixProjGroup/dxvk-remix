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

#include <cstddef>
#include <cstdint>

// The decisions behind cheap per-frame geometry refreshes, kept free of device code so they can be unit tested
// (tests/rtx/unit/test_mesh_refresh.cpp):
// - rtx.hostImport.refreshGeometryInPlace: which path a surface of remixapi_CreateMesh takes;
// - rtx.rebuildParticleBlas: whether a per-geometry BLAS is rebuilt instead of refit;
// - the spare BLAS of a geometry that is rebuilt every frame: whether it can take the build, and when it is given back.
namespace dxvk::mesh_refresh {

  enum class SurfacePath : uint8_t {
    Usual,     // The path every create took before: new buffers, staged to device memory where that applies.
    Allocate,  // New host-visible buffers, kept as the surface's slot for the next refresh.
    InPlace,   // A new physical slice of the slot's buffers; nothing is allocated.
  };

  struct SurfaceInput {
    bool refresh = false;            // remixapi_MeshInfoRefreshGeometryEXT is chained
    bool optionOn = false;           // rtx.hostImport.refreshGeometryInPlace
    bool skinned = false;            // the surface has skinning data (staged to device memory for GPU skinning)
    bool deviceLocalStatic = false;  // rtx.hostImport.deviceLocalStaticMeshes
    size_t vertexBytes = 0;
    size_t indexBytes = 0;
    // The surface's slot from the last refresh, if any.
    bool haveSlot = false;
    size_t slotVertexBytes = 0;
    size_t slotIndexBytes = 0;
  };

  inline SurfacePath chooseSurfacePath(const SurfaceInput& in) {
    // Only refreshes change paths. Skinned surfaces live in device memory for GPU skinning, and with device-local
    // static meshes an indexed surface is staged to device memory (and read by no CPU feature): both keep the usual
    // path, so what they produce does not change.
    if (!in.refresh || !in.optionOn || in.skinned || (in.deviceLocalStatic && in.indexBytes > 0) || in.vertexBytes == 0) {
      return SurfacePath::Usual;
    }
    if (in.haveSlot && in.slotVertexBytes == in.vertexBytes && in.slotIndexBytes == in.indexBytes) {
      return SurfacePath::InPlace;
    }
    return SurfacePath::Allocate;
  }

  // rtx.rebuildParticleBlas: a per-geometry BLAS that would be refit this frame is rebuilt instead when it holds
  // particle geometry. A build that is already due stays a build.
  inline bool rebuildInsteadOfRefit(bool optionOn, bool particle, bool update, bool build) {
    return optionOn && particle && update && !build;
  }

  // Whether the spare BLAS of a geometry can take a full build this frame. Same rule as the merged-BLAS pool: the
  // previous frame's TLAS may still be traversed this frame, so a BLAS it references (touched last frame) must not
  // be built into. lastTouched is kInvalidFrameIndex (UINT32_MAX) for a BLAS never used, which wraps to "idle".
  inline bool spareCanTakeBuild(bool haveSpare, uint32_t lastTouched, uint32_t currentFrame, uint32_t previousTlasFrames,
                                uint64_t spareSize, uint64_t neededSize, bool spareCompacted) {
    if (!haveSpare || spareCompacted || spareSize < neededSize) {
      return false;
    }
    const uint32_t paddedLastTouched = lastTouched + 1u + previousTlasFrames;
    return paddedLastTouched <= currentFrame;
  }

  // Frames a geometry keeps its spare BLAS after the last rebuild that used it.
  inline constexpr uint32_t kSpareKeepFrames = 60;

  // Whether the memory of a geometry's spare BLAS is released, because the geometry has stopped being rebuilt.
  inline bool spareIsIdle(uint32_t lastTouched, uint32_t currentFrame, uint32_t keepFrames = kSpareKeepFrames) {
    return lastTouched + keepFrames < currentFrame;
  }

}  // namespace dxvk::mesh_refresh
