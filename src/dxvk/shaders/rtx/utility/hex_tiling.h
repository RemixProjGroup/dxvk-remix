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

// The maths of rtx.hexTiling (documentation/HexTiling.md), shared by the shaders and the unit test.
//
// The texture plane is covered by a grid of equilateral triangles whose corners are the centres of hexagonal cells.
// Every cell shows the texture from its own random place (and, optionally, turned by its own random angle). A point is
// covered by the three cells at the corners of its triangle, with weights that are 1 at a cell's own centre and 0 on
// the opposite side, so a cell fades out before it stops covering the point. Either all three cells are read and mixed
// by weight, or one is read, picked at random with its weight as the probability. Both have the same average.
// The grid follows [Heitz and Neyret 2018, "High-Performance By-Example Noise using a Histogram-Preserving Blending Operator"].

#include "rtx/utility/shader_types.h"

#ifdef __cplusplus
#include <cmath>
#define HEX_TILING_INLINE inline
#define HEX_TILING_FLOOR std::floor
#define HEX_TILING_POW std::pow
#define HEX_TILING_EXP std::exp
#define HEX_TILING_COS std::cos
#define HEX_TILING_SIN std::sin
#else
#define HEX_TILING_INLINE
#define HEX_TILING_FLOOR floor
#define HEX_TILING_POW pow
#define HEX_TILING_EXP exp
#define HEX_TILING_COS cos
#define HEX_TILING_SIN sin
#endif

// The layout of OpaqueMaterialArgs::hexTilingSettings.
#define HEX_TILING_SETTINGS_SHARPNESS_MASK 0xFFFFu
#define HEX_TILING_SETTINGS_SHARPNESS_SCALE 256.0f
#define HEX_TILING_SETTINGS_ROTATION (1u << 16)
#define HEX_TILING_SETTINGS_BLEND_PRIMARY (1u << 17)
#define HEX_TILING_SETTINGS_HEIGHT_SHIFT 24
#define HEX_TILING_SETTINGS_HEIGHT_SCALE 4.0f

#define HEX_TILING_SQRT3_OVER_2 0.8660254037844386f

// A cell of the grid, by its integer coordinates along the grid's two axes: (1, 0) and (1/2, sqrt(3)/2).
struct HexTilingCell
{
  int x;
  int y;
};

// The triangle of the grid that holds a point: its lower left cell, which half of the parallelogram it is and the
// weights of its three corner cells (hexTilingCorner), which sum to 1.
struct HexTilingGrid
{
  HexTilingCell base;
  bool isUpper;
  float weights[3];
};

// How a cell shows the texture: turned by an angle around the cell's centre, then moved by an offset.
struct HexTilingTransform
{
  vec2 offset;
  float cosine;
  float sine;
};

// Finds the triangle of the grid at uv. cellsPerUnit is the number of cells per unit of uv, and sharpness the exponent
// that narrows the zone where cells mix (1 mixes over the whole cell).
HEX_TILING_INLINE HexTilingGrid hexTilingCreateGrid(vec2 uv, float cellsPerUnit, float sharpness)
{
  const float gridY = uv.y * cellsPerUnit / HEX_TILING_SQRT3_OVER_2;
  const float gridX = uv.x * cellsPerUnit - 0.5f * gridY;
  const float baseX = HEX_TILING_FLOOR(gridX);
  const float baseY = HEX_TILING_FLOOR(gridY);
  const float fractionX = gridX - baseX;
  const float fractionY = gridY - baseY;

  HexTilingGrid grid;
  grid.base.x = int(baseX);
  grid.base.y = int(baseY);
  grid.isUpper = fractionX + fractionY >= 1.0f;

  // The barycentric coordinates in the triangle. The largest is at least 1/3.
  const float weight0 = grid.isUpper ? fractionX + fractionY - 1.0f : 1.0f - fractionX - fractionY;
  const float weight1 = grid.isUpper ? 1.0f - fractionY : fractionX;
  const float weight2 = grid.isUpper ? 1.0f - fractionX : fractionY;
  const float largest01 = weight0 > weight1 ? weight0 : weight1;
  const float largest = largest01 > weight2 ? largest01 : weight2;

  // Dividing by the largest first keeps high exponents away from underflow.
  const float sharpened0 = HEX_TILING_POW(weight0 / largest, sharpness);
  const float sharpened1 = HEX_TILING_POW(weight1 / largest, sharpness);
  const float sharpened2 = HEX_TILING_POW(weight2 / largest, sharpness);
  const float scale = 1.0f / (sharpened0 + sharpened1 + sharpened2);
  grid.weights[0] = sharpened0 * scale;
  grid.weights[1] = sharpened1 * scale;
  grid.weights[2] = sharpened2 * scale;

  return grid;
}

// The cell at one of the three corners of the grid's triangle.
HEX_TILING_INLINE HexTilingCell hexTilingCorner(HexTilingGrid grid, uint corner)
{
  HexTilingCell cell;
  cell.x = grid.base.x + (corner == 1u || (corner == 0u && grid.isUpper) ? 1 : 0);
  cell.y = grid.base.y + (corner == 2u || (corner == 0u && grid.isUpper) ? 1 : 0);
  return cell;
}

// Lets the cell whose surface is higher at the point win, so a stone at a border is shown whole or not at all instead of
// half see-through. heights are the cells' height map values, 0 to 1, and influence how strongly they count (0 to 64, 0
// changes nothing). The factors stay above 0 and a weight of 0 stays 0, so cells still fade out before they stop
// covering the point.
HEX_TILING_INLINE HexTilingGrid hexTilingApplyHeights(HexTilingGrid grid, vec3 heights, float influence)
{
  const float highest01 = heights.x > heights.y ? heights.x : heights.y;
  const float highest = highest01 > heights.z ? highest01 : heights.z;

  HexTilingGrid result = grid;
  result.weights[0] = grid.weights[0] * HEX_TILING_EXP(influence * (heights.x - highest));
  result.weights[1] = grid.weights[1] * HEX_TILING_EXP(influence * (heights.y - highest));
  result.weights[2] = grid.weights[2] * HEX_TILING_EXP(influence * (heights.z - highest));
  const float scale = 1.0f / (result.weights[0] + result.weights[1] + result.weights[2]);
  result.weights[0] *= scale;
  result.weights[1] *= scale;
  result.weights[2] *= scale;

  return result;
}

// Picks a corner with its weight as the probability. random is in [0, 1).
HEX_TILING_INLINE uint hexTilingPickCorner(HexTilingGrid grid, float random)
{
  return random < grid.weights[0] ? 0u : (random < grid.weights[0] + grid.weights[1] ? 1u : 2u);
}

// The vector from one cell's centre to another's, in uv. It is exact for neighbours at any distance from the origin.
HEX_TILING_INLINE vec2 hexTilingCellDistance(HexTilingCell from, HexTilingCell to, float cellsPerUnit)
{
  const float x = float(to.x - from.x);
  const float y = float(to.y - from.y);
  return vec2((x + 0.5f * y) / cellsPerUnit, y * HEX_TILING_SQRT3_OVER_2 / cellsPerUnit);
}

HEX_TILING_INLINE vec2 hexTilingCellCentre(HexTilingCell cell, float cellsPerUnit)
{
  HexTilingCell origin;
  origin.x = 0;
  origin.y = 0;
  return hexTilingCellDistance(origin, cell, cellsPerUnit);
}

// A 32-bit mixing hash (two multiply-xorshift rounds, constants from Chris Wellons' hash-prospector, public domain).
HEX_TILING_INLINE uint hexTilingHash(uint value)
{
  value ^= value >> 16;
  value *= 0x21f0aaadu;
  value ^= value >> 15;
  value *= 0x735a2d97u;
  value ^= value >> 15;
  return value;
}

// Combines a hash with one more value. The first argument is a hash, not a raw value, which would give patterns. The added constant gives 0 a hash of its own.
HEX_TILING_INLINE uint hexTilingHashCombine(uint hash, uint value)
{
  return hexTilingHash(hash ^ (value + 0x9e3779b9u));
}

// A uniform number in [0, 1) from a hash.
HEX_TILING_INLINE float hexTilingHashToFloat(uint hash)
{
  return float(hash >> 8) * (1.0f / 16777216.0f);
}

// The random transform of a cell. It depends only on the cell, so every triangle around the cell shows the same image.
HEX_TILING_INLINE HexTilingTransform hexTilingCellTransform(HexTilingCell cell, bool rotate)
{
  const uint hash = hexTilingHashCombine(hexTilingHashCombine(0u, uint(cell.x)), uint(cell.y));

  HexTilingTransform transform;
  transform.offset = vec2(float(hash & 0xFFFFu) / 65536.0f, float(hash >> 16) / 65536.0f);
  transform.cosine = 1.0f;
  transform.sine = 0.0f;

  if (rotate)
  {
    const float angle = hexTilingHashToFloat(hexTilingHash(hash)) * 6.2831853f;
    transform.cosine = HEX_TILING_COS(angle);
    transform.sine = HEX_TILING_SIN(angle);
  }

  return transform;
}

// The transform that turns by a's angle after undoing b's. Its offset is 0.
HEX_TILING_INLINE HexTilingTransform hexTilingRelativeRotation(HexTilingTransform a, HexTilingTransform b)
{
  HexTilingTransform relative;
  relative.offset = vec2(0.0f, 0.0f);
  relative.cosine = a.cosine * b.cosine + a.sine * b.sine;
  relative.sine = a.sine * b.cosine - a.cosine * b.sine;
  return relative;
}

// Turns a uv vector (a distance or a gradient) into the turned texture.
HEX_TILING_INLINE vec2 hexTilingRotate(HexTilingTransform transform, vec2 direction)
{
  return vec2(transform.cosine * direction.x - transform.sine * direction.y,
              transform.sine * direction.x + transform.cosine * direction.y);
}

// Turns a tangent-space vector read from the turned texture back to the unturned one.
HEX_TILING_INLINE vec2 hexTilingRotateBack(HexTilingTransform transform, vec2 direction)
{
  return vec2(transform.cosine * direction.x + transform.sine * direction.y,
              transform.cosine * direction.y - transform.sine * direction.x);
}

// The coordinates a cell reads the texture at for a point. They stay near 0 however far the point is from the origin.
HEX_TILING_INLINE vec2 hexTilingTextureCoordinates(
  HexTilingCell cell, HexTilingTransform transform, vec2 uv, float cellsPerUnit)
{
  return hexTilingRotate(transform, uv - hexTilingCellCentre(cell, cellsPerUnit)) + transform.offset;
}
