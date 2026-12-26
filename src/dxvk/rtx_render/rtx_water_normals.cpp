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
#include "rtx_water_normals.h"

#include <algorithm>
#include <cmath>

namespace dxvk {
  namespace water_normals {
    namespace {
      // D3DFORMAT values.
      constexpr uint32_t kA8R8G8B8 = 21;
      constexpr uint32_t kX8R8G8B8 = 22;
      constexpr uint32_t kA8B8G8R8 = 32;
      constexpr uint32_t kX8B8G8R8 = 33;
      constexpr uint32_t kV8U8 = 60;
      constexpr uint32_t kX8L8V8U8 = 62;
      constexpr uint32_t kQ8W8V8U8 = 63;

      uint32_t texelSize(uint32_t d3dFormat) {
        return d3dFormat == kV8U8 ? 2u : 4u;
      }

      // A signed byte as D3D reads it: -128 and -127 are both -1.
      float signedValue(uint8_t byte) {
        return std::max(float(int8_t(byte)) / 127.f, -1.f);
      }

      float unsignedValue(uint8_t byte) {
        return float(byte) / 255.f * 2.f - 1.f;
      }

      void normalize(float* n) {
        const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (length > 1e-6f) {
          n[0] /= length;
          n[1] /= length;
          n[2] /= length;
        } else {
          n[0] = 0.f;
          n[1] = 0.f;
          n[2] = 1.f;
        }
      }
    }

    bool readable(uint32_t d3dFormat) {
      switch (d3dFormat) {
      case kA8R8G8B8:
      case kX8R8G8B8:
      case kA8B8G8R8:
      case kX8B8G8R8:
      case kV8U8:
      case kX8L8V8U8:
      case kQ8W8V8U8:
        return true;
      default:
        return false;
      }
    }

    bool readableTarget(uint32_t d3dFormat) {
      return d3dFormat == kA8R8G8B8 || d3dFormat == kX8R8G8B8 || d3dFormat == kA8B8G8R8 || d3dFormat == kX8B8G8R8;
    }

    uint32_t texelBytes(uint32_t d3dFormat) {
      return readable(d3dFormat) ? texelSize(d3dFormat) : 0u;
    }

    bool decodeLevel(const uint8_t* pData, size_t size, uint32_t width, uint32_t height, uint32_t rowPitch,
                     uint32_t d3dFormat, std::vector<float>& normals) {
      if (!readable(d3dFormat) || pData == nullptr || width == 0 || height == 0 ||
          rowPitch < size_t(width) * texelSize(d3dFormat) || size < size_t(rowPitch) * (height - 1) + size_t(width) * texelSize(d3dFormat)) {
        return false;
      }
      normals.resize(size_t(width) * height * 3);
      for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* pRow = pData + size_t(rowPitch) * y;
        for (uint32_t x = 0; x < width; ++x) {
          const uint8_t* t = pRow + size_t(x) * texelSize(d3dFormat);
          float* n = &normals[(size_t(y) * width + x) * 3];
          // Bytes in memory order. The signed formats store U, V, W (or L), Q; A8R8G8B8 stores blue, green, red, alpha.
          switch (d3dFormat) {
          case kQ8W8V8U8:
            n[0] = signedValue(t[0]); n[1] = signedValue(t[1]); n[2] = signedValue(t[2]);
            break;
          case kV8U8:
          case kX8L8V8U8:
            n[0] = signedValue(t[0]); n[1] = signedValue(t[1]);
            n[2] = std::sqrt(std::max(1.f - n[0] * n[0] - n[1] * n[1], 0.f));
            break;
          case kA8R8G8B8:
          case kX8R8G8B8:
            n[0] = unsignedValue(t[2]); n[1] = unsignedValue(t[1]); n[2] = unsignedValue(t[0]);
            break;
          default:
            n[0] = unsignedValue(t[0]); n[1] = unsignedValue(t[1]); n[2] = unsignedValue(t[2]);
            break;
          }
          normalize(n);
        }
      }
      return true;
    }

    void halveLevel(const std::vector<float>& normals, uint32_t width, uint32_t height, std::vector<float>& smaller) {
      const uint32_t w = std::max(width / 2, 1u);
      const uint32_t h = std::max(height / 2, 1u);
      smaller.assign(size_t(w) * h * 3, 0.f);
      for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
          float* n = &smaller[(size_t(y) * w + x) * 3];
          for (uint32_t dy = 0; dy < (height > 1 ? 2u : 1u); ++dy) {
            for (uint32_t dx = 0; dx < (width > 1 ? 2u : 1u); ++dx) {
              const float* s = &normals[(size_t(std::min(y * 2 + dy, height - 1)) * width + std::min(x * 2 + dx, width - 1)) * 3];
              n[0] += s[0];
              n[1] += s[1];
              n[2] += s[2];
            }
          }
          normalize(n);
        }
      }
    }

    void encodeOctahedral(const std::vector<float>& normals, float strength, std::vector<uint8_t>& texels) {
      const size_t count = normals.size() / 3;
      texels.resize(count * 4);
      for (size_t i = 0; i < count; ++i) {
        float n[3] = { normals[i * 3] * strength, normals[i * 3 + 1] * strength, std::max(normals[i * 3 + 2], 0.f) };
        normalize(n);
        // The hemisphere's octahedral encoding, turned by 45 degrees as the path tracer reads it
        // (signedOctahedralToHemisphereDirection in packing.slangh).
        const float sum = std::abs(n[0]) + std::abs(n[1]) + n[2];
        const float tx = n[0] / sum;
        const float ty = n[1] / sum;
        const float px = tx + ty;
        const float py = tx - ty;
        const auto toByte = [](float value) { return uint8_t(std::clamp(std::lround((value * 0.5f + 0.5f) * 255.f), 0l, 255l)); };
        texels[i * 4] = toByte(px);
        texels[i * 4 + 1] = toByte(py);
        texels[i * 4 + 2] = 0;
        texels[i * 4 + 3] = 255;
      }
    }

    void decodeOctahedral(uint8_t red, uint8_t green, float normal[3]) {
      const float px = float(red) / 255.f * 2.f - 1.f;
      const float py = float(green) / 255.f * 2.f - 1.f;
      const float tx = (px + py) * 0.5f;
      const float ty = (px - py) * 0.5f;
      normal[0] = tx;
      normal[1] = ty;
      normal[2] = 1.f - std::abs(tx) - std::abs(ty);
      normalize(normal);
    }
  }
}
