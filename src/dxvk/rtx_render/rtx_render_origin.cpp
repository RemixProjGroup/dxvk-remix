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
#include "rtx_render_origin.h"

#include <algorithm>
#include <cmath>

namespace dxvk {

  namespace {

    // A host may tell the same origin as a float in one place and as a decimal number in another.
    bool isSameOrigin(const Vector3d& a, const Vector3d& b) {
      return Vector3 { a } == Vector3 { b };
    }

  } // namespace

  RenderOrigin::Result RenderOrigin::declare(const Vector3d& origin, Source source, uint32_t frame,
                                             bool mainCameraUpdated) {
    if (source == Source::GameValue && mainCameraUpdated) {
      return Result::None;
    }
    if (!m_known) {
      adopt(origin);
      m_declaredFrame = frame;
      return Result::None;
    }
    if (isSameOrigin(origin, m_origin)) {
      return Result::None;
    }
    if (m_declaredFrame != frame) {
      return apply(origin, frame);
    }
    if (render_origin::isSameWithinRounding(origin, m_origin, m_previousOrigin)) {
      // The exact origin replaces the one computed from the frame's shift event, so the next frame finds no difference.
      m_origin = origin;
      return Result::None;
    }
    return Result::Conflict;
  }

  RenderOrigin::Result RenderOrigin::declareShift(const Vector3d& renderDelta, uint32_t frame) {
    if (renderDelta == Vector3d(0.0)) {
      return Result::None;
    }
    if (m_declaredFrame != frame) {
      return apply(m_origin - renderDelta, frame);
    }
    if (m_previousOrigin == m_origin) {
      // The host told its first origin in this frame, which is the one after this move.
      m_previousOrigin = m_origin + renderDelta;
      m_cacheAnchor += renderDelta;
      m_lastShiftDelta = renderDelta;
      return Result::Shift;
    }
    // The host sends the move as a float, so it may differ from the difference of two origins by its rounding.
    const bool isSame = render_origin::isSameWithinRounding(m_previousOrigin - renderDelta, m_origin, m_previousOrigin);
    return isSame ? Result::None : Result::Conflict;
  }

  void RenderOrigin::adopt(const Vector3d& origin) {
    if (m_known) {
      return;
    }
    // Everything the class keeps moves along, so cache space stays where it is.
    const Vector3d correction = origin - m_origin;
    m_origin = origin;
    m_cacheAnchor += correction;
    m_previousOrigin += correction;
    m_known = true;
  }

  RenderOrigin::Result RenderOrigin::apply(const Vector3d& origin, uint32_t frame) {
    m_declaredFrame = frame;
    m_previousOrigin = m_origin;
    m_lastShiftDelta = m_origin - origin;
    m_origin = origin;
    return Result::Shift;
  }

  namespace render_origin {

    bool isSameWithinRounding(const Vector3d& a, const Vector3d& b, const Vector3d& reference) {
      constexpr float kFloatSteps = 2.f;
      for (uint32_t axis = 0; axis < 3; ++axis) {
        const float magnitude = float(std::max({ std::abs(a[axis]), std::abs(b[axis]), std::abs(reference[axis]) }));
        const float step = std::nextafter(magnitude, INFINITY) - magnitude;
        if (!(std::abs(a[axis] - b[axis]) <= double(step * kFloatSteps))) {
          return false;
        }
      }
      return true;
    }

    Matrix4 rebase(const Matrix4& transform, const Vector3d& base, const Vector3d& origin) {
      return shift(transform, base - origin);
    }

    Vector3 shift(const Vector3& position, const Vector3d& delta) {
      return Vector3 { Vector3d { position } + delta };
    }

    Matrix4 shift(const Matrix4& transform, const Vector3d& delta) {
      Matrix4 result = transform;
      result[3].xyz() = shift(transform[3].xyz(), delta);
      return result;
    }

  } // namespace render_origin
} // namespace dxvk
