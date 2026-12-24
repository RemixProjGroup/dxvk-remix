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

#include <functional>
#include <iostream>
#include <string>
#include <utility>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_scene_manager.h"

namespace dxvk {

  Logger Logger::s_instance("test_external_draw_description.log");

  namespace {

    void require(bool condition, const std::string& message) {
      if (!condition) {
        throw DxvkError(message.c_str());
      }
    }

    // A draw whose alpha test, texture factor, instancing list and clip plane are set.
    void describeDraw(ExternalDrawState& state) {
      LegacyMaterialData& material = state.drawCall.modifyMaterialData();
      material.alphaTestEnabled = true;
      material.alphaTestCompareOp = VK_COMPARE_OP_GREATER;
      material.alphaTestReferenceValue = 128;
      material.tFactor = 0xff808080;
      material.isTextureFactorBlend = true;
      state.gpuInstancingTransforms.resize(3);
      DrawCallTransforms& transforms = state.drawCall.modifyTransformData();
      transforms.enableClipPlane = true;
      transforms.clipPlane = Vector4(0.f, 0.f, 1.f, 5.f);
    }

    using Change = std::function<void(ExternalDrawState&)>;

    bool changesDescription(const Change& change) {
      ExternalDrawState before;
      ExternalDrawState after;
      describeDraw(before);
      describeDraw(after);
      require(before.computeDescriptionHash() == after.computeDescriptionHash(),
              "Two equal draws must have the same description.");
      change(after);
      return before.computeDescriptionHash() != after.computeDescriptionHash();
    }

    void testChangesThatNeedAnUpdate() {
      const std::pair<const char*, Change> changes[] = {
        { "texture factor", [](ExternalDrawState& s) { s.drawCall.modifyMaterialData().tFactor = 0x7f808080; } },
        { "texture factor blend", [](ExternalDrawState& s) { s.drawCall.modifyMaterialData().isTextureFactorBlend = false; } },
        { "alpha test", [](ExternalDrawState& s) { s.drawCall.modifyMaterialData().alphaTestEnabled = false; } },
        { "alpha reference", [](ExternalDrawState& s) { s.drawCall.modifyMaterialData().alphaTestReferenceValue = 64; } },
        { "blending", [](ExternalDrawState& s) { s.drawCall.modifyMaterialData().blendMode.enableBlending = true; } },
        { "alpha stage", [](ExternalDrawState& s) { s.drawCall.modifyMaterialData().textureAlphaArg2Source = RtTextureArgSource::TFactor; } },
        { "material hash", [](ExternalDrawState& s) { s.drawCall.modifyMaterialData().setHashOverride(7); } },
        { "double sided", [](ExternalDrawState& s) { s.doubleSided = true; } },
        // 0 is an order of its own, so it must differ from no order.
        { "decal order", [](ExternalDrawState& s) { s.sortOrder = uint8_t(0); } },
        { "ray visibility", [](ExternalDrawState& s) { s.drawCall.secondaryRaysOnly = true; } },
        { "render target texture", [](ExternalDrawState& s) { s.drawCall.isUsingRaytracedRenderTarget = true; } },
        { "instancing list", [](ExternalDrawState& s) { s.gpuInstancingTransforms[2][3].x = 1.f; } },
        { "instance wind", [](ExternalDrawState& s) { s.drawCall.modifyTransformData().instanceWind.emplace(); } },
        { "texture transform", [](ExternalDrawState& s) { s.drawCall.modifyTransformData().textureTransform[3].x = 0.5f; } },
        { "texture coordinate generation", [](ExternalDrawState& s) { s.drawCall.modifyTransformData().texgenMode = TexGenMode::ViewPositions; } },
        { "clip plane", [](ExternalDrawState& s) { s.drawCall.modifyTransformData().clipPlane.w = 6.f; } },
        { "clip plane switch", [](ExternalDrawState& s) { s.drawCall.modifyTransformData().enableClipPlane = false; } },
      };
      for (const auto& [name, change] : changes) {
        require(changesDescription(change), str::format("A changed ", name, " must change the description."));
      }
    }

    void testChangesTheCallersHandle() {
      const std::pair<const char*, Change> changes[] = {
        { "transform", [](ExternalDrawState& s) { s.drawCall.modifyTransformData().objectToWorld[3].x = 2.f; } },
        { "camera", [](ExternalDrawState& s) { s.drawCall.modifyTransformData().worldToView[3].x = 2.f; } },
        { "picking value", [](ExternalDrawState& s) { s.drawCall.drawCallID = 12; } },
      };
      for (const auto& [name, change] : changes) {
        require(!changesDescription(change), str::format("A changed ", name, " must not change the description."));
      }

      // The plane of a disabled clip plane is not read.
      ExternalDrawState first;
      ExternalDrawState second;
      second.drawCall.modifyTransformData().clipPlane = Vector4(1.f, 0.f, 0.f, 3.f);
      require(first.computeDescriptionHash() == second.computeDescriptionHash(),
              "The plane of a disabled clip plane must not change the description.");
    }

  }
}

int main() {
  try {
    dxvk::testChangesThatNeedAnUpdate();
    dxvk::testChangesTheCallersHandle();
  } catch (const dxvk::DxvkError& error) {
    std::cerr << "TEST FAILED: " << error.message() << std::endl;
    return -1;
  }
  std::cout << "All external draw description tests passed." << std::endl;
  return 0;
}
