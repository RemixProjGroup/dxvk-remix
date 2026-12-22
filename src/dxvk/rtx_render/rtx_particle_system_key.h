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
#pragma once

#include <cstdint>

namespace dxvk {

  // The key of a GPU particle system in RtxParticleSystemManager.
  // Emitters share a system only when the game draw's material, the material the particles render with
  // and the particle description all match. Two USD replacement prims on one game draw with different
  // particle materials therefore get a system each.
  // The inputs are mixed in order, so equal hashes in two slots do not cancel each other out.
  inline uint64_t calcParticleSystemKey(uint64_t legacyMaterialHash, uint64_t renderMaterialHash, uint64_t descHash) {
    // MurmurHash3's 64-bit finalizer.
    const auto mix = [](uint64_t x) {
      x ^= x >> 33;
      x *= 0xff51afd7ed558ccdull;
      x ^= x >> 33;
      x *= 0xc4ceb9fe1a85ec53ull;
      x ^= x >> 33;
      return x;
    };
    uint64_t key = mix(legacyMaterialHash + 0x9e3779b97f4a7c15ull);
    key = mix(key ^ renderMaterialHash);
    key = mix(key ^ descHash);
    return key;
  }

}
