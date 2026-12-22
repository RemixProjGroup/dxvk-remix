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
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#include <cstdint>
#include <iostream>
#include <set>

#include "rtx_render/rtx_particle_system_key.h"

namespace {
  int g_failures = 0;

  void expect(bool condition, const char* message) {
    if (!condition) {
      std::cerr << "FAILED: " << message << '\n';
      ++g_failures;
    }
  }

  // Two USD replacement prims on one game draw: the same game material and particle description, but different
  // particle materials (the sky-lit and plain emitters of a test scene). Each needs its own system.
  void testRenderMaterialSeparatesSystems() {
    const uint64_t legacy = 0x1234abcd5678ef01ull;
    const uint64_t desc = 0x0badf00ddeadbeefull;
    const uint64_t skyLit = 0x1111222233334444ull;
    const uint64_t plain = 0x5555666677778888ull;
    expect(dxvk::calcParticleSystemKey(legacy, skyLit, desc) != dxvk::calcParticleSystemKey(legacy, plain, desc),
           "Different particle materials on one draw must give different systems");
    expect(dxvk::calcParticleSystemKey(legacy, skyLit, desc) == dxvk::calcParticleSystemKey(legacy, skyLit, desc),
           "The same inputs must give the same system");
  }

  void testNoCancellation() {
    // With a plain XOR, equal hashes in two slots cancel, and these pairs would collide.
    const uint64_t desc = 0x42ull;
    expect(dxvk::calcParticleSystemKey(7, 7, desc) != dxvk::calcParticleSystemKey(9, 9, desc),
           "Equal game and render material hashes must not cancel out");
    expect(dxvk::calcParticleSystemKey(1, 2, desc) != dxvk::calcParticleSystemKey(2, 1, desc),
           "The game and render material slots must not be interchangeable");
    expect(dxvk::calcParticleSystemKey(0, 0, 3) != dxvk::calcParticleSystemKey(0, 3, 0),
           "The render material and description slots must not be interchangeable");
  }

  void testSpread() {
    std::set<uint64_t> keys;
    for (uint64_t legacy = 0; legacy < 16; ++legacy) {
      for (uint64_t render = 0; render < 16; ++render) {
        for (uint64_t desc = 0; desc < 16; ++desc) {
          keys.insert(dxvk::calcParticleSystemKey(legacy, render, desc));
        }
      }
    }
    expect(keys.size() == 16 * 16 * 16, "Small input hashes must not collide");
  }
}

int main() {
  testRenderMaterialSeparatesSystems();
  testNoCancellation();
  testSpread();
  if (g_failures != 0) {
    std::cerr << g_failures << " check(s) failed.\n";
    return 1;
  }
  std::cout << "test_particle_system_key passed.\n";
  return 0;
}
