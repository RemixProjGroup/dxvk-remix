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

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "rtx_ray_view_data.h"

// The boxes of the ray tracing scene and how many of them lie on the way of the camera's rays.
// Needs no graphics device (documentation/PerformanceTools.md, "Boxes on the way of a ray").

namespace dxvk {

  enum class RayBoxBounds : uint8_t {
    Exact = 0,
    Approximate, // Skinned and changing meshes have the box of the vertices they were sent with. A merged tree can also hold
                 // meshes of unknown bounds.
    Unknown      // The game or the plugin sent no box. min and max are the position of the mesh.
  };

  // The box of one tree in the scene, or of one mesh inside a merged tree. A placement of a repeated tree has its own box.
  struct RaySceneBox {
    float min[3] = {};
    float max[3] = {};
    RayTreeKind kind = RayTreeKind::Merged;
    RayBoxBounds bounds = RayBoxBounds::Unknown;
    bool isEffect = false; // smoke, sparks and other surfaces without a fixed order, which have trees of their own
    uint32_t tree = 0;     // the number of the tree or placement, which a merged tree shares with its meshes
    uint32_t meshes = 0;
    uint64_t triangles = 0;
    uint64_t hash = 0;     // of the mesh, or of all meshes in a merged tree in any order
  };

  // The boxes of a frame.
  struct RaySceneBoxes {
    std::vector<RaySceneBox> trees;
    std::vector<RaySceneBox> mergedMeshes; // the meshes inside the merged trees
  };

  struct RaySceneCamera {
    float position[3] = {};
    // Unit vectors.
    float forward[3] = {};
    float right[3] = {};
    float up[3] = {};
    // The tangents of half the horizontal and vertical field of view.
    float tanHalfWidth = 1.0f;
    float tanHalfHeight = 1.0f;
  };

  // The boxes that a grid of camera rays passes through. A ray counts every box in its direction, also behind the first
  // wall, because the boxes do not say where a ray ends.
  struct RaySceneOverlap {
    static constexpr uint32_t kColumns = 64;
    static constexpr uint32_t kRows = 36;
    static constexpr uint32_t kRays = kColumns * kRows;
    // The kinds of tree, and the effects after them.
    static constexpr size_t kGroups = size_t(RayTreeKind::Count) + 1;

    uint32_t boxes = 0;         // without those of unknown bounds
    uint32_t unknownBoxes = 0;
    uint32_t boxesInGroup[kGroups] = {};
    uint32_t aroundCamera = 0; // the boxes that the camera is inside of, which every ray has to enter
    float average = 0.0f;
    float averageInGroup[kGroups] = {};
    uint32_t nearlyAll = 0;    // 95 % of the rays pass through at most this many boxes
    uint32_t most = 0;
    std::vector<uint32_t> boxesOfRay; // row by row from the top left
  };

  inline size_t groupOfBox(const RaySceneBox& box) {
    return box.isEffect ? size_t(RayTreeKind::Count) : size_t(box.kind);
  }

  // Returns whether a ray that starts at origin passes through the box. inverseDirection is 1 over the direction.
  inline bool rayPassesBox(const float (&origin)[3], const float (&inverseDirection)[3], const RaySceneBox& box) {
    float enter = 0.0f;
    float leave = FLT_MAX;
    for (int axis = 0; axis < 3; ++axis) {
      const float a = (box.min[axis] - origin[axis]) * inverseDirection[axis];
      const float b = (box.max[axis] - origin[axis]) * inverseDirection[axis];
      enter = std::max(enter, std::min(a, b));
      leave = std::min(leave, std::max(a, b));
    }
    return enter <= leave;
  }

  inline RaySceneOverlap countBoxesOnRays(const std::vector<RaySceneBox>& boxes, const RaySceneCamera& camera) {
    constexpr uint32_t kColumns = RaySceneOverlap::kColumns;
    constexpr uint32_t kRows = RaySceneOverlap::kRows;
    RaySceneOverlap overlap;
    overlap.boxesOfRay.assign(RaySceneOverlap::kRays, 0);

    struct InverseDirection {
      float value[3];
    };
    std::vector<InverseDirection> rays(RaySceneOverlap::kRays);
    for (uint32_t row = 0; row < kRows; ++row) {
      for (uint32_t column = 0; column < kColumns; ++column) {
        const float x = ((float(column) + 0.5f) / float(kColumns) * 2.0f - 1.0f) * camera.tanHalfWidth;
        const float y = (1.0f - (float(row) + 0.5f) / float(kRows) * 2.0f) * camera.tanHalfHeight;
        for (int axis = 0; axis < 3; ++axis) {
          const float direction = camera.forward[axis] + camera.right[axis] * x + camera.up[axis] * y;
          // A ray that does not move on an axis moves very slowly instead, which gives the same answer.
          rays[row * kColumns + column].value[axis] = 1.0f / (std::abs(direction) > 1e-20f ? direction : 1e-20f);
        }
      }
    }

    uint64_t passes[RaySceneOverlap::kGroups] = {};
    for (const RaySceneBox& box : boxes) {
      if (box.bounds == RayBoxBounds::Unknown) {
        overlap.unknownBoxes += 1;
        continue;
      }
      const size_t group = groupOfBox(box);
      overlap.boxes += 1;
      overlap.boxesInGroup[group] += 1;

      bool inside = true;
      for (int axis = 0; axis < 3; ++axis) {
        inside = inside && camera.position[axis] >= box.min[axis] && camera.position[axis] <= box.max[axis];
      }
      overlap.aroundCamera += inside ? 1 : 0;

      // The corners limit the rays that can hit the box, unless some are behind the camera.
      float left = FLT_MAX, right = -FLT_MAX, bottom = FLT_MAX, top = -FLT_MAX, nearest = FLT_MAX, farthest = -FLT_MAX;
      for (int corner = 0; corner < 8; ++corner) {
        float depth = 0.0f, x = 0.0f, y = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
          const float offset = ((corner >> axis) & 1 ? box.max[axis] : box.min[axis]) - camera.position[axis];
          depth += offset * camera.forward[axis];
          x += offset * camera.right[axis];
          y += offset * camera.up[axis];
        }
        nearest = std::min(nearest, depth);
        farthest = std::max(farthest, depth);
        if (depth > 0.0f) {
          left = std::min(left, x / depth);
          right = std::max(right, x / depth);
          bottom = std::min(bottom, y / depth);
          top = std::max(top, y / depth);
        }
      }
      if (farthest <= 0.0f) {
        continue;
      }
      uint32_t firstColumn = 0, lastColumn = kColumns - 1, firstRow = 0, lastRow = kRows - 1;
      // A corner close to the camera plane projects too far out to limit anything reliably.
      if (nearest > farthest * 1e-4f) {
        // One cell of margin absorbs the rounding.
        const auto cell = [](float position, uint32_t cells) {
          return int64_t(std::clamp(std::floor(position * float(cells)), -2.0f, float(cells) + 1.0f));
        };
        const int64_t columnA = cell((left / camera.tanHalfWidth + 1.0f) * 0.5f, kColumns) - 1;
        const int64_t columnB = cell((right / camera.tanHalfWidth + 1.0f) * 0.5f, kColumns) + 1;
        const int64_t rowA = cell((1.0f - top / camera.tanHalfHeight) * 0.5f, kRows) - 1;
        const int64_t rowB = cell((1.0f - bottom / camera.tanHalfHeight) * 0.5f, kRows) + 1;
        if (columnB < 0 || rowB < 0 || columnA >= int64_t(kColumns) || rowA >= int64_t(kRows)) {
          continue;
        }
        firstColumn = uint32_t(std::max<int64_t>(columnA, 0));
        lastColumn = uint32_t(std::min<int64_t>(columnB, kColumns - 1));
        firstRow = uint32_t(std::max<int64_t>(rowA, 0));
        lastRow = uint32_t(std::min<int64_t>(rowB, kRows - 1));
      }
      for (uint32_t row = firstRow; row <= lastRow; ++row) {
        for (uint32_t column = firstColumn; column <= lastColumn; ++column) {
          const uint32_t ray = row * kColumns + column;
          if (rayPassesBox(camera.position, rays[ray].value, box)) {
            overlap.boxesOfRay[ray] += 1;
            passes[group] += 1;
          }
        }
      }
    }

    for (size_t group = 0; group < RaySceneOverlap::kGroups; ++group) {
      overlap.averageInGroup[group] = float(double(passes[group]) / double(RaySceneOverlap::kRays));
      overlap.average += overlap.averageInGroup[group];
    }
    std::vector<uint32_t> sorted = overlap.boxesOfRay;
    std::sort(sorted.begin(), sorted.end());
    overlap.nearlyAll = sorted[(sorted.size() * 95) / 100];
    overlap.most = sorted.back();
    return overlap;
  }

  // Returns the boxes as CSV text: a comment line with the camera, the column names, a line for every tree or placement,
  // and a line for every mesh inside a merged tree. So another grouping of the same meshes can be tried without the game.
  inline std::string raySceneBoxesToCsv(const RaySceneBoxes& boxes, const RaySceneCamera& camera) {
    char line[512];
    std::snprintf(line, sizeof(line), "# camera position %.9g %.9g %.9g forward %.9g %.9g %.9g right %.9g %.9g %.9g up %.9g %.9g %.9g "
                  "tangents of half the width and height %.9g %.9g\n",
                  camera.position[0], camera.position[1], camera.position[2], camera.forward[0], camera.forward[1], camera.forward[2],
                  camera.right[0], camera.right[1], camera.right[2], camera.up[0], camera.up[1], camera.up[2],
                  camera.tanHalfWidth, camera.tanHalfHeight);
    std::string csv = line;
    csv += "level,tree,kind,scene,min_x,min_y,min_z,max_x,max_y,max_z,bounds,meshes,triangles,hash\n";
    // About the length of a line.
    csv.reserve(csv.size() + (boxes.trees.size() + boxes.mergedMeshes.size()) * 160);

    const auto append = [&csv, &line](const char* level, const RaySceneBox& box) {
      static constexpr const char* kKinds[size_t(RayTreeKind::Count)] = { "merged", "own", "repeated", "moving" };
      static constexpr const char* kBounds[] = { "exact", "approximate", "unknown" };
      std::snprintf(line, sizeof(line), "%s,%u,%s,%s,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%s,%u,%llu,0x%016llX\n",
                    level, box.tree, kKinds[size_t(box.kind)], box.isEffect ? "effects" : "main",
                    box.min[0], box.min[1], box.min[2], box.max[0], box.max[1], box.max[2], kBounds[size_t(box.bounds)],
                    box.meshes, static_cast<unsigned long long>(box.triangles), static_cast<unsigned long long>(box.hash));
      csv += line;
    };
    for (const RaySceneBox& box : boxes.trees) {
      append("tree", box);
    }
    for (const RaySceneBox& box : boxes.mergedMeshes) {
      append("mesh in tree", box);
    }
    return csv;
  }

}
