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
// The sparse rendering activity test with blue noise (activity_probability.h).
// The share of the noise that passes has to be the probability the radiance scale divides by, for every rate the rate
// texture can store, or sparse rendering changes the brightness of the image.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "../../../src/dxvk/shaders/rtx/pass/sparse_rendering/activity_probability.h"
#include "../../../src/util/util_blueNoise_128x128x64.h"

namespace {
  constexpr uint32_t kNoiseValueCount = 256u;
  constexpr uint32_t kNoiseTexelCount = 64u * 128u * 128u;

  int g_failures = 0;

  void expect(bool condition, const char* what, uint32_t level) {
    if (!condition) {
      std::printf("FAILED: %s (level %u)\n", what, level);
      ++g_failures;
    }
  }

  // Returns what a shader reads from an R8_UNORM texel. The offset stands for a decode that is not rounded exactly.
  float decodeUnorm8(uint32_t value, float offset = 0.0f) {
    return float(value) / 255.0f + offset;
  }

  bool isActive(float noiseValue, float samplingRate) {
    return calculateBlueNoiseActivityThreshold(noiseValue) < calculateBlueNoiseActivityProbability(samplingRate);
  }

  void testShareMatchesProbability() {
    for (uint32_t level = 0; level < kNoiseValueCount; ++level) {
      for (const float offset : { -1e-6f, 0.0f, 1e-6f }) {
        const float samplingRate = decodeUnorm8(level, offset);

        uint32_t activeCount = 0;
        for (uint32_t noise = 0; noise < kNoiseValueCount; ++noise) {
          activeCount += isActive(decodeUnorm8(noise, offset), samplingRate) ? 1u : 0u;
        }

        // Both sides are multiples of 1 / 256, so the comparison is exact.
        expect(float(activeCount) / float(kNoiseValueCount) == calculateBlueNoiseActivityProbability(samplingRate),
               "the share of passing noise values is the activity probability", level);
      }
    }
  }

  void testBounds() {
    expect(calculateBlueNoiseActivityProbability(0.0f) == 0.0f, "a rate of 0 is never active", 0u);
    expect(calculateBlueNoiseActivityProbability(1.0f) == 1.0f, "a rate of 1 is always active", 255u);

    for (uint32_t level = 0; level < kNoiseValueCount; ++level) {
      const float samplingRate = decodeUnorm8(level);
      expect(std::fabs(calculateBlueNoiseActivityProbability(samplingRate) - samplingRate) <= 1.0f / 256.0f,
             "the activity probability stays within one noise step of the rate", level);
    }
  }

  void testNoiseTexture() {
    uint32_t valueCounts[kNoiseValueCount] = {};
    const uint8_t* pTexels = reinterpret_cast<const uint8_t*>(&blueNoise_128x128x64[0][0]);
    static_assert(sizeof(blueNoise_128x128x64) == kNoiseTexelCount);
    for (uint32_t i = 0; i < kNoiseTexelCount; ++i) {
      ++valueCounts[pTexels[i]];
    }

    // Every value is equally common in the texture, so the share of its values is the share of its texels as well.
    for (uint32_t value = 0; value < kNoiseValueCount; ++value) {
      expect(valueCounts[value] * kNoiseValueCount == kNoiseTexelCount, "the noise values are equally common", value);
    }
  }
}

int main() {
  testShareMatchesProbability();
  testBounds();
  testNoiseTexture();

  if (g_failures == 0) {
    std::printf("test_sparse_activity: all passed\n");
    return 0;
  }
  std::printf("test_sparse_activity: %d failed\n", g_failures);
  return 1;
}
