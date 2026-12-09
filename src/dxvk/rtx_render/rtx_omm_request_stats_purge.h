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

// Purge of the opacity micromap request filter's statistics table (OpacityMicromapManager::m_ommBuildRequestStatistics).
// An entry is otherwise erased only when its request passes the filter. A hash whose instances are destroyed first
// (a batch rebuilt with new geometry, a mesh sent again) would stay for good, and once
// rtx.opacityMicromap.buildRequests.maxRequests entries have piled up every new request is refused: no micromap is
// baked for the rest of the session.
namespace OmmRequestStatsPurge {
  // The purge runs every kPurgeEveryTicks traced frames ...
  constexpr uint32_t kPurgeEveryTicks = 256;
  // ... and drops the entries no candidate has asked for in more than kMaxIdleTicks traced frames.
  constexpr uint32_t kMaxIdleTicks = 600;

  inline bool isDue(uint32_t tick) {
    return (tick % kPurgeEveryTicks) == 0;
  }

  // True when an entry last asked for at lastSeenTick is stale at tick. Unsigned arithmetic, so a tick that has
  // wrapped around still measures the idle time correctly.
  inline bool isStale(uint32_t tick, uint32_t lastSeenTick, uint32_t maxIdleTicks = kMaxIdleTicks) {
    return tick - lastSeenTick > maxIdleTicks;
  }

  // Erases the stale entries of a map whose values have a uint32_t lastSeenTick. Returns how many were erased.
  template<typename Map>
  uint32_t purge(Map& table, uint32_t tick, uint32_t maxIdleTicks = kMaxIdleTicks) {
    uint32_t purged = 0;
    for (auto it = table.begin(); it != table.end();) {
      if (isStale(tick, it->second.lastSeenTick, maxIdleTicks)) {
        it = table.erase(it);
        ++purged;
      } else {
        ++it;
      }
    }
    return purged;
  }
}
