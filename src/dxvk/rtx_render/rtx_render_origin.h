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

#include "../util/util_matrix.h"
#include "../util/util_vector.h"

namespace dxvk {

  // The render origin of a host, in render units: render position + origin = absolute position.
  // The host contract is described in docs/LargeWorldPrecision.md.
  // This class only keeps the state. SceneManager::applyRenderOriginShift moves what the runtime keeps.
  class RenderOrigin {
  public:
    // How the host told the origin.
    enum class Source : uint8_t {
      // The __mcrtx.world_origin.* game values, read at SetupCamera.
      GameValue,
      // The scene origin passed to DrawRetainedInstances.
      RetainedDraw,
      // The ORIGIN_SHIFT frame event, which tells a move instead of an origin.
      ShiftEvent,
    };

    enum class Result : uint8_t {
      // The origin stays.
      None,
      // The origin moved. Everything kept from before moves by lastShiftDelta().
      Shift,
      // The frame already has another origin, so this one is ignored.
      Conflict,
    };

    // Tells the origin of a frame. The first origin moves nothing, because the host's positions were relative to it
    // before the runtime knew it. An origin that stays does not hold back a move told later in the frame.
    // mainCameraUpdated is true when the frame's Main camera is already set. Game values belong to the next SetupCamera
    // then, which reads them again.
    Result declare(const Vector3d& origin, Source source, uint32_t frame, bool mainCameraUpdated);
    // Tells that every render position moved in this frame: new position = old position + renderDelta.
    Result declareShift(const Vector3d& renderDelta, uint32_t frame);
    // Names the origin that the host's positions are relative to now, without a move. Only the first call has an effect.
    void adopt(const Vector3d& origin);
    // For a host whose origin was not followed for a while. The next one it tells is adopted, because what it sent
    // meanwhile is relative to that one.
    void forget() { m_known = false; }

    const Vector3d& origin() const { return m_origin; }
    // True once the host told an origin. After shift events alone, origin() is only relative to the first frame.
    bool known() const { return m_known; }
    // Cache space is render position + this offset. It never moves, so world-space caches keep their cells in it.
    // Zero until the origin moves for the first time.
    Vector3d renderToCacheOffset() const { return m_origin - m_cacheAnchor; }
    // The previous origin minus the current one. Adding it to an old render position gives the new one.
    const Vector3d& lastShiftDelta() const { return m_lastShiftDelta; }

  private:
    Result apply(const Vector3d& origin, uint32_t frame);

    Vector3d m_origin { 0.0, 0.0, 0.0 };
    Vector3d m_cacheAnchor { 0.0, 0.0, 0.0 };
    // The origin before the last move, so a move and an origin told in one frame can be compared.
    Vector3d m_previousOrigin { 0.0, 0.0, 0.0 };
    Vector3d m_lastShiftDelta { 0.0, 0.0, 0.0 };
    // The frame of the last move, or of the first origin.
    uint32_t m_declaredFrame = ~0u;
    bool m_known = false;
  };

  namespace render_origin {

    // The render origin that a kept transform is relative to, and the frame the host sent it in.
    struct Base {
      Vector3d origin { 0.0, 0.0, 0.0 };
      uint32_t frame = ~0u;

      // Everything sent in a frame is relative to that frame's origin, also what came ahead of the shift.
      void onShift(const Vector3d& shiftedOrigin, uint32_t shiftFrame) {
        if (frame == shiftFrame) {
          origin = shiftedOrigin;
        }
      }
    };

    // Returns true when a and b differ by no more than the rounding of floats of their size or the size of reference.
    bool isSameWithinRounding(const Vector3d& a, const Vector3d& b, const Vector3d& reference);
    // Returns a transform that was sent relative to the origin base, relative to the current origin.
    Matrix4 rebase(const Matrix4& transform, const Vector3d& base, const Vector3d& origin);
    // Returns the render position moved by delta, rounded once.
    Vector3 shift(const Vector3& position, const Vector3d& delta);
    // Returns a matrix whose translation moved by delta, rounded once.
    Matrix4 shift(const Matrix4& transform, const Vector3d& delta);

  } // namespace render_origin
} // namespace dxvk
