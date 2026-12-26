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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dxvk {

  // One entry of the table that undoes a gamma ramp, laid out for a constant buffer.
  struct InverseGammaRampEntry {
    float r, g, b, pad;
  };

  constexpr uint32_t kInverseGammaRampSize = 256;

  // Builds the table that undoes a gamma ramp. The ramp holds count control points with 16-bit r, g and b, and the
  // present blit reads it as a linearly filtered 1D texture, so a value x lands at x * count - 0.5. The result is read
  // at x * (kInverseGammaRampSize - 1) with linear interpolation between entries.
  // Returns an empty table for a ramp that falls anywhere or has no range, because it cannot be undone.
  template<typename Cp>
  std::vector<InverseGammaRampEntry> invertGammaRamp(uint32_t count, const Cp* ramp) {
    if (ramp == nullptr || count < 2) {
      return {};
    }
    std::vector<InverseGammaRampEntry> table(kInverseGammaRampSize);
    const auto invertChannel = [&](auto Cp::* channel, float InverseGammaRampEntry::* out) {
      for (uint32_t i = 1; i < count; ++i) {
        if (ramp[i].*channel < ramp[i - 1].*channel) {
          return false;
        }
      }
      if (ramp[0].*channel == ramp[count - 1].*channel) {
        return false;
      }
      const auto applied = [&](float x) {
        const float position = std::clamp(x * float(count) - 0.5f, 0.0f, float(count - 1));
        const uint32_t low = std::min(uint32_t(position), count - 2);
        const float a = float(ramp[low].*channel);
        const float b = float(ramp[low + 1].*channel);
        return (a + (b - a) * (position - float(low))) / 65535.0f;
      };
      for (uint32_t i = 0; i < kInverseGammaRampSize; ++i) {
        const float target = float(i) / float(kInverseGammaRampSize - 1);
        float low = 0.0f;
        float high = 1.0f;
        for (uint32_t step = 0; step < 24; ++step) {
          const float middle = 0.5f * (low + high);
          (applied(middle) < target ? low : high) = middle;
        }
        table[i].*out = high;
      }
      // The ends stay put, so black and white survive the round trip.
      table[0].*out = 0.0f;
      table[kInverseGammaRampSize - 1].*out = 1.0f;
      return true;
    };
    if (!invertChannel(&Cp::r, &InverseGammaRampEntry::r) ||
        !invertChannel(&Cp::g, &InverseGammaRampEntry::g) ||
        !invertChannel(&Cp::b, &InverseGammaRampEntry::b)) {
      return {};
    }
    return table;
  }

}
