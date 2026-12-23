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
#include <utility>
#include <vector>

namespace dxvk {

  // The rules by which DerivedTextureCache lets go of an entry. Times are in milliseconds.
  struct DerivedTexturePolicy {
    // Above this many entries, the longest unused ones go.
    size_t maxEntries = 1024;
    // False when the value only refers to the source's memory, as a second view does. It then goes together with the
    // source, and low memory is no reason to drop it, because that would free nothing.
    bool ownsMemory = true;
    // How long an entry without a source stays after its last use. The application may load the same content again.
    uint64_t keepAfterReleaseMs = 30000;
    // The most entries without a source. A texture that gets new content in every frame leaves one behind each time.
    size_t maxWithoutSource = 64;
    // An entry with a source that was used in this time never goes, also when there are too many or memory is low.
    uint64_t minIdleMs = 10000;
    // The most entries with a source that one sweep drops, so a returning view does not make them again in one burst.
    size_t maxDropsPerSweep = 8;
    // An entry made again this soon after it was dropped counts as a return, and doubles the times above.
    uint64_t returnWindowMs = 60000;
    uint32_t maxKeepScale = 8;
  };

  // Holds what Remix makes out of the application's textures (repacked maps, second views), by key.
  //
  // An entry that is only out of view stays: its source still exists and it can come back at any moment. An entry whose
  // source the application released gives up the source at once and stays itself for a while. The rest goes only when
  // there are too many entries or memory is low, the longest unused first and a few at a time.
  //
  // Not thread safe. Source is a reference that keeps the application's texture alive, and Source() holds nothing.
  template<typename Key, typename Source, typename Value>
  class DerivedTextureCache {
  public:
    explicit DerivedTextureCache(const DerivedTexturePolicy& policy = DerivedTexturePolicy())
      : m_policy(policy) { }

    // The value of key, or null. source replaces the entry's source, which may be gone.
    Value* find(const Key& key, const Source& source, const uint64_t nowMs) {
      const auto entry = m_entries.find(key);
      if (entry == m_entries.end()) {
        return nullptr;
      }
      entry->second.source = source;
      entry->second.hasSource = true;
      entry->second.lastUsedMs = nowMs;
      return &entry->second.value;
    }

    // Adds or replaces the value of key.
    Value& insert(const Key& key, const Source& source, Value value, const uint64_t nowMs) {
      const auto dropped = m_dropped.find(key);
      if (dropped != m_dropped.end()) {
        if (nowMs - dropped->second <= m_policy.returnWindowMs) {
          ++m_returns;
          m_keepScale = std::min(m_keepScale * 2, m_policy.maxKeepScale);
        }
        m_dropped.erase(dropped);
      }
      Entry& entry = m_entries[key];
      entry.source = source;
      entry.hasSource = true;
      entry.value = std::move(value);
      entry.lastUsedMs = nowMs;
      return entry.value;
    }

    // isGone(key, source) says whether the application released source or put other content into it.
    // onDrop(value) runs for every value that leaves the cache.
    template<typename IsGone, typename OnDrop>
    void sweep(const uint64_t nowMs, const bool lowMemory, const IsGone& isGone, const OnDrop& onDrop) {
      for (auto it = m_dropped.begin(); it != m_dropped.end(); ) {
        it = nowMs - it->second > m_policy.returnWindowMs ? m_dropped.erase(it) : std::next(it);
      }

      const uint64_t minIdleMs = m_policy.minIdleMs * m_keepScale;
      const uint64_t keepMs = lowMemory ? minIdleMs : m_policy.keepAfterReleaseMs * m_keepScale;
      size_t withoutSource = 0;
      m_candidates.clear();
      for (auto it = m_entries.begin(); it != m_entries.end(); ) {
        Entry& entry = it->second;
        if (entry.hasSource && isGone(it->first, entry.source)) {
          if (!m_policy.ownsMemory) {
            ++m_drops;
            onDrop(entry.value);
            it = m_entries.erase(it);
            continue;
          }
          entry.source = Source();
          entry.hasSource = false;
        }
        withoutSource += entry.hasSource ? 0 : 1;
        if (!entry.hasSource || nowMs - entry.lastUsedMs >= minIdleMs) {
          m_candidates.push_back({ entry.lastUsedMs, entry.hasSource, it->first });
        }
        ++it;
      }

      // Entries without a source go first, then the longest unused.
      std::sort(m_candidates.begin(), m_candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.hasSource != b.hasSource ? !a.hasSource : a.lastUsedMs < b.lastUsedMs;
      });
      size_t left = m_policy.maxDropsPerSweep;
      for (const Candidate& candidate : m_candidates) {
        if (candidate.hasSource) {
          if (left == 0 || (m_entries.size() <= m_policy.maxEntries && !(lowMemory && m_policy.ownsMemory))) {
            break;
          }
          --left;
        } else {
          if (nowMs - candidate.lastUsedMs < keepMs && withoutSource <= m_policy.maxWithoutSource) {
            continue;
          }
          --withoutSource;
        }
        const auto entry = m_entries.find(candidate.key);
        ++m_drops;
        m_dropped[candidate.key] = nowMs;
        onDrop(entry->second.value);
        m_entries.erase(entry);
      }
    }

    size_t size() const { return m_entries.size(); }
    // Entries dropped so far, and how many of them were made again soon after. Returns that keep rising mean thrashing.
    uint64_t drops() const { return m_drops; }
    uint64_t returns() const { return m_returns; }
    uint32_t keepScale() const { return m_keepScale; }

  private:
    struct Entry {
      Source source = Source();
      bool hasSource = false;
      Value value = Value();
      uint64_t lastUsedMs = 0;
    };

    struct Candidate {
      uint64_t lastUsedMs;
      bool hasSource;
      Key key;
    };

    DerivedTexturePolicy m_policy;
    std::unordered_map<Key, Entry> m_entries;
    std::unordered_map<Key, uint64_t> m_dropped;  // When a key was dropped, for returnWindowMs.
    std::vector<Candidate> m_candidates;
    uint64_t m_drops = 0;
    uint64_t m_returns = 0;
    uint32_t m_keepScale = 1;
  };

}
