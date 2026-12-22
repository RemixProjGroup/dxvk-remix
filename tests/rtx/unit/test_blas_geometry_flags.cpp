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
// The geometry flags of a BLAS that several instances share (rtx_blas_geometry_flags.h): whatever flags it was built with,
// every instance has to trace as solid or as non-opaque exactly as it would on a BLAS of its own.

#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "../../../src/dxvk/rtx_render/rtx_blas_geometry_flags.h"

namespace {
  using namespace dxvk::blas_geometry_flags;

  constexpr VkGeometryFlagsKHR kSolid = VK_GEOMETRY_OPAQUE_BIT_KHR;
  constexpr VkGeometryFlagsKHR kCutout = 0;
  constexpr VkGeometryFlagsKHR kBlended = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;

  constexpr VkGeometryInstanceFlagsKHR kForceOpaque = VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
  constexpr VkGeometryInstanceFlagsKHR kForceNoOpaque = VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
  constexpr VkGeometryInstanceFlagsKHR kCullDisable = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;

  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  // Returns whether traversal treats the triangles as opaque: the instance flags override the geometry flags.
  bool tracesOpaque(VkGeometryInstanceFlagsKHR instanceFlags, VkGeometryFlagsKHR blasGeometryFlags) {
    if (instanceFlags & kForceOpaque) {
      return true;
    }
    if (instanceFlags & kForceNoOpaque) {
      return false;
    }
    return (blasGeometryFlags & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0;
  }

  void testInstancesTraceAsOnTheirOwnBlas() {
    for (const VkGeometryFlagsKHR blas : { kSolid, kCutout, kBlended }) {
      for (const VkGeometryFlagsKHR geometry : { kSolid, kCutout, kBlended }) {
        for (const VkGeometryInstanceFlagsKHR instance : { VkGeometryInstanceFlagsKHR(0), kCullDisable, kForceNoOpaque, kForceNoOpaque | kCullDisable }) {
          const VkGeometryInstanceFlagsKHR resolved = resolveInstanceFlags(instance, geometry, blas);
          expect(tracesOpaque(resolved, blas) == tracesOpaque(instance, geometry), "an instance traces as on a BLAS of its own");
          expect((resolved & (kForceOpaque | kForceNoOpaque)) != (kForceOpaque | kForceNoOpaque), "the force flags exclude each other");
          expect((resolved & kCullDisable) == (instance & kCullDisable), "the other instance flags stay");
          if (blas == geometry) {
            expect(resolved == instance, "nothing changes when the BLAS has the instance's own flags");
          }
        }
      }
    }
  }

  void testCombine() {
    expect(combine(kCombineIdentity, kSolid) == kSolid, "one solid instance makes an opaque BLAS");
    expect(combine(kCombineIdentity, kCutout) == kCutout, "one cutout instance makes a non-opaque BLAS");
    expect(combine(kCombineIdentity, kBlended) == kBlended, "one blended instance keeps its flags");

    expect(combine(kSolid, kCutout) == kCutout, "solid and cutout share a non-opaque BLAS");
    expect(combine(kCutout, kSolid) == kCutout, "the order of solid and cutout does not matter");
    expect(combine(kCutout, kBlended) == kBlended, "one instance that must not see duplicate hits is enough");
    expect(combine(kBlended, kCutout) == kBlended, "the order of cutout and blended does not matter");
    expect(combine(combine(kSolid, kBlended), kSolid) == kBlended, "a later solid instance does not make it opaque again");
  }
}

int main() {
  testInstancesTraceAsOnTheirOwnBlas();
  testCombine();
  if (g_failures == 0) {
    std::printf("test_blas_geometry_flags: all passed\n");
    return 0;
  }
  std::printf("test_blas_geometry_flags: %d failed\n", g_failures);
  return 1;
}
