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

// The CPU side of host particle batches (remixapi_DrawParticleBatch, documentation/RasterParticles.md, "Host particle
// batches"): the argument checks, the copy into world space and the back-to-front order. Self-contained, so
// test_host_particles runs it without the runtime.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

#include "../../../public/include/remix/remix_c.h"
#include "../shaders/rtx/pass/instance_definitions.h"

namespace dxvk {
  namespace host_particles {

    // A quad corner in world space. The layout of remixapi_ParticleVertex.
    struct Vertex {
      float position[3];
      float texcoord[2];
      uint32_t color;
    };

    constexpr uint32_t kKnownFlags =
      REMIXAPI_PARTICLE_BATCH_FLAG_KEEP_ORDER | REMIXAPI_PARTICLE_BATCH_FLAG_UNLIT | REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_U |
      REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_V | REMIXAPI_PARTICLE_BATCH_FLAG_HIDE_BEHIND_PSR;

    // Returns true for a batch the API accepts.
    inline bool checkBatch(const remixapi_ParticleBatchInfo& info) {
      if (info.sType != REMIXAPI_STRUCT_TYPE_PARTICLE_BATCH_INFO) {
        return false;
      }
      if (info.quadCount && info.vertices == nullptr) {
        return false;
      }
      if (info.blendMode != REMIXAPI_PARTICLE_BLEND_ALPHA && info.blendMode != REMIXAPI_PARTICLE_BLEND_ADDITIVE) {
        return false;
      }
      if ((info.flags & ~kKnownFlags) != 0 || info.reserved0 || info.reserved1) {
        return false;
      }
      for (float e : info.emission) {
        if (!std::isfinite(e) || e < 0.0f) {
          return false;
        }
      }
      return std::isfinite(info.softDistance) && info.softDistance >= 0.0f && std::isfinite(info.skyLight);
    }

    inline bool isZeroTransform(const float (&m)[3][4]) {
      for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
          if (m[r][c] != 0.0f) {
            return false;
          }
        }
      }
      return true;
    }

    // Copies the batch's quads into world space. Quads whose four corners have an alpha of 0 cover nothing and are left
    // out, as are quads with a corner that is not finite (counted in skippedQuads).
    inline void copyQuads(const remixapi_ParticleBatchInfo& info, std::vector<Vertex>& out, uint32_t& skippedQuads) {
      out.clear();
      skippedQuads = 0;
      out.reserve(size_t(info.quadCount) * 4);
      const bool identity = isZeroTransform(info.transform);
      for (uint32_t q = 0; q < info.quadCount; ++q) {
        const remixapi_ParticleVertex* corners = info.vertices + size_t(q) * 4;
        if (((corners[0].color | corners[1].color | corners[2].color | corners[3].color) >> 24) == 0) {
          continue;
        }
        Vertex v[4];
        bool finite = true;
        for (int i = 0; i < 4; ++i) {
          const float* p = corners[i].position;
          for (int r = 0; r < 3; ++r) {
            v[i].position[r] = identity
              ? p[r]
              : info.transform[r][0] * p[0] + info.transform[r][1] * p[1] + info.transform[r][2] * p[2] + info.transform[r][3];
            finite = finite && std::isfinite(v[i].position[r]);
          }
          v[i].texcoord[0] = corners[i].texcoord[0];
          v[i].texcoord[1] = corners[i].texcoord[1];
          v[i].color = corners[i].color;
        }
        if (!finite) {
          ++skippedQuads;
          continue;
        }
        out.insert(out.end(), v, v + 4);
      }
    }

    // Returns the distance of a quad's centre along the view direction.
    inline float quadDepth(const Vertex* quad, const float (&camera)[3], const float (&forward)[3]) {
      float depth = 0.0f;
      for (int r = 0; r < 3; ++r) {
        const float centre = 0.25f * (quad[0].position[r] + quad[1].position[r] + quad[2].position[r] + quad[3].position[r]);
        depth += (centre - camera[r]) * forward[r];
      }
      return depth;
    }

    // Fills order with the batch's quad indices, farthest first. Equal depths keep the given order, so the order is the
    // same every run. With keepOrder the given order stays. Returns the batch's mean quad depth.
    inline float orderQuads(const std::vector<Vertex>& vertices, const float (&camera)[3], const float (&forward)[3],
                            bool keepOrder, std::vector<uint32_t>& order, std::vector<float>& depths) {
      const uint32_t quadCount = uint32_t(vertices.size() / 4);
      order.resize(quadCount);
      depths.resize(quadCount);
      double sum = 0.0;
      for (uint32_t q = 0; q < quadCount; ++q) {
        depths[q] = quadDepth(&vertices[size_t(q) * 4], camera, forward);
        sum += depths[q];
      }
      std::iota(order.begin(), order.end(), 0u);
      if (!keepOrder) {
        std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return depths[a] > depths[b]; });
      }
      return quadCount ? float(sum / quadCount) : 0.0f;
    }

    // Returns the batch indices in drawing order: the farthest mean depth first, ties in submission order.
    inline std::vector<uint32_t> orderBatches(const std::vector<float>& meanDepths) {
      std::vector<uint32_t> order(meanDepths.size());
      std::iota(order.begin(), order.end(), 0u);
      std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return meanDepths[a] > meanDepths[b]; });
      return order;
    }

  }

  // Particles that only secondary rays see (REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY,
  // documentation/RasterParticles.md, "Particles in reflections"): the instance mask rule, the option checks and the
  // PSR step cap. Self-contained, so test_host_particles runs it without the runtime.
  namespace secondary_rays {

    // What a flagged instance becomes this frame.
    enum class Mode : uint8_t {
      AllRays,        // not flagged: no change
      SecondaryOnly,  // camera rays skip it, PSR and indirect rays see it
      Hidden,         // no ray sees it (the host's on-screen copy stays the only one)
    };

    // Why a flagged instance is hidden instead (one log line each).
    enum class HiddenReason : uint8_t {
      None,
      NotUnordered,           // not an alpha-blended particle in the unordered resolve
      PlayerOrViewModel,      // the player model's or the view model's particles
      SeparateUnorderedOff,   // rtx.enableSeparateUnorderedApproximations is off: no unordered TLAS masks
      OrientationCorrectionOff,  // rtx.enableBillboardOrientationCorrection is off: PSR uses the camera-ray masks
      BillboardsOnPrimaryRays,   // rtx.useIntersectionBillboardsOnPrimaryRays is on: camera rays use the PSR masks
      Count
    };

    inline const char* hiddenReasonName(HiddenReason r) {
      switch (r) {
      case HiddenReason::NotUnordered: return "not an alpha-blended particle (unordered resolve)";
      case HiddenReason::PlayerOrViewModel: return "player model or view model";
      case HiddenReason::SeparateUnorderedOff: return "rtx.enableSeparateUnorderedApproximations is off";
      case HiddenReason::OrientationCorrectionOff: return "rtx.enableBillboardOrientationCorrection is off";
      case HiddenReason::BillboardsOnPrimaryRays: return "rtx.useIntersectionBillboardsOnPrimaryRays is on";
      default: return "none";
      }
    }

    struct Options {
      bool separateUnordered = true;            // rtx.enableSeparateUnorderedApproximations
      bool billboardOrientationCorrection = true;  // rtx.enableBillboardOrientationCorrection
      bool billboardsOnPrimaryRays = false;     // rtx.useIntersectionBillboardsOnPrimaryRays
    };

    // Camera rays mask the unordered TLAS with the _GEOMETRY bits, PSR and indirect rays with the
    // _INTERSECTION_PRIMITIVE bits while billboard orientation correction is on (resolve.slangh,
    // resolveVertexUnordered*). A secondary-only instance therefore needs that split: orientation correction on and
    // billboards off for camera rays. Anything else would either drop it from reflections or show it to camera rays
    // next to the host's own copy, so it is hidden.
    inline Mode chooseMode(bool flagged, bool unordered, bool playerOrViewModel, const Options& o,
                           HiddenReason* reason = nullptr) {
      HiddenReason r = HiddenReason::None;
      if (!flagged) {
        if (reason) *reason = r;
        return Mode::AllRays;
      }
      if (!o.separateUnordered) r = HiddenReason::SeparateUnorderedOff;
      else if (!o.billboardOrientationCorrection) r = HiddenReason::OrientationCorrectionOff;
      else if (o.billboardsOnPrimaryRays) r = HiddenReason::BillboardsOnPrimaryRays;
      else if (!unordered) r = HiddenReason::NotUnordered;
      else if (playerOrViewModel) r = HiddenReason::PlayerOrViewModel;
      if (reason) *reason = r;
      return r == HiddenReason::None ? Mode::SecondaryOnly : Mode::Hidden;
    }

    // The triangle instance's mask after the billboard step. With qualifying billboards it is already down to the
    // _GEOMETRY bits, so it ends at 0 and no triangle BLAS is built; otherwise the triangles keep the
    // _INTERSECTION_PRIMITIVE bits and PSR and indirect rays hit them.
    inline uint32_t applyMask(uint32_t mask, Mode mode) {
      switch (mode) {
      case Mode::SecondaryOnly: return mask & ~uint32_t(OBJECT_MASK_UNORDERED_ALL_GEOMETRY);
      case Mode::Hidden: return 0u;
      default: return mask;
      }
    }

    // Billboards read their quads on the CPU with 16-bit indices. A secondary-only instance may use 32-bit ones (the
    // only kind remixapi_CreateMesh makes) while every index fits 16 bits. Others keep the 16-bit rule.
    inline bool billboardIndicesReadable(bool uint16Indices, bool uint32Indices, uint32_t vertexCount, bool secondaryOnly) {
      return uint16Indices || (secondaryOnly && uint32Indices && vertexCount <= 65536u);
    }

    // rtx.unorderedResolve.psrMaxSteps as the shader takes it: the PSR passes' unordered steps, 1 to 128 (the most the
    // camera-ray passes take, which PSR passes shared before).
    constexpr uint32_t kMaxPsrUnorderedSteps = 128;
    inline uint32_t psrMaxSteps(int option) {
      return option < 1 ? 1u : (option > int(kMaxPsrUnorderedSteps) ? kMaxPsrUnorderedSteps : uint32_t(option));
    }

  }
}
