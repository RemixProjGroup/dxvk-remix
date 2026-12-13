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

#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>

#include "../../test_utils.h"
#include "../../../src/dxvk/shaders/rtx/utility/hex_tiling.h"

// The maths of rtx.hexTiling (documentation/HexTiling.md).
namespace dxvk {
  Logger Logger::s_instance("test_hex_tiling.log");

  namespace {
    constexpr float kCellsPerUnit = 2.f;
    constexpr float kSharpness = 16.f;
    constexpr float kHeightInfluence = 32.f;

    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    float length(const vec2& v) {
      return std::sqrt(v.x * v.x + v.y * v.y);
    }

    vec2 cellCoordinates(const HexTilingGrid& grid, uint corner, const vec2& uv, bool rotate) {
      const HexTilingCell cell = hexTilingCorner(grid, corner);
      return hexTilingTextureCoordinates(cell, hexTilingCellTransform(cell, rotate), uv, kCellsPerUnit);
    }

    // A smooth texture that repeats once per uv unit.
    float texture(const vec2& uv) {
      constexpr float kTwoPi = 6.2831853f;
      return 0.5f + 0.25f * std::sin(kTwoPi * uv.x) + 0.25f * std::cos(kTwoPi * (2.f * uv.y + uv.x));
    }

    float blendedTexture(const vec2& uv, bool rotate) {
      const HexTilingGrid grid = hexTilingCreateGrid(uv, kCellsPerUnit, kSharpness);
      float sum = 0.f;
      for (uint corner = 0; corner < 3; ++corner) {
        sum += grid.weights[corner] * texture(cellCoordinates(grid, corner, uv, rotate));
      }
      return sum;
    }

    void testWeights() {
      std::mt19937 generator(1);
      std::uniform_real_distribution<float> coordinate(-4096.f, 4096.f);
      std::uniform_real_distribution<float> sharpness(1.f, 64.f);
      for (int i = 0; i < 100000; ++i) {
        const vec2 uv(coordinate(generator), coordinate(generator));
        const HexTilingGrid grid = hexTilingCreateGrid(uv, kCellsPerUnit, sharpness(generator));
        require(std::abs(grid.weights[0] + grid.weights[1] + grid.weights[2] - 1.f) < 1e-5f, "The weights sum to 1.");
        for (uint corner = 0; corner < 3; ++corner) {
          require(grid.weights[corner] >= 0.f, "No weight is negative.");
          require(length(uv - hexTilingCellCentre(hexTilingCorner(grid, corner), kCellsPerUnit)) < 0.505f,
                  "Every cell found covers the point, at negative and at large coordinates too.");
        }
      }
    }

    void testPickMatchesBlend() {
      constexpr int kPickCount = 200000;
      std::mt19937 generator(2);
      std::uniform_real_distribution<float> coordinate(-20.f, 20.f);
      for (int i = 0; i < 10; ++i) {
        const bool rotate = (i & 1) != 0;
        const vec2 uv(coordinate(generator), coordinate(generator));
        const HexTilingGrid grid = hexTilingCreateGrid(uv, kCellsPerUnit, kSharpness);
        double sum = 0.;
        for (int pick = 0; pick < kPickCount; ++pick) {
          const uint hash = hexTilingHashCombine(hexTilingHash(uint(pick)), uint(generator()));
          sum += texture(cellCoordinates(grid, hexTilingPickCorner(grid, hexTilingHashToFloat(hash)), uv, rotate));
        }
        require(std::abs(sum / kPickCount - blendedTexture(uv, rotate)) < 0.005, "The random pick averages to the mix of all cells.");
      }
    }

    void testContinuity() {
      constexpr float kStep = 1e-4f;
      for (const bool rotate : { false, true }) {
        float previous = blendedTexture(vec2(-1.3f, -0.7f), rotate);
        for (int i = 1; i < 50000; ++i) {
          const float value = blendedTexture(vec2(-1.3f + 0.6f * kStep * float(i), -0.7f + 0.8f * kStep * float(i)), rotate);
          require(std::abs(value - previous) < 5e-3f, "The mix does not jump at the borders of triangles and cells.");
          previous = value;
        }
      }
    }

    HexTilingGrid heightGrid(const vec2& uv, float influence) {
      const HexTilingGrid grid = hexTilingCreateGrid(uv, kCellsPerUnit, kSharpness);
      return hexTilingApplyHeights(grid, vec3(texture(cellCoordinates(grid, 0, uv, false)), texture(cellCoordinates(grid, 1, uv, false)),
                                              texture(cellCoordinates(grid, 2, uv, false))), influence);
    }

    // The height map moves weight to the higher cell and leaves no jump at the borders of triangles and cells.
    void testHeights() {
      const HexTilingGrid plain = hexTilingCreateGrid(vec2(0.31f, 0.17f), kCellsPerUnit, 1.f);
      const HexTilingGrid same = hexTilingApplyHeights(plain, vec3(0.4f, 0.4f, 0.4f), kHeightInfluence);
      const HexTilingGrid raised = hexTilingApplyHeights(plain, vec3(0.4f, 0.6f, 0.4f), kHeightInfluence);
      for (uint corner = 0; corner < 3; ++corner) {
        require(std::abs(same.weights[corner] - plain.weights[corner]) < 1e-6f, "Equal heights change nothing.");
      }
      require(raised.weights[1] > 0.9f && plain.weights[1] < 0.9f, "The higher cell wins.");

      std::mt19937 generator(4);
      std::uniform_real_distribution<float> coordinate(-64.f, 64.f);
      std::uniform_real_distribution<float> height(0.f, 1.f);
      for (int i = 0; i < 100000; ++i) {
        const HexTilingGrid grid = hexTilingApplyHeights(
          hexTilingCreateGrid(vec2(coordinate(generator), coordinate(generator)), kCellsPerUnit, 64.f),
          vec3(height(generator), height(generator), height(generator)), 63.f);
        require(std::abs(grid.weights[0] + grid.weights[1] + grid.weights[2] - 1.f) < 1e-5f,
                "The weights sum to 1 at the highest sharpness and influence.");
      }

      constexpr float kStep = 1e-5f;
      float previous = 0.f;
      for (int i = 0; i < 400000; ++i) {
        const vec2 uv(-1.3f + 0.6f * kStep * float(i), -0.7f + 0.8f * kStep * float(i));
        const HexTilingGrid grid = heightGrid(uv, kHeightInfluence);
        float value = 0.f;
        for (uint corner = 0; corner < 3; ++corner) {
          value += grid.weights[corner] * texture(cellCoordinates(grid, corner, uv, false));
        }
        require(i == 0 || std::abs(value - previous) < 5e-3f, "The mix does not jump where the height map decides.");
        previous = value;
      }
    }

    void testLargeCoordinates() {
      constexpr float kTexel = 1.f / 1024.f;
      for (int i = 0; i < 10000; ++i) {
        const vec2 uv(4096.f + float(i % 97) * 0.125f, -4096.f + float(i % 89) * 0.125f);
        const HexTilingGrid grid = hexTilingCreateGrid(uv, kCellsPerUnit, kSharpness);
        const HexTilingCell cell = hexTilingCorner(grid, uint(i % 3));
        const HexTilingTransform transform = hexTilingCellTransform(cell, (i & 1) != 0);
        const vec2 here = hexTilingTextureCoordinates(cell, transform, uv, kCellsPerUnit);
        const vec2 next = hexTilingTextureCoordinates(cell, transform, vec2(uv.x + kTexel, uv.y), kCellsPerUnit);
        require(std::abs(length(next - here) - kTexel) < 0.01f * kTexel, "A cell keeps the texture's scale far from the origin.");
      }
    }

    // Reading another cell from the picked cell's coordinates and frame, as the mix of all cells does, matches reading
    // it directly, for the coordinates and for a normal.
    void testRelativeRotation() {
      std::mt19937 generator(3);
      std::uniform_real_distribution<float> coordinate(-3.f, 3.f);
      for (int i = 0; i < 10000; ++i) {
        const vec2 uv(coordinate(generator), coordinate(generator));
        const HexTilingGrid grid = hexTilingCreateGrid(uv, kCellsPerUnit, kSharpness);
        const HexTilingCell picked = hexTilingCorner(grid, uint(i % 3));
        const HexTilingCell other = hexTilingCorner(grid, uint((i + 1) % 3));
        const HexTilingTransform pickedTransform = hexTilingCellTransform(picked, true);
        const HexTilingTransform otherTransform = hexTilingCellTransform(other, true);
        const HexTilingTransform relative = hexTilingRelativeRotation(otherTransform, pickedTransform);

        const vec2 pickedCoordinates = hexTilingTextureCoordinates(picked, pickedTransform, uv, kCellsPerUnit);
        const vec2 expected = hexTilingTextureCoordinates(other, otherTransform, uv, kCellsPerUnit);
        const vec2 actual = hexTilingRotate(relative, pickedCoordinates - pickedTransform.offset) +
          hexTilingRotate(otherTransform, hexTilingCellDistance(other, picked, kCellsPerUnit)) + otherTransform.offset;
        require(length(actual - expected) < 1e-5f, "The other cell's coordinates follow from the picked cell's.");

        const vec2 normal(0.3f, -0.2f);
        const vec2 viaPicked = hexTilingRotateBack(pickedTransform, hexTilingRotateBack(relative, normal));
        require(length(viaPicked - hexTilingRotateBack(otherTransform, normal)) < 1e-5f,
                "A normal of the other cell keeps its direction through the picked cell's frame.");
      }
    }
  }
}

int main() {
  try {
    dxvk::testWeights();
    dxvk::testPickMatchesBlend();
    dxvk::testContinuity();
    dxvk::testHeights();
    dxvk::testLargeCoordinates();
    dxvk::testRelativeRotation();
    std::cout << "All hex tiling tests passed." << std::endl;
  } catch (const dxvk::DxvkError& error) {
    std::cerr << error.message() << std::endl;
    return 1;
  }
  return 0;
}
