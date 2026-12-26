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

// Covers the specular occlusion estimators of rtx.specularOcclusion.*: a C++ mirror of
// shaders/rtx/algorithm/specular_occlusion.slangh, checked against a reference table of the cone-cone estimate.
namespace dxvk {
  Logger Logger::s_instance("test_specular_occlusion.log");

  namespace {
    constexpr float kPi = 3.1415926535897932384626433832795f;

    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    float saturate(float x) {
      return std::clamp(x, 0.0f, 1.0f);
    }

    float capArea(float a) {
      return 1.0f - std::cos(a);
    }

    float capIntersection(float a, float b, float d) {
      const float inside = std::abs(a - b);
      const float apart = a + b;
      const float smaller = capArea(std::min(a, b));
      if (d <= inside) {
        return smaller;
      }
      if (d >= apart) {
        return 0.0f;
      }
      const float t = 1.0f - (d - inside) / (apart - inside);
      return smaller * t * t * (3.0f - 2.0f * t);
    }

    float cone(float occlusion, float perceptualRoughness, float nDotV) {
      if (occlusion >= 1.0f) {
        return 1.0f;
      }
      const float specularAngle = std::max(perceptualRoughness, 0.1f) * (kPi / 2.0f);
      const float visibilityAngle = std::acos(std::sqrt(saturate(1.0f - occlusion)));
      const float between = std::acos(saturate(nDotV));
      const float open = capIntersection(specularAngle, visibilityAngle, between);
      const float hemisphere = capIntersection(specularAngle, kPi / 2.0f, between);
      return std::min(1.0f, open / std::max(hemisphere, 1e-6f));
    }

    float lagarde(float occlusion, float perceptualRoughness, float nDotV) {
      const float alpha = perceptualRoughness * perceptualRoughness;
      return saturate(std::pow(saturate(nDotV) + occlusion, std::exp2(-16.0f * alpha - 1.0f)) - 1.0f + occlusion);
    }

    void testCone() {
      // Reference values: roughness, n.v, then the estimate at AO 0.5, 0.7, 0.85 and 0.95.
      const float table[][6] = {
        { 0.5f, 0.90f, 0.80f, 0.93f, 1.00f, 1.00f },
        { 0.5f, 0.40f, 0.20f, 0.40f, 0.60f, 0.79f },
        { 0.5f, 0.15f, 0.04f, 0.20f, 0.42f, 0.67f },
        { 0.7f, 0.90f, 0.52f, 0.76f, 0.92f, 0.98f },
        { 0.7f, 0.40f, 0.31f, 0.49f, 0.66f, 0.82f },
        { 0.7f, 0.15f, 0.19f, 0.37f, 0.56f, 0.75f },
        { 0.9f, 0.40f, 0.36f, 0.52f, 0.67f, 0.83f },
        { 0.9f, 0.15f, 0.30f, 0.46f, 0.62f, 0.79f },
      };
      const float aos[4] = { 0.5f, 0.7f, 0.85f, 0.95f };
      for (const auto& row : table) {
        for (int i = 0; i < 4; ++i) {
          require(std::abs(cone(aos[i], row[0], row[1]) - row[2 + i]) <= 0.02f, "Cone must match the reference table.");
        }
      }
      for (int r = 0; r <= 10; ++r) {
        const float roughness = 0.1f * float(r);
        for (int v = 0; v <= 20; ++v) {
          const float nDotV = 0.05f * float(v);
          require(cone(1.0f, roughness, nDotV) == 1.0f, "AO 1 must leave the reflection unchanged.");
          float previous = 0.0f;
          for (int a = 0; a <= 100; ++a) {
            const float value = cone(0.01f * float(a), roughness, nDotV);
            require(!std::isnan(value) && value >= 0.0f && value <= 1.0f, "Cone must stay in [0, 1].");
            require(value >= previous - 1e-6f, "Cone must not decrease as AO grows.");
            previous = value;
          }
        }
      }
      // The point of the estimator: grazing views are occluded more than head-on views.
      require(cone(0.7f, 0.7f, 0.15f) < cone(0.7f, 0.7f, 0.9f) - 0.3f, "Cone must single out grazing angles.");
    }

    void testLagarde() {
      // On rough surfaces it returns about the AO value at every angle (specular_occlusion.py, part 2).
      for (float nDotV : { 0.9f, 0.4f, 0.15f }) {
        require(std::abs(lagarde(0.5f, 0.7f, nDotV) - 0.5f) <= 0.02f, "Lagarde on a rough surface is about the AO.");
      }
      require(lagarde(1.0f, 0.5f, 0.4f) == 1.0f, "Lagarde at AO 1 must be 1.");
    }

    // The call site in opaque_surface_material_interaction.slangh passes
    // nDotV = dot(shadingNormal, minimalRayInteraction.viewDirection). viewDirection is -ray.direction (see
    // minimal_ray_interaction.slangh), so it already points from the surface to the viewer: no extra minus. A
    // reversed sign gives n.v <= 0, which saturates to 0, and every view was occluded as if grazing.
    float callSiteNDotV(const float normal[3], const float rayDirection[3]) {
      const float viewDirection[3] = { -rayDirection[0], -rayDirection[1], -rayDirection[2] };
      return normal[0] * viewDirection[0] + normal[1] * viewDirection[1] + normal[2] * viewDirection[2];
    }

    void testCallSiteSign() {
      const float up[3] = { 0.0f, 0.0f, 1.0f };
      const float lookingDown[3] = { 0.0f, 0.0f, -1.0f };
      const float grazing[3] = { 0.0f, 0.988f, -0.1564f };  // 9 degrees above the ground
      const float headOnNDotV = callSiteNDotV(up, lookingDown);
      const float grazingNDotV = callSiteNDotV(up, grazing);
      require(headOnNDotV > 0.99f, "Looking straight down at the ground must give n.v of about 1.");
      require(grazingNDotV > 0.1f && grazingNDotV < 0.2f, "A view 9 degrees above the ground must give n.v of about 0.16.");
      require(cone(0.6f, 0.7f, headOnNDotV) > cone(0.6f, 0.7f, grazingNDotV) + 0.2f,
              "Looking down must be occluded less than a grazing view.");
    }

    void testArgs() {
      static_assert(sizeof(OpaqueMaterialArgs) % 16 == 0, "The opaque material arguments stay 16-byte aligned.");
      const OpaqueMaterialArgs defaults;
      require(defaults.specularOcclusionMode == 0, "Specular occlusion must be off by default in the shader arguments.");
      OpaqueMaterialArgs filled;
      OpaqueMaterialOptions::fillShaderParams(filled);
      require(filled.specularOcclusionMode == 0, "The option must default off.");
      require(filled.grazingFollowsBaseReflectivity == 0, "Specular occlusion off must not force the grazing rule.");
      static_assert(SPECULAR_OCCLUSION_ESTIMATOR_CONE == 1 && SPECULAR_OCCLUSION_ESTIMATOR_LAGARDE == 2,
                    "shaderMode() maps the estimator option 0 and 1 to these.");
      // The toggle decides what the extension entry carries, so retained API instances must be rebuilt on a change.
      require((SpecularOcclusionOptions::enableObject().getFlags()
               & static_cast<uint32_t>(RtxOptionFlags::InvalidatesDrawcallTranslation)) != 0,
              "rtx.specularOcclusion.enable must invalidate drawcall translation.");
    }
  }
}

int main() {
  try {
    // The tests read the options at their code defaults, without config files.
    dxvk::RtxOptionImpl::setInitialized(true);

    dxvk::testCone();
    dxvk::testLagarde();
    dxvk::testCallSiteSign();
    dxvk::testArgs();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
