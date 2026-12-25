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
#include <vector>

#include "../../test_utils.h"
#include "../../../src/dxvk/shaders/rtx/pass/opacity_micromap/opacity_chain_shared.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_opacity_chain.log");
}

namespace {
  using namespace dxvk;

  void check(bool condition, const char* message) {
    if (!condition) {
      throw dxvk::DxvkError(message);
    }
  }

  struct Texture {
    uint32_t width;
    uint32_t height;
    std::vector<float> opacity;

    float at(uint32_t x, uint32_t y) const {
      return opacity[size_t(y) * width + x];
    }
  };

  // Builds the chain the way opacity_chain.comp.slang does.
  std::vector<uint16_t> buildChain(const Texture& texture) {
    const uint32_t levels = opacityChainLevelCount(texture.width, texture.height);
    std::vector<uint16_t> chain(opacityChainLevelOffset(texture.width, texture.height, levels));
    for (uint32_t level = 0; level < levels; level++) {
      const uint32_t cellsU = opacityChainCells(texture.width, level);
      const uint32_t cellsV = opacityChainCells(texture.height, level);
      const uint32_t offset = opacityChainLevelOffset(texture.width, texture.height, level);
      for (uint32_t v = 0; v < cellsV; v++) {
        for (uint32_t u = 0; u < cellsU; u++) {
          uint32_t cell = opacityChainPack(255u, 0u);
          if (level == 0) {
            for (uint32_t y = v * 4; y < std::min(v * 4 + 4, texture.height); y++) {
              for (uint32_t x = u * 4; x < std::min(u * 4 + 4, texture.width); x++) {
                const float opacity = texture.at(x, y);
                cell = opacityChainMerge(cell, opacityChainPack(opacityChainEncodeLowest(opacity), opacityChainEncodeHighest(opacity)));
              }
            }
          } else {
            const uint32_t childrenU = opacityChainCells(texture.width, level - 1);
            const uint32_t childrenV = opacityChainCells(texture.height, level - 1);
            const uint32_t childOffset = opacityChainLevelOffset(texture.width, texture.height, level - 1);
            for (uint32_t i = 0; i < 4; i++) {
              const uint32_t childU = std::min(u * 2 + (i & 1), childrenU - 1);
              const uint32_t childV = std::min(v * 2 + (i >> 1), childrenV - 1);
              cell = opacityChainMerge(cell, chain[childOffset + childV * childrenU + childU]);
            }
          }
          chain[offset + v * cellsU + u] = uint16_t(cell);
        }
      }
    }
    return chain;
  }

  struct Range {
    float lowest = 1.0f;
    float highest = 0.0f;
    uint32_t reads = 0;
  };

  int32_t wrap(int32_t index, uint32_t texels, bool repeats) {
    if (repeats) {
      return ((index % int32_t(texels)) + int32_t(texels)) % int32_t(texels);
    }
    return std::clamp(index, 0, int32_t(texels) - 1);
  }

  Range readTexels(const Texture& texture, const int32_t first[2], const int32_t last[2], const bool repeats[2]) {
    Range range;
    for (int32_t v = first[1]; v <= last[1]; v++) {
      for (int32_t u = first[0]; u <= last[0]; u++) {
        const float opacity = texture.at(uint32_t(wrap(u, texture.width, repeats[0])), uint32_t(wrap(v, texture.height, repeats[1])));
        range.lowest = std::min(range.lowest, opacity);
        range.highest = std::max(range.highest, opacity);
        range.reads++;
      }
    }
    return range;
  }

  Range readCells(const Texture& texture, const std::vector<uint16_t>& chain, const int32_t first[2], const int32_t last[2],
                  const bool repeats[2], uint32_t maxCells) {
    const OpacityChainFootprint footprint = opacityChainFootprint(first[0], first[1], last[0], last[1],
                                                                  texture.width, texture.height, repeats[0], repeats[1], maxCells);
    uint32_t cell = opacityChainPack(255u, 0u);
    Range range;
    for (uint32_t v = 0; v < footprint.v.count; v++) {
      for (uint32_t u = 0; u < footprint.u.count; u++) {
        const uint32_t cellU = opacityChainCell(footprint.u, u, footprint.cellsU, repeats[0]);
        const uint32_t cellV = opacityChainCell(footprint.v, v, footprint.cellsV, repeats[1]);
        check(cellU < footprint.cellsU && cellV < footprint.cellsV, "a cell outside its level");
        cell = opacityChainMerge(cell, chain.at(footprint.offset + cellV * footprint.cellsU + cellU));
        range.reads++;
      }
    }
    range.lowest = opacityChainDecodeLowest(opacityChainLowest(cell));
    range.highest = opacityChainDecodeHighest(opacityChainHighest(cell));
    return range;
  }

  void testLayout() {
    check(opacityChainLevelCount(1, 1) == 1 && opacityChainLevelCount(4, 4) == 1, "one cell needs one level");
    check(opacityChainLevelCount(5, 4) == 2, "two cells need two levels");
    check(opacityChainLevelCount(2048, 2048) == 10 && opacityChainLevelCount(2048, 4) == 10, "the longer edge sets the level count");
    check(opacityChainLevelCount(16384, 16384) == OPACITY_CHAIN_MAX_LEVELS, "the largest texture uses every level");
    check(opacityChainLevelOffset(2048, 2048, 1) == 512 * 512, "level 0 has a cell per 4x4 texels");
    check(opacityChainLevelOffset(2048, 2048, 10) * sizeof(uint16_t) == 699050, "the chain of a 2048 texture has 0.67 MiB");
    for (uint32_t size : { 1u, 3u, 4u, 6u, 17u, 100u, 640u, 1023u, 4096u }) {
      const uint32_t levels = opacityChainLevelCount(size, 9);
      check(opacityChainCells(size, levels - 1) == 1 && opacityChainCells(9, levels - 1) == 1, "the last level has one cell");
    }
  }

  // Every opacity an 8-bit texture can hold must come back as itself for the thresholds and alpha tests the bake
  // compares it with, and in-between values must stay inside the stored range.
  void testRounding() {
    for (uint32_t i = 0; i <= 255; i++) {
      const float opacity = float(i) / 255.0f;
      for (float value : { std::nextafter(opacity, 0.0f), opacity, std::nextafter(opacity, 1.0f) }) {
        if (value != opacity && (i == 0 || i == 255)) {
          continue; // An 8-bit 0 and 1 are exact.
        }
        check(opacityChainEncodeLowest(value) == i && opacityChainEncodeHighest(value) == i, "an 8-bit opacity keeps its step");
      }
      check(opacityChainDecodeLowest(i) <= opacity && opacityChainDecodeHighest(i) >= opacity, "the decoded range holds the opacity");
      check(opacityChainDecodeHighest(i) - opacityChainDecodeLowest(i) < 1.0e-6f, "the decoded range of a step is narrow");
    }
    for (uint32_t i = 0; i <= 65535; i++) {
      const float opacity = float(i) / 65535.0f;
      const uint32_t lowest = opacityChainEncodeLowest(opacity);
      const uint32_t highest = opacityChainEncodeHighest(opacity);
      check(lowest <= 255 && highest <= 255, "a step fits a byte");
      check(opacityChainDecodeLowest(lowest) <= opacity && opacityChainDecodeHighest(highest) >= opacity, "a 16-bit opacity stays inside its step");
      check((lowest == 255) == (i == 65535) && (highest == 0) == (i == 0), "only 0 and 1 use the exact steps");
    }
  }

  void testSpans() {
    // 64 texels are 16 cells of level 0.
    OpacityChainSpan span = opacityChainSpan(-1, 4, 64, 0, true);
    check(span.first == -1 && span.count == 3, "a repeating footprint may start left of the texture");
    check(opacityChainCell(span, 0, 16, true) == 15 && opacityChainCell(span, 1, 16, true) == 0, "it reads the cells of the far edge");
    span = opacityChainSpan(-1, 4, 64, 0, false);
    check(span.first == 0 && span.count == 2, "a clamped footprint reads the edge");
    span = opacityChainSpan(-900, -700, 64, 0, false);
    check(span.first == 0 && span.count == 1, "a clamped footprint outside the texture reads the edge cell");
    span = opacityChainSpan(-900, 900, 64, 2, true);
    check(span.count == 4, "a footprint over several repeats reads every cell once");
    span = opacityChainSpan(-5, 7, 2, 0, true);
    check(span.count == 1 && opacityChainCell(span, 0, 1, true) == 0, "a texture smaller than a cell has one cell");
  }

  // The rules of the bake: opacities up to 1/255 are transparent and from 254/255 on opaque, and an alpha test sets
  // everything up to its reference to 0 and the rest to 1.
  int classify(float opacity, int alphaTestReference) {
    if (alphaTestReference >= 0) {
      opacity = opacity > float(alphaTestReference) / 255.0f ? 1.0f : 0.0f;
    }
    return opacity <= 1.0f / 255.0f ? 0 : (opacity >= 254.0f / 255.0f ? 1 : 2);
  }

  void testAgainstTexels() {
    std::mt19937 random(20261224);
    const auto below = [&](uint32_t n) { return uint32_t(random() % n); };

    const uint32_t kSizes[] = { 1, 2, 4, 8, 16, 64, 128, 256 };
    const uint32_t kOddSizes[] = { 3, 5, 12, 50, 100, 129, 200 };
    uint64_t known = 0;
    uint64_t total = 0;

    for (uint32_t iTexture = 0; iTexture < 120; iTexture++) {
      const bool powerOfTwo = (iTexture & 1) == 0;
      const auto pickSize = [&]() { return powerOfTwo ? kSizes[below(8)] : kOddSizes[below(7)]; };
      Texture texture { pickSize(), pickSize() };
      texture.opacity.resize(size_t(texture.width) * texture.height);
      // Blobs with a soft edge, single texels, or noise.
      const uint32_t kind = below(3);
      const float scale = 3.0f + float(below(40));
      const float phase = float(below(100));
      for (uint32_t y = 0; y < texture.height; y++) {
        for (uint32_t x = 0; x < texture.width; x++) {
          float opacity;
          if (kind == 0) {
            opacity = std::clamp(0.5f + 4.0f * std::sin((float(x) + phase) / scale) * std::cos(float(y) / scale), 0.0f, 1.0f);
          } else if (kind == 1) {
            opacity = below(97) == 0 ? 1.0f : 0.0f;
          } else {
            opacity = float(below(256)) / 255.0f;
          }
          // Half of the textures hold 8-bit opacities, the others 16-bit ones.
          const float steps = (iTexture & 2) != 0 ? 255.0f : 65535.0f;
          texture.opacity[size_t(y) * texture.width + x] = std::floor(opacity * steps + 0.5f) / steps;
        }
      }
      const std::vector<uint16_t> chain = buildChain(texture);

      for (uint32_t iFootprint = 0; iFootprint < 3000; iFootprint++) {
        const bool repeats[2] = { powerOfTwo && below(2) == 0, powerOfTwo && below(2) == 0 };
        const uint32_t extent = 1u + below(1u << (1 + below(6)));
        int32_t first[2];
        int32_t last[2];
        for (uint32_t axis = 0; axis < 2; axis++) {
          const int32_t texels = int32_t(axis == 0 ? texture.width : texture.height);
          first[axis] = int32_t(below(uint32_t(texels) * 5 + 40)) - texels * 2 - 20;
          last[axis] = first[axis] + int32_t(below(extent + 1));
        }

        const Range texels = readTexels(texture, first, last, repeats);
        const int reference = below(2) == 0 ? -1 : int(below(255));
        for (uint32_t maxCells : { OPACITY_CHAIN_MAX_CELLS_COARSE, OPACITY_CHAIN_MAX_CELLS_FINE }) {
          const Range cells = readCells(texture, chain, first, last, repeats, maxCells);
          check(cells.reads >= 1 && cells.reads <= maxCells, "the number of cells is bounded");
          check(cells.lowest <= texels.lowest && cells.highest >= texels.highest, "the cells hold every texel of the footprint");

          const int fromLowest = classify(cells.lowest, reference);
          const int fromHighest = classify(cells.highest, reference);
          total++;
          if (fromLowest == fromHighest && fromLowest != 2) {
            known++;
            check(classify(texels.lowest, reference) == fromLowest && classify(texels.highest, reference) == fromLowest,
                  "a state known from the cells is the state the texels give");
          }
        }
      }
    }
    check(known > total / 10, "the cells decide a fair share of the footprints");
    std::cout << "known from the cells: " << known << " of " << total << std::endl;
  }

  void testExpectedReads() {
    // The bake reads at most the cells of both tests and one test for its group.
    const float worst = float(2 * OPACITY_CHAIN_MAX_CELLS_COARSE + OPACITY_CHAIN_MAX_CELLS_FINE);
    float previous = 0.0f;
    for (float texels = 1.0f; texels <= 64.0f; texels += 1.0f) {
      const float reads = opacityChainExpectedReads(texels);
      check(reads > previous && reads >= 1.0f && reads <= worst, "the charge grows with the footprint");
      previous = reads;
    }
    check(opacityChainExpectedReads(65535.0f) == 26.0f, "the charge of a large footprint is bounded");
  }
}

int main() {
  try {
    testLayout();
    testRounding();
    testSpans();
    testAgainstTexels();
    testExpectedReads();
  } catch (const dxvk::DxvkError& error) {
    std::cerr << error.message() << std::endl;
    return -1;
  }
  std::cout << "All passed" << std::endl;
  return 0;
}
