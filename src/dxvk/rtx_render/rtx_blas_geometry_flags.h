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

#include <vulkan/vulkan_core.h>

// How instances that share a BLAS, but want different geometry flags, still trace as they each want.
// Free of device code, so it can be unit tested (tests/rtx/unit/test_blas_geometry_flags.cpp).
namespace dxvk::blas_geometry_flags {

  // The value to start combining from.
  constexpr VkGeometryFlagsKHR kCombineIdentity = VK_GEOMETRY_OPAQUE_BIT_KHR;

  // Returns the flags to build a BLAS with that serves instances wanting either of the two sets.
  // It is opaque only when both are. A non-opaque BLAS keeps its opacity micromaps useful for the cutout instances,
  // and an instance can still ask for opaque hits.
  // VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR has no instance flag, so it applies as soon as one instance needs it.
  constexpr VkGeometryFlagsKHR combine(VkGeometryFlagsKHR a, VkGeometryFlagsKHR b) {
    if (a & VK_GEOMETRY_OPAQUE_BIT_KHR) {
      return b;
    }
    if (b & VK_GEOMETRY_OPAQUE_BIT_KHR) {
      return a;
    }
    return a | b;
  }

  // Returns the instance flags that give an instance the opacity its own geometry flags ask for,
  // on a BLAS that was built with blasGeometryFlags.
  // An instance that already forces non-opaque hits is left alone, because the two force flags exclude each other.
  constexpr VkGeometryInstanceFlagsKHR resolveInstanceFlags(VkGeometryInstanceFlagsKHR instanceFlags,
                                                            VkGeometryFlagsKHR geometryFlags,
                                                            VkGeometryFlagsKHR blasGeometryFlags) {
    const bool wantsOpaque = (geometryFlags & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0;
    const bool isBlasOpaque = (blasGeometryFlags & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0;
    if (wantsOpaque == isBlasOpaque || (instanceFlags & VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR) != 0) {
      return instanceFlags;
    }

    return instanceFlags | (wantsOpaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR : VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR);
  }

}  // namespace dxvk::blas_geometry_flags
