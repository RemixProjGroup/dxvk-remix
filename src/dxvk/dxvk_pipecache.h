#pragma once

#include <atomic>
#include <condition_variable>
#include <fstream>
#include <shared_mutex>
#include <string>
#include <vector>

#include "dxvk_include.h"
#include "dxvk_pipecache_save_policy.h"

#include "../util/sha1/sha1_util.h"
#include "../util/util_env.h"
#include "../util/util_time.h"
#include "../util/thread.h"
#include "rtx_render/rtx_option.h"

namespace dxvk {

  class DxvkDevice;

  /**
   * \brief Pipeline cache
   *
   * Allows the Vulkan implementation to
   * re-use previously compiled pipelines.
   *
   * Persisted across runs (rtx.pipelineCache.*). Every compute and ray tracing pipeline the runtime creates
   * goes through this one VkPipelineCache, the prewarm included. It is loaded at device creation from
   * <DXVK_STATE_CACHE_PATH or the working directory>/<exe>.remix-pipeline-cache, next to the DXVK state cache
   * (<exe>.dxvk-cache) it complements: the state cache records which pipelines a game needs, this one holds their
   * compiled code, so a run no longer depends on the driver's shared disk cache (on NVIDIA one 1 GiB LRU for every
   * Vulkan/OpenGL application). The file starts with a header checked against the device (vendor, device, driver
   * version, pipelineCacheUUID), the runtime build (version, build tag, and the module's size and write time) and a
   * checksum of the data; any mismatch, a short file or a bad checksum discards it and the cache is rebuilt.
   * rtx.pipelineCache.keepAcrossBuilds skips the build check. While loaded data is in use, a marker file
   * (<cache>.loading) exists until the startup prewarm finishes, no compile has run for a minute, or the device is
   * destroyed; a marker left by another process means that run ended there, and the saved cache is discarded instead
   * of loaded. The cache is saved after the runtime's compiles settle and at shutdown, through a temporary file
   * renamed over the old one.
   */
  class DxvkPipelineCache : public RcObject {

  public:
    RTX_OPTION("rtx.pipelineCache", bool, persist, true,
               "Keeps the runtime's compiled compute and ray tracing pipelines on disk between runs "
               "(<exe>.remix-pipeline-cache, next to the DXVK state cache), so startup does not recompile pipelines the "
               "driver's shader cache has evicted. The file is checked against the GPU, the driver and the runtime build, "
               "and a mismatched or damaged file is discarded and rebuilt. Read when the device is created.");
    RTX_OPTION("rtx.pipelineCache", bool, keepAcrossBuilds, false,
               "Loads a pipeline cache saved by another runtime build, as long as the GPU and driver match, so an update "
               "compiles only the shaders it changed. Off discards the cache whenever the runtime build changes, which "
               "costs a full compile after an update but cannot carry pipelines from an older build into a newer one. "
               "Read when the device is created.");
    RTX_OPTION("rtx.pipelineCache", uint32_t, maxSizeMB, 2048,
               "The largest pipeline cache file kept, in MB. A cache that grows past this is not saved and the old file "
               "is removed, so the next run starts a new one.");

    DxvkPipelineCache(DxvkDevice* device);
    ~DxvkPipelineCache();

    /**
     * \brief Pipeline cache handle
     * \returns Pipeline cache handle
     */
    VkPipelineCache handle() const {
      return m_handle;
    }

    // Held while a pipeline is created with this cache. Writing the cache out holds it exclusively,
    // since some drivers (Intel) crash in vkGetPipelineCacheData while pipelines are being added.
    class CreateScope {
    public:
      explicit CreateScope(const DxvkPipelineCache& cache)
        : m_count(cache.m_creationsInProgress) {
        // Counted before the wait for the lock, since the caller waits for its pipeline from here on.
        ++m_count;
        m_lock = std::shared_lock<std::shared_mutex>(cache.m_useLock);
      }
      ~CreateScope() { --m_count; }

      CreateScope(const CreateScope&) = delete;
      CreateScope& operator=(const CreateScope&) = delete;

    private:
      std::atomic<uint32_t>& m_count;
      std::shared_lock<std::shared_mutex> m_lock;
    };
    CreateScope lockForCreate() const { return CreateScope(*this); }

    // Pipelines being created right now, on the shader compile threads and on every other thread.
    uint32_t creationsInProgress() const { return m_creationsInProgress.load(); }

    // What happened to the saved file when the device was created.
    enum class LoadResult {
      Disabled,       // rtx.pipelineCache.persist is off.
      Missing,        // No file was saved yet.
      Loaded,         // The file matched this GPU, driver and runtime build.
      DeviceChanged,  // The file came from another GPU or driver.
      BuildChanged,   // The file came from another runtime build, and rtx.pipelineCache.keepAcrossBuilds is off.
      Damaged,        // The file was short, corrupt or refused by the driver.
      Abandoned,      // An earlier run that loaded the file ended before its startup prewarm finished.
    };
    LoadResult loadResult() const { return m_loadResult; }
    static const char* describe(LoadResult result);

    // A pipeline was created through this cache; `hit` from VK_PIPELINE_CREATION_FEEDBACK (1 / 0), or -1 when
    // the driver gave no feedback. `compiled` is RtxPipelineStats' verdict that the driver really compiled it.
    // `background` is true on a state cache worker, false when the creating frame waited for it.
    void notePipelineCreated(int hit, double milliseconds, bool remix, bool compiled, bool background);

    // Running totals for the startup prewarm and first-frames reports.
    struct CompileCounts {
      uint32_t remixCreated = 0;
      uint32_t remixCompiled = 0;
      uint64_t remixCompiledMicroseconds = 0;
      uint32_t onDemandCompiled = 0;
      uint64_t onDemandMicroseconds = 0;
      uint32_t backgroundCompiled = 0;
      uint64_t backgroundMicroseconds = 0;
    };
    CompileCounts compileCounts() const;

    // Once per frame (render thread): logs the hit / miss summary and saves in the background once the
    // runtime's compiles have settled (`compilesInFlight` 0) after the driver cache can have gained data since the
    // last save (a pipeline missed it or reported no creation feedback), or to retry a save that failed
    // (see PipelineCacheSavePolicy).
    void onFrame(uint32_t compilesInFlight);

    // Whether creation feedback (core in Vulkan 1.3) can be chained into pipeline create infos.
    bool feedbackSupported() const { return m_feedbackSupported; }

    // Set by RtxInitializer once the startup shader prewarm has finished. Pipelines compiled after it are
    // late compiles: the prewarm did not cover them. It also removes the load marker.
    void setStartupPrewarmDone();
    bool startupPrewarmDone() const { return m_startupPrewarmDone.load(); }

    // Counts a late compile and keeps the first kLoggedLateCompiles of the run by name for lateCompileList.
    // Returns whether it is still within those, which are also logged one line each.
    static constexpr uint32_t kLoggedLateCompiles = 64;
    bool noteLateCompile(const char* kind, const std::string& name, bool background);

    // Returns the late compiles kept so far as "<kind> <name> (on demand)" or "(in the background)", joined by "; ".
    // Returns "none" when there were none.
    std::string lateCompileList() const;

  private:

    mutable std::shared_mutex m_useLock;
    mutable std::atomic<uint32_t> m_creationsInProgress { 0 };

    struct Header;

    Rc<vk::DeviceFn>        m_vkd;
    VkPipelineCache         m_handle = VK_NULL_HANDLE;
    std::wstring            m_path;
    std::wstring            m_markerPath; // exists while loaded data is in use before the startup prewarm finished
    std::atomic<bool>       m_markerActive { false };
    std::vector<uint8_t>    m_identity;   // header fields the file must match: the device part, then the build text
    std::string             m_build;      // the build text: version, build tag, module size and write time
    bool                    m_feedbackSupported = false;

    std::atomic<uint32_t>   m_created { 0 };       // pipelines created this session
    std::atomic<uint32_t>   m_hits { 0 };
    std::atomic<uint32_t>   m_misses { 0 };
    std::atomic<uint32_t>   m_unknown { 0 };
    std::atomic<uint32_t>   m_untrustedHits { 0 };   // hits before the cache held a loaded or saved file
    std::atomic<bool>       m_hitsTrusted { false }; // the cache was loaded from its file, or saved once this run
    std::atomic<uint64_t>   m_missMicroseconds { 0 };
    uint32_t                m_changesAtLastSave = 0;   // PipelineCacheSavePolicy::cacheChanges when the last save started
    uint32_t                m_createdAtLastSummary = 0;
    dxvk::high_resolution_clock::time_point m_lastSave;
    dxvk::high_resolution_clock::time_point m_settledSince;  // when compilesInFlight last became 0
    bool                    m_settled = false;
    dxvk::thread            m_saveThread;
    std::atomic<bool>       m_saving { false };
    std::atomic<bool>       m_saveFailed { false };    // the last save did not reach the file
    std::atomic<uint32_t>   m_failedSaves { 0 };       // failed saves in a row (retried up to kMaxSaveRetries)
    std::atomic<bool>       m_restampPending { false }; // the file loaded was saved by another runtime build
    std::atomic<bool>       m_startupPrewarmDone { false };
    std::atomic<uint32_t>   m_lateCompiles { 0 };
    mutable dxvk::mutex     m_lateCompileMutex;
    std::vector<std::string> m_lateCompileNames;
    LoadResult              m_loadResult = LoadResult::Disabled;
    std::atomic<uint32_t>   m_remixCreated { 0 };
    std::atomic<uint32_t>   m_remixCompiled { 0 };
    std::atomic<uint64_t>   m_remixCompiledMicroseconds { 0 };
    std::atomic<uint32_t>   m_onDemandCompiled { 0 };
    std::atomic<uint64_t>   m_onDemandMicroseconds { 0 };
    std::atomic<uint32_t>   m_backgroundCompiled { 0 };
    std::atomic<uint64_t>   m_backgroundMicroseconds { 0 };

    void computeIdentity(DxvkDevice* device);
    std::vector<uint8_t> load();
    void createLoadMarker();
    void clearLoadMarker();
    // True when the cache reached the file, or was over maxSizeMB and the file was removed on purpose.
    bool save();
    PipelineCacheSavePolicy::State saveState() const;
    void logSummary();

  };

}
