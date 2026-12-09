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

// The software opacity micromap gating rules (rtx_software_omm.h): when software micromaps replace hardware ones,
// and which shader flags each combination of options produces.

#include <cstdio>
#include <initializer_list>

#include "../../../src/dxvk/rtx_render/rtx_software_omm.h"

using namespace dxvk;

namespace {
  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  SoftOmmSettings makeSettings(bool extensionSupported, int mode, bool autoEnable) {
    SoftOmmSettings s;
    s.opacityMicromapEnabled = true;
    s.extensionSupported = extensionSupported;
    s.mode = mode;
    s.autoEnable = autoEnable;
    return s;
  }

  // The defaults never turn software micromaps on, with or without the extension.
  void testDefaultsOff() {
    for (const bool ext : { false, true }) {
      const SoftOmmSettings s = makeSettings(ext, 0, false);
      check(!softOmmActive(s), "defaults: not active");
      check(!softOmmAutoApplies(s), "defaults: auto does not apply");
      check(softOmmFlags(s) == 0u, "defaults: no flags");
    }
  }

  // The mode table: 1 acts only without the extension, 2 always, and nothing acts with micromaps disabled.
  void testModes() {
    check(!softOmmActive(makeSettings(true, 1, false)), "mode 1 with the extension: off");
    check(softOmmActive(makeSettings(false, 1, false)), "mode 1 without the extension: on");
    check(softOmmActive(makeSettings(true, 2, false)), "mode 2 with the extension: on");
    check(softOmmActive(makeSettings(false, 2, false)), "mode 2 without the extension: on");

    for (int mode = 0; mode <= 2; ++mode) {
      for (const bool autoEnable : { false, true }) {
        SoftOmmSettings s = makeSettings(false, mode, autoEnable);
        s.opacityMicromapEnabled = false;
        s.visibility = true;
        s.resolveSkip = true;
        s.counters = true;
        check(!softOmmActive(s), "micromaps disabled: never active");
        check(softOmmFlags(s) == 0u, "micromaps disabled: no flags");
      }
    }
  }

  // softwareOmmAuto does nothing where the extension exists, in any mode, and adds no consumer to mode 2 there.
  void testAutoInertWithExtension() {
    for (int mode = 0; mode <= 2; ++mode) {
      const SoftOmmSettings s = makeSettings(true, mode, true);
      check(!softOmmAutoApplies(s), "auto with the extension: does not apply");
      check(softOmmActive(s) == (mode == 2), "auto with the extension: activity follows the mode only");
      check(softOmmFlags(s) == 0u, "auto with the extension: no consumer flags");
    }
  }

  // Without the extension, softwareOmmAuto turns on the store and exactly the visibility and G-buffer skip consumers.
  void testAutoWithoutExtension() {
    for (int mode = 0; mode <= 2; ++mode) {
      const SoftOmmSettings s = makeSettings(false, mode, true);
      check(softOmmAutoApplies(s), "auto without the extension: applies");
      check(softOmmActive(s), "auto without the extension: active");
      check(softOmmFlags(s) == (SOFT_OMM_FLAG_VISIBILITY | SOFT_OMM_FLAG_RESOLVE_SKIP),
            "auto without the extension: visibility and G-buffer skip only");
    }
  }

  // The manual consumers keep working on top of auto, and the indirect skip still needs a G-buffer skip.
  void testManualConsumers() {
    SoftOmmSettings s = makeSettings(true, 2, false);
    s.resolveSkipIndirect = true;
    check(softOmmFlags(s) == 0u, "indirect skip alone: no flags");

    s.resolveSkip = true;
    check(softOmmFlags(s) == (SOFT_OMM_FLAG_RESOLVE_SKIP | SOFT_OMM_FLAG_RESOLVE_SKIP_INDIRECT), "skip + indirect");

    SoftOmmSettings a = makeSettings(false, 0, true);
    a.resolveSkipIndirect = true;
    check((softOmmFlags(a) & SOFT_OMM_FLAG_RESOLVE_SKIP_INDIRECT) != 0u, "auto skip enables the indirect option");

    SoftOmmSettings c = makeSettings(true, 2, false);
    c.counters = true;
    check(softOmmFlags(c) == SOFT_OMM_FLAG_COUNTERS, "counters alone");
  }

  // The traversal mask maps bits 1 / 2 / 4 to the three pass flags and drops higher bits.
  void testTraversalMask() {
    SoftOmmSettings s = makeSettings(true, 2, false);
    s.traversal = 1u;
    check(softOmmFlags(s) == SOFT_OMM_FLAG_TRAVERSAL_GBUFFER, "traversal bit 1");
    s.traversal = 2u;
    check(softOmmFlags(s) == SOFT_OMM_FLAG_TRAVERSAL_SHARC_UPDATE, "traversal bit 2");
    s.traversal = 4u;
    check(softOmmFlags(s) == SOFT_OMM_FLAG_TRAVERSAL_INDIRECT, "traversal bit 4");
    s.traversal = 0xFFu;
    check(softOmmFlags(s) == SOFT_OMM_FLAG_TRAVERSAL_MASK, "traversal high bits dropped");

    SoftOmmSettings inactive = makeSettings(true, 1, false);
    inactive.traversal = 7u;
    check(softOmmFlags(inactive) == 0u, "traversal without an active store: no flags");
  }

  // The flag bits must stay distinct, since the shaders test them one by one.
  void testFlagLayout() {
    const uint32_t bits[] = { SOFT_OMM_FLAG_VISIBILITY, SOFT_OMM_FLAG_COUNTERS, SOFT_OMM_FLAG_RESOLVE_SKIP,
                              SOFT_OMM_FLAG_RESOLVE_SKIP_INDIRECT, SOFT_OMM_FLAG_TRAVERSAL_GBUFFER,
                              SOFT_OMM_FLAG_TRAVERSAL_SHARC_UPDATE, SOFT_OMM_FLAG_TRAVERSAL_INDIRECT };
    uint32_t seen = 0u;
    for (const uint32_t bit : bits) {
      check((bit & (bit - 1u)) == 0u, "flag is a single bit");
      check((seen & bit) == 0u, "flag bits are distinct");
      seen |= bit;
    }
    check((1u << SOFT_OMM_FLAG_TRAVERSAL_SHIFT) == SOFT_OMM_FLAG_TRAVERSAL_GBUFFER, "traversal shift matches bit 1");
  }
}

int main() {
  testDefaultsOff();
  testModes();
  testAutoInertWithExtension();
  testAutoWithoutExtension();
  testManualConsumers();
  testTraversalMask();
  testFlagLayout();

  if (g_failures != 0) {
    std::printf("%d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("test_software_omm: all passed\n");
  return 0;
}
