// The containers that are filled and cleared every frame (util_fast_cache.h): NodePool, fast_frame_map and
// fast_frame_table.

#include <cstdint>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../../../src/util/util_fast_cache.h"

namespace {
  using namespace dxvk;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  void testPool() {
    NodePool pool;
    std::set<void*> nodes;
    for (int i = 0; i < 1000; ++i) {
      nodes.insert(pool.take(40));
    }
    require(nodes.size() == 1000 && nodes.count(nullptr) == 0, "Every taken node is its own memory.");
    require(pool.take(48) == nullptr, "A pool holds nodes of one size.");
    require(pool.holds(40) && !pool.holds(48), "A pool knows the size of its nodes.");
    for (void* pNode : nodes) {
      pool.put(pNode);
    }
    for (int i = 0; i < 1000; ++i) {
      require(nodes.count(pool.take(40)) == 1, "Freed nodes are taken again before new memory is.");
    }
  }

  void testAlignment() {
    NodePool pool;
    for (int i = 0; i < 600; ++i) {
      require(reinterpret_cast<uintptr_t>(pool.take(24)) % alignof(void*) == 0, "Nodes are aligned.");
    }
  }

  // Two maps that trade places every frame, as the capture's current and last draws do.
  void testFrames() {
    fast_frame_map<std::shared_ptr<int>> current;
    fast_frame_map<std::shared_ptr<int>> previous;
    std::weak_ptr<int> watched;
    for (uint64_t frame = 0; frame < 50; ++frame) {
      for (uint64_t key = 0; key < 700; ++key) {
        const auto [entry, added] = current.emplace(key * 0x9E3779B97F4A7C15ull, std::make_shared<int>(int(frame * 1000 + key)));
        require(added, "A cleared map holds none of its former keys.");
      }
      require(current.size() == 700, "Every key has its own entry.");
      if (frame > 0) {
        for (uint64_t key = 0; key < 700; ++key) {
          const auto found = previous.find(key * 0x9E3779B97F4A7C15ull);
          require(found != previous.end() && *found->second == int((frame - 1) * 1000 + key), "The last frame's entries keep their values.");
        }
        previous.erase(previous.begin());
      }
      previous.swap(current);
      if (frame == 48) {
        watched = previous.begin()->second;
      }
      current.clear();
    }
    require(watched.expired(), "A cleared map destroys its values.");

    fast_frame_map<std::shared_ptr<int>> copy = previous;
    previous.clear();
    require(copy.size() == 700 && *copy.find(0)->second == 49000, "A copy outlives the map it was made from.");
    fast_frame_map<std::shared_ptr<int>> moved = std::move(copy);
    copy = {};
    require(moved.size() == 700 && moved.count(0x9E3779B97F4A7C15ull) == 1, "A moved map outlives the map it was moved from.");
  }

  void testSet() {
    fast_frame_set set;
    for (int frame = 0; frame < 3; ++frame) {
      for (uint64_t key = 1; key <= 300; ++key) {
        set.insert(key);
        set.insert(key);
      }
      require(set.size() == 300 && set.count(300) == 1 && set.count(301) == 0, "A set holds each key once.");
      set.clear();
      require(set.empty(), "A cleared set is empty.");
    }
  }

  void testTable() {
    fast_frame_table<uint32_t> table;
    require(table.find(1) == nullptr && table.size() == 0, "A new table is empty.");
    for (uint32_t frame = 0; frame < 20; ++frame) {
      // Keys that share their low bits lie next to each other, and one is 0.
      for (uint32_t i = 0; i < 1500; ++i) {
        const uint64_t key = i % 3 == 0 ? uint64_t(i) << 40 : i * 0x9E3779B97F4A7C15ull;
        require(table.find(key) == nullptr, "A cleared table holds none of its former keys.");
        require(table.emplace(key, frame + i) == frame + i, "A new key gets the value.");
        require(table.emplace(key, 7) == frame + i, "A known key keeps its value.");
      }
      require(table.size() == 1500, "Every key has its own entry.");
      for (uint32_t i = 0; i < 1500; ++i) {
        const uint64_t key = i % 3 == 0 ? uint64_t(i) << 40 : i * 0x9E3779B97F4A7C15ull;
        const uint32_t* pValue = table.find(key);
        require(pValue != nullptr && *pValue == frame + i, "Entries keep their values while the table grows.");
      }
      ++table[0];
      require(*table.find(0) == frame + 1, "A value can be changed in place.");
      require(table[12345]++ == 0 && table[12345] == 1, "A new key counts from zero.");
      table.clear();
      require(table.size() == 0 && table.find(0) == nullptr, "A cleared table is empty.");
    }
  }
}

int main() {
  try {
    testPool();
    testAlignment();
    testFrames();
    testSet();
    testTable();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return -1;
  }
  std::cout << "Frame containers OK" << std::endl;
  return 0;
}
