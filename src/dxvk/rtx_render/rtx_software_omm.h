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

#include <cstdint>

#include "rtx/pass/opacity_micromap/software_omm_shared.h"

namespace dxvk {

  // The rtx.alphaBake.softwareOmm* settings, plus the device's micromap support.
  // RtxOptions::getSoftwareOmmSettings() fills it from the options. The functions below hold the rules so they can be
  // tested without a device.
  struct SoftOmmSettings {
    bool opacityMicromapEnabled = false; // rtx.opacityMicromap.enable
    bool extensionSupported = false;     // VK_EXT_opacity_micromap is usable (false under softwareOmmSimulateNoExtension)
    int mode = 0;                        // rtx.alphaBake.softwareOmm: 0 off, 1 without the extension, 2 always
    bool autoEnable = false;             // rtx.alphaBake.softwareOmmAuto
    bool visibility = false;             // rtx.alphaBake.softwareOmmVisibility
    bool counters = false;               // rtx.alphaBake.softwareOmmCounters
    bool resolveSkip = false;            // rtx.alphaBake.softwareOmmResolveSkip
    bool resolveSkipIndirect = false;    // rtx.alphaBake.softwareOmmResolveSkipIndirect
    uint32_t traversal = 0;              // rtx.alphaBake.softwareOmmTraversal (bits 1 / 2 / 4)
  };

  // Returns whether rtx.alphaBake.softwareOmmAuto acts: it is on, micromaps are enabled and the extension is missing.
  inline bool softOmmAutoApplies(const SoftOmmSettings& s) {
    return s.autoEnable && s.opacityMicromapEnabled && !s.extensionSupported;
  }

  // Returns whether software micromaps replace hardware ones.
  inline bool softOmmActive(const SoftOmmSettings& s) {
    if (!s.opacityMicromapEnabled) {
      return false;
    }
    return s.mode == 2 || (s.mode == 1 && !s.extensionSupported) || softOmmAutoApplies(s);
  }

  // Returns whether visibility rays use the software micromaps.
  inline bool softOmmVisibilityOn(const SoftOmmSettings& s) {
    return softOmmActive(s) && (s.visibility || softOmmAutoApplies(s));
  }

  // Returns whether the primary and PSR resolve loops skip transparent micro-triangles.
  inline bool softOmmResolveSkipOn(const SoftOmmSettings& s) {
    return softOmmActive(s) && (s.resolveSkip || softOmmAutoApplies(s));
  }

  // Returns whether the indirect resolve loops skip too. They need the G-buffer skip as well.
  inline bool softOmmResolveSkipIndirectOn(const SoftOmmSettings& s) {
    return softOmmResolveSkipOn(s) && s.resolveSkipIndirect;
  }

  // Returns the RaytraceArgs::softOmmFlags of a frame.
  // Returns 0 while software micromaps are not in effect.
  // softwareOmmAuto adds only the consumers that are image-exact and cost no measurable time on NVIDIA: the
  // visibility rays and the G-buffer resolve skip. The indirect skip and the traversal stay manual.
  inline uint32_t softOmmFlags(const SoftOmmSettings& s) {
    if (!softOmmActive(s)) {
      return 0u;
    }
    uint32_t flags = 0u;
    if (softOmmVisibilityOn(s)) {
      flags |= SOFT_OMM_FLAG_VISIBILITY;
    }
    if (s.counters) {
      flags |= SOFT_OMM_FLAG_COUNTERS;
    }
    if (softOmmResolveSkipOn(s)) {
      flags |= SOFT_OMM_FLAG_RESOLVE_SKIP;
    }
    if (softOmmResolveSkipIndirectOn(s)) {
      flags |= SOFT_OMM_FLAG_RESOLVE_SKIP_INDIRECT;
    }
    flags |= (s.traversal << SOFT_OMM_FLAG_TRAVERSAL_SHIFT) & SOFT_OMM_FLAG_TRAVERSAL_MASK;
    return flags;
  }

}
