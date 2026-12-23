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
#include <unordered_set>

// Rules for how long an opacity micromap request lives, kept free of Vulkan and instance types so they can be unit
// tested (tests/rtx/unit/test_omm_request_lifetime.cpp).
namespace OmmRequestLifetime {

  // What evicting a cache item does (idle trim and memory pressure).
  enum class Eviction : uint8_t {
    None,         // A waiting request holds no memory, so there is nothing to gain.
    RestartBake,  // The unfinished bake gives its memory back and the request keeps its place in the queue.
    Destroy
  };

  inline Eviction evictionFor(bool holdsMemory, bool inBakeQueue) {
    if (!inBakeQueue) {
      return Eviction::Destroy;
    }
    return holdsMemory ? Eviction::RestartBake : Eviction::None;
  }

  // Finds the instances that still count on a request that was dropped, a slice of the instance table per frame.
  // The table removes an entry by moving its last one into the gap. The walk runs from the end to the start, so a moved
  // entry has either been visited already or is still ahead, and none is missed.
  class LostRequestSweep {
  public:
    void add(uint64_t hash) {
      m_pending.insert(hash);
    }

    void clear() {
      m_pending.clear();
      m_active.clear();
      m_cursor = 0;
    }

    bool isIdle() const {
      return m_pending.empty() && m_active.empty();
    }

    // Visits at most maxVisits table entries.
    // hashAt(index) returns the hash the entry has requested, or 0 for none.
    // needsRequest(hash) returns whether nobody has asked for the hash again and it may be asked for.
    // Calls rerequest(index) for every entry that has to ask again.
    // Hashes added during a walk wait for the next one.
    template<typename HashAt, typename NeedsRequest, typename Rerequest>
    void advance(uint32_t tableSize, uint32_t maxVisits, HashAt hashAt, NeedsRequest needsRequest, Rerequest rerequest) {
      if (m_active.empty()) {
        for (const uint64_t hash : m_pending) {
          if (needsRequest(hash)) {
            m_active.insert(hash);
          }
        }
        m_pending.clear();
        m_cursor = tableSize;
        if (m_active.empty()) {
          return;
        }
      }

      m_cursor = std::min(m_cursor, tableSize);
      for (uint32_t visits = 0; visits < maxVisits && m_cursor > 0; visits++) {
        --m_cursor;
        const uint64_t hash = hashAt(m_cursor);
        if (hash != 0 && m_active.find(hash) != m_active.end() && needsRequest(hash)) {
          rerequest(m_cursor);
        }
      }
      if (m_cursor == 0) {
        m_active.clear();
      }
    }

  private:
    std::unordered_set<uint64_t> m_pending;
    std::unordered_set<uint64_t> m_active;
    uint32_t m_cursor = 0;
  };
}
