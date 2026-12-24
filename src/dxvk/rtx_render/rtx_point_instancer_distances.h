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

namespace dxvk {
  // The distances a USD PointInstancer sets for its own copies, in world units.
  // A negative value stands for the rtx.pointInstancer option of the same name.
  // See documentation/PointInstancers.md.
  struct PointInstancerDistances {
    float cullingRadius = -1.f;    // remix:cullingRadius. 0: the copies are never culled.
    float fadeStartRadius = -1.f;  // remix:fadeStartRadius. 0: the copies do not thin out.

    bool operator==(const PointInstancerDistances& other) const {
      return cullingRadius == other.cullingRadius && fadeStartRadius == other.fadeStartRadius;
    }
    bool operator!=(const PointInstancerDistances& other) const { return !(*this == other); }
  };

  // The rtx.pointInstancer options that decide the culling.
  struct PointInstancerCullingOptions {
    bool enable = true;
    bool cullHostInstancers = false;
    float cullingRadius = 0.f;
    float fadeStartRadius = 0.f;
  };

  // The culling of one instancer.
  struct PointInstancerCulling {
    bool isCullable = false;
    float cullingRadius = 0.f;
    float fadeStartRadius = 0.f;
  };

  // fromHost: the copies come from the host's own instancing (Remix API).
  inline PointInstancerCulling calcPointInstancerCulling(
      const PointInstancerDistances& own, bool fromHost, const PointInstancerCullingOptions& options) {
    const bool hasOwnRadius = own.cullingRadius >= 0.f;
    PointInstancerCulling culling;
    culling.isCullable = options.enable &&
      (hasOwnRadius ? own.cullingRadius > 0.f : !fromHost || options.cullHostInstancers);
    culling.cullingRadius = hasOwnRadius ? own.cullingRadius : options.cullingRadius;
    culling.fadeStartRadius = own.fadeStartRadius >= 0.f ? own.fadeStartRadius : options.fadeStartRadius;
    return culling;
  }
}
