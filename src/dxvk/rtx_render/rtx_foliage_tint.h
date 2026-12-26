#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace dxvk {

  // rtx.replacementFoliageColorVariation: the tint of a plant by the place it stands at. A game draws the same few plant
  // models everywhere, and real plants of one kind differ in color with their age and their ground. The tint changes
  // smoothly over the ground, so a plant that moves does not flicker.
  namespace foliage_tint {

    inline float hash(int32_t x, int32_t y, int32_t z, uint32_t seed) {
      uint32_t h = seed;
      for (const int32_t v : { x, y, z }) {
        h = (h ^ uint32_t(v)) * 0x9E3779B1u;
        h ^= h >> 15;
      }
      h *= 0x85EBCA77u;
      h ^= h >> 13;
      return float(h >> 8) / float(1u << 24);
    }

    // Smooth noise from -1 to 1 whose hills are one cell wide.
    inline float noise(const std::array<float, 3>& place, float cell, uint32_t seed) {
      std::array<int32_t, 3> low;
      std::array<float, 3> blend;
      for (size_t i = 0; i < 3; ++i) {
        const float x = place[i] / cell;
        const float floor = std::floor(x);
        low[i] = int32_t(floor);
        blend[i] = (x - floor) * (x - floor) * (3.f - 2.f * (x - floor));
      }
      float sum = 0.f;
      for (int32_t corner = 0; corner < 8; ++corner) {
        const std::array<int32_t, 3> at { corner & 1, (corner >> 1) & 1, corner >> 2 };
        float weight = 1.f;
        for (size_t i = 0; i < 3; ++i) {
          weight *= at[i] != 0 ? blend[i] : 1.f - blend[i];
        }
        sum += weight * hash(low[0] + at[0], low[1] + at[1], low[2] + at[2], seed);
      }
      return 2.f * sum - 1.f;
    }

    // The factor for the linear albedo of a plant at place, each channel from 0 to 1. strength 0 gives white.
    inline std::array<float, 3> at(const std::array<float, 3>& place, float unitsPerMeter, float strength) {
      if (!(strength > 0.f) || !(unitsPerMeter > 0.f) || !std::all_of(place.begin(), place.end(), [](float v) { return std::isfinite(v); })) {
        return { 1.f, 1.f, 1.f };
      }
      // Neighbors differ, and whole patches of ground do.
      constexpr float kPlantMeters = 1.7f;
      constexpr float kPatchMeters = 19.f;
      constexpr std::array<float, 3> kYoung { 1.f, 0.84f, 0.42f };
      constexpr std::array<float, 3> kOld { 0.52f, 0.80f, 1.f };
      constexpr float kDarkest = 0.55f;
      // Noise reaches its ends seldom, so it is stretched to use the range.
      const float age = std::clamp(1.3f * noise(place, kPlantMeters * unitsPerMeter, 11u) + 0.9f * noise(place, kPatchMeters * unitsPerMeter, 23u), -1.f, 1.f);
      const float shade = std::clamp(0.5f + 0.75f * noise(place, kPlantMeters * 1.3f * unitsPerMeter, 37u), 0.f, 1.f);
      const std::array<float, 3>& end = age > 0.f ? kYoung : kOld;
      std::array<float, 3> tint;
      for (size_t i = 0; i < 3; ++i) {
        tint[i] = (1.f + (end[i] - 1.f) * std::abs(age) * strength) * (1.f + (kDarkest - 1.f) * shade * strength);
      }
      return tint;
    }

  }

}
