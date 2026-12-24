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
// The rules of DerivedTextureCache: what the application released goes, what is only out of view stays while there is
// room, and nothing is thrown away in one burst.

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_derived_texture_cache.h"

namespace {
  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  // Stands for a texture of the application. The cache holds it through the shared pointer.
  struct Texture {
    bool released = false;
    int content = 0;
  };
  using Source = std::shared_ptr<Texture>;
  using Cache = dxvk::DerivedTextureCache<int, Source, std::string>;

  Source texture(int content) {
    auto result = std::make_shared<Texture>();
    result->content = content;
    return result;
  }

  std::vector<std::string> sweep(Cache& cache, uint64_t nowMs, bool lowMemory) {
    std::vector<std::string> dropped;
    cache.sweep(nowMs, lowMemory,
      [](int key, const Source& source) { return source->released || source->content != key; },
      [&](const std::string& value) { dropped.push_back(value); });
    return dropped;
  }

  void outOfViewStays() {
    Cache cache;
    for (int i = 0; i < 100; ++i) {
      cache.insert(i, texture(i), std::to_string(i), 0);
    }
    expect(sweep(cache, 3600000, false).empty(), "an hour out of view with free memory drops nothing");
    expect(cache.size() == 100, "all entries are still there");
    expect(cache.find(7, texture(7), 3600000) != nullptr, "a returning texture finds its value");
  }

  void releasedSourceGoesAtOnce() {
    Cache cache;
    Source source = texture(1);
    std::weak_ptr<Texture> alive = source;
    cache.insert(1, source, "one", 1000);
    source->released = true;
    source.reset();
    expect(sweep(cache, 1500, false).empty(), "the value outlives its source");
    expect(alive.expired(), "the cache let go of the released texture in the first sweep");
    expect(sweep(cache, 30999, false).empty(), "the value stays for 30 seconds after its last use");
    expect(cache.find(1, texture(1), 30999) != nullptr, "the same content loaded again finds the value");
    expect(sweep(cache, 200000, false).empty(), "with a source again, the value stays");

    Source second = texture(2);
    cache.insert(2, second, "two", 200000);
    second->released = true;
    expect(sweep(cache, 200500, false).empty(), "nothing goes at once");
    const auto dropped = sweep(cache, 230000, false);
    expect(dropped.size() == 1 && dropped[0] == "two", "without a source, the value goes after 30 seconds");
  }

  void newContentCountsAsReleased() {
    Cache cache;
    Source source = texture(1);
    cache.insert(1, source, "one", 0);
    source->content = 5;
    sweep(cache, 500, false);
    expect(source.use_count() == 1, "a texture with new content is no longer held for its old content");
  }

  void rewrittenTextureIsBounded() {
    Cache cache;
    Source source = texture(0);
    size_t most = 0;
    for (int frame = 0; frame < 6000; ++frame) {
      source->content = frame;
      cache.insert(frame, source, "frame", frame * 16);
      if (frame % 30 == 0) {
        sweep(cache, frame * 16, false);
        most = std::max(most, cache.size());
      }
    }
    expect(most <= 64 + 1, "a texture that gets new content in every frame leaves at most 64 values behind");
  }

  void secondViewGoesWithItsSource() {
    dxvk::DerivedTexturePolicy policy;
    policy.ownsMemory = false;
    Cache cache(policy);
    Source source = texture(1);
    cache.insert(1, source, "view", 0);
    cache.insert(2, texture(2), "other view", 0);
    source->released = true;
    const auto dropped = sweep(cache, 1, false);
    expect(dropped.size() == 1 && dropped[0] == "view", "a second view goes together with the released texture");
    expect(sweep(cache, 3600000, true).empty(), "low memory drops no view, because a view has no memory of its own");
  }

  void lowMemoryDropsLongestUnusedSlowly() {
    Cache cache;
    for (int i = 0; i < 40; ++i) {
      cache.insert(i, texture(i), std::to_string(i), i);
    }
    for (int i = 30; i < 40; ++i) {
      cache.find(i, texture(i), 15000);
    }
    const auto first = sweep(cache, 20000, true);
    expect(first.size() == 8, "one sweep drops at most 8 values whose texture still exists");
    expect(first.size() == 8 && first[0] == "0" && first[7] == "7", "the longest unused go first");
    for (int i = 1; i < 10; ++i) {
      sweep(cache, 20000 + i, true);
    }
    expect(cache.size() == 10, "what was used in the last 10 seconds stays when memory is low");
    expect(sweep(cache, 21000, false).empty(), "nothing goes once there is room again");
  }

  void tooManyIsNoCliff() {
    dxvk::DerivedTexturePolicy policy;
    policy.maxEntries = 100;
    Cache cache(policy);
    for (int i = 0; i < 130; ++i) {
      cache.insert(i, texture(i), std::to_string(i), 0);
    }
    expect(sweep(cache, 5000, false).empty(), "values in use stay, also above the limit");
    size_t sweeps = 0;
    while (!sweep(cache, 20000, false).empty()) {
      ++sweeps;
    }
    expect(cache.size() == 100 && sweeps == 4, "the rest shrinks to the limit in steps");
  }

  void loadingPauseAgesNothing() {
    dxvk::DerivedTextureClock clock;
    expect(clock.advance(5000000) == 0, "the clock starts at 0, whatever the time is");
    expect(clock.advance(5000016) == 16, "a normal frame counts in full");
    expect(clock.advance(5060016) == 116, "a minute without a frame counts as a tenth of a second");
    expect(clock.advance(5060016) == 116 && clock.now() == 116, "two frames at the same time count once");

    Cache cache;
    Source source = texture(1);
    cache.insert(1, source, "one", clock.now());
    source->released = true;
    expect(sweep(cache, clock.advance(5120016), false).empty(), "a level change that takes a minute keeps the values");
    expect(cache.find(1, texture(1), clock.now()) != nullptr, "so the same texture of the next level finds its value");
  }

  void busyEntriesDoNotCountAsCandidates() {
    dxvk::DerivedTexturePolicy policy;
    policy.maxEntries = 2;
    dxvk::DerivedTextureRules<int> rules(policy);
    std::vector<dxvk::DerivedTextureRules<int>::Candidate> candidates = { { 7, 0, true }, { 8, 5, true } };
    std::vector<int> dropped;
    rules.sweep(20000, false, candidates, 3, [&](int key) { dropped.push_back(key); });
    expect(dropped.size() == 1 && dropped[0] == 7, "entries that cannot go now still count towards the limit");
  }

  void returnsKeepLonger() {
    Cache cache;
    uint64_t now = 0;
    cache.insert(1, texture(1), "one", now);
    now += 10000;
    expect(sweep(cache, now, true).size() == 1, "unused for 10 seconds with low memory: gone");
    now += 5000;
    expect(cache.find(1, texture(1), now) == nullptr, "it has to be made again");
    cache.insert(1, texture(1), "one", now);
    expect(cache.returns() == 1 && cache.keepScale(now) == 2, "made again after 5 seconds counts as a return");
    expect(sweep(cache, now + 19999, true).empty(), "after a return, values stay twice as long");
    expect(sweep(cache, now + 20000, true).size() == 1, "and then go");
    now += 20000 + 60001;
    cache.insert(1, texture(1), "one", now);
    expect(cache.returns() == 1, "made again after more than a minute is no return");
    for (int i = 0; i < 10; ++i) {
      now += 10000 * cache.keepScale(now);
      sweep(cache, now, true);
      cache.insert(1, texture(1), "one", now + 1);
      ++now;
    }
    expect(cache.keepScale(now) == 8, "the times grow to at most 8 times");
    expect(cache.keepScale(now + 179998) == 8, "they stay for three minutes");
    expect(cache.keepScale(now + 180000) == 4 && cache.keepScale(now + 360000) == 2, "and halve every three minutes after that");
    expect(cache.keepScale(now + 100000000) == 1, "down to the usual times");
    now += 540000;
    expect(sweep(cache, now, true).size() == 1, "an unused value goes by them again");
    cache.insert(1, texture(1), "one", now + 1);
    expect(cache.keepScale(now + 1) == 2, "the next return starts from there");
  }
}

int main() {
  outOfViewStays();
  releasedSourceGoesAtOnce();
  newContentCountsAsReleased();
  rewrittenTextureIsBounded();
  secondViewGoesWithItsSource();
  lowMemoryDropsLongestUnusedSlowly();
  tooManyIsNoCliff();
  loadingPauseAgesNothing();
  busyEntriesDoNotCountAsCandidates();
  returnsKeepLonger();
  if (g_failures == 0) {
    std::printf("All derived texture cache checks passed.\n");
  }
  return g_failures == 0 ? 0 : 1;
}
