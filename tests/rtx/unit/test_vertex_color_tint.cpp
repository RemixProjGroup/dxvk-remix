#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_vertex_color_tint.h"

using namespace dxvk;

namespace {

  int failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::cerr << "FAILED: " << what << std::endl;
      ++failures;
    }
  }

  bool near1(float a, float b) {
    return std::abs(a - b) < 0.01f;
  }

}

int main() {
  using vertex_color_tint::Layout;

  // Two vertices 16 bytes apart whose colors start at byte 12.
  std::vector<uint8_t> vertices(32, 0x55);
  const std::array<uint8_t, 4> first { 10, 20, 30, 255 };
  const std::array<uint8_t, 4> second { 30, 40, 50, 0 };
  for (size_t i = 0; i < 4; ++i) {
    vertices[12 + i] = first[i];
    vertices[28 + i] = second[i];
  }
  check(vertex_color_tint::mean(vertices.data() + 12, 16, 2, Layout::Bgra8) == 0xff281e14u, "mean of a D3DCOLOR");
  check(vertex_color_tint::mean(vertices.data() + 12, 16, 2, Layout::Rgba8) == 0xff141e28u, "mean of red first");
  check(vertex_color_tint::mean(vertices.data() + 12, 16, 0, Layout::Bgra8) == vertex_color_tint::kWhite, "no vertex is white");
  check(vertex_color_tint::mean(nullptr, 16, 2, Layout::Bgra8) == vertex_color_tint::kWhite, "no colors are white");

  const std::array<float, 6> floats { 0.f, 0.5f, 1.f, 1.f, 0.5f, 3.f };
  check(vertex_color_tint::mean(reinterpret_cast<const uint8_t*>(floats.data()), 12, 2, Layout::Float3) == 0xff8080ffu, "mean of floats, cut at 1");
  const std::array<float, 3> broken { std::numeric_limits<float>::quiet_NaN(), 0.f, 1.f };
  check(vertex_color_tint::mean(reinterpret_cast<const uint8_t*>(broken.data()), 12, 1, Layout::Float3) == 0xffff00ffu, "a broken channel is white");

  const std::array<float, 3> white { 1.f, 1.f, 1.f };
  check(vertex_color_tint::between(0xff808080u, 0xff808080u) == white, "the color it was made for");
  check(vertex_color_tint::between(vertex_color_tint::kUnknown, 0xff808080u) == white, "a replacement that names no color");
  check(vertex_color_tint::between(0xff808080u, vertex_color_tint::kUnknown) == white, "a mesh whose colors were not read");
  const std::array<float, 3> red = vertex_color_tint::between(0xffc8c8c8u, 0xffc86432u);
  check(near1(red[0], 1.f) && near1(red[1], std::pow(0.5f, 2.2f)) && near1(red[2], std::pow(0.25f, 2.2f)), "a red variant");
  const std::array<float, 3> brighter = vertex_color_tint::between(0xff008040u, 0xffffffffu);
  check(brighter == white, "never brighter than the replacement");

  if (failures == 0) {
    std::cout << "All vertex color tint tests passed" << std::endl;
  }
  return failures;
}
