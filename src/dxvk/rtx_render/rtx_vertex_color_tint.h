#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dxvk {

  // The tint a mesh replacement takes from the game's vertex colors (documentation/MeshReplacementTints.md).
  // Colors are packed as D3DCOLOR (A8R8G8B8) with full alpha.
  namespace vertex_color_tint {

    // The color of a mesh whose colors were never read.
    constexpr uint32_t kUnknown = 0;
    constexpr uint32_t kWhite = 0xffffffffu;

    enum class Layout {
      Bgra8,
      Rgba8,
      Float3,
    };

    inline uint32_t pack(const std::array<double, 3>& color) {
      uint32_t packed = 0xff000000u;
      for (size_t i = 0; i < 3; ++i) {
        const double channel = std::isfinite(color[i]) ? std::clamp(color[i], 0.0, 1.0) : 1.0;
        packed |= uint32_t(channel * 255.0 + 0.5) << (16 - 8 * i);
      }
      return packed;
    }

    // Returns the mean color of count vertices that are stride bytes apart.
    // Returns white when there is no vertex.
    inline uint32_t mean(const uint8_t* pColors, size_t stride, size_t count, Layout layout) {
      if (pColors == nullptr || count == 0) {
        return kWhite;
      }
      std::array<double, 3> sum {};
      if (layout == Layout::Float3) {
        for (size_t i = 0; i < count; ++i) {
          std::array<float, 3> color;
          std::memcpy(color.data(), pColors + i * stride, sizeof(color));
          for (size_t c = 0; c < 3; ++c) {
            sum[c] += color[c];
          }
        }
        return pack({ sum[0] / double(count), sum[1] / double(count), sum[2] / double(count) });
      }
      std::array<uint64_t, 3> bytes {};
      for (size_t i = 0; i < count; ++i) {
        const uint8_t* pColor = pColors + i * stride;
        for (size_t c = 0; c < 3; ++c) {
          bytes[c] += pColor[c];
        }
      }
      const double scale = 1.0 / (255.0 * double(count));
      const bool blueFirst = layout == Layout::Bgra8;
      return pack({ double(bytes[blueFirst ? 2 : 0]) * scale, double(bytes[1]) * scale, double(bytes[blueFirst ? 0 : 2]) * scale });
    }

    // Returns the factor for the linear albedo of a replacement that was made for the mean color madeFor and stands in for
    // a mesh of the mean color drawn. A channel is at most 1, since a texture factor holds no more.
    // Returns white when either color is unknown.
    inline std::array<float, 3> between(uint32_t madeFor, uint32_t drawn) {
      std::array<float, 3> tint { 1.f, 1.f, 1.f };
      if (madeFor == kUnknown || drawn == kUnknown || madeFor == drawn) {
        return tint;
      }
      for (size_t i = 0; i < 3; ++i) {
        const uint32_t shift = 16 - 8 * uint32_t(i);
        const float from = float(std::max((madeFor >> shift) & 0xffu, 1u));
        const float to = float((drawn >> shift) & 0xffu);
        tint[i] = std::min(std::pow(to / from, 2.2f), 1.f);
      }
      return tint;
    }

  }

}
