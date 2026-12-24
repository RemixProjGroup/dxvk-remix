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
// The rules behind the memory report: a cache that only grows is noticed once, one that breathes with the scene is not,
// and a look at a large cache is spread over many small steps.

#include <cstdio>
#include <set>
#include <string>
#include <unordered_map>

#include "../../../src/dxvk/rtx_render/rtx_memory_watch.h"
#include "../../../src/util/util_reference_alarm.h"

namespace {
  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  constexpr uint64_t kSecond = 1000;
  constexpr uint64_t kMinute = 60 * kSecond;

  // Notes count(ms) every 5 seconds and returns the number of alarms.
  template<typename Count>
  uint32_t run(dxvk::GrowthWatch& watch, uint64_t fromMs, uint64_t toMs, const Count& count) {
    uint32_t alarms = 0;
    for (uint64_t ms = fromMs; ms < toMs; ms += 5 * kSecond) {
      alarms += watch.note(ms, count(ms)) ? 1 : 0;
    }
    return alarms;
  }

  void testGrowth() {
    using dxvk::GrowthWatch;
    {
      GrowthWatch watch;
      const auto leak = [](uint64_t ms) { return 100 + ms / kSecond; };
      expect(run(watch, 0, 5 * kMinute, leak) == 0, "five minutes are too short to call it a leak");
      expect(run(watch, 5 * kMinute, 8 * kMinute, leak) == 1, "a steady leak is noticed once");
      expect(watch.grownBy() >= 240, "the growth is measured from its start");
      expect(watch.grownMinutes() >= 5, "the minutes are counted from its start");
      expect(run(watch, 8 * kMinute, 11 * kMinute, leak) == 0, "the same leak is not reported again right away");
      expect(run(watch, 11 * kMinute, 60 * kMinute, leak) >= 1, "it is reported again after it doubled");
    }
    {
      GrowthWatch watch;
      expect(run(watch, 0, 60 * kMinute, [](uint64_t) { return uint64_t(5000); }) == 0, "a steady count raises nothing");
    }
    {
      GrowthWatch watch;
      const auto level = [](uint64_t ms) { return std::min<uint64_t>(ms / 10, 20000); };
      expect(run(watch, 0, 60 * kMinute, level) == 0, "a level that loads for three minutes raises nothing");
    }
    {
      GrowthWatch watch;
      // Grows for three minutes, then empties again.
      const auto breathing = [](uint64_t ms) { return (ms % (3 * kMinute)) / 100; };
      expect(run(watch, 0, 120 * kMinute, breathing) == 0, "a cache that empties again raises nothing");
    }
    {
      GrowthWatch watch;
      const auto slow = [](uint64_t ms) { return ms / kMinute; };
      expect(run(watch, 0, 60 * kMinute, slow) == 0, "less than 64 new entries are too few");
      expect(run(watch, 60 * kMinute, 80 * kMinute, slow) == 1, "a slow leak is noticed once it is large enough");
    }
    {
      GrowthWatch watch;
      // Peaks inside an interval do not count, only what stays.
      const auto peaks = [](uint64_t ms) { return ms % (30 * kSecond) == 0 ? 10 : 10 + ms / kSecond; };
      expect(run(watch, 0, 60 * kMinute, peaks) == 0, "rising peaks over a steady floor raise nothing");
    }
  }

  void testUnused() {
    dxvk::UnusedTracker<int> tracker;
    expect(tracker.note(1, false, 1000) == 0, "a new object counts as just used");
    tracker.note(2, true, 1000);
    tracker.endPass();
    expect(tracker.note(1, false, 6000) == 5000, "an unused object ages");
    expect(tracker.note(2, true, 6000) == 0, "a used object does not age");
    tracker.endPass();
    expect(tracker.note(1, true, 9000) == 0, "use makes it young again");
    tracker.endPass();
    expect(tracker.size() == 1, "an object that is gone is forgotten");
    expect(tracker.note(2, false, 20000) == 0, "a new object with an old key starts new");
  }

  void testCursor() {
    using Result = dxvk::BucketCursor::Result;
    std::unordered_map<int, int> container;
    for (int i = 0; i < 1000; i++) {
      container.emplace(i * 7, i);
    }
    {
      dxvk::BucketCursor cursor;
      std::set<int> seen;
      size_t steps = 0;
      size_t visits = 0;
      Result result;
      do {
        size_t left = 64;
        result = cursor.walk(container, left, [&](const auto& element) { seen.insert(element.first); visits++; });
        steps++;
      } while (result == Result::More);
      expect(result == Result::Done, "the walk ends");
      expect(seen.size() == 1000 && visits == 1000, "every element is seen once");
      expect(steps >= 15 && steps < 60, "the walk is spread over steps");
    }
    {
      dxvk::BucketCursor cursor;
      size_t left = 64;
      expect(cursor.walk(container, left, [](const auto&) { }) == Result::More, "a first step");
      expect(left == 0, "the step used its share");
      container.rehash(8192);
      left = 64;
      expect(cursor.walk(container, left, [](const auto&) { }) == Result::Restart, "a rehash starts over");
      size_t visits = 0;
      left = 1u << 20;
      expect(cursor.walk(container, left, [&](const auto&) { visits++; }) == Result::Done && visits == 1000,
        "the next walk sees everything");
    }
    {
      dxvk::BucketCursor cursor;
      const std::unordered_map<int, int> empty;
      size_t left = 16;
      expect(cursor.walk(empty, left, [](const auto&) { }) == Result::Done, "an empty container is done at once");
    }
    {
      // A huge, almost empty table must not be walked in one step.
      std::unordered_map<int, int> sparse;
      sparse.rehash(1u << 20);
      dxvk::BucketCursor cursor;
      size_t left = 512;
      expect(cursor.walk(sparse, left, [](const auto&) { }) == Result::More, "empty buckets count too");
    }
  }

  void testReferences() {
    dxvk::ReferenceAlarm alarm;
    uint32_t alarms = 0;
    for (uint32_t refs = 1; refs < 1000; refs++) {
      alarms += alarm.note(refs) ? 1 : 0;
    }
    expect(alarms == 0, "many references are normal");
    expect(alarm.note(1000), "a thousand are not");
    for (int i = 0; i < 100; i++) {
      alarms += alarm.note(999) || alarm.note(1000) ? 1 : 0;
    }
    expect(alarms == 0, "swinging around the limit is reported once");
    for (uint32_t refs = 1001; refs <= 8000; refs++) {
      alarms += alarm.note(refs) ? 1 : 0;
    }
    expect(alarms == 3, "2000, 4000 and 8000 are reported");
    expect(alarm.note(UINT32_MAX - 1), "a huge count is reported");
    expect(!alarm.note(UINT32_MAX - 1), "and only once");
    alarm.note(UINT32_MAX);
    expect(!alarm.note(UINT32_MAX), "the largest count is not reported over and over");
  }
}

int main() {
  testGrowth();
  testUnused();
  testCursor();
  testReferences();
  std::printf(g_failures == 0 ? "All memory watch tests passed.\n" : "%d memory watch test(s) failed.\n", g_failures);
  return g_failures == 0 ? 0 : 1;
}
