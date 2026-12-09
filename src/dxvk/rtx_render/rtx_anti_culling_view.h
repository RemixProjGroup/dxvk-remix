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

// Which camera anti-culling follows. Anti-culling always judges objects against the game camera, because the game
// culls against it. The free camera only changes what is rendered.
// See docs/anticulling-rewrite.md.

namespace dxvk {
  namespace anti_culling {

    // Returns whether an anti-culling kind (objects or lights) runs this frame.
    // With the free camera on it runs only when enableWithFreeCamera is set.
    constexpr bool active(bool enabled, bool freeCameraOn, bool enableWithFreeCamera) {
      return enabled && (!freeCameraOn || enableWithFreeCamera);
    }

    // Returns whether this frame arms a camera cut that keeps the scene.
    // The camera reports no cuts while the free camera is on, so the game camera's own jump arms the cut then, as long
    // as anti-culling follows the game camera. Portal teleports and cameras that return the next frame never count.
    constexpr bool armKeptCut(bool cameraCutThisFrame, bool freeCameraOn, bool enableWithFreeCamera,
                              bool gameCameraJumped, bool didTeleport, bool cameraReturned) {
      const bool cut = cameraCutThisFrame || (freeCameraOn && enableWithFreeCamera && gameCameraJumped);
      return cut && !didTeleport && !cameraReturned;
    }

  } // namespace anti_culling
} // namespace dxvk
