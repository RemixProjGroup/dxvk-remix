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

// Translator toolkit: what a draw's place in the world says about the object it draws, for draws whose vertices are
// already in world space. Their world matrix is the identity, so the place comes from the shader's constants. No
// backend or game API types, so it is tested without a device.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "../../util/util_matrix.h"
#include "../../util/util_vector.h"
#include "../../util/xxHash/xxhash.h"

namespace dxvk {
  namespace translator {

    // How far an object that stood still may move in one frame, as a share of its distance from the camera. An object
    // that starts to move stays far below it, also in a slow frame, and another copy of it nearly always stands farther
    // away.
    constexpr float kStartReach = 0.02f;

    inline float startReach(const Vector3& place, const Vector3& eye) {
      return kStartReach * length(place - eye);
    }

    // The position of the camera of a rigid view matrix.
    inline Vector3 viewEye(const Matrix4& worldToView) {
      const Vector3 t = worldToView[3].xyz();
      return Vector3(-dot(worldToView[0].xyz(), t), -dot(worldToView[1].xyz(), t), -dot(worldToView[2].xyz(), t));
    }

    // The world places one draw reads from its constants, such as the trees of a batch: registers with their world
    // values, in register order. Points into the caller's list.
    struct PlaceList {
      const std::pair<uint32_t, Vector4>* pPlaces = nullptr;
      size_t count = 0;
      // The draw's camera.
      Vector3 eye { 0.f, 0.f, 0.f };

      // A key of the registers and their values, 0 for an empty list.
      uint64_t key() const {
        uint64_t seed = 0;
        for (size_t i = 0; i < count; ++i) {
          seed = XXH3_64bits_withSeed(&pPlaces[i].second, sizeof(Vector4), seed ^ pPlaces[i].first);
        }
        return count != 0 ? seed | 1 : 0;
      }
    };

    // Follows the places of one object's draws. A batch is drawn by index, so when a tree leaves the list, the ones after
    // it move up, and the vertices at one index are another tree's than in the last frame.
    class PlaceHistory {
    public:
      // Returns false when a place went farther than its object can have moved, or the list has other registers. The
      // vertices of the last draw then belong to other objects.
      bool follow(const PlaceList& list) {
        bool same = m_places.size() == list.count;
        for (size_t i = 0; same && i < list.count; ++i) {
          same = m_places[i].first == list.pPlaces[i].first;
        }
        if (!same) {
          m_places.assign(list.pPlaces, list.pPlaces + list.count);
          m_steps.assign(list.count, 0.f);
          return false;
        }
        for (size_t i = 0; i < list.count; ++i) {
          const Vector3 now = list.pPlaces[i].second.xyz();
          const float step = length(now - m_places[i].second.xyz());
          // The limit of a moving object follows its last step.
          const bool continues = step <= 2.f * m_steps[i] + startReach(now, list.eye);
          same = same && continues;
          m_steps[i] = continues ? step : 0.f;
          m_places[i].second = list.pPlaces[i].second;
        }
        return same;
      }

      bool empty() const {
        return m_places.empty();
      }

    private:
      std::vector<std::pair<uint32_t, Vector4>> m_places;
      std::vector<float> m_steps;
    };

    // What an object drawn in world space was drawn from and where, for handing its history to the object that replaces
    // it under another key, such as after a change of the vertex shader.
    struct PlacedDraw {
      // The mesh range. 0: the object is not placed by its shader.
      uint64_t mesh = 0;
      // A hash of the places of a batch. 0: the draw has one place.
      uint64_t places = 0;
      Vector3 centre { 0.f, 0.f, 0.f };
      // The size of the object in world units, 0 when it is not known.
      float extent = 0.f;
    };

    // The squared distance over which now can continue last's object, or a negative value when it cannot. look: both
    // draw the same layout, counts and colour texture. A batch has to hold the same places. Any other object may have
    // moved by its own size, so that a copy standing elsewhere does not count.
    inline float continuedDistanceSqr(const PlacedDraw& last, const PlacedDraw& now, bool look) {
      const bool sameMesh = last.mesh != 0 && last.mesh == now.mesh;
      if ((!sameMesh && !look) || last.places != now.places) {
        return -1.f;
      }
      if (last.places != 0) {
        return sameMesh ? 0.f : -1.f;
      }
      const float distance = length(now.centre - last.centre);
      return distance <= (std::max)(last.extent, now.extent) ? distance * distance : -1.f;
    }

  } // namespace translator
} // namespace dxvk
