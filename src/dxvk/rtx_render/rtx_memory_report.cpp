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
#include "rtx_memory_report.h"

#include <algorithm>
#include <chrono>
#include <new>

#include "dxvk_device.h"
#include "dxvk_image.h"
#include "rtx_accel_manager.h"
#include "rtx_asset_replacer.h"
#include "rtx_fork_hooks.h"
#include "rtx_fork_pom_cone_map.h"
#include "rtx_geometry_utils.h"
#include "rtx_opacity_micromap_manager.h"
#include "rtx_options.h"
#include "rtx_retained_scene.h"
#include "rtx_scene_manager.h"
#include "rtx_texture_manager.h"
#include "rtx_vram_budget.h"
#include "../imgui/dxvk_imgui.h"
#include "../../util/util_env.h"

namespace dxvk {

  namespace {
    // Pause between two passes, and the entries that one frame looks at.
    constexpr uint64_t kPassPauseMs = 5000;
    constexpr size_t kEntriesPerFrame = 128;

    // The log gets a report soon after the start, then at long intervals, and when memory gets short.
    constexpr uint64_t kFirstLogMs = 2 * 60 * 1000;
    constexpr uint64_t kLogIntervalMs = 10 * 60 * 1000;
    constexpr uint64_t kPressureLogPauseMs = 60 * 1000;

    std::string megabytes(uint64_t bytes) {
      return str::format((bytes + (1u << 19)) >> 20, " MB");
    }

    std::string describe(const RtxMemoryReport::Amount& amount) {
      return str::format(amount.count, " (", megabytes(amount.bytes), ")");
    }
  }

  RtxMemoryReport::RtxMemoryReport(DxvkDevice* device)
    : CommonDeviceObject(device)
    , m_nextLogMs(kFirstLogMs) { }

  const char* RtxMemoryReport::contentName(DxvkMemoryStats::Category category) {
    switch (category) {
    case DxvkMemoryStats::Category::AppTexture: return "Game textures and render targets";
    case DxvkMemoryStats::Category::AppBuffer: return "Game buffers";
    case DxvkMemoryStats::Category::RTXMaterialTexture: return "Material textures";
    case DxvkMemoryStats::Category::RTXReplacementGeometry: return "Replacement and API meshes";
    case DxvkMemoryStats::Category::RTXSceneGeometry: return "Scene geometry";
    case DxvkMemoryStats::Category::RTXAccelerationStructure: return "Acceleration structures";
    case DxvkMemoryStats::Category::RTXOpacityMicromap: return "Opacity micromaps";
    case DxvkMemoryStats::Category::RTXRenderTarget: return "Remix render targets";
    case DxvkMemoryStats::Category::RTXBuffer: return "Other Remix buffers";
    default: return "Unknown";
    }
  }

  void RtxMemoryReport::update() {
    ScopedCpuProfileZone();
    const uint64_t nowMs = m_clock.advance(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count()));

    const uint32_t level = vram_budget::level();
    if (level > m_lastPressureLevel && (m_lastLogMs == 0 || nowMs - m_lastLogMs >= kPressureLogPauseMs)) {
      requestLog();
    }
    m_lastPressureLevel = level;

    // The report must not end the game when it is the one that finds no memory.
    try {
      runPass(nowMs);
    } catch (const std::bad_alloc&) {
      m_isRunning = false;
      m_lastPassMs = nowMs;
    }
  }

  void RtxMemoryReport::runPass(uint64_t nowMs) {
    if (!m_isRunning) {
      const bool isDue = m_lastPassMs == 0 || nowMs - m_lastPassMs >= kPassPauseMs || m_logRequested.load(std::memory_order_relaxed);
      if (!isDue) {
        return;
      }
      startPass();
    }

    size_t left = kEntriesPerFrame;
    while (left > 0 && runPhase(left)) {
      m_phase = static_cast<Phase>(static_cast<uint32_t>(m_phase) + 1);
      m_tableIndex = 0;
      m_seenImages.clear();
      if (m_phase == Phase::Count) {
        m_isRunning = false;
        m_lastPassMs = std::max<uint64_t>(nowMs, 1);
        finishPass(nowMs);
        return;
      }
    }
  }

  void RtxMemoryReport::startPass() {
    m_isRunning = true;
    m_phase = Phase::DrawnGeometry;
    m_cursor = BucketCursor();
    m_tableIndex = 0;
    m_sums.fill(Sums());
    m_usedMeshes.clear();
    m_usedMaterials.clear();
    m_seenImages.clear();
    m_keptImages.clear();
    m_taggedImages = Amount();
    m_releasedImageInMaterial = 0;
    ImGUI::visitKeptTextures([this](const DxvkImage& image) {
      if (m_keptImages.insert(&image).second && image.isHeldAfterAppRelease()) {
        m_taggedImages.add(image.memSize());
      }
    });
  }

  void RtxMemoryReport::addGeometry(const BlasEntry& entry, Sums& sums) {
    if (!entry.getLinkedInstances().empty()) {
      if (const remixapi_MeshHandle mesh = entry.input.getGeometryData().externalMesh) {
        m_usedMeshes.insert(reinterpret_cast<uint64_t>(mesh));
      }
      return;
    }

    const RaytraceGeometry& geometry = entry.modifiedGeometryData;
    uint64_t geometryBytes = geometry.indexCacheBuffer != nullptr ? geometry.indexCacheBuffer->info().size : 0;
    for (const Rc<DxvkBuffer>& buffer : geometry.historyBuffer) {
      // An API mesh's own buffer stays with the mesh.
      if (buffer != nullptr && !isAliasableGeometryBuffer(*buffer)) {
        geometryBytes += buffer->info().size;
      }
    }
    sums.unused.add(geometryBytes);

    for (const PooledBlas* blas : { entry.dynamicBlas.ptr(), entry.spareDynamicBlas.ptr() }) {
      if (blas != nullptr && blas->accelStructure != nullptr) {
        sums.accelerationBytes += blas->accelStructure->info().size;
      }
    }
  }

  bool RtxMemoryReport::runPhase(size_t& maxElements) {
    SceneManager& scene = m_device->getCommon()->getSceneManager();
    RtxTextureManager& textures = m_device->getCommon()->getTextureManager();
    const uint64_t nowMs = m_clock.now();
    Sums& sums = m_sums[static_cast<uint32_t>(m_phase)];

    const auto walk = [&](auto& container, const auto& visit) {
      const BucketCursor::Result result = m_cursor.walk(container, maxElements, visit);
      if (result == BucketCursor::Result::Restart) {
        sums = Sums();
        m_seenImages.clear();
      }
      return result == BucketCursor::Result::Done;
    };

    switch (m_phase) {
    case Phase::DrawnGeometry:
      return walk(scene.m_drawCallCache.getEntries(), [&](const auto& item) { addGeometry(item.second, sums); });

    case Phase::RetainedGeometry:
      if (!walk(scene.m_retainedScene->m_geometry, [&](const auto& item) { addGeometry(item.second->blas, sums); })) {
        return false;
      }
      for (const auto& geometry : scene.m_retainedScene->m_retiredGeometry) {
        addGeometry(geometry->blas, sums);
      }
      return true;

    case Phase::RetainedEntries:
      return walk(scene.m_retainedScene->m_entries, [&](const auto& item) {
        if (!item.second.frontend) {
          m_usedMeshes.insert(reinterpret_cast<uint64_t>(item.second.desc.mesh));
          m_usedMaterials.insert(reinterpret_cast<uint64_t>(item.second.desc.materialOverride));
        }
      });

    case Phase::Micromaps: {
      if (scene.m_opacityMicromapManager == nullptr) {
        return true;
      }
      // The ray scenes of the current and the previous frame may use a micromap.
      constexpr uint32_t kInUseFrames = 2;
      const OpacityMicromapManager& micromaps = *scene.m_opacityMicromapManager;
      return walk(micromaps.m_ommCache, [&](const auto& item) {
        if (micromaps.m_tracedFrameIndex - item.second.lastUseFrameIndex > kInUseFrames) {
          sums.unused.add(item.second.getDeviceSize());
        }
      });
    }

    case Phase::MaterialTextures: {
      std::lock_guard lock { textures.m_assetHashToTextures_mutex };
      return walk(textures.m_assetHashToTextures, [&](const auto& item) {
        const Rc<ManagedTexture>& texture = item.second;
        if (texture != nullptr && texture->m_refCount <= 0 && texture->m_currentMipView != nullptr) {
          sums.unused.add(texture->m_currentMipView->image()->memSize());
        }
      });
    }

    case Phase::ApiTextures: {
      const std::vector<TextureRef>& table = textures.getTextureTable();
      for (; m_tableIndex < table.size() && maxElements > 0; m_tableIndex++, maxElements--) {
        const TextureRef& texture = table[m_tableIndex];
        if (!texture.isValid() || texture.getManagedTexture() != nullptr || !fork_hooks::isApiTexture(texture.getUniqueKey())) {
          continue;
        }
        const uint64_t idleMs = m_textureUse.note(texture.getUniqueKey(), textures.isTextureInUse(texture.getUniqueKey()), nowMs);
        const DxvkImageView* view = texture.getImageView();
        if (idleMs >= kUnusedMs && view != nullptr && m_seenImages.insert(view->image().ptr()).second) {
          sums.unused.add(view->image()->memSize());
        }
      }
      return m_tableIndex >= table.size();
    }

    case Phase::ApiMeshes:
      return walk(scene.m_pReplacer->m_extMeshes, [&](const auto& item) {
        const uint64_t mesh = reinterpret_cast<uint64_t>(item.first);
        const bool isUsed = m_usedMeshes.count(mesh) != 0 || m_replacedMeshes.count(mesh) != 0;
        if (m_meshUse.note(mesh, isUsed, nowMs) < kUnusedMs) {
          for (const RasterGeometry& geometry : *item.second) {
            m_usedMaterials.insert(reinterpret_cast<uint64_t>(geometry.externalMaterial));
          }
          return;
        }
        uint64_t bytes = 0;
        std::unordered_set<const DxvkBuffer*> counted;
        for (const RasterGeometry& geometry : *item.second) {
          for (const RasterBuffer* slice : { &geometry.positionBuffer, &geometry.normalBuffer, &geometry.texcoordBuffer, &geometry.color0Buffer,
                                             &geometry.indexBuffer, &geometry.blendWeightBuffer, &geometry.blendIndicesBuffer }) {
            if (slice->defined() && counted.insert(slice->buffer().ptr()).second) {
              bytes += slice->buffer()->info().size;
            }
          }
        }
        sums.unused.add(bytes);
      });

    case Phase::ApiMaterials:
      return walk(scene.m_pReplacer->m_extMaterials, [&](auto& item) {
        const uint64_t material = reinterpret_cast<uint64_t>(item.first);
        const bool isUsed = m_usedMaterials.count(material) != 0 || scene.m_liveMaterialSlots.count(material) != 0;
        if (m_materialUse.note(material, isUsed, nowMs) >= kUnusedMs) {
          sums.unused.add(0);
        }
        if (!item.second) {
          return;
        }
        AssetReplacer::forEachTexture(*item.second, [&](const TextureRef& texture) {
          const DxvkImageView* view = texture.isValid() ? texture.getImageView() : nullptr;
          if (view == nullptr || !view->image()->isHeldAfterAppRelease()) {
            return;
          }
          const DxvkImage& image = *view->image();
          if (m_keptImages.count(&image) == 0 && m_seenImages.insert(&image).second) {
            sums.releasedImages.add(image.memSize());
            m_releasedImageInMaterial = image.getHash();
          }
        });
      });

    default:
      return true;
    }
  }

  void RtxMemoryReport::finishPass(uint64_t nowMs) {
    m_meshUse.endPass();
    m_materialUse.endPass();
    m_textureUse.endPass();
    m_replacedMeshes.clear();

    const auto sums = [this](Phase phase) -> const Sums& { return m_sums[static_cast<uint32_t>(phase)]; };
    SceneManager& scene = m_device->getCommon()->getSceneManager();
    AccelManager::MemoryBreakdown acceleration;
    scene.m_accelManager.getMemoryBreakdown(acceleration);

    Figures found;
    found.isComplete = true;
    found.frame = m_device->getCurrentFrameId();

    const Amount drawn = sums(Phase::DrawnGeometry).unused;
    const Amount retained = sums(Phase::RetainedGeometry).unused;
    const uint64_t unusedBlasBytes = sums(Phase::DrawnGeometry).accelerationBytes + sums(Phase::RetainedGeometry).accelerationBytes;
    found.unusedGeometry.add(drawn);
    found.unusedGeometry.add(retained);
    found.contents[DxvkMemoryStats::Category::RTXSceneGeometry].keptBytes = found.unusedGeometry.bytes;
    found.contents[DxvkMemoryStats::Category::RTXAccelerationStructure].keptBytes = acceleration.pooledIdleBytes + unusedBlasBytes;
    found.contents[DxvkMemoryStats::Category::RTXOpacityMicromap].keptBytes = sums(Phase::Micromaps).unused.bytes;
    found.contents[DxvkMemoryStats::Category::RTXMaterialTexture].keptBytes = sums(Phase::MaterialTextures).unused.bytes;
    found.unusedGeometry.bytes += unusedBlasBytes;

    found.unusedTextures = sums(Phase::ApiTextures).unused;
    found.unusedMeshes = sums(Phase::ApiMeshes).unused;
    found.unusedMaterials = sums(Phase::ApiMaterials).unused;
    found.releasedImagesInMaterials = sums(Phase::ApiMaterials).releasedImages;
    found.releasedImagesForTagging = m_taggedImages;
    const vram_budget::ImportTokenStats tokens = vram_budget::importTokenStats();
    found.releasedImportTextures = Amount { tokens.onlyTokenHoldsBytes, tokens.onlyTokenHolds };

    m_device->getCommon()->metaPomConeMaps().getDropCounts(found.droppedCount, found.returnedCount);
    found.droppedCount += m_frontendDropped.load(std::memory_order_relaxed);
    found.returnedCount += m_frontendReturned.load(std::memory_order_relaxed);

    OutOfViewMemory& outOfView = m_device->getCommon()->metaOutOfViewMemory();
    found.keepsOutOfView = outOfView.isActive();
    found.outOfViewBytes = outOfView.budget().dueBytes();
    found.outOfView = outOfView.counts();

    {
      std::lock_guard lock { m_mutex };
      m_found = found;
    }

    const Figures complete = figures();
    watchGrowth(complete, nowMs);
    giveHints(complete);
    if (m_logRequested.exchange(false, std::memory_order_relaxed) || nowMs >= m_nextLogMs) {
      m_lastLogMs = std::max<uint64_t>(nowMs, 1);
      m_nextLogMs = nowMs + kLogIntervalMs;
      writeLog(complete);
    }
  }

  RtxMemoryReport::Figures RtxMemoryReport::figures() const {
    Figures figures;
    {
      std::lock_guard lock { m_mutex };
      figures = m_found;
    }

    DxvkMemoryAllocator& allocator = m_device->getCommon()->memoryManager();
    const VkPhysicalDeviceMemoryProperties& properties = allocator.getMemoryProperties();
    for (uint32_t heap = 0; heap < properties.memoryHeapCount; heap++) {
      if (!(properties.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) {
        continue;
      }
      const DxvkMemoryStats& stats = allocator.getMemoryStats(heap);
      for (uint32_t c = DxvkMemoryStats::Category::First; c <= DxvkMemoryStats::Category::Last; c++) {
        figures.contents[c].videoMemoryBytes += stats.usedByCategory(static_cast<DxvkMemoryStats::Category>(c));
      }
      figures.unusedBlockBytes += allocator.getChunkUsage(heap).freeBytes;
    }
    for (uint32_t c = DxvkMemoryStats::Category::First; c <= DxvkMemoryStats::Category::Last; c++) {
      const auto category = static_cast<DxvkMemoryStats::Category>(c);
      Content& content = figures.contents[c];
      content.keptBytes = std::min(content.keptBytes, content.videoMemoryBytes);
      content.displacedBytes = allocator.getDisplacedBytes(category);
      content.movedBytes = allocator.getSystemMemoryFallbackBytes(category);
      content.refusedCount = allocator.getRefusedCount(category);
    }

    const DxvkAdapterMemoryInfo heaps = m_device->adapter()->getMemoryHeapInfo();
    for (uint32_t heap = 0; heap < heaps.heapCount; heap++) {
      if (heaps.heaps[heap].heapFlags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
        figures.videoMemoryUsedBytes += heaps.heaps[heap].memoryAllocated;
        figures.videoMemoryBudgetBytes += heaps.heaps[heap].memoryBudget;
      }
    }

    const DxvkAppImageStats& images = DxvkAppImageStats::get();
    figures.releasedImages.count = uint32_t(std::max<int64_t>(images.heldAfterRelease.load(), 0));
    figures.releasedImages.bytes = uint64_t(std::max<int64_t>(images.heldAfterReleaseBytes.load(), 0));

    env::getAvailableSystemPhysicalMemory(figures.availableSystemMemoryBytes);
    env::getProcessMemoryUsage(figures.processSystemMemoryBytes);
    return figures;
  }

  void RtxMemoryReport::watchGrowth(const Figures& figures, uint64_t nowMs) {
    struct Watched {
      const Amount& amount;
      const char* what;
      const char* advice;
    };
    const std::array<Watched, kWatchCount> watched = { {
      { figures.releasedImages, "Textures that the game has released and that still take memory",
        "Something still refers to them. The memory report in this log and in the menu says what it knows about it." },
      { figures.releasedImagesInMaterials, "Released game textures that API materials still name",
        "They go when the host destroys these materials or gives them other textures." },
      { figures.releasedImportTextures, "Released D3D11 textures that only a host's import token keeps",
        "They go when the host calls ReleaseD3D11Texture." },
      { figures.unusedMeshes, "API meshes that nothing has used for 5 minutes",
        "They stay until the host calls DestroyMesh." },
      { figures.unusedMaterials, "API materials that nothing has used for 5 minutes",
        "They stay until the host calls DestroyMaterial, and so do the textures they name." },
      { figures.unusedTextures, "API textures that no material in the scene has used for 5 minutes",
        "They stay until the host calls DestroyTexture." },
      { figures.unusedGeometry, "Geometry that Remix keeps although nothing in the scene uses it",
        "It should go after rtx.numFramesToKeepBLAS frames. When that is a low number, please report this." },
    } };
    for (size_t i = 0; i < watched.size(); i++) {
      GrowthWatch& watch = m_watches[i];
      if (figures.keepsOutOfView && &watched[i].amount == &figures.unusedGeometry) {
        // It grows until memory runs short, as it should.
        watch = GrowthWatch();
        continue;
      }
      if (watch.note(nowMs, watched[i].amount.count)) {
        Logger::warn(str::format("[Memory] ", watched[i].what, ": ", describe(watched[i].amount), ", ", watch.grownBy(),
          " more than ", watch.grownMinutes(), " minutes ago, and the number only ever grows. ", watched[i].advice));
      }
    }
  }

  void RtxMemoryReport::giveHints(const Figures& figures) {
    constexpr uint64_t kManyBytes = uint64_t(256) << 20;

    if (!m_hintedTagging && figures.releasedImagesForTagging.bytes >= kManyBytes) {
      m_hintedTagging = true;
      Logger::warn(str::format("[Memory] rtx.keepTexturesForTagging is on and keeps textures that the game has released: ",
        describe(figures.releasedImagesForTagging), ". It is meant for tagging textures, so turn it off to play."));
    }

    constexpr uint32_t kManyFrames = 60;
    if (!m_hintedGeometry && RtxOptions::numFramesToKeepBLAS() > kManyFrames && figures.unusedGeometry.bytes >= kManyBytes) {
      m_hintedGeometry = true;
      Logger::warn(str::format("[Memory] rtx.numFramesToKeepBLAS is ", RtxOptions::numFramesToKeepBLAS(),
        ", so geometry that nothing uses any more stays for that many frames: ", describe(figures.unusedGeometry),
        ". A lower value frees it sooner."));
    }

    const uint64_t textureBudget = uint64_t(std::max(RtxOptions::TextureManager::fixedBudgetMiB(), 0)) << 20;
    if (!m_hintedTextureBudget && RtxOptions::TextureManager::fixedBudgetEnable() && figures.videoMemoryBudgetBytes != 0 &&
        textureBudget > figures.videoMemoryBudgetBytes) {
      m_hintedTextureBudget = true;
      Logger::warn(str::format("[Memory] rtx.texturemanager.fixedBudgetMiB allows ", megabytes(textureBudget),
        " of replacement textures, but the whole game has only ", megabytes(figures.videoMemoryBudgetBytes),
        " of video memory. Lower it, or turn rtx.texturemanager.fixedBudgetEnable off."));
    }

    if (!m_hintedMaterials && figures.releasedImagesInMaterials.count > 0) {
      m_hintedMaterials = true;
      Logger::warn(str::format("[Memory] API materials name textures that the game has released: ",
        describe(figures.releasedImagesInMaterials), ", one of them 0x", std::hex, m_releasedImageInMaterial, std::dec,
        ". They take memory until the host destroys these materials or gives them other textures."));
    }
  }

  void RtxMemoryReport::writeLog(const Figures& figures) const {
    std::string text = str::format(
      "[Memory] Report. The game uses ", megabytes(figures.videoMemoryUsedBytes), " of the ", megabytes(figures.videoMemoryBudgetBytes),
      " of video memory that it may use. ", megabytes(figures.unusedBlockBytes), " of that is free inside Remix's memory blocks.",
      "\n[Memory]   System memory: this process uses ", megabytes(figures.processSystemMemoryBytes), ", ",
      megabytes(figures.availableSystemMemoryBytes), " are free.");

    uint64_t refused = 0;
    for (uint32_t c = DxvkMemoryStats::Category::First; c <= DxvkMemoryStats::Category::Last; c++) {
      const Content& content = figures.contents[c];
      refused += content.refusedCount;
      text += str::format("\n[Memory]   ", contentName(static_cast<DxvkMemoryStats::Category>(c)), ": ", megabytes(content.videoMemoryBytes),
        content.keptBytes ? str::format(", of which nothing uses ", megabytes(content.keptBytes), " now") : std::string(),
        content.displacedBytes ? str::format(", and ", megabytes(content.displacedBytes), " more in system memory for lack of room") : std::string());
    }

    text += str::format(
      "\n[Memory]   Textures that the game released and that still take memory: ", describe(figures.releasedImages),
      ". API materials name ", describe(figures.releasedImagesInMaterials), " of them, and rtx.keepTexturesForTagging keeps ",
      describe(figures.releasedImagesForTagging), ".",
      "\n[Memory]   Released D3D11 textures that only a host's import token keeps: ", describe(figures.releasedImportTextures), ".",
      "\n[Memory]   API objects that nothing has used for 5 minutes: meshes ", describe(figures.unusedMeshes),
      ", materials ", figures.unusedMaterials.count, ", textures ", describe(figures.unusedTextures), ".",
      !figures.keepsOutOfView ? std::string() : str::format(
        "\n[Memory]   Kept for a quick return because it is only out of view: ", megabytes(figures.outOfViewBytes),
        ". It goes first when memory runs short. So far ", figures.outOfView.drops, " objects went, and ", figures.outOfView.returns, " (",
        megabytes(figures.outOfView.returnedBytes), ") were needed again within a minute."),
      "\n[Memory]   Since the start: ", refused, " allocations left out for lack of room, ", figures.droppedCount,
      " derived textures dropped, ", figures.returnedCount, " of them made again soon after.");
    Logger::status(text);
  }

}
