#include "dxvk_pipecache.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#include <version.h>

#include "dxvk_device.h"
#include "dxvk_instance.h"
#include "../util/log/log.h"
#include "../util/util_string.h"
#include "../util/xxHash/xxhash.h"

namespace dxvk {

  // The persisted file: this header, the identity it was saved under, then the driver's VkPipelineCache data.
  struct DxvkPipelineCache::Header {
    char     magic[8];        // "RMXPSO01"
    uint32_t identitySize;    // bytes of identity after the header
    uint32_t reserved;
    uint64_t dataSize;
    uint64_t dataHash;        // XXH3-64 of the data
  };

  namespace {
    constexpr char kMagic[8] = { 'R', 'M', 'X', 'P', 'S', 'O', '0', '1' };

    // The identity starts with the device part: vendor, device and driver version, then the pipelineCacheUUID.
    // The build text follows it.
    constexpr size_t kDeviceIdentitySize = 3 * sizeof(uint32_t) + VK_UUID_SIZE;

    // Returns the runtime build as text: the version, the build tag, and this module's size and last write time.
    // The module part tells apart two builds of one commit, such as development builds with local changes.
    std::string buildText() {
      std::string text = DXVK_VERSION;
      const std::string tag = remixBuildTag();
      if (!tag.empty()) {
        text += " \"" + tag + "\"";
      }
#ifdef _WIN32
      HMODULE module = nullptr;
      if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&buildText), &module)) {
        wchar_t path[MAX_PATH + 1] = {};
        const DWORD len = ::GetModuleFileNameW(module, path, MAX_PATH);
        WIN32_FILE_ATTRIBUTE_DATA attributes = {};
        if (len > 0 && ::GetFileAttributesExW(path, GetFileExInfoStandard, &attributes)) {
          const uint64_t size = (uint64_t(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
          const uint64_t written = (uint64_t(attributes.ftLastWriteTime.dwHighDateTime) << 32) | attributes.ftLastWriteTime.dwLowDateTime;
          text += str::format(", module ", size, " bytes, written ", written);
        }
      }
#endif
      return text;
    }

    // Returns the build text saved in a file for the log, or a placeholder when it is empty or not text.
    std::string describeSavedBuild(const std::vector<uint8_t>& identity) {
      if (identity.size() <= kDeviceIdentitySize) {
        return "a build that saved no build stamp";
      }
      const std::string text(identity.begin() + kDeviceIdentitySize, identity.end());
      const bool printable = std::all_of(text.begin(), text.end(), [](char c) { return c >= 0x20 && c < 0x7f; });
      return printable ? text : std::string("an older build");
    }

    uint32_t currentProcessId() {
#ifdef _WIN32
      return uint32_t(::GetCurrentProcessId());
#else
      return 0;
#endif
    }

    // How long no compile may run before a run that loaded the cache counts as having survived it, for runs whose
    // startup prewarm does not report its end.
    constexpr double kMarkerFallbackSeconds = 60.0;

    void removeFile(const std::wstring& path) {
#ifdef _WIN32
      ::DeleteFileW(path.c_str());
#else
      std::remove(str::fromws(path.c_str()).c_str());
#endif
    }
  }

  DxvkPipelineCache::DxvkPipelineCache(DxvkDevice* device)
  : m_vkd(device->vkd()) {
    m_feedbackSupported = device->properties().core.properties.apiVersion >= VK_API_VERSION_1_3;

    std::vector<uint8_t> initialData;
    if (persist()) {
      std::string dir = env::getEnvVar("DXVK_STATE_CACHE_PATH");
      if (!dir.empty() && *dir.rbegin() != '/' && *dir.rbegin() != '\\')
        dir += '/';
      m_path = str::tows((dir + env::getExeBaseName() + ".remix-pipeline-cache").c_str());
      m_markerPath = m_path + L".loading";
      computeIdentity(device);
      initialData = load();
      // The marker stays while the driver reads the data and the startup prewarm compiles against it, so a crash
      // there discards the cache at the next start.
      if (!initialData.empty()) {
        createLoadMarker();
      }
    }

    VkPipelineCacheCreateInfo info;
    info.sType            = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    info.pNext            = nullptr;
    info.flags            = 0;
    info.initialDataSize  = initialData.size();
    info.pInitialData     = initialData.empty() ? nullptr : initialData.data();

    VkResult vr = m_vkd->vkCreatePipelineCache(m_vkd->device(), &info, nullptr, &m_handle);
    if (vr != VK_SUCCESS && !initialData.empty()) {
      // The driver refused the data (it checks its own header too): start empty.
      Logger::warn(str::format("[PipelineCache] the driver rejected the saved cache (", int32_t(vr), "); rebuilding it"));
      m_loadResult = LoadResult::Damaged;
      info.initialDataSize = 0;
      info.pInitialData = nullptr;
      vr = m_vkd->vkCreatePipelineCache(m_vkd->device(), &info, nullptr, &m_handle);
    }
    if (vr != VK_SUCCESS)
      throw DxvkError("DxvkPipelineCache: Failed to create cache");
    m_lastSave = dxvk::high_resolution_clock::now();
  }


  DxvkPipelineCache::~DxvkPipelineCache() {
    if (m_saveThread.joinable())
      m_saveThread.join();
    if (!m_path.empty() && PipelineCacheSavePolicy::shutdownSaveDue(saveState()))
      save();
    clearLoadMarker();
    logSummary();
    m_vkd->vkDestroyPipelineCache(
      m_vkd->device(), m_handle, nullptr);
  }


  void DxvkPipelineCache::computeIdentity(DxvkDevice* device) {
    const VkPhysicalDeviceProperties& p = device->properties().core.properties;
    const uint32_t fields[3] = { p.vendorID, p.deviceID, p.driverVersion };
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(fields);
    m_identity.assign(bytes, bytes + sizeof(fields));
    m_identity.insert(m_identity.end(), p.pipelineCacheUUID, p.pipelineCacheUUID + VK_UUID_SIZE);
    m_build = buildText();
    m_identity.insert(m_identity.end(), m_build.begin(), m_build.end());
  }


  void DxvkPipelineCache::createLoadMarker() {
    std::ofstream marker(m_markerPath.c_str(), std::ios_base::binary | std::ios_base::trunc);
    marker << currentProcessId() << ' ' << m_build << '\n';
    m_markerActive.store(bool(marker));
  }


  void DxvkPipelineCache::clearLoadMarker() {
    if (m_markerActive.exchange(false))
      removeFile(m_markerPath);
  }


  void DxvkPipelineCache::setStartupPrewarmDone() {
    m_startupPrewarmDone.store(true);
    clearLoadMarker();
  }


  std::vector<uint8_t> DxvkPipelineCache::load() {
    // A marker left behind means that a run which loaded the saved cache ended before its startup prewarm finished,
    // such as in a driver crash while it compiled against the loaded data. A marker of this process belongs to an
    // earlier device of the same run.
    uint32_t markerProcess = 0;
    std::ifstream marker(m_markerPath.c_str());
    const bool markerFound = marker.good();
    marker >> markerProcess;
    marker.close();
    if (markerFound && markerProcess != currentProcessId()) {
      removeFile(m_markerPath);
      Logger::warn("[PipelineCache] discarding the saved pipeline cache (an earlier run that loaded it ended before its "
                   "startup shader compiles finished); it will be rebuilt");
      m_loadResult = LoadResult::Abandoned;
      return {};
    }

    std::ifstream file(m_path.c_str(), std::ios_base::binary | std::ios_base::ate);
    if (!file) {
      Logger::info("[PipelineCache] no saved pipeline cache yet; it will be created");
      m_loadResult = LoadResult::Missing;
      return {};
    }
    const std::streamoff fileSize = file.tellg();
    file.seekg(0);
    Header header = {};
    std::vector<uint8_t> identity;
    std::vector<uint8_t> data;
    std::string reason;
    m_loadResult = LoadResult::Damaged;
    if (fileSize < std::streamoff(sizeof(Header)) || !file.read(reinterpret_cast<char*>(&header), sizeof(header))) {
      reason = "short file";
    } else if (std::memcmp(header.magic, kMagic, sizeof(kMagic)) != 0) {
      reason = "not a Remix pipeline cache";
    } else if (header.identitySize < kDeviceIdentitySize
            || std::streamoff(sizeof(Header)) + std::streamoff(header.identitySize) + std::streamoff(header.dataSize) != fileSize) {
      reason = "size mismatch (partial file)";
    } else {
      identity.resize(header.identitySize);
      data.resize(size_t(header.dataSize));
      if (!file.read(reinterpret_cast<char*>(identity.data()), std::streamsize(identity.size()))
       || !file.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()))) {
        reason = "read failed";
      } else if (!std::equal(m_identity.begin(), m_identity.begin() + kDeviceIdentitySize, identity.begin())) {
        reason = "another GPU or driver";
        m_loadResult = LoadResult::DeviceChanged;
      } else if (!keepAcrossBuilds()
              && !std::equal(identity.begin() + kDeviceIdentitySize, identity.end(),
                             m_identity.begin() + kDeviceIdentitySize, m_identity.end())) {
        reason = str::format("another runtime build: saved by ", describeSavedBuild(identity), ", this is ", m_build);
        m_loadResult = LoadResult::BuildChanged;
      } else if (XXH3_64bits(data.data(), data.size()) != header.dataHash) {
        reason = "checksum mismatch";
      }
    }
    if (!reason.empty()) {
      Logger::info(str::format("[PipelineCache] discarding the saved pipeline cache (", reason, "); it will be rebuilt"));
      return {};
    }
    Logger::info(str::format("[PipelineCache] loaded ", data.size() / (1024 * 1024), " MB of saved pipelines"));
    m_loadResult = LoadResult::Loaded;
    m_hitsTrusted.store(true);
    // A file another build saved (rtx.pipelineCache.keepAcrossBuilds) is saved once with this build's stamp, also
    // when every pipeline is a hit and nothing else would rewrite it.
    if (!std::equal(identity.begin() + kDeviceIdentitySize, identity.end(),
                    m_identity.begin() + kDeviceIdentitySize, m_identity.end()))
      m_restampPending.store(true);
    return data;
  }


  bool DxvkPipelineCache::save() {
    size_t size = 0;
    std::vector<uint8_t> data;
    // No pipeline is created while the data is read out (see lockForCreate).
    std::unique_lock<std::shared_mutex> useLock(m_useLock);
    for (int attempt = 0; attempt < 4 && data.empty(); ++attempt) {
      if (m_vkd->vkGetPipelineCacheData(m_vkd->device(), m_handle, &size, nullptr) != VK_SUCCESS)
        return false;
      data.resize(size);
      const VkResult vr = m_vkd->vkGetPipelineCacheData(m_vkd->device(), m_handle, &size, data.data());
      if (vr == VK_SUCCESS) {
        data.resize(size);
      } else {
        data.clear();
        if (vr != VK_INCOMPLETE)
          return false;
      }
    }
    useLock.unlock();
    if (data.empty())
      return false;

    const std::string path = str::fromws(m_path.c_str());
    if (data.size() > size_t(maxSizeMB()) * 1024 * 1024) {
      Logger::warn(str::format("[PipelineCache] ", data.size() / (1024 * 1024), " MB is over rtx.pipelineCache.maxSizeMB; "
                               "not saved, and the old file is removed so the next run starts a fresh one"));
      std::remove(path.c_str());
      return true;
    }

    Header header = {};
    std::memcpy(header.magic, kMagic, sizeof(kMagic));
    header.identitySize = uint32_t(m_identity.size());
    header.dataSize = data.size();
    header.dataHash = XXH3_64bits(data.data(), data.size());

    const std::string temporary = path + ".tmp";
    bool written = false;
    {
      std::ofstream file(temporary.c_str(), std::ios_base::binary | std::ios_base::trunc);
      written = file
        && file.write(reinterpret_cast<const char*>(&header), sizeof(header))
        && file.write(reinterpret_cast<const char*>(m_identity.data()), std::streamsize(m_identity.size()))
        && file.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    }
    if (!written) {
      Logger::warn(str::format("[PipelineCache] could not write ", temporary));
      std::remove(temporary.c_str());
      return false;
    }
#ifdef _WIN32
    const bool replaced = ::MoveFileExW(str::tows(temporary.c_str()).c_str(), m_path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    const bool replaced = std::rename(temporary.c_str(), path.c_str()) == 0;
#endif
    if (!replaced) {
      Logger::warn(str::format("[PipelineCache] could not replace ", path));
      std::remove(temporary.c_str());
      return false;
    }
    Logger::info(str::format("[PipelineCache] saved ", data.size() / (1024 * 1024), " MB to ", path));
    return true;
  }


  const char* DxvkPipelineCache::describe(LoadResult result) {
    switch (result) {
    case LoadResult::Disabled: return "pipeline cache not kept on disk (rtx.pipelineCache.persist is off)";
    case LoadResult::Missing: return "cache missing";
    case LoadResult::Loaded: return "cache current";
    case LoadResult::DeviceChanged: return "GPU or driver changed";
    case LoadResult::BuildChanged: return "runtime build changed";
    case LoadResult::Damaged: return "cache damaged";
    case LoadResult::Abandoned: return "cache discarded after an unfinished run";
    }
    return "unknown";
  }


  bool DxvkPipelineCache::noteLateCompile(const char* kind, const std::string& name, bool background) {
    if (m_lateCompiles.fetch_add(1) >= kLoggedLateCompiles) {
      return false;
    }
    std::lock_guard<dxvk::mutex> lock(m_lateCompileMutex);
    m_lateCompileNames.push_back(str::format(kind, " ", name, background ? " (in the background)" : " (on demand)"));
    return true;
  }


  std::string DxvkPipelineCache::lateCompileList() const {
    std::lock_guard<dxvk::mutex> lock(m_lateCompileMutex);
    if (m_lateCompileNames.empty()) {
      return "none";
    }
    std::string list;
    for (const std::string& entry : m_lateCompileNames) {
      if (!list.empty()) {
        list += "; ";
      }
      list += entry;
    }
    return list;
  }


  DxvkPipelineCache::CompileCounts DxvkPipelineCache::compileCounts() const {
    CompileCounts counts;
    counts.remixCreated = m_remixCreated.load();
    counts.remixCompiled = m_remixCompiled.load();
    counts.remixCompiledMicroseconds = m_remixCompiledMicroseconds.load();
    counts.onDemandCompiled = m_onDemandCompiled.load();
    counts.onDemandMicroseconds = m_onDemandMicroseconds.load();
    counts.backgroundCompiled = m_backgroundCompiled.load();
    counts.backgroundMicroseconds = m_backgroundMicroseconds.load();
    counts.backgroundWaitMicroseconds = m_backgroundWaitMicroseconds.load();
    return counts;
  }


  void DxvkPipelineCache::noteBackgroundWait(double milliseconds) {
    m_backgroundWaitMicroseconds.fetch_add(uint64_t(milliseconds * 1000.0));
  }


  void DxvkPipelineCache::notePipelineCreated(int hit, double milliseconds, bool remix, bool compiled, bool background) {
    const uint64_t microseconds = uint64_t(milliseconds * 1000.0);
    if (remix) {
      m_remixCreated.fetch_add(1);
      if (compiled) {
        m_remixCompiled.fetch_add(1);
        m_remixCompiledMicroseconds.fetch_add(microseconds);
      }
    }
    if (compiled) {
      if (background) {
        m_backgroundCompiled.fetch_add(1);
        m_backgroundMicroseconds.fetch_add(microseconds);
      } else {
        m_onDemandCompiled.fetch_add(1);
        m_onDemandMicroseconds.fetch_add(microseconds);
      }
    }
    m_created.fetch_add(1);
    if (hit > 0) {
      m_hits.fetch_add(1);
      if (!m_hitsTrusted.load()) {
        m_untrustedHits.fetch_add(1);
      }
    } else if (hit == 0) {
      m_misses.fetch_add(1);
      m_missMicroseconds.fetch_add(uint64_t(milliseconds * 1000.0));
    } else {
      m_unknown.fetch_add(1);
    }
  }


  void DxvkPipelineCache::logSummary() {
    const uint32_t created = m_created.load();
    if (created == m_createdAtLastSummary)
      return;
    m_createdAtLastSummary = created;
    const uint32_t unknown = m_unknown.load();
    const uint32_t late = m_lateCompiles.load();
    Logger::info(str::format("[PipelineCache] ", created, " pipelines created so far: ", m_hits.load(),
                             " from the pipeline cache, ", m_misses.load(), " compiled (", m_missMicroseconds.load() / 1000,
                             " ms in total)", unknown ? str::format(", ", unknown, " without creation feedback") : std::string(),
                             late ? str::format(", ", late, " compiled after the startup prewarm") : std::string()));
  }


  void DxvkPipelineCache::onFrame(uint32_t compilesInFlight) {
    if (compilesInFlight != 0) {
      m_settled = false;
      return;
    }
    if (m_markerActive.load()) {
      const auto now = dxvk::high_resolution_clock::now();
      if (!m_settled) {
        m_settled = true;
        m_settledSince = now;
      } else if (std::chrono::duration<double>(now - m_settledSince).count() > kMarkerFallbackSeconds) {
        clearLoadMarker();
      }
    }
    if (m_saving.load())
      return;
    // The compiles have settled: one summary per burst (logSummary skips it when nothing was created since).
    logSummary();
    if (m_path.empty())
      return;
    // Saves only after a pipeline that can have changed the driver cache, to retry a failed save, or to restamp a
    // file another build saved; at most once every 30 s, except the first such save.
    const auto now = dxvk::high_resolution_clock::now();
    PipelineCacheSavePolicy::State state = saveState();
    state.secondsSinceLastSave = std::chrono::duration<double>(now - m_lastSave).count();
    if (!PipelineCacheSavePolicy::backgroundSaveDue(state))
      return;
    if (m_saveThread.joinable())
      m_saveThread.join();
    m_changesAtLastSave = state.changes;
    m_restampPending.store(false);
    m_lastSave = now;
    m_saving.store(true);
    m_saveThread = dxvk::thread([this] () {
      env::setThreadName("dxvk-pipecache");
      if (save()) {
        m_hitsTrusted.store(true);
        m_failedSaves.store(0);
        m_saveFailed.store(false);
      } else {
        m_failedSaves.fetch_add(1);
        m_saveFailed.store(true);
      }
      m_saving.store(false);
    });
  }


  PipelineCacheSavePolicy::State DxvkPipelineCache::saveState() const {
    PipelineCacheSavePolicy::State state;
    state.changes = PipelineCacheSavePolicy::cacheChanges(m_misses.load(), m_unknown.load(), m_untrustedHits.load());
    state.changesAtLastSave = m_changesAtLastSave;
    state.lastSaveFailed = m_saveFailed.load();
    state.failedSaves = m_failedSaves.load();
    state.restampPending = m_restampPending.load();
    return state;
  }

}
