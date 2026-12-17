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

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace dxvk::worker_scaling {

  constexpr uint32_t kMaxAutoGeometryWorkers = 8u;
  constexpr uint32_t kMaxConfiguredGeometryWorkers = 16u;
  constexpr uint32_t kMaxDeferredFinalizerWorkers = 16u;
  constexpr uint32_t kMaxParallelStripes = 32u;

  // Resolves the D3D9 geometry worker thread count, reserving headroom for the game, command-stream and submit threads.
  inline uint32_t resolveGeometryWorkerCount(uint32_t configuredThreads, bool autoScale, uint32_t hardwareThreads) {
    const uint32_t cores = std::max(1u, hardwareThreads);
    if (autoScale || !configuredThreads) {
      const uint32_t floorCount = cores >= 4u ? 2u : 1u;
      const uint32_t scaled = std::max(floorCount, cores / 3u);
      return std::clamp(scaled, 1u, std::min(cores, kMaxAutoGeometryWorkers));
    }
    return std::clamp(configuredThreads, 1u, std::min(cores, kMaxConfiguredGeometryWorkers));
  }

  // Resolves the condition-variable worker count used for parallel ray-tracing pipeline deferred-operation joins.
  inline uint8_t resolveDeferredFinalizerWorkerCount(uint32_t hardwareThreads) {
    const uint32_t cores = std::max(1u, hardwareThreads);
    const uint32_t workers = std::clamp(cores / 2u, 1u, kMaxDeferredFinalizerWorkers);
    return static_cast<uint8_t>(workers);
  }

  // Partitions a batch of items into at most one coarse stripe per logical processor when enough work is present.
  inline size_t resolveParallelStripeCount(size_t itemCount, size_t minItemsPerStripe, uint32_t hardwareThreads) {
    if (!itemCount || !minItemsPerStripe || hardwareThreads <= 1u || itemCount < minItemsPerStripe * 2u) {
      return 1u;
    }
    const size_t maxByWork = itemCount / minItemsPerStripe;
    const size_t maxByCores = static_cast<size_t>(std::min(hardwareThreads, kMaxParallelStripes));
    return std::max<size_t>(1u, std::min(maxByWork, maxByCores));
  }

} // namespace dxvk::worker_scaling
