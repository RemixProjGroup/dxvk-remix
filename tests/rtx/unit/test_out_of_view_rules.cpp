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
// The rules for keeping what is only out of view: what is in use never goes, the longest unused goes first and only
// while memory is short, and what comes back again and again is no longer dropped.

#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_out_of_view_rules.h"

namespace {
  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  using dxvk::KeptObjects;
  using dxvk::LastUseList;
  using dxvk::OutOfViewBudget;
  using dxvk::ReturnCounter;
  using dxvk::kOutOfViewWaitMs;

  constexpr uint64_t kMB = uint64_t(1) << 20;

  void testList() {
    LastUseList<int> list;
    const auto bytesOf = [](int key) { return uint64_t(key) * 10; };
    const auto a = list.add(1, 0);
    const auto b = list.add(2, 1000);
    const auto c = list.add(3, 2000);
    list.update(9999, kOutOfViewWaitMs, bytesOf);
    expect(!list.hasDue(), "nothing is due before the wait is over");
    list.update(11000, kOutOfViewWaitMs, bytesOf);
    expect(list.dueCount() == 2 && list.dueBytes() == 30, "two items are due after the wait");
    expect(list.oldestDueAgeMs(11000) == 11000, "the front item is the oldest");

    list.touch(a, 11000);
    expect(list.dueCount() == 1 && list.dueBytes() == 20 && list.begin()->key == 2, "a used item is not due any more");
    list.update(12000, kOutOfViewWaitMs, bytesOf);
    expect(list.dueCount() == 2 && list.dueBytes() == 50, "the next item follows");
    list.update(12000, 2 * kOutOfViewWaitMs, bytesOf);
    expect(!list.hasDue() && list.dueBytes() == 0, "a longer wait takes the due items back");
    list.update(21000, 2 * kOutOfViewWaitMs, bytesOf);
    expect(list.dueCount() == 1 && list.dueBytes() == 20, "the longer wait holds");
    list.update(21000, kOutOfViewWaitMs, bytesOf);
    expect(list.dueCount() == 3 && list.dueBytes() == 60, "a shorter wait applies at once");

    list.erase(c);
    expect(list.dueCount() == 2 && list.dueBytes() == 30, "an erased item takes its memory along");
    expect(list.erase(b) == a, "erase returns the next item");
    list.erase(a);
    expect(list.size() == 0 && !list.hasDue() && list.dueBytes() == 0, "an empty list has nothing due");
    const auto d = list.add(4, 30000);
    list.touch(d, 30001);
    list.update(50000, kOutOfViewWaitMs, bytesOf);
    expect(list.dueCount() == 1 && list.dueBytes() == 40, "the list works again after it was empty");
    list.clear();
    list.add(5, 50000);
    list.update(60000, kOutOfViewWaitMs, bytesOf);
    expect(list.dueCount() == 1 && list.dueBytes() == 50, "and after a clear");
  }

  // Compares the list with a plain model under random use.
  void testListRandom() {
    std::srand(7);
    LastUseList<int> list;
    std::map<int, LastUseList<int>::Handle> handles;
    std::map<int, uint64_t> lastUsed;
    uint64_t nowMs = 0;
    int nextKey = 0;
    uint64_t waitMs = kOutOfViewWaitMs;
    for (int step = 0; step < 20000; step++) {
      nowMs += uint64_t(std::rand() % 50);
      const int action = std::rand() % 10;
      if (action < 3 || handles.empty()) {
        handles[nextKey] = list.add(nextKey, nowMs);
        lastUsed[nextKey] = nowMs;
        nextKey++;
      } else {
        auto it = std::next(handles.begin(), std::rand() % int(handles.size()));
        if (action < 8) {
          list.touch(it->second, nowMs);
          lastUsed[it->first] = nowMs;
        } else {
          list.erase(it->second);
          lastUsed.erase(it->first);
          handles.erase(it);
        }
      }
      if (std::rand() % 200 == 0) {
        waitMs = kOutOfViewWaitMs << (std::rand() % 4);
      }
      list.update(nowMs, waitMs, [](int key) { return uint64_t(key % 7); });

      size_t count = 0;
      uint64_t bytes = 0;
      for (const auto& [key, usedMs] : lastUsed) {
        if (nowMs - usedMs >= waitMs) {
          count++;
          bytes += uint64_t(key % 7);
        }
      }
      if (count != list.dueCount() || bytes != list.dueBytes() || lastUsed.size() != list.size()) {
        expect(false, "the list agrees with a plain model");
        return;
      }
    }
  }

  void testReturns() {
    ReturnCounter<int> returns;
    expect(!returns.noteMade(1, 0), "something new is no return");
    returns.noteDropped(1, 100, 1000);
    expect(returns.noteMade(1, 61000), "within a minute it is one");
    expect(returns.returns() == 1 && returns.returnedBytes() == 100, "it is counted with its size");
    expect(returns.waitMs(61000, false) == 2 * kOutOfViewWaitMs, "a return doubles the wait");
    expect(returns.waitMs(61000, true) == kOutOfViewWaitMs, "the wait is short again while what is in use does not fit");
    returns.noteDropped(1, 100, 70000);
    returns.noteDropped(2, 100, 140000);
    expect(!returns.noteMade(1, 140000), "after more than a minute it is no return");
    for (int i = 0; i < 10; i++) {
      returns.noteDropped(3, 1, 200000);
      returns.noteMade(3, 200001);
    }
    expect(returns.waitMs(200001, false) == 8 * kOutOfViewWaitMs, "the wait has a limit");
    expect(returns.waitMs(200001 + 180000, false) == 4 * kOutOfViewWaitMs, "it is half as long after three minutes without a return");
    expect(returns.waitMs(200001 + 540000, false) == kOutOfViewWaitMs, "and in the end as short as before");
    // Dropped twice: the first entry must not remove the second one when it expires.
    returns.noteDropped(4, 1, 300000);
    returns.noteMade(4, 300001);
    returns.noteDropped(4, 1, 350000);
    returns.noteDropped(5, 1, 361000);
    expect(returns.noteMade(4, 362000), "the latest drop counts");
  }

  OutOfViewBudget::Demand demandOf(uint64_t bytes, bool isShort = false) {
    return OutOfViewBudget::Demand { bytes, 9000 * kMB, 8600 * kMB, true, isShort };
  }

  void testBudget() {
    OutOfViewBudget budget;
    budget.update(100, demandOf(8900 * kMB));
    budget.setDue(OutOfViewBudget::RetainedGeometry, 1000 * kMB, 50000);
    expect(!budget.isTight() && !budget.mayDrop(OutOfViewBudget::RetainedGeometry, 50000, kMB), "with room left nothing goes");
    budget.update(101, demandOf(9000 * kMB));
    expect(budget.isTight(), "dropping starts at the upper line");
    uint64_t dropped = 0;
    while (budget.mayDrop(OutOfViewBudget::RetainedGeometry, 50000, 10 * kMB)) {
      dropped += 10 * kMB;
    }
    expect(dropped == 400 * kMB, "it frees what lies above the lower line");
    budget.update(102, demandOf(9000 * kMB));
    expect(!budget.mayDrop(OutOfViewBudget::RetainedGeometry, 50000, kMB), "it waits until the freed memory shows");
    budget.update(110, demandOf(8700 * kMB));
    expect(budget.mayDrop(OutOfViewBudget::RetainedGeometry, 50000, kMB), "it goes on between the lines");
    budget.update(120, demandOf(8599 * kMB));
    expect(!budget.isTight() && !budget.mayDrop(OutOfViewBudget::RetainedGeometry, 50000, kMB), "it stops below the lower line");
    budget.update(130, demandOf(8700 * kMB));
    expect(!budget.isTight(), "it does not start again between the lines");

    budget.update(140, demandOf(4000 * kMB, true));
    expect(budget.mayDrop(OutOfViewBudget::RetainedGeometry, 50000, kMB), "an allocation that did not fit makes room");
  }

  void testOrderOfCaches() {
    OutOfViewBudget budget;
    budget.update(100, demandOf(9500 * kMB));
    budget.setDue(OutOfViewBudget::RetainedGeometry, 100 * kMB, 20000);
    budget.setDue(OutOfViewBudget::Textures, 100 * kMB, 60000);
    expect(!budget.mayDrop(OutOfViewBudget::RetainedGeometry, 20000, kMB), "geometry waits for textures unused for longer");
    expect(budget.mayDrop(OutOfViewBudget::Textures, 60000, kMB), "which go first");
    budget.setDue(OutOfViewBudget::Textures, 99 * kMB, 21000);
    expect(budget.mayDrop(OutOfViewBudget::RetainedGeometry, 20000, kMB), "caches of about the same age both go");
    expect(budget.dueBytes() == 199 * kMB && budget.dueBytes(OutOfViewBudget::Textures) == 99 * kMB, "the figures add up");
    budget.setDue(OutOfViewBudget::Textures, 99 * kMB, 90000);
    budget.update(200, demandOf(9500 * kMB));
    budget.setDue(OutOfViewBudget::RetainedGeometry, 99 * kMB, 25000);
    expect(budget.mayDrop(OutOfViewBudget::RetainedGeometry, 25000, kMB), "a cache that no longer reports blocks nobody");
    expect(budget.dueBytes() == 99 * kMB, "and does not count");
  }

  void testKeptObjects() {
    using Object = std::unique_ptr<int>;
    KeptObjects<uint32_t, Object> kept;
    int released = 0;
    const auto release = [&released](Object& object) { released += *object; };
    constexpr uint64_t kMeshA = 7;
    constexpr uint64_t kMeshB = 8;
    kept.keep(1, kMeshA, std::make_unique<int>(1), 0);
    kept.keep(2, kMeshA, std::make_unique<int>(10), 10);
    kept.keep(3, kMeshB, std::make_unique<int>(100), 20);
    kept.keep(4, 0, std::make_unique<int>(1000), 30);
    kept.keep(5, 0, std::make_unique<int>(10000), 40);
    kept.order().update(kOutOfViewWaitMs + 15, kOutOfViewWaitMs, [](uint32_t) { return 5; });
    expect(kept.order().dueCount() == 2 && kept.order().begin()->key == 1, "the longest unused is due first");

    const std::optional<Object> taken = kept.take(1);
    expect(taken.has_value() && **taken == 1 && !kept.contains(1), "an object comes back whole");
    expect(!kept.take(1).has_value(), "but only once");
    expect(released == 0 && kept.order().dueCount() == 1 && kept.order().dueBytes() == 5, "and is no longer due");

    kept.dropGroup(kMeshA, release);
    expect(released == 10 && kept.objects().size() == 3, "a group goes together, without what came back");
    kept.dropGroup(kMeshA, release);
    kept.dropGroup(12345, release);
    expect(released == 10, "a group that is gone does nothing");
    kept.dropAllGroups(release);
    expect(released == 110 && kept.contains(4) && kept.contains(5), "what has no group stays");
    kept.drop(4, release);
    kept.drop(4, release);
    expect(released == 1110 && kept.order().size() == 1, "one object goes once");
    kept.keep(4, kMeshA, std::make_unique<int>(2), 50);
    kept.dropAll(release);
    expect(released == 11112 && kept.objects().empty() && kept.order().size() == 0, "in the end all of them go");
    kept.keep(4, kMeshA, std::make_unique<int>(3), 60);
    kept.dropGroup(kMeshA, release);
    expect(released == 11115, "and nothing of the earlier ones is left in a group");
  }

  struct SwingResult {
    uint64_t firstReturns = 0;  // In the first half of the run.
    uint64_t lastReturns = 0;   // In the second half.
    uint64_t peak = 0;
    uint64_t usedDrops = 0;     // Drops of something seen in the last ten seconds.
  };

  // A camera that looks at each of a number of views in turn. An object is made when it is seen and not there.
  SwingResult swing(uint64_t cardMB, uint32_t views, uint64_t viewMs, uint64_t minutes) {
    constexpr uint32_t kObjectsPerView = 100;
    constexpr uint64_t kObjectBytes = 10 * kMB;
    constexpr uint64_t kFrameMs = 20;
    const uint64_t startBytes = cardMB * kMB / 100 * 90;
    const uint64_t stopBytes = cardMB * kMB / 100 * 86;
    const uint64_t pressingBytes = cardMB * kMB / 100 * 94;

    LastUseList<uint32_t> list;
    ReturnCounter<uint32_t> returns;
    OutOfViewBudget budget;
    std::map<uint32_t, LastUseList<uint32_t>::Handle> objects;
    SwingResult result;
    const uint64_t endMs = minutes * 60000;
    for (uint64_t ms = 0; ms < endMs; ms += kFrameMs) {
      const uint32_t frame = uint32_t(ms / kFrameMs) + 100;
      const uint32_t view = uint32_t(ms / viewMs) % views;
      for (uint32_t i = 0; i < kObjectsPerView; i++) {
        const uint32_t key = view * kObjectsPerView + i;
        const auto found = objects.find(key);
        if (found != objects.end()) {
          list.touch(found->second, ms);
        } else {
          const bool isReturn = returns.noteMade(key, ms);
          (ms < endMs / 2 ? result.firstReturns : result.lastReturns) += isReturn ? 1 : 0;
          objects[key] = list.add(key, ms);
        }
      }
      const uint64_t used = objects.size() * kObjectBytes;
      result.peak = std::max(result.peak, used);
      budget.update(frame, { used, startBytes, stopBytes, frame % 15 == 0, false });
      list.update(ms, returns.waitMs(ms, used - list.dueBytes() >= pressingBytes), [&](uint32_t) { return kObjectBytes; });
      budget.setDue(OutOfViewBudget::RetainedGeometry, list.dueBytes(), list.oldestDueAgeMs(ms));
      while (list.hasDue()) {
        const auto oldest = list.begin();
        if (!budget.mayDrop(OutOfViewBudget::RetainedGeometry, ms - oldest->lastUsedMs, oldest->bytes)) {
          break;
        }
        result.usedDrops += ms - oldest->lastUsedMs < kOutOfViewWaitMs ? 1 : 0;
        returns.noteDropped(oldest->key, oldest->bytes, ms);
        objects.erase(oldest->key);
        list.erase(oldest);
      }
    }
    return result;
  }

  void testSwingingCamera() {
    const SwingResult large = swing(16000, 4, 5000, 10);
    expect(large.firstReturns + large.lastReturns == 0, "on a large card nothing is made twice");

    // Four views of 1000 MB, each out of view for 15 seconds. They fit, but only above the line where dropping starts.
    const SwingResult small = swing(4300, 4, 5000, 60);
    std::printf("small card: %llu returns in the first half, %llu in the second\n",
                (unsigned long long) small.firstReturns, (unsigned long long) small.lastReturns);
    expect(small.firstReturns != 0, "on a small card something has to be made again");
    // Half an hour shows 360 views of 100 objects.
    expect(small.lastReturns < 360, "but less than one in a hundred, also after the wait became shorter again");
    expect(small.usedDrops == 0, "and nothing goes that was in use a moment ago");

    // The same views on a card that cannot hold them. What was seen a moment ago stays even then.
    const SwingResult tooSmall = swing(3600, 4, 5000, 20);
    expect(tooSmall.usedDrops == 0, "nothing in use goes on a card that is too small");
    expect(tooSmall.peak <= 4000 * kMB, "and nothing is held twice");

    // Travelling: every view is new, so the memory stays below the line and nothing comes back.
    const SwingResult travel = swing(3600, 100000, 2000, 20);
    expect(travel.firstReturns + travel.lastReturns == 0, "what is left behind does not come back");
    expect(travel.peak > 3240 * kMB, "memory is used up to the line");
  }
}

int main() {
  testList();
  testListRandom();
  testReturns();
  testKeptObjects();
  testBudget();
  testOrderOfCaches();
  testSwingingCamera();
  std::printf(g_failures == 0 ? "All out of view tests passed.\n" : "%d out of view test(s) failed.\n", g_failures);
  return g_failures == 0 ? 0 : 1;
}
