// Checks the numbers and colors behind the ray views (rtx_ray_view_data.h and rtx_ray_scene_boxes.h in src/dxvk/rtx_render):
// - the average and the percentiles of the ray cost histogram are right within the width of a bucket;
// - the heat scale ends at a round number that covers the picture, and stays put while the picture moves a little;
// - the heat colors get brighter from cheap to expensive, so the scale reads without color vision;
// - a box counts on exactly the camera rays that pass through it, whether it is in view, around the camera or behind it;
// - boxes of unknown size are reported and not counted, and effects are counted apart from the kinds of tree;
// - the list of boxes has one line for each tree and each mesh in a merged tree, with every column filled.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_ray_scene_boxes.h"

namespace {
  using dxvk::RayBoxBounds;
  using dxvk::RaySceneBox;
  using dxvk::RaySceneCamera;
  using dxvk::RaySceneOverlap;
  using dxvk::RayTreeKind;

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

  RaySceneBox makeBox(float x, float y, float z, float halfSize) {
    RaySceneBox box;
    const float center[3] = { x, y, z };
    for (int axis = 0; axis < 3; ++axis) {
      box.min[axis] = center[axis] - halfSize;
      box.max[axis] = center[axis] + halfSize;
    }
    box.bounds = RayBoxBounds::Exact;
    return box;
  }

  // A camera at the origin that looks along z, with a view as wide as 16:9.
  RaySceneCamera makeCamera() {
    RaySceneCamera camera;
    camera.right[0] = 1.0f;
    camera.up[1] = 1.0f;
    camera.forward[2] = 1.0f;
    camera.tanHalfHeight = 0.6f;
    camera.tanHalfWidth = 0.6f * 16.0f / 9.0f;
    return camera;
  }

  // Turns the camera around its up axis and then around its right axis.
  void turn(RaySceneCamera& camera, float yaw, float pitch) {
    const float right[3] = { std::cos(yaw), 0.0f, -std::sin(yaw) };
    const float ahead[3] = { std::sin(yaw), 0.0f, std::cos(yaw) };
    const float up[3] = { 0.0f, 1.0f, 0.0f };
    for (int axis = 0; axis < 3; ++axis) {
      camera.right[axis] = right[axis];
      camera.forward[axis] = ahead[axis] * std::cos(pitch) + up[axis] * std::sin(pitch);
      camera.up[axis] = up[axis] * std::cos(pitch) - ahead[axis] * std::sin(pitch);
    }
  }

  // Tests every ray of the grid against the box, without the limits that countBoxesOnRays derives from its corners.
  bool matchesEveryRay(const RaySceneBox& box, const RaySceneCamera& camera) {
    const RaySceneOverlap overlap = dxvk::countBoxesOnRays({ box }, camera);
    for (uint32_t ray = 0; ray < RaySceneOverlap::kRays; ++ray) {
      const float column = float(ray % RaySceneOverlap::kColumns) + 0.5f;
      const float row = float(ray / RaySceneOverlap::kColumns) + 0.5f;
      const float x = (column / float(RaySceneOverlap::kColumns) * 2.0f - 1.0f) * camera.tanHalfWidth;
      const float y = (1.0f - row / float(RaySceneOverlap::kRows) * 2.0f) * camera.tanHalfHeight;
      float inverse[3];
      for (int axis = 0; axis < 3; ++axis) {
        const float direction = camera.forward[axis] + camera.right[axis] * x + camera.up[axis] * y;
        inverse[axis] = 1.0f / (std::abs(direction) > 1e-20f ? direction : 1e-20f);
      }
      if (dxvk::rayPassesBox(camera.position, inverse, box) != (overlap.boxesOfRay[ray] == 1)) {
        return false;
      }
    }
    return true;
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

  check(dxvk::rayViewHeatColor(0.0f) == dxvk::kRayViewHeatColors[0] && dxvk::rayViewHeatColor(2.0f) == dxvk::kRayViewHeatColors[5],
        "the heat scale stays within its ends");
  check(dxvk::rayViewHeatColor(0.4f) == dxvk::kRayViewHeatColors[2], "the heat scale passes through each of its colors");

  {
    const RaySceneOverlap overlap = dxvk::countBoxesOnRays({}, makeCamera());
    check(overlap.boxes == 0 && overlap.average == 0.0f && overlap.most == 0 && overlap.nearlyAll == 0, "an empty scene has no boxes");
  }
  {
    // Around the camera, ahead of it in the middle of the picture, and behind it.
    std::vector<RaySceneBox> boxes = { makeBox(0, 0, 0, 5), makeBox(0, 0, 100, 5), makeBox(0, 0, -100, 5) };
    boxes[1].kind = RayTreeKind::Repeated;
    boxes[2].kind = RayTreeKind::Own;
    boxes.push_back(makeBox(0, 0, 0, 1000));
    boxes.back().isEffect = true;
    boxes.push_back(makeBox(0, 0, 0, 1000));
    boxes.back().bounds = RayBoxBounds::Unknown;
    const RaySceneOverlap overlap = dxvk::countBoxesOnRays(boxes, makeCamera());
    check(overlap.boxes == 4 && overlap.unknownBoxes == 1, "boxes of unknown size are not counted");
    check(overlap.aroundCamera == 2, "the boxes around the camera are counted");
    check(overlap.averageInGroup[size_t(RayTreeKind::Merged)] == 1.0f, "every ray passes a box around the camera");
    check(overlap.averageInGroup[size_t(RayTreeKind::Own)] == 0.0f, "no ray passes a box behind the camera");
    check(overlap.boxesInGroup[RaySceneOverlap::kGroups - 1] == 1, "effects are a group of their own");
    check(overlap.most == 3 && overlap.nearlyAll == 2, "only the rays in the middle pass the box ahead");
    const uint32_t middle = (RaySceneOverlap::kRows / 2) * RaySceneOverlap::kColumns + RaySceneOverlap::kColumns / 2;
    check(overlap.boxesOfRay[middle] == 3 && overlap.boxesOfRay[0] == 2, "the box ahead is in the middle of the picture");
  }
  {
    // Up and to the right in the picture.
    const RaySceneOverlap overlap = dxvk::countBoxesOnRays({ makeBox(50, 30, 100, 5) }, makeCamera());
    uint32_t wrong = 0;
    for (uint32_t ray = 0; ray < RaySceneOverlap::kRays; ++ray) {
      const bool upperRight = ray % RaySceneOverlap::kColumns >= RaySceneOverlap::kColumns / 2 && ray / RaySceneOverlap::kColumns < RaySceneOverlap::kRows / 2;
      wrong += overlap.boxesOfRay[ray] != 0 && !upperRight ? 1 : 0;
    }
    check(overlap.most == 1 && wrong == 0, "the first row of the grid is the top of the picture");
  }
  {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    bool matches = true;
    for (int i = 0; i < 2000 && matches; ++i) {
      RaySceneCamera camera = makeCamera();
      turn(camera, unit(random) * 3.1f, unit(random) * 1.5f);
      for (int axis = 0; axis < 3; ++axis) {
        camera.position[axis] = unit(random) * 100.0f;
      }
      RaySceneBox box = makeBox(unit(random) * 150.0f, unit(random) * 150.0f, unit(random) * 150.0f, std::pow(10.0f, unit(random) * 2.0f));
      if (i % 5 == 0) {
        box.max[i % 3] = box.min[i % 3]; // flat
      }
      matches = matchesEveryRay(box, camera);
    }
    check(matches, "the limits from the corners of a box never change the count");
  }
  {
    dxvk::RaySceneBoxes boxes;
    boxes.trees = { makeBox(1, 2, 3, 0.5f), makeBox(0, 0, 0, 1) };
    boxes.trees[0].meshes = 2;
    boxes.trees[0].triangles = 5000000000ull;
    boxes.trees[0].hash = 0xABCull;
    boxes.trees[1].tree = 1;
    boxes.trees[1].kind = RayTreeKind::Moving;
    boxes.trees[1].isEffect = true;
    boxes.trees[1].bounds = RayBoxBounds::Unknown;
    boxes.mergedMeshes = { makeBox(1, 2, 3, 0.25f) };
    const std::string csv = dxvk::raySceneBoxesToCsv(boxes, makeCamera());
    std::vector<std::string> lines;
    for (size_t start = 0; start < csv.size();) {
      const size_t end = csv.find('\n', start);
      lines.push_back(csv.substr(start, end - start));
      start = end + 1;
    }
    check(lines.size() == 5 && lines[0].rfind("# camera position 0 0 0 forward 0 0 1", 0) == 0, "the list starts with the camera");
    if (lines.size() == 5) {
      check(lines[2] == "tree,0,merged,main,0.5,1.5,2.5,1.5,2.5,3.5,exact,2,5000000000,0x0000000000000ABC", "a tree has one line");
      check(lines[3] == "tree,1,moving,effects,-1,-1,-1,1,1,1,unknown,0,0,0x0000000000000000", "an effect of unknown size is marked");
      check(lines[4].rfind("mesh in tree,0,merged,main,0.75,", 0) == 0, "a mesh names the tree it is in");
      const auto columns = [](const std::string& text) { return std::count(text.begin(), text.end(), ','); };
      check(columns(lines[1]) == columns(lines[2]) && columns(lines[1]) == columns(lines[4]), "every line has every column");
    }
  }

  check(dxvk::rayViewColorScaled(dxvk::rayViewColor(200, 100, 10), 0.5f) == dxvk::rayViewColor(100, 50, 5), "a dimmed color keeps its channels");
  check(dxvk::rayViewColorScaled(dxvk::rayViewColor(255, 255, 255), 1.0f) == 0xFFFFFF, "a color at full brightness is unchanged");

  if (g_failures == 0) {
    std::printf("All ray view checks passed\n");
  }
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
