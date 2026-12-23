// Checks the numbers and colors behind the ray views (src/dxvk/rtx_render/rtx_ray_view_data.h):
// - the average and the percentiles of the ray cost histogram are right within the width of a bucket;
// - the heat scale ends at a round number that covers the picture, and stays put while the picture moves a little;
// - the heat colors get brighter from cheap to expensive, so the scale reads without color vision.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_ray_view_data.h"

namespace {
  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  // The histogram's buckets are an eighth of a power of two wide, which is 9 %.
  bool closeTo(float value, float expected) {
    return std::abs(value - expected) <= expected * 0.09f;
  }

  float brightness(uint32_t color) {
    const float red = std::pow(float(color & 0xFF) / 255.0f, 2.2f);
    const float green = std::pow(float((color >> 8) & 0xFF) / 255.0f, 2.2f);
    const float blue = std::pow(float((color >> 16) & 0xFF) / 255.0f, 2.2f);
    return 0.2126f * red + 0.7152f * green + 0.0722f * blue;
  }
}

int main() {
  constexpr uint32_t kBucketsPerOctave = 8;

  {
    const std::vector<uint32_t> buckets(256, 0);
    const dxvk::RayCostHistogram histogram(buckets.data(), buckets.size(), kBucketsPerOctave);
    check(histogram.rays() == 0 && histogram.average() == 0.0f && histogram.percentile(0.98) == 0.0f, "a histogram without rays is 0");
  }

  // 90 rays of 1000 cycles and 10 rays of 10000, sorted into buckets as ray_view.comp.slang does it.
  {
    std::vector<uint32_t> buckets(256, 0);
    buckets[size_t(std::log2(1000.0f) * kBucketsPerOctave)] = 90;
    buckets[size_t(std::log2(10000.0f) * kBucketsPerOctave)] = 10;
    const dxvk::RayCostHistogram histogram(buckets.data(), buckets.size(), kBucketsPerOctave);
    check(histogram.rays() == 100, "every ray counts");
    check(closeTo(histogram.average(), 1900.0f), "the average weighs each bucket with its rays");
    check(closeTo(histogram.percentile(0.5), 1000.0f) && closeTo(histogram.percentile(0.9), 1000.0f), "half of the rays are cheap");
    check(closeTo(histogram.percentile(0.98), 10000.0f), "the slowest rays decide the end of the scale");
  }

  check(dxvk::rayCostScaleEnd(0.0f, 9500.0f) == 10000.0f, "the scale ends at a round number above the picture");
  check(dxvk::rayCostScaleEnd(0.0f, 1200.0f) == 1500.0f, "the scale has steps between the powers of ten");
  check(dxvk::rayCostScaleEnd(10000.0f, 5000.0f) == 10000.0f, "the scale stays while the picture still fills it");
  check(dxvk::rayCostScaleEnd(10000.0f, 10500.0f) == 15000.0f, "the scale grows when the picture passes its end");
  check(dxvk::rayCostScaleEnd(10000.0f, 2500.0f) == 3000.0f, "the scale shrinks when the picture leaves most of it empty");
  check(dxvk::rayCostScaleEnd(10000.0f, 0.0f) == 10000.0f, "a frame without rays keeps the scale");

  for (size_t i = 1; i < std::size(dxvk::kRayViewHeatColors); ++i) {
    check(brightness(dxvk::kRayViewHeatColors[i]) > brightness(dxvk::kRayViewHeatColors[i - 1]) * 1.2f, "each heat color is brighter than the one before");
  }

  check(dxvk::rayViewColorScaled(dxvk::rayViewColor(200, 100, 10), 0.5f) == dxvk::rayViewColor(100, 50, 5), "a dimmed color keeps its channels");
  check(dxvk::rayViewColorScaled(dxvk::rayViewColor(255, 255, 255), 1.0f) == 0xFFFFFF, "a color at full brightness is unchanged");

  if (g_failures == 0) {
    std::printf("All ray view checks passed\n");
  }
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
