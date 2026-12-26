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
// The replacement switches (rtx.enableReplacementAssets, Lights, Meshes and Materials): objects the scene keeps between
// frames look their replacements up only when they are built, so a change of a switch has to invalidate the translated
// draw calls. Without that a kept object goes on showing what it was built with.

#include <cstdio>

#include "rtx_render/rtx_option_layer.h"
#include "rtx_render/rtx_option_manager.h"
#include "rtx_render/rtx_options.h"

struct remixapi_Interface;

namespace dxvk {
  Logger Logger::s_instance("", LogLevel::None);

  // MSVC's linker can take an option's inline definition from rtx_remix_api.cpp.obj in libdxvk, which references
  // this function. Its real definition is in the API frontend, which only the d3d9 DLL links, and this test never
  // calls it.
  namespace remix_api {
    void fillDeviceEntries(remixapi_Interface&) { }
  }

  static int g_failures = 0;

  static void check(bool condition, const char* option, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s %s\n", option, what);
      ++g_failures;
    }
  }

  static void checkSwitch(RtxOption<bool>& option, const char* name) {
    check((option.getFlags() & uint32_t(RtxOptionFlags::UserSetting)) != 0, name, "is no longer a player setting");
    // Takes the state from a change before this one.
    RtxOptionManager::applyPendingValues(nullptr, /* forceOnChange */ false);
    RtxOptionManager::clearDrawcallTranslationInvalid();

    for (const bool value : { false, true }) {
      option.setDeferred(value, RtxOptionLayer::getUserLayer());
      RtxOptionManager::applyPendingValues(nullptr, /* forceOnChange */ false);
      check(option.get() == value, name, "did not take the new value");
      check(RtxOptionManager::isDrawcallTranslationInvalid(), name, "changed without rebuilding the kept objects");
      RtxOptionManager::clearDrawcallTranslationInvalid();
    }
  }
}

int main() {
  dxvk::RtxOptionLayer::initializeSystemLayers();
  dxvk::RtxOptionImpl::setInitialized(true);
  dxvk::checkSwitch(dxvk::RtxOptions::enableReplacementAssetsObject(), "rtx.enableReplacementAssets");
  dxvk::checkSwitch(dxvk::RtxOptions::enableReplacementLightsObject(), "rtx.enableReplacementLights");
  dxvk::checkSwitch(dxvk::RtxOptions::enableReplacementMeshesObject(), "rtx.enableReplacementMeshes");
  dxvk::checkSwitch(dxvk::RtxOptions::enableReplacementMaterialsObject(), "rtx.enableReplacementMaterials");
  if (dxvk::g_failures != 0) {
    std::printf("test_replacement_switches: %d FAILED\n", dxvk::g_failures);
    return 1;
  }
  std::printf("test_replacement_switches: PASS\n");
  return 0;
}
