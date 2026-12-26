#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

#include "../util/util_vector.h"

namespace dxvk {

  // The height below which a water mesh is only walls. Games close the edges of distant water with walls that hang from
  // its level surface and never show there. In the path tracer a ray that enters the water beside such a wall leaves it
  // again after a few steps, which draws a bright line across the lake. See documentation/WorldSpaceShaderCapture.md,
  // "Walls below water".
  // `positions` are in the world, `triangles` holds three indices each, and `up` is the vertical axis. Empty unless every
  // triangle is either level at the mesh's top or an upright one that reaches below it, so a waterfall, a slope and the
  // closed body of water in a tank keep all of their triangles.
  inline std::optional<float> waterWallFloor(const std::vector<Vector3>& positions, const std::vector<uint32_t>& triangles, uint32_t up) {
    float top = -std::numeric_limits<float>::infinity(), bottom = std::numeric_limits<float>::infinity();
    for (const uint32_t index : triangles) {
      top = std::max(top, positions[index][up]);
      bottom = std::min(bottom, positions[index][up]);
    }
    constexpr float kLevel = 1e-4f;
    constexpr float kUpright = 1e-2f;
    const float tolerance = std::max(kLevel * (top - bottom), 1e-3f);
    if (!std::isfinite(top) || !std::isfinite(bottom) || top - bottom <= tolerance) {
      return std::nullopt;
    }
    // The walls are left out by their vertices below the surface, so the limit lies between those and the surface.
    float highestBelow = bottom;
    for (size_t i = 0; i + 2 < triangles.size(); i += 3) {
      const Vector3 corners[3] = { positions[triangles[i]], positions[triangles[i + 1]], positions[triangles[i + 2]] };
      bool below = false;
      for (const Vector3& corner : corners) {
        if (corner[up] < top - tolerance) {
          below = true;
          highestBelow = std::max(highestBelow, corner[up]);
        }
      }
      const Vector3 normal = cross(corners[1] - corners[0], corners[2] - corners[0]);
      if (below && !(std::abs(normal[up]) <= kUpright * length(normal))) {
        return std::nullopt;
      }
    }
    return 0.5f * (top + highestBelow);
  }
}
