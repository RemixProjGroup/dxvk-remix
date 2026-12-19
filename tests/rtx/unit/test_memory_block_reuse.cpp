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
#include <memory>
#include <random>
#include <vector>

#include "../../test_utils.h"
#include "../../../src/dxvk/dxvk_memory_policy.h"
#include "../../../src/dxvk/rtx_render/rtx_vram_budget_policy.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_memory_block_reuse.log");
}

namespace {
  using dxvk::memory_policy::FreeList;
  constexpr uint64_t kMiB = uint64_t(1) << 20;

  void check(bool condition, const char* message) {
    if (!condition) {
      throw dxvk::DxvkError(message);
    }
  }

  void testFreeListMergesAndCountsUsableSpace() {
    FreeList list(32 * kMiB);
    uint64_t lenA = 0, lenB = 0, lenC = 0;
    const uint64_t a = list.alloc(10 * kMiB, 256, lenA);
    const uint64_t b = list.alloc(21 * kMiB, 256, lenB);
    const uint64_t c = list.alloc(kMiB / 2, 256, lenC);
    check(a != FreeList::kInvalid && b != FreeList::kInvalid && c != FreeList::kInvalid, "three allocations must fit into 32 MiB");
    check(list.freeBytes() == kMiB / 2, "the free bytes must be what the allocations left");
    check(list.usableBytes(dxvk::memory_policy::kUsableFreeSliceBytes) == 0, "a 512 KiB hole is not usable headroom");
    list.free(a, lenA);
    check(list.usableBytes(dxvk::memory_policy::kUsableFreeSliceBytes) == 10 * kMiB, "the freed 10 MiB slice is usable");
    list.free(b, lenB);
    list.free(c, lenC);
    check(list.isEmpty() && list.largestSlice() == 32 * kMiB, "freed neighbours must merge back into one slice");
  }

  void testOwnMemoryDecision() {
    using dxvk::memory_policy::allocatesOwnMemory;
    check(allocatesOwnMemory(21 * kMiB, 8 * kMiB, 100, 4096), "a 21 MiB texture gets memory of its own");
    check(!allocatesOwnMemory(5 * kMiB, 8 * kMiB, 100, 4096), "a 5 MiB texture stays in a chunk");
    check(!allocatesOwnMemory(21 * kMiB, 8 * kMiB, 2048, 4096), "half of the allocation limit stays in reserve");
    check(!allocatesOwnMemory(64 * kMiB, 0, 0, 4096), "0 turns the rule off");
  }

  void testPressureTarget() {
    using dxvk::vram_budget::pressureTarget;
    const float t[4] = { 0.f, 0.90f, 0.94f, 0.97f };
    check(pressureTarget(0.777, t, 3) == 0, "demand below Elevated gives no pressure");
    check(pressureTarget(0.91, t, 3) == 1, "demand above Elevated gives Elevated");
    check(pressureTarget(0.95, t, 3) == 2, "demand above High gives High");
    check(pressureTarget(0.98, t, 3) == 3, "demand above Critical gives Critical");
    check(pressureTarget(0.98, t, 1) == 1, "maxLevel caps the level");

    using dxvk::vram_budget::requestsHostRelease;
    check(requestsHostRelease(2, 2, 1), "High with memory to release asks the host");
    check(!requestsHostRelease(2, 2, 0), "a held level with nothing to release does not ask the host");
    check(!requestsHostRelease(1, 2, 1), "below the signal level the host is not asked");
  }

  // A model of DxvkMemoryAllocator for one chunk class: the real free list and own-memory rule, the
  // chunk order of allocFromChunks and tryAllocFromType, the draining marks of updateDrainingChunks
  // and the one-spare-empty-chunk rule of freeChunkMemory. The VRAM budget is over its High threshold
  // throughout, the case where the old code opened new chunks instead of reusing draining ones.
  struct ModelAllocator {
    bool reuseDraining = true;
    uint64_t ownMemoryMinSize = 0;
    uint64_t chunkSize = 32 * kMiB;

    struct Chunk {
      FreeList list;
      bool draining = false;
      explicit Chunk(uint64_t size) : list(size) { }
    };
    struct Allocation {
      Chunk* chunk;
      uint64_t offset;
      uint64_t length;
    };
    std::vector<std::unique_ptr<Chunk>> chunks;
    uint64_t ownBytes = 0;
    uint32_t chunksMade = 0;

    uint64_t allocated() const {
      return chunks.size() * chunkSize + ownBytes;
    }

    Allocation alloc(uint64_t size) {
      if (dxvk::memory_policy::allocatesOwnMemory(size, ownMemoryMinSize, 0, 4096)) {
        ownBytes += size;
        return { nullptr, 0, size };
      }
      for (const bool useDraining : { false, true }) {
        if (useDraining && !reuseDraining) {
          break;
        }
        // The fullest chunk that fits is tried first.
        std::vector<Chunk*> order;
        for (const auto& chunk : chunks) {
          if (chunk->list.freeBytes() >= size && (!chunk->draining || useDraining)) {
            order.push_back(chunk.get());
          }
        }
        std::stable_sort(order.begin(), order.end(), [] (const Chunk* a, const Chunk* b) { return a->list.freeBytes() < b->list.freeBytes(); });
        for (Chunk* chunk : order) {
          uint64_t length = 0;
          const uint64_t offset = chunk->list.alloc(size, 256, length);
          if (offset != FreeList::kInvalid) {
            return { chunk, offset, length };
          }
        }
      }
      chunks.push_back(std::make_unique<Chunk>(chunkSize));
      chunksMade++;
      uint64_t length = 0;
      const uint64_t offset = chunks.back()->list.alloc(size, 256, length);
      return { chunks.back().get(), offset, length };
    }

    void free(const Allocation& allocation) {
      if (allocation.chunk == nullptr) {
        ownBytes -= allocation.length;
        return;
      }
      allocation.chunk->list.free(allocation.offset, allocation.length);
      if (!allocation.chunk->list.isEmpty()) {
        return;
      }
      allocation.chunk->draining = false;
      // One empty chunk is kept as a spare.
      uint32_t empty = 0;
      for (const auto& chunk : chunks) {
        empty += chunk->list.isEmpty() ? 1 : 0;
      }
      if (empty > 1) {
        chunks.erase(std::find_if(chunks.begin(), chunks.end(), [&] (const auto& c) { return c.get() == allocation.chunk; }));
      }
    }

    // updateDrainingChunks with the default slackPercent 25 and drainOccupancyPercent 50.
    void updateDraining() {
      uint64_t classBytes = 0, classFree = 0;
      for (const auto& chunk : chunks) {
        chunk->draining = false;
        classBytes += chunk->list.size();
        classFree += chunk->list.freeBytes();
      }
      if (double(classFree) < 0.25 * double(classBytes)) {
        return;
      }
      std::vector<Chunk*> candidates;
      uint64_t keptFree = 0;
      uint32_t kept = 0;
      for (const auto& chunk : chunks) {
        const uint64_t used = chunk->list.size() - chunk->list.freeBytes();
        if (used > 0 && double(used) < 0.5 * double(chunk->list.size())) {
          candidates.push_back(chunk.get());
        } else {
          keptFree += chunk->list.freeBytes();
          kept++;
        }
      }
      if (kept == 0) {
        return;
      }
      std::stable_sort(candidates.begin(), candidates.end(), [] (const Chunk* a, const Chunk* b) { return a->list.freeBytes() > b->list.freeBytes(); });
      uint64_t moved = 0;
      for (Chunk* chunk : candidates) {
        const uint64_t used = chunk->list.size() - chunk->list.freeBytes();
        if (moved + used > keptFree) {
          break;
        }
        moved += used;
        chunk->draining = true;
      }
    }
  };

  struct ChurnResult {
    uint64_t liveBytes = 0;        // at the end
    uint64_t allocatedMid = 0;     // allocated at half time
    uint64_t allocatedEnd = 0;
    uint64_t allocatedPeak = 0;
    uint32_t chunksMade = 0;
  };

  // Streams textures in and out: a constant number of live textures, one replaced per step. A fifth of
  // them live 50 times longer, like textures of the cell the player stays in, and pin their chunks.
  // largeShare of the textures are 11-21 MiB (4K), the others smallMin-smallMax.
  ChurnResult runChurn(ModelAllocator& allocator, double largeShare, uint64_t smallMin, uint64_t smallMax, uint32_t liveCount, uint32_t steps, uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<uint64_t> largeDist(11 * kMiB, 21 * kMiB);
    std::uniform_int_distribution<uint64_t> smallDist(smallMin, smallMax);
    std::uniform_real_distribution<double> unit(0.0, 1.0);

    struct Texture {
      ModelAllocator::Allocation allocation;
      uint64_t size;
      double weight;
    };
    std::vector<Texture> live;
    uint64_t liveBytes = 0;
    auto add = [&] () {
      const uint64_t size = (unit(rng) < largeShare ? largeDist(rng) : smallDist(rng)) & ~uint64_t(0xffff);
      const double weight = unit(rng) < 0.2 ? 0.02 : 1.0;
      live.push_back({ allocator.alloc(size), size, weight });
      liveBytes += size;
    };
    for (uint32_t i = 0; i < liveCount; i++) {
      add();
    }

    ChurnResult result;
    for (uint32_t step = 0; step < steps; step++) {
      // Picks a texture to free in proportion to its weight.
      double total = 0.0;
      for (const Texture& t : live) {
        total += t.weight;
      }
      double pick = unit(rng) * total;
      size_t victim = 0;
      for (; victim + 1 < live.size(); victim++) {
        pick -= live[victim].weight;
        if (pick <= 0.0) {
          break;
        }
      }
      allocator.free(live[victim].allocation);
      liveBytes -= live[victim].size;
      live[victim] = live.back();
      live.pop_back();
      add();

      // The budget marks draining chunks every 60 frames, here every 16 replacements.
      if (step % 16 == 0) {
        allocator.updateDraining();
      }
      result.allocatedPeak = std::max(result.allocatedPeak, allocator.allocated());
      if (step == steps / 2) {
        result.allocatedMid = allocator.allocated();
      }
    }
    result.liveBytes = liveBytes;
    result.allocatedEnd = allocator.allocated();
    result.chunksMade = allocator.chunksMade;
    return result;
  }

  void print(const char* name, const ChurnResult& r) {
    std::cout << name << ": live " << (r.liveBytes / kMiB) << " MiB, allocated mid " << (r.allocatedMid / kMiB)
              << " MiB, end " << (r.allocatedEnd / kMiB) << " MiB, peak " << (r.allocatedPeak / kMiB)
              << " MiB, chunks made " << r.chunksMade << "\n";
  }

  ChurnResult runPolicy(bool reuseDraining, uint64_t ownMemoryMinSize, double largeShare, uint32_t liveCount, uint32_t steps, uint32_t seed) {
    ModelAllocator allocator;
    allocator.reuseDraining = reuseDraining;
    allocator.ownMemoryMinSize = ownMemoryMinSize;
    return runChurn(allocator, largeShare, kMiB / 4, 4 * kMiB, liveCount, steps, seed);
  }

  // Streamed game textures, mostly small with 15% 4K textures of 11-21 MiB, in 32 MiB scene-content chunks
  // (the A Storywealth logs: 11-21 MiB textures next to an average texture of 0.5 MiB).
  void testMixedTextureChurnIsBounded() {
    for (const uint32_t seed : { 7u, 8u, 9u }) {
      const ChurnResult old = runPolicy(false, 32 * kMiB, 0.15, 1500, 60000, seed);
      print("mixed textures, before (no draining reuse over budget, own memory from 32 MiB)", old);
      const ChurnResult reuse = runPolicy(true, 32 * kMiB, 0.15, 1500, 60000, seed);
      print("mixed textures, draining reuse only", reuse);
      const ChurnResult fixed = runPolicy(true, 8 * kMiB, 0.15, 1500, 60000, seed);
      print("mixed textures, after (draining reuse, own memory from 8 MiB)", fixed);

      check(double(old.allocatedPeak) > 1.4 * double(old.liveBytes), "the model must reproduce the growth before the fix");
      check(reuse.allocatedPeak < old.allocatedPeak, "reusing draining chunks must hold less memory than opening new ones");
      check(double(fixed.allocatedPeak) < 1.25 * double(fixed.liveBytes), "after the fix, allocated memory must stay near the live textures");
      check(fixed.chunksMade * 4 < old.chunksMade, "after the fix, far fewer chunks must be opened");
    }
  }

  // Only 11-21 MiB textures: with memory of their own, allocated memory is exactly the live textures.
  void testLargeTextureChurnIsBounded() {
    const ChurnResult old = runPolicy(false, 32 * kMiB, 1.0, 200, 20000, 7);
    print("4K textures only, before", old);
    const ChurnResult fixed = runPolicy(true, 8 * kMiB, 1.0, 200, 20000, 7);
    print("4K textures only, after", fixed);

    check(old.allocatedEnd > old.liveBytes, "before the fix, 4K textures leave holes in their chunks");
    check(fixed.allocatedEnd == fixed.liveBytes && fixed.chunksMade == 0, "after the fix, 4K textures must not use chunks");
  }
}

int main() {
  try {
    testFreeListMergesAndCountsUsableSpace();
    testOwnMemoryDecision();
    testPressureTarget();
    testMixedTextureChurnIsBounded();
    testLargeTextureChurnIsBounded();
    std::cout << "All passed\n";
  } catch (const dxvk::DxvkError& error) {
    std::cerr << error.message() << std::endl;
    return 1;
  }

  return 0;
}
