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

#include <algorithm>
#include <cmath>

#include "../../test_utils.h"
#include "../../../src/dxvk/shaders/rtx/utility/shader_types.h"
#include "../../../src/dxvk/shaders/rtx/pass/material_args.h"

// Covers the grazing-reflectance rule of rtx.opaqueMaterial.grazingFollowsBaseReflectivity. The rule is a C++
// mirror of calcGrazingReflectanceFromBaseReflectivity in shaders/rtx/utility/brdf.slangh and shares its constant.
namespace dxvk {
  Logger Logger::s_instance("test_grazing_follows_f0.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    float saturate(float x) {
      return std::clamp(x, 0.0f, 1.0f);
    }

    float grazingFromBaseReflectivity(float r, float g, float b, float opacity) {
      const float maxBaseReflectivity = std::max(r, std::max(g, b));
      return saturate(maxBaseReflectivity / std::max(GRAZING_FOLLOWS_BASE_REFLECTIVITY_REFERENCE * opacity, 1e-6f));
    }

    // A mirror of calcDarkAlbedoReflectivityScale in the same file (rtx.opaqueMaterial.fullReflectivityAlbedo).
    float darkAlbedoScale(float r, float g, float b, float fullReflectivityAlbedo) {
      if (fullReflectivityAlbedo <= 0.0f) {
        return 1.0f;
      }
      const float ratio = saturate(std::max(r, std::max(g, b)) / fullReflectivityAlbedo);
      return ratio * ratio;
    }

    bool approxEqual(float a, float b) {
      return std::abs(a - b) < 1e-5f;
    }

    void testRule() {
      // The standard dielectric F0 and anything above it keeps the full grazing reflection.
      require(grazingFromBaseReflectivity(0.04f, 0.04f, 0.04f, 1.0f) == 1.0f, "F0 0.04 must keep f90 at 1.");
      // 0.04 after 16-bit float rounding (0.0399780) must still be 1.
      require(grazingFromBaseReflectivity(0.039978f, 0.039978f, 0.039978f, 1.0f) == 1.0f, "Rounded F0 0.04 must keep f90 at 1.");
      require(grazingFromBaseReflectivity(0.2f, 0.1f, 0.05f, 1.0f) == 1.0f, "Raised F0 must keep f90 at 1.");
      require(grazingFromBaseReflectivity(0.9f, 0.6f, 0.3f, 1.0f) == 1.0f, "Bright metal must keep f90 at 1.");
      // Below the reference it is proportional.
      require(approxEqual(grazingFromBaseReflectivity(0.0195f, 0.0195f, 0.0195f, 1.0f), 0.5f), "Half the reference F0 must give half f90.");
      require(approxEqual(grazingFromBaseReflectivity(0.0039f, 0.0039f, 0.0039f, 1.0f), 0.1f), "A tenth of the reference F0 must give a tenth f90.");
      require(grazingFromBaseReflectivity(0.0f, 0.0f, 0.0f, 1.0f) == 0.0f, "Zero F0 must give zero f90.");
      // The brightest channel decides, so a tinted metal is not dimmed by its dark channels.
      require(grazingFromBaseReflectivity(0.039f, 0.001f, 0.001f, 1.0f) == 1.0f, "The brightest channel must decide.");
      // The stored F0 is multiplied by opacity; the rule divides it back out.
      require(grazingFromBaseReflectivity(0.02f, 0.02f, 0.02f, 0.5f) == 1.0f, "F0 0.04 at half opacity must keep f90 at 1.");
      require(approxEqual(grazingFromBaseReflectivity(0.00975f, 0.00975f, 0.00975f, 0.5f), 0.5f), "Opacity must be divided out.");
      // A fully transparent texel has no F0 left and must not produce NaN.
      const float transparent = grazingFromBaseReflectivity(0.0f, 0.0f, 0.0f, 0.0f);
      require(!std::isnan(transparent) && transparent == 0.0f, "Zero opacity must give a finite zero.");
      // Monotonic in F0.
      float previous = 0.0f;
      for (int i = 0; i <= 100; ++i) {
        const float f0 = 0.0005f * float(i);
        const float f90 = grazingFromBaseReflectivity(f0, f0, f0, 1.0f);
        require(f90 >= previous, "f90 must not decrease as F0 grows.");
        previous = f90;
      }
    }

    void testDarkAlbedo() {
      require(darkAlbedoScale(0.0f, 0.0f, 0.0f, 0.0f) == 1.0f, "Off must keep the reflectivity of black.");
      // Grass painted 0.011, 0.020, 0.002 keeps about a tenth, and its grazing reflection follows.
      const float grass = darkAlbedoScale(0.011f, 0.020f, 0.002f, 0.06f);
      require(approxEqual(grass, 1.0f / 9.0f), "Dark grass must keep a ninth of its reflectivity.");
      require(grazingFromBaseReflectivity(0.04f * grass, 0.04f * grass, 0.04f * grass, 1.0f) < 0.12f,
              "The grazing reflection must fall with the reflectivity.");
      require(darkAlbedoScale(0.06f, 0.01f, 0.01f, 0.06f) == 1.0f && darkAlbedoScale(0.5f, 0.5f, 0.5f, 0.06f) == 1.0f,
              "Paint at the limit or above must keep its reflectivity.");
      require(darkAlbedoScale(0.0f, 0.0f, 0.0f, 0.06f) == 0.0f, "Black must reflect nothing while the rule is on.");
    }

    void testArgs() {
      static_assert(sizeof(OpaqueMaterialArgs) % 16 == 0, "The opaque material arguments stay 16-byte aligned.");
      const OpaqueMaterialArgs defaults;
      require(defaults.grazingFollowsBaseReflectivity == 0, "The rule must be off by default in the shader arguments.");
      OpaqueMaterialArgs filled;
      OpaqueMaterialOptions::fillShaderParams(filled);
      require(filled.grazingFollowsBaseReflectivity == 0, "The option must default off.");
      require(defaults.fullReflectivityAlbedo == 0.0f && filled.fullReflectivityAlbedo == 0.0f,
              "The dark paint rule must default off.");
    }
  }
}

int main() {
  try {
    // The tests read the options at their code defaults, without config files.
    dxvk::RtxOptionImpl::setInitialized(true);

    dxvk::testRule();
    dxvk::testDarkAlbedo();
    dxvk::testArgs();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
