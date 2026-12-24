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

// The parts of the ray views that need no graphics device (documentation/PerformanceTools.md, "The ray views").

namespace dxvk {

  // Colors are 0xBBGGRR, which is both the shader's R8G8B8 packing and ImGui's color without its alpha.
  constexpr uint32_t rayViewColor(uint32_t red, uint32_t green, uint32_t blue) {
    return red | (green << 8) | (blue << 16);
  }

  // Returns a color with its gamma encoded channels multiplied by factor, which is at most 1.
  constexpr uint32_t rayViewColorScaled(uint32_t color, float factor) {
    return rayViewColor(uint32_t(float(color & 0xFF) * factor), uint32_t(float((color >> 8) & 0xFF) * factor),
                        uint32_t(float((color >> 16) & 0xFF) * factor));
  }

  // From cheap to expensive. The brightness rises along the scale, so it also reads without color vision.
  constexpr uint32_t kRayViewHeatColors[] = {
    rayViewColor(10, 12, 60),
    rayViewColor(60, 30, 140),
    rayViewColor(150, 40, 130),
    rayViewColor(225, 75, 60),
    rayViewColor(250, 160, 40),
    rayViewColor(255, 250, 190),
  };

  // Returns the color at a place on the heat scale, from 0 (cheap) to 1 (expensive).
  constexpr uint32_t rayViewHeatColor(float amount) {
    constexpr size_t kLast = sizeof(kRayViewHeatColors) / sizeof(kRayViewHeatColors[0]) - 1;
    const float position = std::clamp(amount, 0.0f, 1.0f) * float(kLast);
    const size_t index = std::min(size_t(position), kLast - 1);
    const float share = position - float(index);
    const auto blend = [&](uint32_t shift) {
      const float from = float((kRayViewHeatColors[index] >> shift) & 0xFF);
      const float to = float((kRayViewHeatColors[index + 1] >> shift) & 0xFF);
      return uint32_t(from + (to - from) * share + 0.5f);
    };
    return rayViewColor(blend(0), blend(8), blend(16));
  }

  // The cutout view: rays stop at cutouts with a micromap, or at ones without. Blue and orange stay apart without
  // full color vision.
  constexpr uint32_t kRayViewCutoutColors[] = {
    rayViewColor(70, 160, 255),
    rayViewColor(255, 140, 20),
  };

  // How the ray tracing scene holds a mesh.
  enum class RayTreeKind : uint32_t {
    Merged = 0, // The mesh shares a tree with others.
    Own,        // The mesh has a tree of its own.
    Repeated,   // The mesh has a tree of its own that is placed several times.
    Moving,     // The mesh is skinned, changes its shape or has moved a short time ago.
    Count
  };

  // The colors of the kinds, which stay apart without full color vision.
  constexpr uint32_t kRayViewTreeColors[] = {
    rayViewColor(86, 180, 233),
    rayViewColor(0, 158, 115),
    rayViewColor(240, 228, 66),
    rayViewColor(213, 94, 0),
  };

  // The stops of a ray at the bright end of the cutout view.
  constexpr uint32_t kRayViewFullStops = 8;

  // The distribution of the cycles that rays took, in buckets of a power of two each split into bucketsPerOctave.
  class RayCostHistogram {
  public:
    RayCostHistogram(const uint32_t* buckets, size_t bucketCount, uint32_t bucketsPerOctave)
      : m_buckets(buckets)
      , m_bucketCount(bucketCount)
      , m_bucketsPerOctave(bucketsPerOctave) {
      for (size_t i = 0; i < bucketCount; ++i) {
        m_rays += buckets[i];
      }
    }

    uint64_t rays() const {
      return m_rays;
    }

    // Returns the cycles that the given share of the rays stays below, or 0 without rays.
    float percentile(double share) const {
      const double wanted = double(m_rays) * std::clamp(share, 0.0, 1.0);
      uint64_t seen = 0;
      for (size_t i = 0; i < m_bucketCount; ++i) {
        seen += m_buckets[i];
        if (m_buckets[i] != 0 && double(seen) >= wanted) {
          return cyclesOfBucket(i);
        }
      }
      return 0.0f;
    }

    float average() const {
      double sum = 0.0;
      for (size_t i = 0; i < m_bucketCount; ++i) {
        sum += double(m_buckets[i]) * cyclesOfBucket(i);
      }
      return m_rays != 0 ? float(sum / double(m_rays)) : 0.0f;
    }

  private:
    // Returns the middle of a bucket.
    float cyclesOfBucket(size_t bucket) const {
      return std::exp2((float(bucket) + 0.5f) / float(m_bucketsPerOctave));
    }

    const uint32_t* m_buckets;
    size_t m_bucketCount;
    uint32_t m_bucketsPerOctave;
    uint64_t m_rays = 0;
  };

  // Returns the end of the heat scale for a picture in which nearly all rays stay below cycles.
  // It is a round number, and it keeps the current end while that still fits, so that the colors of a moving picture
  // stay comparable.
  inline float rayCostScaleEnd(float currentEnd, float cycles) {
    if (!(cycles > 0.0f)) {
      return currentEnd;
    }
    if (cycles <= currentEnd && cycles >= currentEnd * 0.4f) {
      return currentEnd;
    }
    const float decade = std::pow(10.0f, std::floor(std::log10(cycles)));
    for (float step : { 1.0f, 1.5f, 2.0f, 3.0f, 5.0f, 7.0f }) {
      if (cycles <= decade * step) {
        return decade * step;
      }
    }
    return decade * 10.0f;
  }

}
