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
#include <iostream>
#include <stdexcept>

#include "../../../src/util/util_worker_scaling.h"

namespace {

  using namespace dxvk::worker_scaling;

  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  void testGeometryWorkerScaling() {
    require(resolveGeometryWorkerCount(2u, 16u) == 2u, "Explicit count 2 should stay 2.");
    require(resolveGeometryWorkerCount(6u, 4u) == 4u, "Explicit count should clamp to hardware threads.");
    require(resolveGeometryWorkerCount(64u, 64u) == kMaxConfiguredGeometryWorkers, "Explicit count should clamp to max configured cap.");

    require(resolveGeometryWorkerCount(0u, 0u) == 1u, "Auto mode with an unknown processor count should return 1.");
    require(resolveGeometryWorkerCount(0u, 1u) == 1u, "Single-core auto mode should return 1.");
    require(resolveGeometryWorkerCount(0u, 2u) == 1u, "2-thread CPU auto mode should reserve headroom and return 1.");
    require(resolveGeometryWorkerCount(0u, 4u) == 2u, "4-thread CPU auto mode should return 2.");
    require(resolveGeometryWorkerCount(0u, 8u) == 2u, "8-thread CPU auto mode should return 2.");
    require(resolveGeometryWorkerCount(0u, 9u) == 3u, "9-thread CPU auto mode should return 3.");
    require(resolveGeometryWorkerCount(0u, 12u) == 4u, "12-thread CPU auto mode should reach cap 4.");
    require(resolveGeometryWorkerCount(0u, 128u) == kMaxAutoGeometryWorkers, "Auto mode should cap at 4.");
  }

  void testDeferredFinalizerScaling() {
    require(resolveDeferredFinalizerWorkerCount(0u) == 1u, "Zero core count fallback should return 1 finalizer worker.");
    require(resolveDeferredFinalizerWorkerCount(1u) == 1u, "Single-core CPU should return 1 finalizer worker.");
    require(resolveDeferredFinalizerWorkerCount(4u) == 1u, "4-thread CPU should return 1 finalizer worker.");
    require(resolveDeferredFinalizerWorkerCount(8u) == 2u, "8-thread CPU should return 2 finalizer workers.");
    require(resolveDeferredFinalizerWorkerCount(20u) == 5u, "20-thread CPU should return 5 finalizer workers.");
    require(resolveDeferredFinalizerWorkerCount(64u) == 16u, "64-thread CPU should return 16 finalizer workers.");
    require(resolveDeferredFinalizerWorkerCount(256u) == kMaxDeferredFinalizerWorkers, "256-thread CPU should clamp to max finalizer cap.");
  }

  void testParallelStripeScaling() {
    require(resolveParallelStripeCount(0u, 16u, 16u) == 1u, "Empty work batch should use 1 stripe.");
    require(resolveParallelStripeCount(20u, 16u, 16u) == 1u, "Batch smaller than two minimum stripes should stay serial.");
    require(resolveParallelStripeCount(64u, 16u, 1u) == 1u, "Single-core CPU should stay serial.");
    require(resolveParallelStripeCount(64u, 16u, 16u) == 4u, "64 items at 16 min per stripe should partition into 4 stripes.");
    require(resolveParallelStripeCount(4096u, 16u, 20u) == 20u, "Large batch on 20-thread CPU should match 20 stripes.");
    require(resolveParallelStripeCount(4096u, 16u, 128u) == kMaxParallelStripes, "Large batch on 128-thread CPU should clamp to max stripes.");
  }

} // namespace

int main() {
  try {
    testGeometryWorkerScaling();
    testDeferredFinalizerScaling();
    testParallelStripeScaling();
  } catch (const std::exception& error) {
    std::cerr << "TEST FAILED: " << error.what() << std::endl;
    return -1;
  }

  std::cout << "All multicore worker-scaling tests passed." << std::endl;
  return 0;
}
