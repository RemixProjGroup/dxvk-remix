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
#include <cstdint>
#include <iostream>
#include <unordered_map>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_omm_request_stats_purge.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_omm_request_stats_purge.log");
}

namespace {
  // The fields of OpacityMicromapManager::OMMBuildRequestStatistics the purge reads.
  struct Stats {
    uint32_t lastSeenTick = 0;
  };
  using Table = std::unordered_map<uint64_t, Stats>;

  void check(bool condition, const char* message) {
    if (!condition) {
      throw dxvk::DxvkError(message);
    }
  }

  void testIdleLimit() {
    constexpr uint32_t kTick = 10000;
    Table table;
    table[1].lastSeenTick = kTick;
    table[2].lastSeenTick = kTick - OmmRequestStatsPurge::kMaxIdleTicks;
    table[3].lastSeenTick = kTick - OmmRequestStatsPurge::kMaxIdleTicks - 1;
    table[4].lastSeenTick = 0;

    const uint32_t purged = OmmRequestStatsPurge::purge(table, kTick);
    check(purged == 2, "two entries idle for more than kMaxIdleTicks must be purged");
    check(table.count(1) == 1, "an entry asked for this tick must stay");
    check(table.count(2) == 1, "an entry idle for exactly kMaxIdleTicks must stay");
    check(table.count(3) == 0, "an entry idle for kMaxIdleTicks + 1 must be purged");
    check(table.count(4) == 0, "an entry never asked for since tick 0 must be purged");
  }

  void testTickWrapAround() {
    Table table;
    table[1].lastSeenTick = UINT32_MAX - 10;  // 21 ticks before tick 10 after the wrap
    table[2].lastSeenTick = UINT32_MAX - 1000; // 1011 ticks before
    const uint32_t purged = OmmRequestStatsPurge::purge(table, 10);
    check(purged == 1, "the idle time must be measured across the tick wrap-around");
    check(table.count(1) == 1, "a recent entry from before the wrap must stay");
  }

  void testDueEveryPeriod() {
    uint32_t due = 0;
    for (uint32_t tick = 1; tick <= 10 * OmmRequestStatsPurge::kPurgeEveryTicks; ++tick) {
      due += OmmRequestStatsPurge::isDue(tick) ? 1 : 0;
    }
    check(due == 10, "the purge must be due once every kPurgeEveryTicks");
    check(OmmRequestStatsPurge::isDue(OmmRequestStatsPurge::kPurgeEveryTicks), "the purge must be due at kPurgeEveryTicks");
  }

  // The failure the purge fixes: hashes asked for a few times and then never again (a batch rebuilt with new
  // geometry) used to stay in the table until it held maxRequests entries, and then every new request was
  // refused for the rest of the session. Replays OpacityMicromapManager's sequence: onFrameStart advances the
  // tick and purges when due, then the candidates ask for their hashes.
  struct Simulation {
    uint32_t peakSize = 0;
    uint32_t refusedAtCap = 0;
    uint32_t purged = 0;
    bool persistentLost = false;
  };

  constexpr uint32_t kMaxRequests = 5000;      // rtx.opacityMicromap.buildRequests.maxRequests default
  constexpr uint32_t kPersistentHashes = 40;   // hashes asked for every frame that never pass the filter
  constexpr uint32_t kNewPerFrame = 2;         // short-lived hashes, each asked for on 3 frames, then gone

  Simulation simulate(bool purge, uint32_t frames) {
    Simulation sim;
    Table table;
    uint32_t tick = 0;
    uint64_t nextHash = 1000;
    auto ask = [&](uint64_t hash) {
      if (table.size() >= kMaxRequests && table.find(hash) == table.end()) {
        ++sim.refusedAtCap;
        return;
      }
      table[hash].lastSeenTick = tick;
    };
    for (uint32_t frame = 0; frame < frames; ++frame) {
      ++tick;
      if (purge && OmmRequestStatsPurge::isDue(tick)) {
        sim.purged += OmmRequestStatsPurge::purge(table, tick);
      }
      for (uint64_t hash = 0; hash < kPersistentHashes; ++hash) {
        if (frame > 0 && table.find(hash) == table.end()) {
          sim.persistentLost = true;
        }
        ask(hash);
      }
      for (uint32_t i = 0; i < kNewPerFrame; ++i) {
        ask(nextHash + i);
      }
      // Each short-lived hash is asked for again on the next two frames.
      if (frame >= 1) {
        for (uint32_t i = 0; i < kNewPerFrame; ++i) {
          ask(nextHash - kNewPerFrame + i);
        }
      }
      if (frame >= 2) {
        for (uint32_t i = 0; i < kNewPerFrame; ++i) {
          ask(nextHash - 2 * kNewPerFrame + i);
        }
      }
      nextHash += kNewPerFrame;
      if (table.size() > sim.peakSize) {
        sim.peakSize = static_cast<uint32_t>(table.size());
      }
    }
    return sim;
  }

  void testStaleHashesNeverFillTheTable() {
    constexpr uint32_t kFrames = 60 * 60 * 30; // an hour at 30 fps
    const Simulation without = simulate(false, kFrames);
    check(without.refusedAtCap > 0, "without the purge the table must fill up and refuse requests (the bug)");

    const Simulation with = simulate(true, kFrames);
    check(with.refusedAtCap == 0, "with the purge no request may be refused at the cap");
    check(!with.persistentLost, "a hash asked for every frame must never be purged");
    // A short-lived hash lives at most kMaxIdleTicks + kPurgeEveryTicks ticks after its last request.
    const uint32_t bound = kPersistentHashes + kNewPerFrame * (OmmRequestStatsPurge::kMaxIdleTicks + OmmRequestStatsPurge::kPurgeEveryTicks + 3);
    check(with.peakSize <= bound, "the purge must keep the table near the hashes asked for in the idle window");
    check(with.purged > 0, "the purge must drop the short-lived hashes");
  }
}

int main() {
  try {
    testIdleLimit();
    testTickWrapAround();
    testDueEveryPeriod();
    testStaleHashesNeverFillTheTable();
    std::cout << "All passed\n";
  } catch (const dxvk::DxvkError& error) {
    std::cerr << error.message() << std::endl;
    return 1;
  }

  return 0;
}
