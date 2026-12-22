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

#include <array>
#include <cmath>
#include <cstddef>
#include <exception>
#include <iostream>
#include <limits>

#include "../../test_utils.h"
#include "rtx_render/rtx_lights.h"
#include "rtx_render/rtx_option_layer.h"
#include "rtx_render/rtx_option_manager.h"
#include "rtx_render/rtx_remix_api_light.h"

// Tests the bounce light factor of API lights (remixapi_LightInfoIndirectEXT): reading the struct, storing it on the
// light and packing it into the flag word that the shaders decode.

namespace dxvk {
  Logger Logger::s_instance("test_light_indirect_scale.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    remixapi_LightInfoIndirectEXT makeIndirect(float scale) {
      remixapi_LightInfoIndirectEXT ext = {};
      ext.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT;
      ext.bodySize = 16;
      ext.revision = 1;
      ext.indirectRadianceScale = scale;
      return ext;
    }

    RtLight makeSphereLight() {
      const RtLightShaping shaping(true, Vector3(0.0f, 0.0f, -1.0f), std::cos(0.5f), 0.0f, 0.0f);
      return RtLight(RtSphereLight(Vector3(1.0f, 2.0f, 3.0f), Vector3(10.0f), 0.5f, shaping));
    }

    // Returns the flag word of the packed light, data3.w.
    uint32_t packFlags(const RtLight& light) {
      std::array<uint32_t, kLightGPUSize / sizeof(uint32_t)> data = {};
      size_t offset = 0;
      light.writeGPUData(reinterpret_cast<unsigned char*>(data.data()), offset, false);
      require(offset == kLightGPUSize, "A packed light must be exactly kLightGPUSize bytes");
      return data[15];
    }

    // Decodes the factor like memoryPolymorphicLightGetIndirectRadianceScale in polymorphic_light.slangh.
    float decodeScale(uint32_t flags) {
      return glm::unpackHalf1x16(static_cast<uint16_t>((flags >> lightIndirectRadianceScaleShift) & lightIndirectRadianceScaleMask));
    }

    void testStructLayout() {
      require(sizeof(remixapi_LightInfoIndirectEXT) - offsetof(remixapi_LightInfoIndirectEXT, bodySize) == 16,
              "The body must be 16 bytes on every architecture");
      std::cout << "Struct layout: PASSED" << std::endl;
    }

    void testFindInChain() {
      remixapi_LightInfoIndirectEXT indirect = makeIndirect(0.25f);
      remixapi_LightInfoSphereEXT sphere = {};
      sphere.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT;
      sphere.pNext = &indirect;

      require(remix_light::findIndirect(&sphere) == &indirect, "The struct must be found behind another extension");
      require(remix_light::findIndirect(nullptr) == nullptr, "An empty chain must have no struct");

      sphere.pNext = nullptr;
      require(remix_light::findIndirect(&sphere) == nullptr, "A chain without the struct must have none");

      remixapi_LightInfoIndirectEXT tooSmall = makeIndirect(0.25f);
      tooSmall.bodySize = 8;
      require(remix_light::findIndirect(&tooSmall) == nullptr, "A body too small for revision 1 must be ignored");

      remixapi_LightInfoIndirectEXT noRevision = makeIndirect(0.25f);
      noRevision.revision = 0;
      require(remix_light::findIndirect(&noRevision) == nullptr, "Revision 0 must be ignored");

      remixapi_LightInfoIndirectEXT larger = makeIndirect(0.25f);
      larger.bodySize = 32;
      larger.revision = 2;
      require(remix_light::findIndirect(&larger) == &larger, "A later revision must be read as revision 1");

      std::cout << "Chain lookup: PASSED" << std::endl;
    }

    void testApply() {
      RtLight light = makeSphereLight();
      require(light.indirectRadianceScale == 1.0f, "A light must default to its full bounce light");

      require(remix_light::applyIndirect(light, makeIndirect(0.25f)) && light.indirectRadianceScale == 0.25f,
              "The factor must be stored on the light");
      require(remix_light::applyIndirect(light, makeIndirect(0.0f)) && light.indirectRadianceScale == 0.0f,
              "A factor of 0 must be stored");
      require(remix_light::applyIndirect(light, makeIndirect(1.0e9f)) && light.indirectRadianceScale == RtLight::kMaxIndirectRadianceScale,
              "A large factor must be clamped to the half float range");

      light.indirectRadianceScale = 0.5f;
      require(!remix_light::applyIndirect(light, makeIndirect(-1.0f)), "A negative factor must be rejected");
      require(!remix_light::applyIndirect(light, makeIndirect(std::numeric_limits<float>::quiet_NaN())), "NaN must be rejected");
      require(!remix_light::applyIndirect(light, makeIndirect(std::numeric_limits<float>::infinity())), "Infinity must be rejected");
      require(light.indirectRadianceScale == 0.5f, "A rejected struct must leave the light unchanged");

      std::cout << "Apply: PASSED" << std::endl;
    }

    void testGpuPacking() {
      const RtLightShaping shaping(true, Vector3(0.0f, 0.0f, 1.0f), std::cos(0.5f), 0.0f, 0.0f);
      RtLight lights[] = {
        makeSphereLight(),
        RtLight(RtRectLight(Vector3(0.0f), Vector2(1.0f, 1.0f), Vector3(1.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 0.0f, 1.0f), Vector3(1.0f), shaping)),
        RtLight(RtCylinderLight(Vector3(0.0f), 0.1f, Vector3(1.0f, 0.0f, 0.0f), 2.0f, Vector3(1.0f))),
        RtLight(RtDistantLight(Vector3(0.0f, -1.0f, 0.0f), 0.01f, Vector3(1.0f))),
      };

      for (RtLight& light : lights) {
        const uint32_t defaultFlags = packFlags(light);
        require(decodeScale(defaultFlags) == 1.0f, "A light without the struct must pack a factor of 1");
        require((defaultFlags >> 29) == static_cast<uint32_t>(light.getType()), "The light type must stay in bits 29 to 31");

        light.ignoreViewModel = true;
        for (const float scale : { 0.0f, 0.125f, 0.3f, 2.5f, RtLight::kMaxIndirectRadianceScale }) {
          light.indirectRadianceScale = scale;
          const uint32_t flags = packFlags(light);
          require(std::abs(decodeScale(flags) - scale) <= scale * 1.0e-3f, "The packed factor must decode to the stored one");
          require((flags >> 29) == static_cast<uint32_t>(light.getType()), "The factor must not reach the light type");
          require((flags & (1u << 1)) != 0, "The factor must keep the view model flag");
          require((flags & 0x3FFu) == ((defaultFlags & 0x3FFu) | (1u << 1)), "The factor must leave bits 0 to 9 alone");
        }
      }

      std::cout << "GPU packing: PASSED" << std::endl;
    }

    void testCopyAndChange() {
      RtLight light = makeSphereLight();
      light.indirectRadianceScale = 0.2f;

      const RtLight copy = light;
      require(copy.indirectRadianceScale == 0.2f, "A copy must keep the factor");
      require(light.isUnchangedBy(copy), "A copy must be unchanged");

      RtLight changed = light;
      changed.indirectRadianceScale = 0.3f;
      require(!light.isUnchangedBy(changed), "A change of the factor alone must count as a change");

      std::cout << "Copy and change: PASSED" << std::endl;
    }
  }
}

int main() {
  try {
    dxvk::RtxOptionLayer::initializeSystemLayers();
    dxvk::RtxOptionImpl::setInitialized(true);
    dxvk::RtxOptionManager::markOptionsWithCallbacksDirty();
    dxvk::RtxOptionManager::applyPendingValues(nullptr, true);

    dxvk::testStructLayout();
    dxvk::testFindInChain();
    dxvk::testApply();
    dxvk::testGpuPacking();
    dxvk::testCopyAndChange();
  } catch (const dxvk::DxvkError& error) {
    std::cerr << "TEST FAILED: " << error.message() << std::endl;
    return -1;
  } catch (const std::exception& error) {
    std::cerr << "TEST FAILED: " << error.what() << std::endl;
    return -1;
  }
  return 0;
}
