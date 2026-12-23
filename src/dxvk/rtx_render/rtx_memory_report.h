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

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include "../dxvk_memory.h"
#include "rtx_common_object.h"
#include "rtx_derived_texture_cache.h"
#include "rtx_memory_watch.h"
#include "rtx_out_of_view_memory.h"

namespace dxvk {

  class DxvkImage;
  struct BlasEntry;

  // Says what fills the memory: what each kind of resource takes, how much of it Remix only keeps for later, and what
  // still takes memory although the application released it. The menu, the log and remixapi_GetMemoryReport show it.
  //
  // It also warns, once and in plain words, about a number that only ever grows and about settings that hold a lot of
  // memory. It never frees anything.
  //
  // The figures of the allocator are read when they are asked for. The others come from a pass over Remix's caches that
  // starts every few seconds and looks at a small number of entries per frame.
  class RtxMemoryReport : public CommonDeviceObject {
    friend class ImGUI;

  public:
    // An object of the API that nothing has used for this long counts as unused. Long pauses, such as loading screens,
    // count as one short frame (DerivedTextureClock).
    static constexpr uint64_t kUnusedMs = 5 * 60 * 1000;

    explicit RtxMemoryReport(DxvkDevice* device);

    struct Amount {
      uint64_t bytes = 0;
      uint32_t count = 0;

      void add(uint64_t size) {
        bytes += size;
        count++;
      }
      void add(const Amount& other) {
        bytes += other.bytes;
        count += other.count;
      }
    };

    // One kind of memory. A field stays 0 where Remix does not know it.
    struct Content {
      uint64_t videoMemoryBytes = 0;
      uint64_t keptBytes = 0;       // Part of videoMemoryBytes that nothing in the scene uses now.
      uint64_t displacedBytes = 0;  // Lies in system memory now, because video memory was full.
      uint64_t movedBytes = 0;      // Went to system memory for lack of room since the start.
      uint64_t refusedCount = 0;    // Allocations that were left out for lack of room since the start.
    };

    struct Figures {
      // The first pass over the caches is complete, so every field has a value.
      bool isComplete = false;
      uint32_t frame = 0;

      // The driver's figures for the whole process, and free space inside the blocks that Remix allocated.
      uint64_t videoMemoryBudgetBytes = 0;
      uint64_t videoMemoryUsedBytes = 0;
      uint64_t unusedBlockBytes = 0;
      uint64_t processSystemMemoryBytes = 0;
      uint64_t availableSystemMemoryBytes = 0;

      // By DxvkMemoryStats::Category.
      std::array<Content, DxvkMemoryStats::Category::Count> contents;

      // Textures that the application released and that still take memory.
      Amount releasedImages;
      // The part of them that API materials name and rtx.keepTexturesForTagging does not keep.
      Amount releasedImagesInMaterials;
      // The part of them that rtx.keepTexturesForTagging keeps.
      Amount releasedImagesForTagging;
      // D3D11 textures that the application released and only a host's import token keeps.
      Amount releasedImportTextures;
      // Geometry that no object in the scene uses, with its acceleration structures.
      Amount unusedGeometry;
      // API objects that exist and that nothing has used for kUnusedMs.
      Amount unusedMeshes;
      Amount unusedMaterials;
      Amount unusedTextures;

      // Textures that Remix made from others and dropped, and how many of them it had to make again soon after.
      // A second number that keeps rising means that Remix throws away what it still needs.
      uint64_t droppedCount = 0;
      uint64_t returnedCount = 0;

      // rtx.memory.keepOutOfView: what goes first when memory runs short, and the same two numbers for it.
      bool keepsOutOfView = false;
      uint64_t outOfViewBytes = 0;
      OutOfViewMemory::Counts outOfView;
    };

    // CS thread, once per frame at its end.
    void update();

    // The name that the menu and the log show.
    static const char* contentName(DxvkMemoryStats::Category category);

    // Any thread. Costs a walk over the memory blocks, so it is not for every draw.
    Figures figures() const;

    // Any thread. Writes the report to the log at the end of the next pass.
    void requestLog() { m_logRequested.store(true, std::memory_order_relaxed); }

    // CS thread. An API mesh was submitted whose geometry a mod replaced, so nothing in the scene names the mesh.
    void noteReplacedMesh(uint64_t mesh) { m_replacedMeshes.insert(mesh); }

    // Any thread. The frontend's own derived textures dropped and made again so far.
    void noteDerivedTextures(uint64_t dropped, uint64_t returned) {
      m_frontendDropped.store(dropped, std::memory_order_relaxed);
      m_frontendReturned.store(returned, std::memory_order_relaxed);
    }

  private:
    // The steps of a pass. Each sums up into its own Sums, so it can start over when its container is rehashed.
    enum class Phase : uint32_t {
      DrawnGeometry,     // Geometry of draws, SceneManager::m_drawCallCache.
      KeptGeometry,      // DrawCallCache::getKept.
      RetainedGeometry,  // Geometry of retained instances, RetainedScene::m_geometry.
      RetainedEntries,   // The retained instances, whose meshes and materials are in use even while they are hidden.
      Micromaps,
      MaterialTextures,  // Streamed replacement textures.
      ApiTextures,
      ApiMeshes,
      ApiMaterials,
      Count
    };

    struct Sums {
      Amount unused;
      uint64_t accelerationBytes = 0;
      Amount releasedImages;
    };

    void runPass(uint64_t nowMs);
    void startPass();
    // Returns true when the phase is complete.
    bool runPhase(size_t& maxElements);
    void finishPass(uint64_t nowMs);
    void addGeometry(const BlasEntry& entry, Sums& sums);
    void watchGrowth(const Figures& figures, uint64_t nowMs);
    void giveHints(const Figures& figures);
    void writeLog(const Figures& figures) const;

    // Members without a note belong to the CS thread.
    DerivedTextureClock m_clock;
    bool m_isRunning = false;
    uint64_t m_lastPassMs = 0;
    Phase m_phase = Phase::DrawnGeometry;
    BucketCursor m_cursor;
    size_t m_tableIndex = 0;
    std::array<Sums, static_cast<uint32_t>(Phase::Count)> m_sums;
    std::unordered_set<uint64_t> m_usedMeshes;            // Handles of the API meshes that the scene uses.
    std::unordered_set<uint64_t> m_usedMaterials;         // Handles of the API materials that those meshes and retained instances name.
    std::unordered_set<uint64_t> m_replacedMeshes;        // Filled by noteReplacedMesh since the last pass.
    std::unordered_set<const DxvkImage*> m_keptImages;    // What rtx.keepTexturesForTagging keeps.
    std::unordered_set<const DxvkImage*> m_seenImages;    // Images that the running phase has counted.
    XXH64_hash_t m_releasedImageInMaterial = 0;           // The hash of one of them, for the hint.
    UnusedTracker<uint64_t> m_meshUse;
    UnusedTracker<uint64_t> m_materialUse;
    UnusedTracker<uint64_t> m_textureUse;
    Amount m_taggedImages;

    // The numbers whose steady growth means a leak, in the order of the table in watchGrowth.
    static constexpr size_t kWatchCount = 7;
    std::array<GrowthWatch, kWatchCount> m_watches;

    uint64_t m_nextLogMs = 0;
    uint64_t m_lastLogMs = 0;
    uint32_t m_lastPressureLevel = 0;
    bool m_hintedTagging = false;
    bool m_hintedGeometry = false;
    bool m_hintedTextureBudget = false;
    bool m_hintedMaterials = false;

    std::atomic<bool> m_logRequested { false };
    std::atomic<uint64_t> m_frontendDropped { 0 };
    std::atomic<uint64_t> m_frontendReturned { 0 };

    // What the last complete pass found. Guarded by m_mutex.
    mutable std::mutex m_mutex;
    Figures m_found;
  };

}
