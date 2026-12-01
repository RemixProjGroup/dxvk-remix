#pragma once

#include "lab_core.h"

#include <algorithm>

namespace shader_lab {
  inline float textureNoise(int x, int y) {
    uint32_t value = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u;
    value = (value ^ (value >> 13)) * 1274126177u;
    return ((value ^ (value >> 16)) & 65535u) / 65535.f;
  }

  inline float segmentDistance(float x, float y, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay;
    float t = std::clamp(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0.f, 1.f);
    return std::hypot(x - ax - t * dx, y - ay - t * dy);
  }

  // Texture slots 5..10 are original procedural art; slots 0..4 retain the diagnostic patterns.
  inline DWORD detailedTexturePixel(int slot, int x, int y, int size) {
    float u = (x + 0.5f) / size, v = (y + 0.5f) / size;
    float noise = textureNoise(x, y);
    auto rgba = [](float r, float g, float b, float a = 1.f) {
      return D3DCOLOR_ARGB(int(std::clamp(a, 0.f, 1.f) * 255), int(std::clamp(r, 0.f, 255.f)),
        int(std::clamp(g, 0.f, 255.f)), int(std::clamp(b, 0.f, 255.f)));
    };
    if (slot == 5) {
      float grain = std::sin(u * 180 + std::sin(v * 27) * 1.8f + noise * 2);
      float cracks = std::pow(std::max(0.f, grain), 10.f);
      float scale = 0.75f + noise * 0.3f - cracks * 0.35f;
      return rgba(112 * scale, 79 * scale, 51 * scale);
    }
    if (slot == 6) {
      float distance = segmentDistance(u, v, 0.04f, 0.5f, 0.98f, 0.5f);
      for (int i = 0; i < 18; ++i) {
        float t = 0.08f + i * 0.047f;
        float reach = 0.40f * std::sin((i + 2) / 22.f * kPi);
        for (int side : { -1, 1 }) {
          distance = std::min(distance, segmentDistance(u, v, t, 0.5f,
            std::min(0.98f, t + 0.16f), 0.5f + side * reach));
        }
      }
      float alpha = std::clamp((0.0055f - distance) * size, 0.f, 1.f);
      float shade = 0.78f + noise * 0.2f + u * 0.16f;
      return rgba(49 * shade, 110 * shade, 57 * shade, alpha);
    }
    if (slot == 7) {
      float stripe = 0.90f + 0.10f * std::sin(v * kPi * 24);
      float etching = std::pow(std::max(0.f, std::cos(u * kPi * 32) * std::sin(v * kPi * 16)), 12.f);
      return rgba(230 * stripe + 25 * etching, 230 * stripe + 25 * etching, 230 * stripe + 25 * etching);
    }
    if (slot == 8) {
      float board = std::floor(v * 8);
      float grain = std::sin(u * 95 + std::sin(v * 140) * 2 + textureNoise(x / 8, y / 4) * 2);
      float seam = std::fmod(v * 8, 1.f) < 0.018f ? 0.55f : 1.f;
      float shade = (0.77f + 0.09f * grain + noise * 0.08f + textureNoise(int(board), 7) * 0.12f) * seam;
      return rgba(137 * shade, 99 * shade, 67 * shade);
    }
    if (slot == 9) {
      bool ribbon = std::abs(u - 0.5f) < 0.055f || std::abs(v - 0.5f) < 0.055f;
      float pattern = std::pow(std::max(0.f, std::sin(u * kPi * 24) * std::sin(v * kPi * 24)), 6.f);
      return ribbon ? rgba(225 + noise * 22, 181 + noise * 25, 75 + noise * 12)
        : rgba(118 + pattern * 55 + noise * 5, 19 + pattern * 25, 31 + pattern * 20);
    }
    return 0xffffffff;
  }
}
