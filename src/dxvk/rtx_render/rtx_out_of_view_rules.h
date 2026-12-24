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
#include <deque>
#include <functional>
#include <iterator>
#include <list>
#include <optional>
#include <unordered_map>
#include <utility>

#include "rtx_derived_texture_cache.h"

// The rules of rtx.memory.keepOutOfView (rtx_out_of_view_memory.h). They have no runtime dependencies, so their unit
// test runs without a device (tests/rtx/unit/test_out_of_view_rules.cpp). Times are in milliseconds.

namespace dxvk {

  // What was used this recently counts as in use and never goes.
  constexpr uint64_t kOutOfViewWaitMs = 10000;

  // Objects in the order of their last use, the longest unused first.
  // Those that nothing has used for a while are "due": they may go when memory runs short.
  //
  // Not thread safe. No call walks the whole list, apart from clear.
  template<typename Key>
  class LastUseList {
  public:
    struct Item {
      Key key;
      uint64_t lastUsedMs = 0;
      uint64_t bytes = 0;  // Known once the item is due.
      bool isDue = false;
    };
    // Stays valid until the item is erased.
    using Handle = typename std::list<Item>::iterator;

    LastUseList() = default;
    LastUseList(const LastUseList&) = delete;
    LastUseList& operator=(const LastUseList&) = delete;

    Handle add(const Key& key, uint64_t nowMs) {
      const Handle item = m_items.insert(m_items.end(), Item { key, nowMs });
      if (m_firstNotDue == m_items.end()) {
        m_firstNotDue = item;
      }
      return item;
    }

    void touch(Handle item, uint64_t nowMs) {
      leaveDue(item);
      m_items.splice(m_items.end(), m_items, item);
      item->lastUsedMs = nowMs;
      if (m_firstNotDue == m_items.end()) {
        m_firstNotDue = item;
      }
    }

    // Returns the item after it.
    Handle erase(Handle item) {
      leaveDue(item);
      return m_items.erase(item);
    }

    void clear() {
      m_items.clear();
      m_firstNotDue = m_items.end();
      m_dueBytes = 0;
      m_dueCount = 0;
    }

    // Makes every item due that nothing has used for waitMs. Call once per frame, with the clock of add and touch.
    // bytesOf(key) returns the memory that goes when the item goes.
    template<typename BytesOf>
    void update(uint64_t nowMs, uint64_t waitMs, const BytesOf& bytesOf) {
      // A longer wait than before takes back the items that are due too early by it.
      while (waitMs > m_waitMs && m_firstNotDue != m_items.begin() && nowMs - std::prev(m_firstNotDue)->lastUsedMs < waitMs) {
        --m_firstNotDue;
        takeBack(*m_firstNotDue);
      }
      m_waitMs = waitMs;
      for (; m_firstNotDue != m_items.end() && nowMs - m_firstNotDue->lastUsedMs >= waitMs; ++m_firstNotDue) {
        m_firstNotDue->isDue = true;
        m_firstNotDue->bytes = bytesOf(m_firstNotDue->key);
        m_dueBytes += m_firstNotDue->bytes;
        m_dueCount++;
      }
    }

    Handle begin() { return m_items.begin(); }
    Handle end() { return m_items.end(); }
    size_t size() const { return m_items.size(); }

    bool hasDue() const { return m_dueCount != 0; }
    size_t dueCount() const { return m_dueCount; }
    uint64_t dueBytes() const { return m_dueBytes; }
    // The age of the longest unused item that is due, or 0 when none is.
    uint64_t oldestDueAgeMs(uint64_t nowMs) const { return hasDue() ? nowMs - m_items.front().lastUsedMs : 0; }

  private:
    void takeBack(Item& item) {
      item.isDue = false;
      m_dueBytes -= item.bytes;
      m_dueCount--;
    }

    void leaveDue(Handle item) {
      if (item == m_firstNotDue) {
        ++m_firstNotDue;
      } else if (item->isDue) {
        takeBack(*item);
      }
    }

    std::list<Item> m_items;                // The due items form the front.
    Handle m_firstNotDue = m_items.end();
    uint64_t m_waitMs = 0;
    uint64_t m_dueBytes = 0;
    size_t m_dueCount = 0;
  };

  // Counts what was dropped and had to be made again soon after. Every return makes the cache wait longer before it
  // drops something (ReturnBackoff), so it cannot throw away and make the same things over and over.
  template<typename Key>
  class ReturnCounter {
  public:
    static constexpr uint64_t kReturnWindowMs = 60000;
    static constexpr uint32_t kMaxWaitScale = 8;

    void noteDropped(const Key& key, uint64_t bytes, uint64_t nowMs) {
      forgetOld(nowMs);
      m_dropped[key] = Drop { nowMs, bytes };
      m_order.emplace_back(nowMs, key);
      m_drops++;
    }

    // Returns true when the object went less than kReturnWindowMs ago.
    bool noteMade(const Key& key, uint64_t nowMs) {
      const auto dropped = m_dropped.find(key);
      if (dropped == m_dropped.end()) {
        return false;
      }
      const bool isReturn = nowMs - dropped->second.timeMs <= kReturnWindowMs;
      if (isReturn) {
        m_returns++;
        m_returnedBytes += dropped->second.bytes;
        m_backoff.noteReturn(nowMs);
      }
      m_dropped.erase(dropped);
      return isReturn;
    }

    uint64_t drops() const { return m_drops; }
    uint64_t returns() const { return m_returns; }
    uint64_t returnedBytes() const { return m_returnedBytes; }

    // How long an unused object stays now. The wait is the shortest one while even what is in use hardly fits
    // (isPressing), so that nothing on screen pays much for what is only kept.
    uint64_t waitMs(uint64_t nowMs, bool isPressing) const {
      return kOutOfViewWaitMs * (isPressing ? 1 : m_backoff.scale(nowMs));
    }

  private:
    struct Drop {
      uint64_t timeMs = 0;
      uint64_t bytes = 0;
    };

    void forgetOld(uint64_t nowMs) {
      while (!m_order.empty() && nowMs - m_order.front().first > kReturnWindowMs) {
        const auto dropped = m_dropped.find(m_order.front().second);
        // An object that went again since then has a later entry.
        if (dropped != m_dropped.end() && dropped->second.timeMs == m_order.front().first) {
          m_dropped.erase(dropped);
        }
        m_order.pop_front();
      }
    }

    std::unordered_map<Key, Drop> m_dropped;
    std::deque<std::pair<uint64_t, Key>> m_order;
    uint64_t m_drops = 0;
    uint64_t m_returns = 0;
    uint64_t m_returnedBytes = 0;
    ReturnBackoff m_backoff { kMaxWaitScale };
  };

  // Objects that a cache set aside because nothing uses them now, until something needs the same content again.
  // The key says what the content is. The objects of one group can go together, for example when their source is gone.
  //
  // Not thread safe. A release function gets the object right before it goes.
  template<typename Key, typename Object, typename KeyHash = std::hash<Key>>
  class KeptObjects {
  public:
    struct Kept {
      Object object;
      uint64_t group = 0;
      typename LastUseList<Key>::Handle lastUse;
    };
    using Map = std::unordered_map<Key, Kept, KeyHash>;

    const Map& objects() const { return m_objects; }
    LastUseList<Key>& order() { return m_order; }
    bool contains(const Key& key) const { return m_objects.find(key) != m_objects.end(); }

    // No object with this key may be kept yet. Group 0 is no group.
    void keep(const Key& key, uint64_t group, Object&& object, uint64_t nowMs) {
      m_objects.emplace(key, Kept { std::move(object), group, m_order.add(key, nowMs) });
      if (group != 0) {
        m_groups.emplace(group, key);
      }
    }

    std::optional<Object> take(const Key& key) {
      const auto kept = m_objects.find(key);
      if (kept == m_objects.end()) {
        return std::nullopt;
      }
      std::optional<Object> object = std::move(kept->second.object);
      remove(kept);
      return object;
    }

    template<typename Release>
    void drop(const Key& key, const Release& release) {
      const auto kept = m_objects.find(key);
      if (kept != m_objects.end()) {
        release(kept->second.object);
        remove(kept);
      }
    }

    template<typename Release>
    void dropGroup(uint64_t group, const Release& release) {
      for (auto member = m_groups.find(group); member != m_groups.end(); member = m_groups.find(group)) {
        // A copy, because the member goes first.
        const Key key = member->second;
        drop(key, release);
      }
    }

    template<typename Release>
    void dropAllGroups(const Release& release) {
      while (!m_groups.empty()) {
        dropGroup(m_groups.begin()->first, release);
      }
    }

    template<typename Release>
    void dropAll(const Release& release) {
      for (auto& [key, kept] : m_objects) {
        release(kept.object);
      }
      clear();
    }

    void clear() {
      m_objects.clear();
      m_groups.clear();
      m_order.clear();
    }

  private:
    void remove(typename Map::iterator kept) {
      const auto members = m_groups.equal_range(kept->second.group);
      for (auto member = members.first; member != members.second; ++member) {
        if (member->second == kept->first) {
          m_groups.erase(member);
          break;
        }
      }
      m_order.erase(kept->second.lastUse);
      m_objects.erase(kept);
    }

    Map m_objects;
    std::unordered_multimap<uint64_t, Key> m_groups;
    LastUseList<Key> m_order;
  };

  // Says when something that is only kept has to go, and how much of it.
  //
  // Dropping starts when the memory in use reaches the upper line and stops below the lower one, so it does not swing
  // around one line. All caches share the amount, and the longest unused goes first, whichever cache it is in.
  class OutOfViewBudget {
  public:
    enum Kind : uint32_t {
      Textures,
      Micromaps,
      DrawnGeometry,     // Geometry of draws, DrawCallCache::getKept.
      RetainedGeometry,  // Geometry of retained instances, RetainedScene::m_geometry.
      HiddenDraws,       // Hidden retained instances drawn through the draw call cache.
      KindCount
    };

    struct Demand {
      uint64_t bytes = 0;       // Memory in use, with what is only kept.
      uint64_t startBytes = 0;
      uint64_t stopBytes = 0;
      bool isNew = false;       // The figure was read again, so it shows what went before.
      bool isShort = false;     // An allocation did not fit.
    };

    // What an allocation that did not fit makes room for at least.
    static constexpr uint64_t kShortBytes = uint64_t(256) << 20;

    // Once per frame.
    void update(uint32_t frame, const Demand& demand) {
      m_frame = frame;
      if (demand.isShort || demand.bytes >= demand.startBytes) {
        m_isTight = true;
      } else if (demand.bytes < demand.stopBytes) {
        m_isTight = false;
      }
      if (!m_isTight) {
        m_left = 0;
      } else if (demand.isNew && frame - m_lastDropFrame >= kSettleFrames) {
        m_left = std::max(demand.bytes - std::min(demand.bytes, demand.stopBytes), demand.isShort ? kShortBytes : 0);
      }
    }

    // Once per frame and kind.
    void setDue(Kind kind, uint64_t bytes, uint64_t oldestAgeMs) { m_due[kind] = Due { bytes, oldestAgeMs, m_frame }; }

    // Asks whether something of this kind may go that nothing has used for ageMs. The caller then has to drop it.
    bool mayDrop(Kind kind, uint64_t ageMs, uint64_t bytes) {
      if (m_left == 0) {
        return false;
      }
      for (uint32_t other = 0; other < KindCount; other++) {
        if (other != kind && dueBytes(Kind(other)) != 0 && m_due[other].oldestAgeMs > ageMs + kAgeSlackMs) {
          return false;
        }
      }
      m_left -= std::min(m_left, bytes);
      m_lastDropFrame = m_frame;
      return true;
    }

    bool isTight() const { return m_isTight; }

    // What may go when memory runs short. It counts as free for everything that is in use.
    uint64_t dueBytes(Kind kind) const { return m_frame - m_due[kind].frame <= kForgetFrames ? m_due[kind].bytes : 0; }
    uint64_t dueBytes() const {
      uint64_t total = 0;
      for (uint32_t kind = 0; kind < KindCount; kind++) {
        total += dueBytes(Kind(kind));
      }
      return total;
    }

  private:
    // Dropped memory is free only after the frames that use it are done.
    static constexpr uint32_t kSettleFrames = 8;
    // A cache lets others go first only when theirs is unused for this much longer, so the caches do not wait for each
    // other over a few milliseconds.
    static constexpr uint64_t kAgeSlackMs = 2000;
    // The figures of a cache that no longer reports are left out after this many frames.
    static constexpr uint32_t kForgetFrames = 60;

    struct Due {
      uint64_t bytes = 0;
      uint64_t oldestAgeMs = 0;
      uint32_t frame = 0;
    };

    Due m_due[KindCount];
    uint32_t m_frame = 0;
    uint32_t m_lastDropFrame = 0;
    uint64_t m_left = 0;
    bool m_isTight = false;
  };

}
