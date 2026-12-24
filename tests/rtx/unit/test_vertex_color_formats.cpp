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
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

#include "rtx/utility/shader_types.h"

using namespace dxvk;

#include "rtx/pass/interleave_geometry_indices.h"
#include "rtx/pass/interleave_geometry.h"

namespace {

  uint32_t bitsOf(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
  }

  void expectColor(uint32_t actual, uint32_t expected, const std::string& label) {
    if (actual != expected) {
      std::cerr << label << ": expected 0x" << std::hex << expected << ", got 0x" << actual << std::dec << std::endl;
      throw std::runtime_error(label);
    }
  }

  // The word before the element keeps a wrong index from passing.
  constexpr uint32_t kOther = 0x12345678u;

  void passesD3dColorThrough() {
    const uint32_t data[] = { kOther, 0x80FF4020u };
    expectColor(interleaver::convertColor(interleaver::VK_FORMAT_B8G8R8A8_UNORM, data, 1), 0x80FF4020u, "B8G8R8A8_UNORM");
  }

  void swapsRedAndBlue() {
    const uint32_t data[] = { kOther, 0x802040FFu };
    expectColor(interleaver::convertColor(interleaver::VK_FORMAT_R8G8B8A8_UNORM, data, 1), 0x80FF4020u, "R8G8B8A8_UNORM");
  }

  void packsFloats() {
    const uint32_t data[] = { kOther, bitsOf(1.0f), bitsOf(0.5f), bitsOf(0.0f), bitsOf(0.25f) };
    expectColor(interleaver::convertColor(interleaver::VK_FORMAT_R32G32B32A32_SFLOAT, data, 1), 0x40FF8000u, "R32G32B32A32_SFLOAT");
    expectColor(interleaver::convertColor(interleaver::VK_FORMAT_R32G32B32_SFLOAT, data, 1), 0xFFFF8000u, "R32G32B32_SFLOAT");
  }

  void packsHalfFloats() {
    // 1.0 is 0x3C00, 0.5 is 0x3800 and 0.25 is 0x3400.
    const uint32_t data[] = { kOther, 0x38003C00u, 0x34000000u };
    expectColor(interleaver::convertColor(interleaver::VK_FORMAT_R16G16B16A16_SFLOAT, data, 1), 0x40FF8000u, "R16G16B16A16_SFLOAT");
  }

  void clampsFloats() {
    const uint32_t data[] = {
      bitsOf(4.0f), bitsOf(-1.0f), bitsOf(std::numeric_limits<float>::quiet_NaN()), bitsOf(std::numeric_limits<float>::infinity())
    };
    expectColor(interleaver::convertColor(interleaver::VK_FORMAT_R32G32B32A32_SFLOAT, data, 0), 0xFFFF0000u, "out of range");
  }

  void returnsWhiteForOtherFormats() {
    const uint32_t data[] = { 0u, 0u, 0u, 0u };
    for (const uint32_t format : { 0u, uint32_t(interleaver::VK_FORMAT_R32G32_SFLOAT), uint32_t(interleaver::VK_FORMAT_R16G16_SNORM) }) {
      if (interleaver::formatConversionColorSupported(format)) {
        throw std::runtime_error("format unexpectedly supported");
      }
      expectColor(interleaver::convertColor(format, data, 0), 0xFFFFFFFFu, "unsupported format");
    }
  }

  void interleavesAFloatColor() {
    const float positions[] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f };
    const uint32_t colors[] = {
      bitsOf(0.0f), bitsOf(0.0f), bitsOf(0.0f), bitsOf(0.0f),
      bitsOf(1.0f), bitsOf(0.5f), bitsOf(0.0f), bitsOf(0.25f)
    };
    InterleaveGeometryArgs args = {};
    args.positionStride = 3;
    args.positionFormat = interleaver::VK_FORMAT_R32G32B32_SFLOAT;
    args.hasColor0 = true;
    args.color0Stride = 4;
    args.color0Format = interleaver::VK_FORMAT_R32G32B32A32_SFLOAT;
    args.outputStride = 4;
    args.vertexCount = 2;

    // Two vertices take 8 floats. MSVC also checks the paths with normals and texture coordinates, which write further.
    float output[16] = {};
    for (uint32_t i = 0; i < args.vertexCount; ++i) {
      interleaver::interleave(i, output, positions, nullptr, nullptr, colors, args);
    }
    if (output[4] != 4.0f || output[5] != 5.0f || output[6] != 6.0f) {
      throw std::runtime_error("position");
    }
    expectColor(bitsOf(output[3]), 0x00000000u, "first vertex");
    expectColor(bitsOf(output[7]), 0x40FF8000u, "second vertex");
  }

}

int main() {
  try {
    passesD3dColorThrough();
    swapsRedAndBlue();
    packsFloats();
    packsHalfFloats();
    clampsFloats();
    returnsWhiteForOtherFormats();
    interleavesAFloatColor();
  } catch (const std::exception& e) {
    std::cerr << "Failed: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "All vertex color tests passed" << std::endl;
  return 0;
}
