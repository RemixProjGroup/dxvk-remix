/*
* Copyright (c) 2021-2023, NVIDIA CORPORATION. All rights reserved.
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

#include "../util/util_matrix.h"
#include "../util/util_vector.h"

namespace dxvk {
  namespace frontend {
    struct FixedFunctionLight;
  }
  struct RtLight;

  struct LightUtils {
    // Function to calculate a radiance value from a light.
    // This function will determine the distance from `light` that the brightness would fall below kLegacyLightEndValue, based on the attenuation function.
    // If the light would never attenuate to less than kLegacyLightEndValue, light.range will be used instead.
    // It will then determine how bright the replacement light needs to be to have a brightness of kNewLightEndValue at the same distance.
    static float calculateIntensity(const frontend::FixedFunctionLight& light, const float radius);

    // Variant of calculateIntensity but also combine that intensity with the original light's diffuse color to determine the radiance.
    static Vector3 calculateRadiance(const frontend::FixedFunctionLight& light, const float radius);

    // Best fit light transform for a given legacy light
    static Matrix4 getLightTransform(const frontend::FixedFunctionLight& light);

    // Returns the handedness of the world as a camera shows it, with X right and Y up on the screen.
    // Returns 1 for a left-handed world, where Z points away from the viewer.
    // Returns -1 for a right-handed world, where Z points toward the viewer.
    // Returns 0 when the matrices are degenerate or not finite.
    static int getWorldHandedness(const Matrix4d& worldToView, const Matrix4d& viewToProjection);
    // Best fit light transform for a light the Remix API created, built as for a legacy light of the same shape.
    static Matrix4 getLightTransform(const RtLight& light);
  };
} // namespace dxvk
