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
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <unordered_map>

// The rules of the memory report (rtx_memory_report.h). They have no runtime dependencies, so their unit test runs
// without a device (tests/rtx/unit/test_memory_watch.cpp).

namespace dxvk {

  // Notices a cache that only ever grows. Times are in milliseconds.
  //
  // The lowest count of each interval is compared with that of the interval before, so a cache that fills and empties
  // with the scene raises nothing, and neither does one that grows while a level loads and then stays as it is.
  class GrowthWatch {
  public:
    static constexpr uint64_t kIntervalMs = 60000;
    static constexpr uint32_t kIntervals = 5;
    static constexpr uint64_t kLeastGrowth = 64;

    // Returns true when the count has grown in kIntervals intervals in a row, by at least kLeastGrowth in total.
    // Returns true again only once the count has doubled since.
    bool note(uint64_t nowMs, uint64_t count) {
      if (!m_started) {
        m_started = true;
        m_intervalStartMs = nowMs;
        m_lowest = count;
        return false;
      }
      m_lowest = std::min(m_lowest, count);
      if (nowMs - m_intervalStartMs < kIntervalMs) {
        return false;
      }

      const uint64_t lowest = m_lowest;
      m_intervalStartMs = nowMs;
      m_lowest = count;
      if (!m_hasPrevious || lowest <= m_previousLowest) {
        m_hasPrevious = true;
        m_previousLowest = lowest;
        m_growthStart = lowest;
        m_grownIntervals = 0;
        return false;
      }
      m_previousLowest = lowest;
      m_grownIntervals++;
      if (m_grownIntervals < kIntervals || lowest - m_growthStart < kLeastGrowth || lowest < m_nextReport) {
        return false;
      }
      m_nextReport = lowest * 2;
      return true;
    }

    // Entries added since the count last stayed the same or fell, and the minutes that took.
    uint64_t grownBy() const { return m_previousLowest - m_growthStart; }
    uint32_t grownMinutes() const { return uint32_t(m_grownIntervals * kIntervalMs / 60000); }

  private:
    uint64_t m_intervalStartMs = 0;
    uint64_t m_lowest = 0;
    uint64_t m_previousLowest = 0;
    uint64_t m_growthStart = 0;
    uint64_t m_nextReport = 0;
    uint32_t m_grownIntervals = 0;
    bool m_started = false;
    bool m_hasPrevious = false;
  };

  // Remembers when each object of a set was last in use. Every pass notes all objects, then calls endPass.
  template<typename Key>
  class UnusedTracker {
  public:
    // Returns for how long the object has not been in use. An object seen for the first time counts as just used.
    uint64_t note(const Key& key, bool isUsed, uint64_t nowMs) {
      const auto [entry, isNew] = m_entries.try_emplace(key, Entry { nowMs, m_pass });
      entry->second.pass = m_pass;
      if (isUsed) {
        entry->second.lastUsedMs = nowMs;
      }
      return nowMs - entry->second.lastUsedMs;
    }

    // Forgets the objects that the pass did not note, because they no longer exist.
    void endPass() {
      for (auto it = m_entries.begin(); it != m_entries.end(); ) {
        it = it->second.pass != m_pass ? m_entries.erase(it) : std::next(it);
      }
      m_pass++;
    }

    size_t size() const { return m_entries.size(); }

  private:
    struct Entry {
      uint64_t lastUsedMs;
      uint32_t pass;
    };

    std::unordered_map<Key, Entry> m_entries;
    uint32_t m_pass = 0;
  };

  // Walks an unordered container a few elements at a time, so that a look at a large cache does not cost a hitch.
  // The container may change between two calls. Elements then added or removed can be missed or counted, which is fine
  // for a report, but no element is seen twice.
  class BucketCursor {
  public:
    enum class Result : uint32_t {
      More,     // There are elements left. Call again.
      Done,     // The walk reached the end, and the next call starts a new one.
      Restart,  // The container was rehashed. Forget what this walk has summed up. The next call starts a new one.
    };

    // Calls visit(element) for whole buckets until at least maxElements were visited, and takes them off maxElements.
    template<typename Container, typename Visit>
    Result walk(Container& container, size_t& maxElements, const Visit& visit) {
      const size_t buckets = container.bucket_count();
      if (m_bucket != 0 && buckets != m_buckets) {
        m_bucket = 0;
        return Result::Restart;
      }
      m_buckets = buckets;
      // Empty buckets cost time too, so each counts as one element in eight.
      size_t skipped = 0;
      while (m_bucket < buckets && maxElements > 0) {
        size_t visited = 0;
        for (auto it = container.begin(m_bucket); it != container.end(m_bucket); ++it) {
          visit(*it);
          visited++;
        }
        m_bucket++;
        if (visited == 0 && ++skipped % 8 == 0) {
          visited = 1;
        }
        maxElements -= std::min(maxElements, visited);
      }
      if (m_bucket < buckets) {
        return Result::More;
      }
      m_bucket = 0;
      return Result::Done;
    }

  private:
    size_t m_bucket = 0;
    size_t m_buckets = 0;
  };

}
