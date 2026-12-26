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

#include <algorithm>
#include <cstdint>

// The pressure level decision of rtx.vramBudget without device dependencies, shared with its unit test
// (tests/rtx/unit/test_memory_block_reuse.cpp).

namespace dxvk::vram_budget {

  // Returns the level demand asks for: the highest level whose threshold demandFrac reaches,
  // at most maxLevel.
  // The driver's usage alone does not raise it: usage above demand is free space inside memory blocks,
  // and lowering quality or releasing content mostly adds to that space instead of returning it.
  // thresholds[1..3] are the ascending Elevated, High and Critical fractions of the budget.
  inline uint32_t pressureTarget(double demandFrac, const float thresholds[4], uint32_t maxLevel) {
    uint32_t target = 0;
    for (uint32_t l = 1; l <= 3; l++) {
      if (demandFrac >= double(thresholds[l])) {
        target = l;
      }
    }
    return std::min(target, maxLevel);
  }

  // Returns true when the host is asked to release content. The level holds for a while after usage
  // falls, and without anything left to release the host would go on dropping content it needs.
  inline bool requestsHostRelease(uint32_t level, uint32_t signalLevel, uint64_t bytesToRelease) {
    return level >= signalLevel && bytesToRelease > 0;
  }

}
