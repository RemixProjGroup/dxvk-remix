// The tint of a plant by its place (rtx_foliage_tint.h), for rtx.replacementFoliageColorVariation.

#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

#include "../../../src/dxvk/rtx_render/rtx_foliage_tint.h"

namespace {
  using Tint = std::array<float, 3>;

  constexpr float kUnits = 70.f;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  float difference(const Tint& a, const Tint& b) {
    return std::max({ std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2]) });
  }

  void testWhite() {
    const Tint white { 1.f, 1.f, 1.f };
    require(dxvk::foliage_tint::at({ 100.f, 5.f, -3.f }, kUnits, 0.f) == white, "strength 0 changes nothing");
    require(dxvk::foliage_tint::at({ std::numeric_limits<float>::quiet_NaN(), 0.f, 0.f }, kUnits, 1.f) == white, "a broken place changes nothing");
  }

  void testRange() {
    float least = 1.f, lowestRatio = 100.f, highestRatio = 0.f, sum = 0.f;
    int count = 0;
    for (int x = -40; x < 40; ++x) {
      for (int y = -40; y < 40; ++y) {
        const Tint tint = dxvk::foliage_tint::at({ x * 2.3f * kUnits, y * 2.3f * kUnits, 8000.f }, kUnits, 1.f);
        for (const float v : tint) {
          require(v > 0.f && v <= 1.f, "a tint darkens and never adds light");
          least = std::min(least, v);
        }
        lowestRatio = std::min(lowestRatio, tint[0] / tint[2]);
        highestRatio = std::max(highestRatio, tint[0] / tint[2]);
        sum += tint[1];
        ++count;
      }
    }
    require(least > 0.2f, "no plant turns black");
    require(lowestRatio < 0.6f && highestRatio > 2.f, "both ends of the color range are used");
    require(sum / count > 0.65f, "on average most of the light stays");
  }

  void testSmooth() {
    const Tint here = dxvk::foliage_tint::at({ 5000.f, -72000.f, 8300.f }, kUnits, 1.f);
    require(here == dxvk::foliage_tint::at({ 5000.f, -72000.f, 8300.f }, kUnits, 1.f), "a place always gives the same tint");
    require(difference(here, dxvk::foliage_tint::at({ 5000.7f, -72000.f, 8300.f }, kUnits, 1.f)) < 0.02f, "a small step is a small change");
  }
}

int main() {
  try {
    testWhite();
    testRange();
    testSmooth();
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "All foliage tint tests passed." << std::endl;
  return 0;
}
