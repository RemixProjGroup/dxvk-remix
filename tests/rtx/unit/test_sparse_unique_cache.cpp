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
// SparseUniqueCache: an index keeps its object until it is freed, a freed index is used again, and an object with a
// successor always sits right before it.

#include <cstdio>
#include <map>
#include <random>

#include "../../../src/dxvk/rtx_render/rtx_sparse_unique_cache.h"

namespace {
  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  // Without a default value, like a surface material.
  struct Item {
    explicit Item(int value_) : value(value_) { }
    bool operator==(const Item& other) const { return value == other.value; }
    int value;
  };
  struct ItemHash {
    // Few buckets, so equality decides.
    size_t operator()(const Item& item) const { return size_t(item.value % 7); }
  };
  using Cache = dxvk::SparseUniqueCache<Item, ItemHash>;

  // The successor of a value. It never equals a tracked value.
  Item successorOf(int value) {
    return Item(-1 - value);
  }

  void freedIndexIsUsedAgain() {
    Cache cache;
    const uint32_t a = cache.track(Item(1));
    const uint32_t b = cache.track(Item(2));
    expect(cache.freeAt(a), "an index in use is freed");
    expect(!cache.freeAt(a), "an index is freed only once");
    expect(cache.getActiveCount() == 1 && cache.getTotalCount() == 2, "the freed index no longer counts as active");
    uint32_t found = 0;
    expect(!cache.find(Item(1), found), "a freed object is not found");
    expect(cache.find(Item(2), found) && found == b, "the other object keeps its index");
    expect(cache.track(Item(3)) == a, "a new object takes the freed index");
    expect(cache.track(Item(1)) == 2, "a freed object that returns gets a new index");
    expect(!cache.getObjectTable().empty() && cache.getObjectTable()[a] == Item(3), "the table holds the new object");
  }

  void staleObjectDoesNotFreeItsNewIndex() {
    Cache cache;
    const uint32_t a = cache.track(Item(1));
    const uint32_t b = cache.track(Item(2));
    cache.freeAt(a);
    cache.freeAt(b);
    // Item 2 returns at the index of item 1, while the free index of item 2 still holds a copy of it.
    expect(cache.track(Item(2)) == a, "the longest free index is used first");
    expect(!cache.freeAt(b), "a free index that holds a copy of an object in use stays free");
    uint32_t found = 0;
    expect(cache.find(Item(2), found) && found == a, "the object in use is still found");
  }

  void pairsStayTogether() {
    Cache cache;
    const uint32_t single = cache.track(Item(1));
    const uint32_t pair = cache.trackWithSuccessor(Item(10), successorOf(10));
    expect(!cache.freeAt(pair + 1), "a successor is not freed on its own");
    expect(cache.freeAt(pair), "a pair is freed by its first index");
    expect(cache.getActiveCount() == 1, "both indices of a freed pair no longer count as active");
    expect(cache.track(Item(2)) == 3, "a single object does not split a freed pair");
    cache.freeAt(single);
    expect(cache.trackWithSuccessor(Item(11), successorOf(11)) == pair, "a new pair takes the freed pair");
    expect(cache.getObjectTable()[pair + 1] == successorOf(11), "the new successor follows its object");
    expect(cache.trackWithSuccessor(Item(12), successorOf(12)) == 4, "a pair does not take a freed single index");
    cache.clear();
    expect(cache.getActiveCount() == 0 && cache.getTotalCount() == 0, "clear empties the cache");
    expect(cache.trackWithSuccessor(Item(12), successorOf(12)) == 0, "clear forgets the free indices");
  }

  // Compares the cache with a plain map over many random steps.
  void randomStepsMatchAMap() {
    Cache cache;
    std::map<int, uint32_t> indices;
    std::mt19937 random(1);
    for (int step = 0; step < 200000; ++step) {
      const int value = int(random() % 300);
      const bool isPair = value % 3 == 0;
      const auto known = indices.find(value);
      if (random() % 2 == 0) {
        const uint32_t index = isPair ? cache.trackWithSuccessor(Item(value), successorOf(value)) : cache.track(Item(value));
        if (known != indices.end()) {
          expect(index == known->second, "a known object keeps its index");
        } else {
          indices[value] = index;
        }
      } else if (known != indices.end()) {
        expect(cache.freeAt(known->second), "a known object can be freed");
        indices.erase(known);
      }
      if (step % 1000 == 0 || g_failures != 0) {
        size_t active = 0;
        for (const auto& [item, index] : indices) {
          expect(cache.getObjectTable()[index] == Item(item), "every index holds its object");
          expect(item % 3 != 0 || cache.getObjectTable()[index + 1] == successorOf(item), "every successor is in place");
          active += item % 3 == 0 ? 2 : 1;
        }
        expect(cache.getActiveCount() == active, "the active count matches");
      }
      if (g_failures != 0) {
        return;
      }
    }
    expect(cache.getTotalCount() <= 400, "the table stays as large as the most objects at one time");
  }
}

int main() {
  freedIndexIsUsedAgain();
  staleObjectDoesNotFreeItsNewIndex();
  pairsStayTogether();
  randomStepsMatchAMap();
  if (g_failures == 0) {
    std::printf("All sparse unique cache checks passed.\n");
  }
  return g_failures == 0 ? 0 : 1;
}
