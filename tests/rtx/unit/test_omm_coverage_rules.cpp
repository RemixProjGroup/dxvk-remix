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
#include <deque>
#include <iostream>
#include <vector>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_omm_coverage_rules.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_omm_coverage_rules.log");
}

namespace {
  using namespace OmmCoverageRules;

  void check(bool condition, const char* message) {
    if (!condition) {
      throw dxvk::DxvkError(message);
    }
  }

  void testTapBound() {
    check(maxTapsPerMicroTriangle(5, 8) == 9, "a micro-triangle under one texel takes at most 3x3 taps");
    check(maxTapsPerMicroTriangle(8, 8) == 9, "at the wanted level a micro-triangle edge is one texel");
    check(maxTapsPerMicroTriangle(9, 8) == 16, "one level coarser doubles the edge");
    check(maxTapsPerMicroTriangle(10, 8) == 36, "two levels coarser quadruples the edge");
    check(maxTapsPerMicroTriangle(11, 8) == 100, "three levels coarser exceeds the default 64-tap cap");
  }

  void testTapFloor() {
    constexpr uint32_t kBins = 13;
    uint32_t bins[kBins] = {};
    // All triangles need level 8 for one-texel micro-triangles: with 64 taps the mesh may go two levels lower.
    bins[8] = 1000;
    check(lowestLevelWithinTaps(bins, kBins, 64, 0.75f, 3, 8) == 6, "two levels below the texel level stay within 64 taps");
    check(lowestLevelWithinTaps(bins, kBins, 16, 0.75f, 3, 8) == 7, "16 taps allow one level below the texel level");
    // Triangles that need level 10 cannot go below 8 with 64 taps.
    bins[8] = 0;
    bins[10] = 1000;
    check(lowestLevelWithinTaps(bins, kBins, 64, 0.75f, 3, 8) == 8, "a texel level beyond the max level keeps the max level");
    // A mix: 80% small triangles, 20% big ones. The big ones may exceed the cap as long as 75% stay valid.
    bins[10] = 200;
    bins[4] = 800;
    check(lowestLevelWithinTaps(bins, kBins, 64, 0.75f, 3, 8) == 3, "the valid fraction counts triangles, not area");
    bins[4] = 700;
    bins[10] = 300;
    check(lowestLevelWithinTaps(bins, kBins, 64, 0.75f, 3, 8) == 8, "with 30% big triangles the floor stays where they are valid");
    uint32_t empty[kBins] = {};
    check(lowestLevelWithinTaps(empty, kBins, 64, 0.75f, 3, 8) == 8, "no triangles keep the max level");
  }

  void testResolveLevel() {
    constexpr uint64_t kBudget = 1536ull << 20;
    check(resolveLevel(1000, 8, 8, 6, kBudget) == 8, "without a size cap the wanted level stays");
    check(resolveLevel(1000, 8, 5, 6, kBudget) == 6, "the size cap stops at the tap floor");
    check(resolveLevel(1000, 8, 7, 6, kBudget) == 7, "a size cap above the floor applies");
    check(resolveLevel(1000, 5, 3, 8, kBudget) == 5, "the floor never raises a mesh above its wanted level");

    // At level 8 a triangle reserves 32 KiB, so 1536 MiB hold 49152 triangles.
    check(resolveLevel(49152, 8, 5, 8, kBudget) == 8, "a mesh that just fits the budget is held at its floor");
    check(resolveLevel(49153, 8, 5, 8, kBudget) == 5, "a mesh the budget can never hold does not wait for memory at its floor");
    check(resolveLevel(49153, 8, 5, 6, kBudget) == 6, "a floor the budget can hold still applies to a large mesh");
    check(resolveLevel(65536, 8, 5, 8, UINT64_MAX) == 5, "a micro-triangle count over 32 bits never fits");
    check(resolveLevel(65535, 8, 5, 8, UINT64_MAX) == 8, "a micro-triangle count of 32 bits fits a large budget");
    check(!canEverFit(UINT32_MAX, 12, UINT64_MAX), "the largest mesh at the finest level does not overflow the test");
  }

  void testPickOldest() {
    const std::vector<uint32_t> queued = { 100, 40, 70, 40 };
    const auto at = [&](uint32_t i) { return queued[i]; };
    check(pickOldest(4u, 200u, at, [](uint32_t) { return true; }) == 1, "the first of the oldest entries wins");
    check(pickOldest(4u, 200u, at, [](uint32_t i) { return i != 1 && i != 3; }) == 2, "ineligible entries are skipped");
    check(pickOldest(4u, 200u, at, [](uint32_t) { return false; }) == 4, "no eligible entry returns the count");
    // Frame counter wrap-around: an entry queued just before the wrap is older than one queued after it.
    const std::vector<uint32_t> wrapped = { 5, UINT32_MAX - 5 };
    const auto atWrapped = [&](uint32_t i) { return wrapped[i]; };
    check(pickOldest(2u, 10u, atWrapped, [](uint32_t) { return true; }) == 1, "age is measured across the frame wrap-around");
    check(waitedLongEnough(100 + kOldestRequestMinWaitFrames, 100), "the minimum wait counts whole frames");
    check(!waitedLongEnough(99 + kOldestRequestMinWaitFrames, 100), "a younger request does not get the share");
    check(oldestRequestBudget(1000) == 500, "the oldest request gets half the frame budget");
  }

  // The failure the share fixes: the bake queue is sorted by mesh size and a moving camera keeps adding small meshes,
  // so a large one never reaches the front. Replays the bake loop: each frame a budget of micro-triangle units is spent
  // on the queue front to back, an item keeps its progress, and new small items are inserted in size order.
  struct Item {
    uint32_t triangles;
    uint64_t remaining;
    uint32_t queuedFrame;
  };

  uint32_t framesUntilBigItemDone(bool oldestShare) {
    constexpr uint32_t kBudget = 1000;
    constexpr uint64_t kUnitsPerTriangle = 10;
    std::vector<Item> queue;
    queue.push_back({ 5000, 5000 * kUnitsPerTriangle, 0 });
    for (uint32_t frame = 1; frame < 20000; frame++) {
      // Two new 50-triangle meshes per frame: more work than the budget, as on a moving camera.
      for (int i = 0; i < 2; i++) {
        Item item { 50, 50 * kUnitsPerTriangle, frame };
        auto it = queue.begin();
        while (it != queue.end() && it->triangles <= item.triangles) {
          ++it;
        }
        queue.insert(it, item);
      }
      uint64_t budget = kBudget;
      if (oldestShare) {
        const uint32_t oldest = pickOldest(uint32_t(queue.size()), frame,
          [&](uint32_t i) { return queue[i].queuedFrame; },
          [&](uint32_t i) { return waitedLongEnough(frame, queue[i].queuedFrame); });
        if (oldest != queue.size()) {
          const uint64_t share = oldestRequestBudget(kBudget);
          const uint64_t spent = std::min<uint64_t>(share, queue[oldest].remaining);
          queue[oldest].remaining -= spent;
          budget -= spent;
        }
      }
      for (auto it = queue.begin(); it != queue.end() && budget > 0;) {
        const uint64_t spent = std::min<uint64_t>(budget, it->remaining);
        it->remaining -= spent;
        budget -= spent;
        ++it;
      }
      for (auto it = queue.begin(); it != queue.end();) {
        if (it->remaining == 0) {
          if (it->triangles == 5000) {
            return frame;
          }
          it = queue.erase(it);
        } else {
          ++it;
        }
      }
    }
    return UINT32_MAX;
  }

  void testLargeMeshIsNotStarved() {
    check(framesUntilBigItemDone(false) == UINT32_MAX, "without the share a large mesh starves behind new small ones (the bug)");
    const uint32_t frames = framesUntilBigItemDone(true);
    check(frames != UINT32_MAX, "with the share the large mesh must finish");
    check(frames <= kOldestRequestMinWaitFrames + 5000 * 10 / oldestRequestBudget(1000) + 1,
          "the large mesh finishes in the time its share of the budget needs");
  }

  void testTally() {
    Tally t;
    t.add(Stage::Ready, 100, 100);
    t.add(Stage::Queued, 5000, 5000);
    t.add(Stage::WaitTexels, 300, 300);
    t.add(Stage::NotUser, 40, 40, NotUserReason::Animated);
    t.add(Stage::Filtered, 60, 60);
    check(t.triangles == 5500 && t.instances == 5, "every instance and triangle is counted once");
    check(t.covered() == 100, "only built micromaps count as covered");
    check(t.pendingTrianglesPerSize[2] == 5000 && t.pendingTrianglesPerSize[1] == 300 && t.pendingTrianglesPerSize[0] == 0,
          "pending triangles are binned by the size of their mesh");
    check(t.trianglesPerNotUserReason[uint32_t(NotUserReason::Animated)] == 40, "not-user triangles are kept per reason");
    check(isOutsideAlphaTest(NotUserReason::MaterialType) && !isOutsideAlphaTest(NotUserReason::Animated),
          "translucent materials are outside the alpha-tested totals, animated ones are not");
    for (uint32_t s = 0; s < uint32_t(Stage::Count); s++) {
      check(std::string(stageName(Stage(s))) != "?", "every stage has a log name");
    }
    for (uint32_t r = 0; r < uint32_t(NotUserReason::Count); r++) {
      check(std::string(notUserReasonName(NotUserReason(r))) != "?", "every reason has a log name");
    }
  }
}

int main() {
  try {
    testTapBound();
    testTapFloor();
    testResolveLevel();
    testPickOldest();
    testLargeMeshIsNotStarved();
    testTally();
    std::cout << "All passed\n";
  } catch (const dxvk::DxvkError& error) {
    std::cerr << error.message() << std::endl;
    return 1;
  }

  return 0;
}
