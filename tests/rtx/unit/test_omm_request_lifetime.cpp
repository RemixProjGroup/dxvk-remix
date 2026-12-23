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
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <unordered_set>
#include <vector>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_omm_request_lifetime.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_omm_request_lifetime.log");
}

namespace {
  using namespace OmmRequestLifetime;

  void check(bool condition, const char* message) {
    if (!condition) {
      throw dxvk::DxvkError(message);
    }
  }

  void testEviction() {
    check(evictionFor(false, true) == Eviction::None, "a waiting request without memory is kept");
    check(evictionFor(true, true) == Eviction::RestartBake, "a partly baked item gives its memory back and stays queued");
    check(evictionFor(true, false) == Eviction::Destroy, "a built micromap is destroyed");
    check(evictionFor(false, false) == Eviction::Destroy, "an item outside the queue is never kept without memory");
  }

  // A stand-in for the instance table: each entry has an id and the hash it asked for.
  struct Entry {
    uint32_t id;
    uint64_t hash;
  };

  struct Scene {
    std::vector<Entry> table;
    std::unordered_set<uint64_t> unwanted;  // cached or blacklisted hashes
    std::vector<uint32_t> asked;
    uint32_t visits = 0;

    void advance(LostRequestSweep& sweep, uint32_t maxVisits) {
      sweep.advance(uint32_t(table.size()), maxVisits,
        [&](uint32_t i) { visits++; return table.at(i).hash; },
        [&](uint64_t hash) { return unwanted.count(hash) == 0; },
        [&](uint32_t i) { asked.push_back(table.at(i).id); });
    }

    bool hasAsked(uint32_t id) const {
      return std::find(asked.begin(), asked.end(), id) != asked.end();
    }

    // As InstanceManager::garbageCollection does.
    void remove(size_t index) {
      std::swap(table[index], table.back());
      table.pop_back();
    }
  };

  void testAllSharersAsk() {
    Scene scene;
    scene.table = { { 0, 7 }, { 1, 8 }, { 2, 7 }, { 3, 0 }, { 4, 7 } };
    LostRequestSweep sweep;
    scene.advance(sweep, 16);
    check(scene.visits == 0, "nothing is visited while no request was lost");
    sweep.add(7);
    sweep.add(0);
    scene.advance(sweep, 16);
    check(scene.asked.size() == 3 && !scene.hasAsked(1) && !scene.hasAsked(3), "exactly the surfaces that share the lost request ask again");
    check(sweep.isIdle(), "a finished walk leaves nothing behind");
    scene.advance(sweep, 16);
    check(scene.asked.size() == 3, "a lost request is asked for once");
  }

  void testUnwantedHashes() {
    Scene scene;
    scene.table = { { 0, 7 }, { 1, 8 } };
    scene.unwanted = { 7 };
    LostRequestSweep sweep;
    sweep.add(7);
    scene.advance(sweep, 16);
    check(scene.visits == 0 && sweep.isIdle(), "a blacklisted hash starts no walk");

    // Another surface asks for the hash while the walk is under way.
    sweep.add(8);
    scene.table = { { 0, 8 }, { 1, 9 } };
    scene.advance(sweep, 1);
    scene.unwanted.insert(8);
    scene.advance(sweep, 1);
    check(scene.asked.empty(), "a hash that is cached again is not asked for");
  }

  void testSliceAndLateLoss() {
    Scene scene;
    for (uint32_t i = 0; i < 100; i++) {
      scene.table.push_back({ i, i < 50 ? 7u : 8u });
    }
    LostRequestSweep sweep;
    sweep.add(7);
    scene.advance(sweep, 10);
    check(scene.visits == 10, "a frame visits at most its share of the table");
    sweep.add(8);
    for (uint32_t i = 0; i < 9; i++) {
      scene.advance(sweep, 10);
    }
    check(scene.asked.size() == 50, "the first walk covers the whole table");
    check(!sweep.isIdle(), "a hash lost during a walk waits for the next one");
    for (uint32_t i = 0; i < 10; i++) {
      scene.advance(sweep, 10);
    }
    check(scene.asked.size() == 100 && sweep.isIdle(), "the next walk covers it");
  }

  // Surfaces come and go while the walk is spread over frames. Every one that stays must be found.
  void testTableChangesDuringWalk() {
    for (uint32_t seed = 1; seed < 200; seed++) {
      uint32_t state = seed;
      const auto random = [&](uint32_t limit) {
        state = state * 1664525u + 1013904223u;
        return (state >> 8) % limit;
      };
      Scene scene;
      for (uint32_t i = 0; i < 300; i++) {
        scene.table.push_back({ i, 7 });
      }
      LostRequestSweep sweep;
      sweep.add(7);
      uint32_t nextId = 300;
      while (!sweep.isIdle()) {
        scene.advance(sweep, 16);
        for (uint32_t i = random(8); i > 0 && !scene.table.empty(); i--) {
          scene.remove(random(uint32_t(scene.table.size())));
        }
        for (uint32_t i = random(4); i > 0; i--) {
          scene.table.push_back({ nextId++, 0 });
        }
      }
      for (const Entry& entry : scene.table) {
        check(entry.id >= 300 || scene.hasAsked(entry.id), "a surface that stays in the table is never missed");
      }
    }

    Scene scene;
    scene.table = { { 0, 7 }, { 1, 7 }, { 2, 7 } };
    LostRequestSweep sweep;
    sweep.add(7);
    scene.advance(sweep, 1);
    scene.table.clear();
    scene.advance(sweep, 1);
    check(sweep.isIdle(), "an emptied table ends the walk");
  }
}

int main() {
  try {
    testEviction();
    testAllSharersAsk();
    testUnwantedHashes();
    testSliceAndLateLoss();
    testTableChangesDuringWalk();
    std::cout << "All passed\n";
  } catch (const dxvk::DxvkError& error) {
    std::cerr << error.message() << std::endl;
    return 1;
  }

  return 0;
}
