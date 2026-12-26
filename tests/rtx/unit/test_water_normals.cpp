// The water normal map conversion (rtx_water_normals.cpp): a game's normal map read in its own format and written in the
// octahedral encoding a translucent material reads. Optional argument: one level dumped from a recording, a 256x256
// Q8W8V8U8 file such as the sea's normal map, read as the runtime reads it.

#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_water_normals.h"

namespace {
  using namespace dxvk::water_normals;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  float angleDegrees(const float* a, const float* b) {
    const float d = std::fmin(std::fmax(a[0] * b[0] + a[1] * b[1] + a[2] * b[2], -1.f), 1.f);
    return std::acos(d) * 57.2957795f;
  }

  void testSignedFormats() {
    // Q8W8V8U8: U, V, W, Q in memory, signed. Flat, tilted along X, tilted along -Y.
    const uint8_t texels[] = { 0, 0, 127, 0,   90, 0, 90, 0,   0, uint8_t(-90), 90, 0 };
    std::vector<float> n;
    require(decodeLevel(texels, sizeof(texels), 3, 1, 12, 63, n), "Q8W8V8U8 is not read.");
    require(std::fabs(n[2] - 1.f) < 1e-4f && std::fabs(n[0]) < 1e-4f, "Q8W8V8U8: a flat texel is not flat.");
    require(std::fabs(n[3] - n[5]) < 1e-4f && n[3] > 0.7f && std::fabs(n[4]) < 1e-4f, "Q8W8V8U8: X is not the first byte, signed.");
    require(n[7] < -0.7f && std::fabs(n[6]) < 1e-4f, "Q8W8V8U8: Y is not the second byte, signed.");
    // V8U8 rebuilds Z.
    const uint8_t two[] = { 64, uint8_t(-64) };
    require(decodeLevel(two, sizeof(two), 1, 1, 2, 60, n), "V8U8 is not read.");
    const float x = 64.f / 127.f;
    require(std::fabs(n[0] - x) < 1e-4f && std::fabs(n[1] + x) < 1e-4f && std::fabs(n[2] - std::sqrt(1.f - 2.f * x * x)) < 1e-4f,
            "V8U8: Z is not rebuilt from X and Y.");
  }

  void testUnsignedFormats() {
    // A8R8G8B8: blue, green, red, alpha in memory, 0 to 1 for -1 to 1. Red holds X.
    const uint8_t texels[] = { 255, 128, 230, 255 };
    std::vector<float> n;
    require(decodeLevel(texels, sizeof(texels), 1, 1, 4, 21, n), "A8R8G8B8 is not read.");
    require(n[0] > 0.6f && n[2] > 0.6f && std::fabs(n[1]) < 0.01f, "A8R8G8B8: X is not red or Z is not blue, times 2 minus 1.");
    require(!decodeLevel(texels, sizeof(texels), 1, 1, 4, 894720068u, n), "DXT5 is taken as readable.");
    require(!decodeLevel(texels, 3, 1, 1, 4, 21, n), "A level that is too short is read.");
    // The GPU pass for render targets decodes times 2 minus 1, so it takes the unsigned formats alone.
    require(readableTarget(21) && readableTarget(22) && readableTarget(32) && readableTarget(33), "An unsigned 8-bit render target is refused.");
    require(!readableTarget(63) && !readableTarget(60) && !readableTarget(113), "A signed or floating point render target is taken as readable.");
  }

  void testEncoding() {
    // Round trip through 8 bits: within about a degree up to 70 degrees of tilt, in every direction.
    float worst = 0.f;
    for (int tilt = 0; tilt <= 70; tilt += 5) {
      for (int turn = 0; turn < 360; turn += 15) {
        const float t = tilt / 57.2957795f;
        const float a = turn / 57.2957795f;
        const std::vector<float> n = { std::sin(t) * std::cos(a), std::sin(t) * std::sin(a), std::cos(t) };
        std::vector<uint8_t> texels;
        encodeOctahedral(n, 1.f, texels);
        require(texels.size() == 4 && texels[3] == 255, "The encoding does not write RGBA texels.");
        float back[3];
        decodeOctahedral(texels[0], texels[1], back);
        worst = std::fmax(worst, angleDegrees(n.data(), back));
      }
    }
    require(worst < 1.f, "The octahedral encoding does not come back within a degree: " + std::to_string(worst));
    // Strength scales the slope.
    const std::vector<float> n = { 0.6f, 0.f, 0.8f };
    std::vector<uint8_t> texels;
    encodeOctahedral(n, 0.5f, texels);
    float back[3];
    decodeOctahedral(texels[0], texels[1], back);
    require(std::fabs(back[0] / back[2] - 0.375f) < 0.01f && std::fabs(back[1]) < 0.01f, "Strength does not scale the slope.");
    // Below the surface lies in it.
    encodeOctahedral({ 0.f, 1.f, -0.5f }, 1.f, texels);
    decodeOctahedral(texels[0], texels[1], back);
    require(back[2] >= 0.f && back[1] > 0.99f, "A normal below the surface is not laid into it.");
  }

  void testHalving() {
    const std::vector<float> n = { 0.6f, 0.f, 0.8f,  -0.6f, 0.f, 0.8f,  0.f, 0.6f, 0.8f,  0.f, -0.6f, 0.8f };
    std::vector<float> half;
    halveLevel(n, 2, 2, half);
    require(half.size() == 3 && std::fabs(half[2] - 1.f) < 1e-4f, "Halving does not average and normalize.");
    halveLevel(std::vector<float>(n.begin(), n.begin() + 6), 2, 1, half);
    require(half.size() == 3 && std::fabs(half[2] - 1.f) < 1e-4f, "Halving a level one texel high fails.");
  }

  // A dumped level of a real normal map: its mean normal points straight up and each texel is unit length, so the format
  // is read as the game's shader reads it (signed, no times 2 minus 1).
  void testDumpedLevel(const char* pPath) {
    std::ifstream file(pPath, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    require(bytes.size() == 256 * 256 * 4, "The dumped level is not 256x256 texels of 4 bytes.");
    std::vector<float> n;
    require(decodeLevel(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), 256, 256, 1024, 63, n), "The dumped level is not read.");
    double mean[3] = {};
    for (size_t i = 0; i < n.size(); i += 3) {
      mean[0] += n[i]; mean[1] += n[i + 1]; mean[2] += n[i + 2];
    }
    const double count = double(n.size() / 3);
    std::cout << "dumped level: mean normal " << mean[0] / count << " " << mean[1] / count << " " << mean[2] / count << std::endl;
    require(std::fabs(mean[0] / count) < 0.02 && std::fabs(mean[1] / count) < 0.02 && mean[2] / count > 0.9,
            "The dumped level's mean normal does not point up.");
    std::vector<uint8_t> texels;
    encodeOctahedral(n, 1.f, texels);
    float worst = 0.f;
    for (size_t i = 0; i < n.size() / 3; ++i) {
      float back[3];
      decodeOctahedral(texels[i * 4], texels[i * 4 + 1], back);
      worst = std::fmax(worst, angleDegrees(&n[i * 3], back));
    }
    std::cout << "dumped level: worst round trip " << worst << " degrees" << std::endl;
    require(worst < 1.f, "The dumped level does not come back within a degree.");
  }
}

int main(int argc, char** argv) {
  try {
    testSignedFormats();
    testUnsignedFormats();
    testEncoding();
    testHalving();
    if (argc > 1) {
      testDumpedLevel(argv[1]);
    }
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "test_water_normals passed" << std::endl;
  return 0;
}
