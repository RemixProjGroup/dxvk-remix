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

// The min/max opacity chain of a texture (rtx.opacityMicromap.building.minMaxBake), shared by C++ and shaders.
//
// Level 0 holds the lowest and highest opacity of every cell of 4x4 texels. Every further level merges 2x2 cells, up to
// a level of one cell. All levels lie one after the other in a buffer of 16-bit cells, row by row, with the lowest
// opacity in the low byte and the highest one in the high byte.
//
// The bake reads a few cells instead of every texel of a footprint. The cells cover the footprint and possibly texels
// around it, so a known answer from the cells is the answer the texels give, and "mixed" means that the texels decide.
//
// Only types both languages have are used, and no Vulkan, so the unit test runs the code the shaders run.

#define OPACITY_CHAIN_CELL_SHIFT           2u    // log2 of the texels along an edge of a level 0 cell
#define OPACITY_CHAIN_MAX_LEVELS           13u   // levels of a texture of 16384 texels, the largest the bake takes
#define OPACITY_CHAIN_MAX_CELLS_COARSE     9u    // cells of the first test of a footprint
#define OPACITY_CHAIN_MAX_CELLS_FINE       64u   // cells of the second test, for footprints over the texel tap limit
#define OPACITY_CHAIN_MAX_TEXEL_INDEX      1048576.0f // beyond this a float texcoord no longer names a texel exactly

#define OPACITY_CHAIN_BINDING_TEXTURE_INPUT 0
#define OPACITY_CHAIN_BINDING_CHAIN         1
#define OPACITY_CHAIN_THREADS_PER_EDGE      8

// Counters of rtx.opacityMicromap.building.minMaxBake.check, in micro-triangles.
#define OPACITY_CHAIN_CHECK_COMPARED        0 // baked both ways
#define OPACITY_CHAIN_CHECK_WITHOUT_TEXELS  1 // the first test of the cells gave the state
#define OPACITY_CHAIN_CHECK_SAME            2 // both ways gave the same state
#define OPACITY_CHAIN_CHECK_DIFFERENT       3 // the texels were within the tap limit and gave another state: an error
#define OPACITY_CHAIN_CHECK_CONFIRMED       4 // over the tap limit, known from the cells, and all texels agree
#define OPACITY_CHAIN_CHECK_CONTRADICTED    5 // over the tap limit, known from the cells, and the texels do not agree: an error
#define OPACITY_CHAIN_CHECK_TOO_LARGE       6 // over the tap limit, known from the cells, and too many texels to verify
#define OPACITY_CHAIN_CHECK_UNKNOWN_SPLIT   7 // unknown both ways, but on the other side of half coverage
#define OPACITY_CHAIN_CHECK_COUNTERS        8

#ifdef __cplusplus
#include <cstdint>
#define OPACITY_CHAIN_FUNCTION inline
namespace dxvk {
#else
#define OPACITY_CHAIN_FUNCTION
#endif

struct OpacityChainBuildArgs {
  uint32_t textureWidth;
  uint32_t textureHeight;
  uint32_t level;      // the level to write
  uint32_t pad0;
};

// Push constants of the bake with a chain.
struct OpacityChainBakeArgs {
  uint32_t repeatU;    // the texture repeats along u, otherwise it is clamped to its edge
  uint32_t repeatV;
  uint32_t pad0;
  uint32_t pad1;
};

// The number of cells along an axis of a level.
OPACITY_CHAIN_FUNCTION uint32_t opacityChainCells(uint32_t texels, uint32_t level) {
  return ((texels - 1u) >> (level + OPACITY_CHAIN_CELL_SHIFT)) + 1u;
}

OPACITY_CHAIN_FUNCTION uint32_t opacityChainLevelCount(uint32_t width, uint32_t height) {
  uint32_t level = 0;
  while (level + 1u < OPACITY_CHAIN_MAX_LEVELS && (opacityChainCells(width, level) > 1u || opacityChainCells(height, level) > 1u)) {
    level++;
  }
  return level + 1u;
}

// The index of a level's first cell. With the level count it is the number of cells in the chain.
OPACITY_CHAIN_FUNCTION uint32_t opacityChainLevelOffset(uint32_t width, uint32_t height, uint32_t level) {
  uint32_t offset = 0;
  for (uint32_t i = 0; i < level && i < OPACITY_CHAIN_MAX_LEVELS; i++) {
    offset += opacityChainCells(width, i) * opacityChainCells(height, i);
  }
  return offset;
}

// Cells next to each other along one axis. The first one can lie outside the texture when the texture repeats.
struct OpacityChainSpan {
  int32_t first;
  uint32_t count;
};

// The cells that cover the texels first to last. A repeating texture needs a power of two of texels along the axis, so
// that its cells repeat with it.
OPACITY_CHAIN_FUNCTION OpacityChainSpan opacityChainSpan(int32_t first, int32_t last, uint32_t texels, uint32_t level, bool repeats) {
  if (!repeats) {
    const int32_t end = int32_t(texels) - 1;
    first = first < 0 ? 0 : (first > end ? end : first);
    last = last < 0 ? 0 : (last > end ? end : last);
  }
  const int32_t shift = int32_t(level + OPACITY_CHAIN_CELL_SHIFT);
  const uint32_t cells = opacityChainCells(texels, level);
  OpacityChainSpan span;
  span.first = first >> shift;
  span.count = uint32_t((last >> shift) - span.first) + 1u;
  // A footprint wider than the texture reads every cell once.
  if (span.count > cells) {
    span.count = cells;
  }
  return span;
}

// The position along the axis of the i-th cell of a span.
OPACITY_CHAIN_FUNCTION uint32_t opacityChainCell(OpacityChainSpan span, uint32_t i, uint32_t cells, bool repeats) {
  const uint32_t cell = uint32_t(span.first) + i;
  return repeats ? (cell & (cells - 1u)) : cell;
}

// The cells to read for a footprint.
struct OpacityChainFootprint {
  OpacityChainSpan u;
  OpacityChainSpan v;
  uint32_t cellsU;     // cells of the level along each axis
  uint32_t cellsV;
  uint32_t offset;     // the level's first cell
};

// Picks the finest level on which at most maxCells cells cover the texels. The last level has one cell, so there always is one.
OPACITY_CHAIN_FUNCTION OpacityChainFootprint opacityChainFootprint(
  int32_t firstU, int32_t firstV, int32_t lastU, int32_t lastV,
  uint32_t width, uint32_t height, bool repeatU, bool repeatV, uint32_t maxCells) {
  OpacityChainFootprint footprint;
  uint32_t offset = 0;
  for (uint32_t level = 0; level < OPACITY_CHAIN_MAX_LEVELS; level++) {
    footprint.u = opacityChainSpan(firstU, lastU, width, level, repeatU);
    footprint.v = opacityChainSpan(firstV, lastV, height, level, repeatV);
    footprint.cellsU = opacityChainCells(width, level);
    footprint.cellsV = opacityChainCells(height, level);
    footprint.offset = offset;
    if (footprint.u.count * footprint.v.count <= maxCells) {
      break;
    }
    offset += footprint.cellsU * footprint.cellsV;
  }
  return footprint;
}

// A cell stores its opacities in steps of 1/255, the lowest one rounded down and the highest one rounded up, so its
// range holds every texel. The tolerance keeps an 8-bit opacity on its own step. The larger tolerance of the decode
// covers it and the float errors of both.
OPACITY_CHAIN_FUNCTION uint32_t opacityChainEncodeLowest(float opacity) {
  return uint32_t(opacity * 255.0f + 5.0e-5f);
}

OPACITY_CHAIN_FUNCTION uint32_t opacityChainEncodeHighest(float opacity) {
  return 255u - uint32_t((1.0f - opacity) * 255.0f + 5.0e-5f);
}

OPACITY_CHAIN_FUNCTION uint32_t opacityChainPack(uint32_t lowest, uint32_t highest) {
  return lowest | (highest << 8);
}

OPACITY_CHAIN_FUNCTION uint32_t opacityChainLowest(uint32_t cell) {
  return cell & 0xffu;
}

OPACITY_CHAIN_FUNCTION uint32_t opacityChainHighest(uint32_t cell) {
  return (cell >> 8) & 0xffu;
}

OPACITY_CHAIN_FUNCTION uint32_t opacityChainMerge(uint32_t a, uint32_t b) {
  const uint32_t lowest = opacityChainLowest(a) < opacityChainLowest(b) ? opacityChainLowest(a) : opacityChainLowest(b);
  const uint32_t highest = opacityChainHighest(a) > opacityChainHighest(b) ? opacityChainHighest(a) : opacityChainHighest(b);
  return opacityChainPack(lowest, highest);
}

// 0 and 255 are exact, because no opacity of a format with up to 16 bits lies closer to them.
OPACITY_CHAIN_FUNCTION float opacityChainDecodeLowest(uint32_t lowest) {
  return lowest == 0u ? 0.0f : (lowest == 255u ? 1.0f : (float(lowest) - 1.0e-4f) / 255.0f);
}

OPACITY_CHAIN_FUNCTION float opacityChainDecodeHighest(uint32_t highest) {
  return highest == 0u ? 0.0f : (highest == 255u ? 1.0f : (float(highest) + 1.0e-4f) / 255.0f);
}

// The reads the bake budget charges a micro-triangle for, from the texels of its footprint. This is an average: a
// footprint across an opacity edge takes more and one inside an even area fewer.
OPACITY_CHAIN_FUNCTION float opacityChainExpectedReads(float texels) {
  if (texels <= float(OPACITY_CHAIN_MAX_CELLS_FINE)) {
    return 2.0f + texels / 5.0f;
  }
  const float reads = 8.0f + texels / 20.0f;
  return reads < 26.0f ? reads : 26.0f;
}

#ifdef __cplusplus
}
#endif
