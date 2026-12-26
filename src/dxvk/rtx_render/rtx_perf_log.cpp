// rtx.profile.detailedLogging: see rtx_perf_log.h for what each line holds.

#include "rtx_perf_log.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "rtx_context.h"
#include "rtx_scene_manager.h"
#include "rtx_accel_manager.h"
#include "rtx_opacity_micromap_manager.h"
#include "rtx_fork_d3d9_alpha.h"
#include "rtx_light_manager.h"
#include "rtx_rtxdi_rayquery.h"
#include "rtx_sharc.h"
#include "rtx_pt_performance.h"
#include "rtx_raster_first_hit.h"
#include "rtx_sparse_rendering.h"
#include "rtx_pathtracer_integrate_indirect.h"
#include "rtx_options.h"
#include "../../util/util_fast_cache.h"
#include "../dxvk_device.h"
#include "../dxvk_cs.h"
#include "../../util/log/log.h"
#include "../../util/util_string.h"

namespace dxvk {

  namespace {
    struct Pct {
      float p50 = 0.f, p95 = 0.f, p99 = 0.f, max = 0.f, avg = 0.f;
    };

    Pct percentiles(const std::vector<float>& values) {
      Pct r;
      if (values.empty()) {
        return r;
      }
      std::vector<float> v = values;
      std::sort(v.begin(), v.end());
      const auto at = [&](double q) { return v[std::min(v.size() - 1, size_t(q * double(v.size() - 1) + 0.5))]; };
      r.p50 = at(0.50);
      r.p95 = at(0.95);
      r.p99 = at(0.99);
      r.max = v.back();
      double sum = 0.0;
      for (float x : v) {
        sum += x;
      }
      r.avg = float(sum / double(v.size()));
      return r;
    }

    std::string f2(double v) {
      char buf[32];
      std::snprintf(buf, sizeof(buf), "%.2f", v);
      return buf;
    }

    std::string f3(double v) {
      char buf[32];
      std::snprintf(buf, sizeof(buf), "%.3f", v);
      return buf;
    }

    // name=p50/p95/max (ms)
    std::string triple(const char* name, const std::vector<float>& v) {
      const Pct p = percentiles(v);
      return str::format(" ", name, "=", f2(p.p50), "/", f2(p.p95), "/", f2(p.max));
    }

    uint64_t threadCpu100ns() {
      FILETIME creationTime, exitTime, kernelTime, userTime;
      if (!GetThreadTimes(GetCurrentThread(), &creationTime, &exitTime, &kernelTime, &userTime)) {
        return 0;
      }
      const auto toU64 = [](const FILETIME& t) { return (uint64_t(t.dwHighDateTime) << 32) | uint64_t(t.dwLowDateTime); };
      return toU64(kernelTime) + toU64(userTime);
    }

    constexpr uint32_t kApiCount = uint32_t(perf::Api::Count);
    constexpr uint32_t kD3D9CtrCount = uint32_t(perf::D3D9Ctr::Count);
  }

  bool RtxPerfLog::presentWaitPacingActive() {
    const uint32_t pacing = presentWaitPacing();
    if (pacing != 1) {
      return pacing > 1;
    }
    static const bool underWine = [] {
      const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
      const bool wine = ntdll != nullptr && ::GetProcAddress(ntdll, "wine_get_version") != nullptr;
      if (wine) {
        Logger::info("[PresentWait] rtx.present.presentWaitPacing = 1 does nothing under Wine, where the wait would lock the"
          " frame rate to whole fractions of the refresh rate; 2 turns it on here too");
      }
      return wine;
    }();
    return !underWine;
  }

  void RtxPerfLog::syncGlobals() {
    const bool detailed = detailedLogging();
    perf::g_perfDetailed.store(detailed, std::memory_order_relaxed);
    perf::g_gpuStallWarnMs.store(uint32_t(std::max(0.f, gpuStallWarnSeconds()) * 1000.f), std::memory_order_relaxed);
    perf::g_gpuStallTimeoutMs.store(uint32_t(std::max(0.f, gpuStallTimeoutSeconds()) * 1000.f), std::memory_order_relaxed);
    perf::g_presentGpuQueueLimit.store(std::min(gpuQueueLimit(), 4u), std::memory_order_relaxed);
    perf::g_presentPacingLogInterval.store(pacingLogIntervalPresents(), std::memory_order_relaxed);
    perf::g_presentGateMaxWaitUs.store(uint32_t(std::clamp(gpuQueueLimitMaxWaitMs(), 0.1f, 200.f) * 1000.f), std::memory_order_relaxed);
    perf::g_presentTraceCsv.store(traceCsv(), std::memory_order_relaxed);
    perf::g_presentWaitPacing.store(presentWaitPacingActive() ? 1u : 0u, std::memory_order_relaxed);
    perf::g_presentWaitLag.store(std::min(presentWaitLag(), 8u), std::memory_order_relaxed);
    perf::g_presentWaitTimeoutUs.store(uint32_t(std::clamp(presentWaitTimeoutMs(), 1.f, 1000.f) * 1000.f), std::memory_order_relaxed);
    g_rtxOptionLockFreeScalarReads.store(RtxOptions::lockFreeScalarOptionReads(), std::memory_order_relaxed);
    g_rtxOptionCountLocks.store(detailed, std::memory_order_relaxed);
  }

  uint16_t RtxPerfLog::labelIndex(const char* label) {
    for (size_t i = 0; i < m_labels.size(); ++i) {
      if (m_labels[i] == label || std::strcmp(m_labels[i], label) == 0) {
        return uint16_t(i);
      }
    }
    m_labels.push_back(label);
    return uint16_t(m_labels.size() - 1);
  }

  void RtxPerfLog::onGpuSample(uint32_t frameId, const char* const* labels, const double* ms, uint32_t count, double measuredMs) {
    if (!m_started) {
      return;
    }
    // Sum repeated labels (e.g. IndirectIntegration is marked twice) into one value per stage.
    std::vector<std::pair<uint16_t, float>> stages;
    stages.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
      const uint16_t idx = labelIndex(labels[i]);
      auto it = std::find_if(stages.begin(), stages.end(), [&](const auto& s) { return s.first == idx; });
      if (it == stages.end()) {
        stages.emplace_back(idx, float(ms[i]));
      } else {
        it->second += float(ms[i]);
      }
    }
    if (m_w.gpuStageMs.size() < m_labels.size()) {
      m_w.gpuStageMs.resize(m_labels.size());
    }
    // Stages absent from this sample count as 0 so percentiles stay per sampled frame.
    for (size_t idx = 0; idx < m_labels.size(); ++idx) {
      auto it = std::find_if(stages.begin(), stages.end(), [&](const auto& s) { return s.first == idx; });
      m_w.gpuStageMs[idx].push_back(it != stages.end() ? it->second : 0.f);
    }
    m_w.gpuMeasuredMs.push_back(float(measuredMs));
    m_w.gpuSamples++;

    FrameRec& r = m_ring[frameId % kRing];
    if (r.frameId == frameId) {
      r.gpuValid = true;
      r.gpuMeasuredMs = float(measuredMs);
      r.gpuStages = std::move(stages);
    }
  }

  void RtxPerfLog::onGpuWorkSequence(uint32_t frameId, const std::vector<std::pair<perf::GpuWork, float>>& work,
                                     const std::array<perf::InitWorkCount, uint32_t(perf::GpuWork::Count)>& initWork) {
    if (!m_started) {
      return;
    }
    // Shorter parts are left out and summed up at the end.
    constexpr float kMinMs = 0.03f;
    constexpr size_t kMaxParts = 60;
    std::string s = str::format("[PerfGpuOrder] frame=", frameId, " before the ray tracing, in GPU order (ms):");
    float restMs = 0.f;
    size_t parts = 0;
    for (const auto& [kind, ms] : work) {
      if (ms < kMinMs || parts >= kMaxParts) {
        restMs += ms;
        continue;
      }
      s += str::format(" ", perf::kGpuWorkLabels[uint32_t(kind)] + std::strlen("BeforeInject."), "=", f2(ms));
      ++parts;
    }
    s += str::format(" | shorter parts ", f2(restMs));
    for (uint32_t i = 0; i < initWork.size(); ++i) {
      if (initWork[i].calls) {
        s += str::format(" | ", perf::kGpuWorkLabels[i] + std::strlen("BeforeInject."), " ", initWork[i].calls, " calls, ",
                         f2(float(double(initWork[i].bytes) / 1024.0)), " KB");
      }
    }
    m_w.gpuWorkSequence = std::move(s);
  }

  void RtxPerfLog::readChanges(RtxContext& ctx, Changes& out) {
    SceneManager& scene = ctx.getSceneManager();
    uint64_t build[8];
    scene.getAccelManager().getCumulativeBuildCounts(build);
    const auto delta = [&](uint32_t i) { const uint64_t d = build[i] >= m_prevBuild[i] ? build[i] - m_prevBuild[i] : build[i]; m_prevBuild[i] = build[i]; return d; };
    out.mergedBuilt = uint32_t(delta(0));
    out.mergedRefit = uint32_t(delta(1));
    out.dynBuilt = uint32_t(delta(2));
    out.dynRefit = uint32_t(delta(3));
    out.addedInstances = uint32_t(delta(4));
    out.tlasBuilt = uint32_t(delta(5));
    out.primsBuilt = delta(6);
    out.surfaceBytes = delta(7);
    if (const OpacityMicromapManager* omm = scene.getOpacityMicromapManager()) {
      out.ommBakedKTris = omm->getMicroTrianglesBakedThisFrame() / 1000;
      out.ommBuiltKTris = omm->getMicroTrianglesBuiltThisFrame() / 1000;
    }
    uint64_t apiNs = 0;
    for (uint32_t i = 0; i < kApiCount; ++i) {
      const uint64_t calls = perf::g_api[i].calls.load(std::memory_order_relaxed);
      const uint64_t ns = perf::g_api[i].ns.load(std::memory_order_relaxed);
      const uint64_t items = perf::g_api[i].items.load(std::memory_order_relaxed);
      out.apiCalls[i] = uint32_t(calls - m_prevApi[i][0]);
      apiNs += ns - m_prevApi[i][1];
      out.apiStageMs[i] = float(double(ns - m_prevApi[i][1]) / 1e6);
      out.apiItems[i] = uint32_t(items - m_prevApi[i][2]);
      m_prevApi[i][0] = calls;
      m_prevApi[i][1] = ns;
      m_prevApi[i][2] = items;
    }
    out.apiMs = double(apiNs) / 1e6;
  }

  void RtxPerfLog::onFrame(RtxContext& ctx, const CpuFrame& cpu) {
    const Rc<DxvkDevice>& device = ctx.getDevice();
    const uint32_t frameId = device->getCurrentFrameId();
    const uint64_t nowNs = perf::nowNs();
    const DxvkStatCounters counters = device->getStatCounters();
    const uint64_t gpuIdleUs = counters.getCtr(DxvkStatCounter::GpuIdleTicks);
    const uint64_t csExecUs = counters.getCtr(DxvkStatCounter::CsExecTicks);
    const uint64_t csIdleUs = counters.getCtr(DxvkStatCounter::CsIdleTicks);
    const uint64_t csSyncUs = counters.getCtr(DxvkStatCounter::CsSyncTicks);
    const uint64_t gpuSyncUs = counters.getCtr(DxvkStatCounter::GpuSyncTicks);
    const uint64_t latencyNs = perf::g_latencyWaitNs.load(std::memory_order_relaxed);

    const auto startWindow = [&]() {
      m_w = Window();
      m_w.firstFrameId = frameId;
      m_w.csThreadCpuStart = threadCpu100ns();
      for (uint32_t i = 0; i < kApiCount; ++i) {
        m_w.apiStart[i][0] = perf::g_api[i].calls.load(std::memory_order_relaxed);
        m_w.apiStart[i][1] = perf::g_api[i].ns.load(std::memory_order_relaxed);
        m_w.apiStart[i][2] = perf::g_api[i].items.load(std::memory_order_relaxed);
        perf::g_api[i].maxNs.store(0, std::memory_order_relaxed);
      }
      for (uint32_t i = 0; i < kD3D9CtrCount; ++i) {
        m_w.d3d9CtrStart[i] = perf::g_d3d9Ctr[i].load(std::memory_order_relaxed);
      }
      m_w.d3d9CpuNsStart = perf::g_d3d9ThreadCpuNs.load(std::memory_order_relaxed);
      m_w.d3d9FramesStart = perf::g_d3d9ThreadFrames.load(std::memory_order_relaxed);
      m_w.optionLocksStart = g_rtxOptionLockCount.load(std::memory_order_relaxed);
      m_w.stallCountStart = perf::g_gpuStallCount.load(std::memory_order_relaxed);
      perf::g_latencyWaitMaxNs.store(0, std::memory_order_relaxed);
      perf::g_gpuStallMaxWaitMs.store(0, std::memory_order_relaxed);
    };

    const auto snapshot = [&]() {
      m_lastFrameNs = nowNs;
      m_prevGpuIdleUs = gpuIdleUs;
      m_prevCsExecUs = csExecUs;
      m_prevCsIdleUs = csIdleUs;
      m_prevCsSyncUs = csSyncUs;
      m_prevGpuSyncUs = gpuSyncUs;
      m_prevLatencyNs = latencyNs;
    };

    if (m_started && frameId > m_lastFrameId + 2) {
      // Frames without ray tracing in between (menus, loading screens, logging switched off and on):
      // re-baseline the counters instead of booking the whole gap as one frame.
      m_lastFrameId = frameId;
      Changes discard;
      readChanges(ctx, discard);
      snapshot();
      return;
    }
    m_lastFrameId = frameId;

    // A frame this long is the game not presenting at all (an unfocused window, a modal dialog, a debugger):
    // the window so far is logged and a new one starts, so the pause does not stand for the play around it.
    const double gapMs = double(nowNs - m_lastFrameNs) / 1e6;
    if (m_started && gapMs > kPauseMs) {
      Logger::info(str::format("[PerfFrame] no frame for ", uint32_t(gapMs / 1000.0), " s before frame ", frameId,
        ": the pause is left out, and the ", m_w.frames, " frames before it are logged as a short window"));
      if (m_w.frames > 0) {
        logInterval(ctx);
      }
      Changes discard;
      readChanges(ctx, discard);
      snapshot();
      startWindow();
      return;
    }

    if (!m_started) {
      m_started = true;
      Changes discard;
      readChanges(ctx, discard);
      snapshot();
      startWindow();
      Logger::info(str::format("[PerfFrame] detailed performance logging on: interval ", detailedLogIntervalFrames(),
        " frames, GPU sample every ", std::max(1u, detailedGpuSamplePeriod()), " frames, spike = max(", spikeThresholdMs(),
        " ms, ", spikeMedianMultiplier(), " x median), GPU stall warn ", gpuStallWarnSeconds(), " s, watchdog ", gpuStallTimeoutSeconds(), " s"));
      return;
    }

    const auto deltaMs = [](uint64_t cur, uint64_t prev) { return cur >= prev ? float(double(cur - prev) / 1000.0) : 0.f; };

    FrameRec& r = m_ring[frameId % kRing];
    r = FrameRec();
    r.frameId = frameId;
    r.frameMs = float(double(nowNs - m_lastFrameNs) / 1e6);
    r.gpuBusyMs = std::max(0.f, r.frameMs - deltaMs(gpuIdleUs, m_prevGpuIdleUs));
    r.csExecMs = deltaMs(csExecUs, m_prevCsExecUs);
    r.csIdleMs = deltaMs(csIdleUs, m_prevCsIdleUs);
    r.appOnCsMs = deltaMs(csSyncUs, m_prevCsSyncUs);
    r.cpuOnGpuMs = deltaMs(gpuSyncUs, m_prevGpuSyncUs);
    r.latencyWaitMs = latencyNs >= m_prevLatencyNs ? float(double(latencyNs - m_prevLatencyNs) / 1e6) : 0.f;
    r.cpu = cpu;
    readChanges(ctx, r.changes);
    snapshot();

    // Rolling median of the last 61 frames.
    m_recentMs[m_recentCount++ % m_recentMs.size()] = r.frameMs;
    const size_t n = std::min<size_t>(m_recentCount, m_recentMs.size());
    std::array<float, 61> tmp = m_recentMs;
    std::nth_element(tmp.begin(), tmp.begin() + n / 2, tmp.begin() + n);
    r.medianMs = tmp[n / 2];

    // Window accumulation
    Window& w = m_w;
    w.frames++;
    w.frameMs.push_back(r.frameMs);
    w.gpuBusyMs.push_back(r.gpuBusyMs);
    w.latencyWaitMs.push_back(r.latencyWaitMs);
    w.csExecMs.push_back(r.csExecMs);
    w.csIdleMs.push_back(r.csIdleMs);
    w.appOnCsMs.push_back(r.appOnCsMs);
    w.cpuOnGpuMs.push_back(r.cpuOnGpuMs);
    w.injectMs.push_back(float(cpu.injectMs));
    w.scenePrepMs.push_back(float(cpu.scenePrepMs));
    w.retainedMs.push_back(float(cpu.retainedMs));
    w.apiDrawMs.push_back(float(cpu.apiDrawMs));
    w.apiDrawGeometryMs.push_back(float(cpu.apiDrawGeometryMs));
    w.apiDrawInstanceMs.push_back(float(cpu.apiDrawInstanceMs));
    w.texUploadMs.push_back(float(cpu.texUploadMs));
    w.flushMs.push_back(float(cpu.flushMs));
    w.flushEndMs.push_back(float(cpu.flushEndMs));
    w.flushSubmitMs.push_back(float(cpu.flushSubmitMs));
    w.flushBeginMs.push_back(float(cpu.flushBeginMs));
    w.retainedFullMs.push_back(float(cpu.retainedFullMs));
    w.retainedFull += cpu.retainedFull;
    w.retainedPreserved += cpu.retainedPreserved;
    w.retainedSkipped += cpu.retainedSkipped;
    w.retainedSteady += cpu.retainedSteady;
    w.retainedPinned += cpu.retainedPinned;
    w.retainedMoved += cpu.retainedMoved;
    w.sceneDirect += cpu.sceneDirect;
    w.sceneLegacy += cpu.sceneLegacy;
    w.sceneCreated += cpu.sceneCreated;
    w.sceneSettled += cpu.sceneSettled;
    w.sceneOmmPending += cpu.sceneOmmPending;
    w.transientKept += cpu.transientKept;
    w.transientMoved += cpu.transientMoved;
    w.transientPosed += cpu.transientPosed;
    w.transientBuilt += cpu.transientBuilt;
    w.transientDeclined += cpu.transientDeclined;
    w.transientUnseenKept += cpu.transientUnseenKept;
    w.transientCollected += cpu.transientCollected;
    w.transientBuiltNew += cpu.transientBuiltNew;
    w.transientBuiltMovedFull += cpu.transientBuiltMovedFull;
    w.transientBuiltDescription += cpu.transientBuiltDescription;
    w.transientBuiltAssets += cpu.transientBuiltAssets;
    w.transientBuiltBlocked += cpu.transientBuiltBlocked;
    w.sceneServiced += cpu.sceneServiced;
    w.lightSlotsUploaded += cpu.lightSlotsUploaded;
    w.apiLightsReplaced += cpu.apiLightsReplaced;
    for (uint32_t i = 0; i < cpu.prepPhases && i < kMaxPrepPhases; ++i) {
      w.prepMs[i].push_back(float(cpu.prepMs[i]));
    }
    for (uint32_t i = 0; i < uint32_t(perf::Work::Count); ++i) {
      w.workMs[i].push_back(float(cpu.workMs[i]));
      w.workCalls[i] += cpu.workCalls[i];
    }
    w.apiDraws += cpu.apiDraws;
    w.flushes += cpu.flushes;
    const Changes& c = r.changes;
    w.changes.mergedBuilt += c.mergedBuilt;
    w.changes.mergedRefit += c.mergedRefit;
    w.changes.dynBuilt += c.dynBuilt;
    w.changes.dynRefit += c.dynRefit;
    w.changes.addedInstances += c.addedInstances;
    w.changes.tlasBuilt += c.tlasBuilt;
    w.changes.primsBuilt += c.primsBuilt;
    w.changes.surfaceBytes += c.surfaceBytes;
    w.changes.ommBakedKTris += c.ommBakedKTris;
    w.changes.ommBuiltKTris += c.ommBuiltKTris;

    // Spike detection (the first frames of a window have a thin median; need 15 frames of history).
    const float threshold = std::max(spikeThresholdMs(), spikeMedianMultiplier() > 0.f ? spikeMedianMultiplier() * r.medianMs : 0.f);
    if (m_recentCount > 15 && r.frameMs > threshold) {
      w.spikes++;
      if (w.spikesLogged < spikeMaxPerInterval()) {
        w.spikesLogged++;
        m_pendingSpikes.push_back(frameId);
      }
    }
    // Emit spikes once their GPU timestamps had time to come back (read 8+ frames late).
    for (auto it = m_pendingSpikes.begin(); it != m_pendingSpikes.end();) {
      if (frameId - *it >= 12 || frameId < *it) {
        const FrameRec& s = m_ring[*it % kRing];
        if (s.frameId == *it) {
          emitSpike(s, m_labels);
        }
        it = m_pendingSpikes.erase(it);
      } else {
        ++it;
      }
    }

    if (w.frames >= std::max(1u, detailedLogIntervalFrames())) {
      logInterval(ctx);
      startWindow();
    }
  }

  void RtxPerfLog::emitSpike(const FrameRec& r, const std::vector<const char*>& labels) {
    std::string cpu = str::format(" | cpu: inject=", f2(r.cpu.injectMs), " scenePrep=", f2(r.cpu.scenePrepMs));
    for (uint32_t i = 0; i < r.cpu.prepPhases && i < kMaxPrepPhases; ++i) {
      if (r.cpu.prepMs[i] >= 0.5) {
        cpu += str::format(" prep.", SceneManager::kPrepPhaseNames[i], "=", f2(r.cpu.prepMs[i]));
      }
    }
    cpu += str::format(" retained=", f2(r.cpu.retainedMs), " apiDraws=", f2(r.cpu.apiDrawMs), "(", r.cpu.apiDraws, ")",
                       " texUpload=", f2(r.cpu.texUploadMs), " flush=", f2(r.cpu.flushMs), "(", r.cpu.flushes, ")",
                       " csExec=", f2(r.csExecMs), " csIdle=", f2(r.csIdleMs), " appOnCs=", f2(r.appOnCsMs),
                       " cpuOnGpu=", f2(r.cpuOnGpuMs), " latencyWait=", f2(r.latencyWaitMs), " hostApi=", f2(r.changes.apiMs));
    for (uint32_t i = 0; i < uint32_t(perf::Work::Count); ++i) {
      if (r.cpu.workCalls[i] != 0) {
        cpu += str::format(" ", perf::kWorkNames[i], "=", f2(r.cpu.workMs[i]), "(", r.cpu.workCalls[i], ")");
      }
    }
    std::string gpu;
    if (r.gpuValid) {
      std::vector<std::pair<uint16_t, float>> sorted = r.gpuStages;
      std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
      gpu = str::format(" | gpu: measured=", f2(r.gpuMeasuredMs));
      for (size_t i = 0; i < sorted.size() && i < 10; ++i) {
        if (sorted[i].first < labels.size()) {
          gpu += str::format(" ", labels[sorted[i].first], "=", f2(sorted[i].second));
        }
      }
    } else {
      gpu = " | gpu: not sampled";
    }
    const Changes& c = r.changes;
    std::string changes = str::format(" | changes: mergedBlasBuilt=", c.mergedBuilt, " mergedBlasRefit=", c.mergedRefit,
      " primsBuilt=", c.primsBuilt, " perGeomBuilt=", c.dynBuilt, " perGeomRefit=", c.dynRefit, " addedInstances=", c.addedInstances,
      " tlasBuilt=", c.tlasBuilt, " surfaceKiB=", c.surfaceBytes >> 10, " ommBakedKTris=", c.ommBakedKTris, " ommBuiltKTris=", c.ommBuiltKTris);
    std::string api = " | api:";
    bool anyApi = false;
    for (uint32_t i = 0; i < kApiCount; ++i) {
      if (c.apiCalls[i] != 0) {
        anyApi = true;
        api += str::format(" ", perf::kApiNames[i], "=", c.apiCalls[i]);
        if (c.apiItems[i] != c.apiCalls[i]) {
          api += str::format("(", c.apiItems[i], " items)");
        }
        // The stage's time in ms since the last frame. Nested stages are also counted in the stage around them.
        if (c.apiStageMs[i] >= 0.05f) {
          api += str::format("/", f2(c.apiStageMs[i]), "ms");
        }
      }
    }
    Logger::warn(str::format("[Spike] frame=", r.frameId, " ms=", f2(r.frameMs), " median=", f2(r.medianMs),
      " gpuBusyEst=", f2(r.gpuBusyMs), cpu, gpu, changes, anyApi ? api : std::string(" | api: none")));
  }

  void RtxPerfLog::logInterval(RtxContext& ctx) {
    Window& w = m_w;
    const double n = std::max(1.0, double(w.frames));
    const Pct frame = percentiles(w.frameMs);
    const Pct busy = percentiles(w.gpuBusyMs);
    const Pct measured = percentiles(w.gpuMeasuredMs);
    const Pct latency = percentiles(w.latencyWaitMs);
    double idleSum = 0.0, frameSum = 0.0;
    for (size_t i = 0; i < w.frameMs.size(); ++i) {
      frameSum += w.frameMs[i];
      idleSum += std::max(0.f, w.frameMs[i] - w.gpuBusyMs[i]);
    }
    const double idleFrac = frameSum > 0.0 ? idleSum / frameSum : 0.0;
    const char* verdict = idleFrac < 0.10 ? "GPU-bound" : (idleFrac > 0.30 ? "CPU/sync-bound" : "mixed");
    const uint32_t lastFrame = ctx.getDevice()->getCurrentFrameId();
    const uint32_t stalls = perf::g_gpuStallCount.load(std::memory_order_relaxed) - w.stallCountStart;

    Logger::info(str::format("[PerfFrame] frames=", w.frames, " ids=", w.firstFrameId, "-", lastFrame,
      " | frameMs p50=", f2(frame.p50), " p95=", f2(frame.p95), " p99=", f2(frame.p99), " max=", f2(frame.max),
      " avg=", f2(frame.avg), " fps=", f2(1000.0 / std::max(0.001f, frame.avg)),
      " | gpuBusyEstMs p50=", f2(busy.p50), " p95=", f2(busy.p95), " p99=", f2(busy.p99), " max=", f2(busy.max),
      " | gpuIdle=", f2(idleFrac * 100.0), "% verdict=", verdict,
      " | gpuRemixMs(", w.gpuSamples, " samples) p50=", f2(measured.p50), " p95=", f2(measured.p95), " p99=", f2(measured.p99),
      " max=", f2(measured.max),
      " | latencyWaitMs p50=", f2(latency.p50), " p95=", f2(latency.p95), " max=", f2(latency.max),
      " | spikes=", w.spikes, " logged=", w.spikesLogged,
      " | gpuStalls=", stalls, " longestFenceWaitMs=", perf::g_gpuStallMaxWaitMs.load(std::memory_order_relaxed)));

    // GPU stages sorted by avg, all stages with p95 >= 0.05 ms.
    // PresentGateGap is GPU idle time behind the present wait, not GPU work, so it follows the stages on its own.
    if (w.gpuSamples > 0) {
      struct Row { size_t idx; Pct p; };
      std::vector<Row> rows;
      std::string idle;
      for (size_t i = 0; i < w.gpuStageMs.size() && i < m_labels.size(); ++i) {
        if (w.gpuStageMs[i].empty()) {
          continue;
        }
        Row row { i, percentiles(w.gpuStageMs[i]) };
        if (std::strcmp(m_labels[i], "PresentGateGap") == 0) {
          idle = str::format(" | GPU idle, not in gpuRemixMs (p50/p95/max/avg ms): PresentGateGap=", f2(row.p.p50), "/",
                             f2(row.p.p95), "/", f2(row.p.max), "/", f2(row.p.avg));
          continue;
        }
        if (row.p.p95 >= 0.05f) {
          rows.push_back(row);
        }
      }
      std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.p.avg > b.p.avg; });
      std::string s = str::format("[PerfGpu] samples=", w.gpuSamples, " (stage=p50/p95/max ms, sorted by avg)");
      for (const Row& row : rows) {
        s += str::format(" ", m_labels[row.idx], "=", f2(row.p.p50), "/", f2(row.p.p95), "/", f2(row.p.max));
      }
      Logger::info(s + idle);
      if (!w.gpuWorkSequence.empty()) {
        Logger::info(w.gpuWorkSequence);
      }
    }

    // CPU (Remix CS thread; injectRTX runs there together with the game's D3D11 command stream).
    const uint64_t csCpu = threadCpu100ns();
    const double csCpuMs = csCpu >= w.csThreadCpuStart ? double(csCpu - w.csThreadCpuStart) / 10000.0 / n : 0.0;
    std::string cpu = str::format("[PerfCpu] frames=", w.frames, " (name=p50/p95/max ms) | csThreadCpuMsPerFrame=", f2(csCpuMs),
      triple("inject", w.injectMs), triple("scenePrep", w.scenePrepMs));
    for (uint32_t i = 0; i < SceneManager::kPrepPhaseCount && i < kMaxPrepPhases; ++i) {
      cpu += triple(str::format("prep.", SceneManager::kPrepPhaseNames[i]).c_str(), w.prepMs[i]);
    }
    cpu += triple("retainedReplay", w.retainedMs) + triple("apiDraws", w.apiDrawMs) +
           triple("apiDraws.geometry", w.apiDrawGeometryMs) + triple("apiDraws.instance", w.apiDrawInstanceMs) +
           str::format(" apiDrawsPerFrame=", f2(double(w.apiDraws) / n)) +
           triple("texUpload", w.texUploadMs) + triple("flush", w.flushMs) +
           str::format(" flushesPerFrame=", f2(double(w.flushes) / n)) +
           triple("flush.end", w.flushEndMs) + triple("flush.submitWait", w.flushSubmitMs) + triple("flush.begin", w.flushBeginMs) +
           triple("retained.full", w.retainedFullMs) +
           str::format(" retainedPerFrame=full:", f2(double(w.retainedFull) / n), ",preserved:", f2(double(w.retainedPreserved) / n),
                       ",skipped:", f2(double(w.retainedSkipped) / n), ",steady:", f2(double(w.retainedSteady) / n),
                       ",pinned:", f2(double(w.retainedPinned) / n),
                       ",moved:", f2(double(w.retainedMoved) / n),
                       ",direct:", f2(double(w.sceneDirect) / n), ",legacy:", f2(double(w.sceneLegacy) / n),
                       ",created:", f2(double(w.sceneCreated) / n), ",settled:", f2(double(w.sceneSettled) / n),
                       ",ommPending:", f2(double(w.sceneOmmPending) / n), ",serviced:", f2(double(w.sceneServiced) / n)) +
           str::format(" transientPerFrame=kept:", f2(double(w.transientKept) / n), ",moved:", f2(double(w.transientMoved) / n),
                       ",posed:", f2(double(w.transientPosed) / n), ",built:", f2(double(w.transientBuilt) / n),
                       ",declined:", f2(double(w.transientDeclined) / n), ",unseenKept:", f2(double(w.transientUnseenKept) / n),
                       ",collected:", f2(double(w.transientCollected) / n),
                       ",builtNew:", f2(double(w.transientBuiltNew) / n), ",builtMovedFull:", f2(double(w.transientBuiltMovedFull) / n),
                       ",builtDesc:", f2(double(w.transientBuiltDescription) / n), ",builtAssets:", f2(double(w.transientBuiltAssets) / n),
                       ",builtBlocked:", f2(double(w.transientBuiltBlocked) / n)) +
           str::format(" lightSlotsUploadedPerFrame=", f2(double(w.lightSlotsUploaded) / n)) +
           str::format(" apiLightsReplacedPerFrame=", f2(double(w.apiLightsReplaced) / n)) +
           triple("csExecAll", w.csExecMs) + triple("csIdleAll", w.csIdleMs) + triple("appWaitOnCs", w.appOnCsMs) +
           triple("cpuWaitOnGpu", w.cpuOnGpuMs) + triple("latencyWait", w.latencyWaitMs);
    for (uint32_t i = 0; i < uint32_t(perf::Work::Count); ++i) {
      cpu += triple(str::format("work.", perf::kWorkNames[i]).c_str(), w.workMs[i]) +
             str::format(" work.", perf::kWorkNames[i], ".callsPerFrame=", f2(double(w.workCalls[i]) / n));
    }
    Logger::info(cpu);

    // Remix API calls by the host during the window.
    {
      std::string api = str::format("[PerfApi] frames=", w.frames, " (name=calls/frame,us/frame,maxUs[,items/frame])");
      double totalUs = 0.0;
      for (uint32_t i = 0; i < kApiCount; ++i) {
        const uint64_t calls = perf::g_api[i].calls.load(std::memory_order_relaxed) - w.apiStart[i][0];
        if (calls == 0) {
          continue;
        }
        const double us = double(perf::g_api[i].ns.load(std::memory_order_relaxed) - w.apiStart[i][1]) / 1000.0;
        const uint64_t items = perf::g_api[i].items.load(std::memory_order_relaxed) - w.apiStart[i][2];
        totalUs += us;
        api += str::format(" ", perf::kApiNames[i], "=", f2(double(calls) / n), ",", f2(us / n), ",",
                           f2(double(perf::g_api[i].maxNs.load(std::memory_order_relaxed)) / 1000.0));
        if (items != calls) {
          api += str::format(",", f2(double(items) / n));
        }
      }
      api += str::format(" | totalUsPerFrame=", f2(totalUs / n));
      Logger::info(api);
    }

    // Standard D3D9 draw path: per-frame averages of the D3D9Ctr counters (non-zero ones only).
    {
      const uint64_t d3d9Frames = perf::g_d3d9ThreadFrames.load(std::memory_order_relaxed) - w.d3d9FramesStart;
      const uint64_t d3d9CpuNs = perf::g_d3d9ThreadCpuNs.load(std::memory_order_relaxed) - w.d3d9CpuNsStart;
      const uint64_t optionLocks = g_rtxOptionLockCount.load(std::memory_order_relaxed) - w.optionLocksStart;
      std::string d3d9 = str::format("[PerfD3D9] frames=", w.frames, " (per ray traced frame) | d3d9ThreadCpuMsPerFrame=",
        d3d9Frames ? f2(double(d3d9CpuNs) / 1e6 / double(d3d9Frames)) : std::string("n/a"), " (", d3d9Frames, " D3D9 frames)",
        " optionMutexLocks=", f2(double(optionLocks) / n), " |");
      for (uint32_t i = 0; i < kD3D9CtrCount; ++i) {
        const uint64_t v = perf::g_d3d9Ctr[i].load(std::memory_order_relaxed) - w.d3d9CtrStart[i];
        if (v != 0) {
          d3d9 += str::format(" ", perf::kD3D9CtrNames[i], "=", f2(double(v) / n));
        }
      }
      Logger::info(d3d9);
    }

    logSceneStats(ctx);
  }

  void RtxPerfLog::logSceneStats(RtxContext& ctx) {
    SceneManager& scene = ctx.getSceneManager();
    const AccelManager& accel = scene.getAccelManager();
    AccelManager::MemoryBreakdown as;
    accel.getMemoryBreakdown(as);

    const OpacityMicromapManager* omm = scene.getOpacityMicromapManager();
    uint32_t instances = 0, hidden = 0, alphaTested = 0, ommUsers = 0, ommReady = 0, ommPending = 0;
    uint64_t tris = 0, alphaTris = 0, ommUserTris = 0, ommReadyTris = 0;
    uint32_t geomOpaque = 0, geomNonOpaque = 0, solidNonOpaque = 0;
    uint64_t solidNonOpaqueTris = 0;
    // The see-through surfaces of view models that camera rays can hit (rtx.viewModel.passSeeThroughLayers).
    uint32_t viewModelLayers = 0;

    // rtx.accelDirtyLogTopN: the instances traced without an opacity micromap, by color texture.
    struct OmmMissing {
      uint64_t tris = 0;
      uint32_t instances = 0;
      uint32_t changing = 0;
      uint32_t pending = 0;
    };
    const uint32_t loggedOmmMissing = RtxOptions::accelDirtyLogTopN();
    const uint32_t changingFrames = OpacityMicromapOptions::changingGeometryFrames();
    fast_unordered_cache<OmmMissing> ommMissing;

    const SurfaceTable& surfaceTable = accel.getSurfaceTable();
    for (size_t r = 0; r < surfaceTable.runCount(); ++r) {
      const RtInstance* inst = surfaceTable.instances[r];
      if (inst == nullptr) {
        continue;
      }
      // Every slot counts, so a point instancer counts once per placement.
      const uint32_t slots = surfaceTable.runs()[r].count;
      instances += slots;
      if (inst->isHidden()) {
        hidden += slots;
      }
      const BlasEntry* blas = inst->getBlas();
      const uint64_t prims = blas ? uint64_t(blas->modifiedGeometryData.calculatePrimitiveCount()) * slots : 0;
      tris += prims;
      if (!inst->isOpaque()) {
        alphaTested += slots;
        alphaTris += prims;
      }
      // Geometry opacity audit. BLAS geometry flags are per member (merged
      // buckets copy each member's own flags), so a fully opaque surface should always carry
      // VK_GEOMETRY_OPAQUE_BIT and no FORCE_NO_OPAQUE instance flag outside the unordered TLAS.
      // solidNonOpaque* counts the ones that do not (render-target surfaces and clip planes are
      // legitimate exceptions); they would take the any-hit / cull-non-opaque paths needlessly.
      if (!inst->usesUnorderedApproximations()) {
        const bool opaqueGeom = (inst->getGeometryFlags() & VK_GEOMETRY_OPAQUE_BIT_KHR) != 0 &&
                                (inst->getVkInstance().flags & VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR) == 0;
        if (opaqueGeom) {
          geomOpaque += slots;
        } else {
          geomNonOpaque += slots;
          if (inst->isViewModelNonReference() && !inst->surface.alphaState.isFullyOpaque) {
            viewModelLayers += slots;
          }
          if (inst->surface.alphaState.isFullyOpaque && inst->getMaterialType() == MaterialDataType::Opaque) {
            solidNonOpaque += slots;
            solidNonOpaqueTris += prims;
          }
        }
      }
      if (omm && OpacityMicromapManager::usesOpacityMicromap(*inst)) {
        ommUsers += slots;
        ommUserTris += prims;
        const int readiness = omm->getOmmReadiness(*inst);
        if (readiness == 2) {
          ommReady += slots;
          ommReadyTris += prims;
        } else if (readiness == 1) {
          ommPending += slots;
        }
        const bool changing = blas != nullptr && blas->vertexChanges.changing(changingFrames);
        if (loggedOmmMissing != 0 && blas != nullptr && (readiness != 2 || changing)) {
          OmmMissing& missing = ommMissing[blas->input.getMaterialData().getColorTexture().getImageHash()];
          missing.tris += prims;
          missing.instances += slots;
          missing.changing += changing ? slots : 0;
          missing.pending += !changing && readiness == 1 ? slots : 0;
        }
      }
    }
    if (!ommMissing.empty()) {
      std::vector<std::pair<XXH64_hash_t, OmmMissing>> sorted(ommMissing.begin(), ommMissing.end());
      std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second.tris > b.second.tris; });
      std::string line = str::format("[OmmMissing] ", ommUserTris, " triangles can have a micromap. Without one, by color texture "
                                     "(triangles, instances: changing + waiting + not requested):");
      for (size_t i = 0; i < std::min<size_t>(sorted.size(), loggedOmmMissing); ++i) {
        const OmmMissing& missing = sorted[i].second;
        line += str::format(" 0x", std::hex, sorted[i].first, std::dec, " ", missing.tris, ", ", missing.instances, ": ", missing.changing,
                            " + ", missing.pending, " + ", missing.instances - missing.changing - missing.pending, ";");
      }
      Logger::info(line);
    }

    uint32_t lightsByType[5] = {};
    for (const auto& [hash, light] : scene.getLightManager().getLightTable()) {
      const uint32_t t = uint32_t(light.getType());
      if (t < 5) {
        lightsByType[t]++;
      }
    }

    // Device-local memory: driver usage / budget and the dxvk allocator's slack.
    const Rc<DxvkDevice>& device = ctx.getDevice();
    const DxvkAdapterMemoryInfo memInfo = device->adapter()->getMemoryHeapInfo();
    const VkPhysicalDeviceMemoryProperties memProps = device->adapter()->memoryProperties();
    uint64_t budget = 0, driverUsed = 0, allocated = 0, used = 0;
    for (uint32_t i = 0; i < memProps.memoryHeapCount; ++i) {
      if (!(memProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) {
        continue;
      }
      if (i < memInfo.heapCount) {
        budget += memInfo.heaps[i].memoryBudget;
        driverUsed += memInfo.heaps[i].memoryAllocated;
      }
      const DxvkMemoryStats stats = device->getMemoryStats(i);
      allocated += stats.totalAllocated();
      used += stats.totalUsed();
    }

    const auto pctOf = [](uint64_t a, uint64_t b) { return b ? f2(100.0 * double(a) / double(b)) : std::string("0"); };
    const RtxPerfLog::Window& w = m_w;
    const double n = std::max(1.0, double(w.frames));
    // Render/output resolution from the most recent frame in the ring.
    const FrameRec& last = m_ring[(ctx.getDevice()->getCurrentFrameId()) % kRing];

    // Performance mode's cache counters since the last line, in percent, or "-" where nothing was counted.
    const DxvkPathtracerIntegrateIndirect::PtPerformanceCounters ptPerformanceCounters =
      ctx.getCommonObjects()->metaPathtracerIntegrateIndirect().takePtPerformanceCounters();
    const auto& rc = ptPerformanceCounters.counts;

    // The sampling rate sparse rendering applies this frame, 0 while it does not run.
    const SparseRendering& sparseRendering = ctx.getCommonObjects()->metaSparseRendering();
    const float sparseRate = sparseRendering.isActive() ? sparseRendering.getSamplingRate() : 0.0f;

    // The distance in meters from which indirect rays treat alpha-tested surfaces as solid, negative while none do.
    const bool nvidiaGpu = ctx.getDevice()->adapter()->deviceProperties().vendorID == static_cast<uint32_t>(DxvkGpuVendor::Nvidia);
    const float alphaOpaqueDistance = PtPerformance::active() ? PtPerformance::resolvedIndirectAlphaOpaqueDistance(nvidiaGpu) : -1.0f;

    // The share of the pixels that the split SHARC query left to the full query shader, negative while the query is not split.
    const float splitQueryListed = ctx.getCommonObjects()->metaPathtracerIntegrateIndirect().getSplitQueryListedShare();

    const auto pctOrDash = [](uint64_t a, uint64_t b) { return b ? f2(100.0 * double(a) / double(b)) : std::string("-"); };
    // The first queries the adaptive cache update interval counts (RtxSharc::onPtPerformanceCounters).
    const uint64_t unresolvableQueries = rc[PT_PERFORMANCE_COUNTER_MISS_REJECTED] + rc[PT_PERFORMANCE_COUNTER_MISS_TOO_CLOSE] +
                                         rc[PT_PERFORMANCE_COUNTER_MISS_FOOTPRINT];
    const uint64_t resolvableQueries = rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES] > unresolvableQueries
      ? rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES] - unresolvableQueries
      : 0;

    Logger::info(str::format("[SceneStats] tlasInstances=", accel.getTlasInstanceCount(),
      " piSlots=", accel.getPointInstancerSlotCount(), " piBatches=", accel.getPointInstancerBatchCount(),
      " surfaces=", instances, " hidden=", hidden,
      " | mergedBlas=", as.bucketCount, " mergedInstances=", as.bucketInstances, " mergedPrims=", as.bucketPrims,
      " perGeomBlas=", as.dynamicCount, " pooledBlas=", as.pooledCount,
      " | tris=", tris, " alphaTestedInstances=", alphaTested, " alphaTestedTris=", alphaTris,
      " geomOpaque=", geomOpaque, " geomNonOpaque=", geomNonOpaque,
      " solidNonOpaque=", solidNonOpaque, " solidNonOpaqueTris=", solidNonOpaqueTris, " viewModelLayers=", viewModelLayers,
      " | ommInstances=", ommUsers, " ommReady=", ommReady, " ommPending=", ommPending,
      " ommCoveragePct=", pctOf(ommReady, ommUsers), " ommTrisCoveragePct=", pctOf(ommReadyTris, ommUserTris),
      " ommCacheItems=", omm ? omm->getCacheItemCount() : 0, " ommUnprocessed=", omm ? omm->getUnprocessedCount() : 0,
      " ommBlacklisted=", omm ? omm->getBlacklistedCount() : 0,
      " ommCacheMiB=", omm ? (omm->getCacheBytesUsed() >> 20) : 0, "/", omm ? (omm->getCacheBudgetBytes() >> 20) : 0,
      " | lights=", scene.getLightManager().getLightTable().size(), " active=", scene.getLightManager().getActiveCount(),
      " sphere=", lightsByType[uint32_t(RtLightType::Sphere)], " rect=", lightsByType[uint32_t(RtLightType::Rect)],
      " disk=", lightsByType[uint32_t(RtLightType::Disk)], " cylinder=", lightsByType[uint32_t(RtLightType::Cylinder)],
      " distant=", lightsByType[uint32_t(RtLightType::Distant)],
      " rtxdiInitialSamples=", DxvkRtxdiRayQuery::effectiveInitialSampleCount(), " risLightSamples=", RtxOptions::risLightSampleCount(),
      " | portals=", scene.getRayPortalManager().getRayPortalInfoSceneData().numActiveRayPortals,
      " portalDuplicatesHidden=", scene.getRayPortalManager().getDuplicatesHidden(),
      " | bounces=", uint32_t(RtxOptions::resolvedPathMinBounces()), "-", uint32_t(RtxOptions::resolvedPathMaxBounces()),
      " indirectMode=", int(RtxOptions::resolvedIntegrateIndirectMode()), " (0 IS,1 ReSTIR-GI,2 NRC,3 SHaRC)",
      " indirectFromCache=", RtxSharc::indirectFromCache() ? 1 : 0,
      " ptPerformance=", PtPerformance::active() ? 1 : 0, " neeCache=", ctx.getCommonObjects()->metaNeeCache().isActive() ? 1 : 0,
      " firstHit=", ctx.getCommonObjects()->metaRasterFirstHit().isActive() ? 1 : 0,
      " firstHitAuto=", !PtPerformance::active() || PtPerformance::firstHit() != PtPerformanceFirstHit::Auto ? "-" : PtPerformance::firstHitRaster() ? "raster" : "trace",
      " sparseRate=", f3(sparseRate),
      " separateDenoisers=", RtxOptions::resolvedDenoiseDirectAndIndirectLightingSeparately() ? 1 : 0,
      " reducedDenoiser=", PtPerformance::reducesDenoiser() ? 1 : 0,
      " denoiserHistoryTuned=", PtPerformance::tunesDenoiserHistory() ? 1 : 0,
      " indirectAlphaOpaqueFrom=", alphaOpaqueDistance < 0.0f ? std::string("-") : f2(alphaOpaqueDistance),
      " cacheHit=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_CACHE_HITS], rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES]),
      " cacheHitResolvable=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_CACHE_HITS], resolvableQueries),
      " extraBounce=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_EXTRA_QUERIES], rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES]),
      " extraCacheHit=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_EXTRA_HITS], rc[PT_PERFORMANCE_COUNTER_EXTRA_QUERIES]),
      " missReject=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_MISS_REJECTED], rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES]),
      " missClose=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_MISS_TOO_CLOSE], rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES]),
      " missFootprint=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_MISS_FOOTPRINT], rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES]),
      " missNoEntry=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_MISS_NO_ENTRY], rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES]),
      " missUnfilled=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_MISS_UNFILLED], rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES]),
      " sky=", pctOrDash(rc[PT_PERFORMANCE_COUNTER_SKY], rc[PT_PERFORMANCE_COUNTER_CACHE_QUERIES] + rc[PT_PERFORMANCE_COUNTER_SKY]),
      " cacheUpdate=", ctx.getCommonObjects()->metaSharc().getUpdateTileSize(), "/",
      ctx.getCommonObjects()->metaSharc().getUpdateInterval(),
      " countedFrames=", ptPerformanceCounters.frames,
      " splitQueryLeft=", splitQueryListed < 0.0f ? std::string("-") : f2(100.0 * splitQueryListed),
      " | render=", last.cpu.renderW, "x", last.cpu.renderH, " output=", last.cpu.outputW, "x", last.cpu.outputH,
      " upscaler=", int(RtxOptions::upscalerType()), " rayReconstruction=", RtxOptions::isRayReconstructionEnabled() ? 1 : 0,
      " dlssProfile=", int(RtxOptions::qualityDLSS()), " dlssNR=", last.cpu.dlssNr ? 1 : 0,
      " | vramMiB driverUsed=", driverUsed >> 20, " budget=", budget >> 20,
      " dxvkAllocated=", allocated >> 20, " dxvkUsed=", used >> 20, " slack=", (allocated - std::min(allocated, used)) >> 20,
      " | perFrame: mergedBlasBuilt=", f2(w.changes.mergedBuilt / n), " mergedBlasRefit=", f2(w.changes.mergedRefit / n),
      " primsBuilt=", f2(double(w.changes.primsBuilt) / n), " perGeomBuilt=", f2(w.changes.dynBuilt / n),
      " perGeomRefit=", f2(w.changes.dynRefit / n), " addedInstances=", f2(w.changes.addedInstances / n),
      " tlasBuilt=", f2(w.changes.tlasBuilt / n), " surfaceKiB=", f2(double(w.changes.surfaceBytes >> 10) / n),
      " ommBakedKTris=", f2(w.changes.ommBakedKTris / n), " ommBuiltKTris=", f2(w.changes.ommBuiltKTris / n)));

    // Since the last [SceneStats] line: micromaps dropped because their opacity texture changed
    // (rtx.opacityMicromap.rebakeOnTextureChange), registered again after a bind miss
    // (rerequestLostMicromaps), LRU-evicted (and how many of those were younger than
    // minUsageFrameAgeBeforeEviction: a budget decrease), and merged-BLAS refreshes
    // (cache.keepMergedBlasMicromapsInUse).
    if (omm != nullptr) {
      const OpacityMicromapManager::ChurnStats churn = const_cast<OpacityMicromapManager*>(omm)->takeChurnStats();
      Logger::info(str::format("[OmmChurn] textureChangeRebakes=", churn.textureChangeRebakes,
        " (kept: slotReused=", churn.slotReusedSkips, " sameSize=", churn.sameExtentSkips, ")",
        " lostRerequests=", churn.lostRerequests, " evictions=", churn.evictions,
        " (younger than minUsageFrameAge ", churn.evictedYoungerThan900, ")",
        " mergedInUseRefreshes=", churn.mergedTouches,
        // The request filter's table: hashes waiting in it now against its cap, entries dropped as stale, and
        // requests refused because it was full (with the table at the cap nothing new is ever baked).
        " requestStats=", omm->getRequestStatisticsCount(), "/", OpacityMicromapOptions::BuildRequests::maxRequests(),
        " (purged ", churn.requestStatsPurged, ", refusedAtCap ", churn.requestsRefusedAtCap, ")",
        " | rebakeOnTextureChange=", OpacityMicromapOptions::rebakeOnTextureChange() ? 1 : 0,
        " rerequestLost=", OpacityMicromapOptions::rerequestLostMicromaps() ? 1 : 0,
        " keepMergedInUse=", OpacityMicromapOptions::Cache::keepMergedBlasMicromapsInUse() ? 1 : 0,
        " lastInteractionSkipsCutouts=", RtxOptions::resolveFinalInteractionSkipsNonOpaque() ? 1 : 0,
        // Record the foliage-ray A/B state next to the other cutout knobs.
        " foliageCullFromBounce=", RtxOptions::cullNonOpaqueFromBounce(),
        " foliageCullDiffuse=", RtxOptions::cullNonOpaqueOnDiffuseRays() ? 1 : 0,
        " foliageFastRayMode=", RtxOptions::fastRayMode()));
      omm->logCacheCensus();
    }
    D3d9Alpha::logStats(omm);
  }

  // rtx.profile.liveTraceReadout. Samples arrive on the CS thread from
  // RtxContext::beginGpuStageTiming; the dev menu reads them, so the state sits behind a mutex.
  namespace {
    struct LiveTraceAccum {
      const char* label;
      double sumMs;
      uint32_t count;
    };
    struct LiveTraceState {
      std::mutex mutex;
      std::vector<LiveTraceAccum> stages;
      uint32_t samples = 0;
      double measuredSumMs = 0.0;
      uint32_t skipBeforeFrameId = 0;
    };
    LiveTraceState& liveTrace() {
      static LiveTraceState s;
      return s;
    }

    bool startsWith(const char* s, const char* prefix) {
      return std::strncmp(s, prefix, std::strlen(prefix)) == 0;
    }

    // Stages whose cost is dominated by ray traversal + hit shading. Shading is the same in an A/B of
    // BLAS layouts, so their sum moves with traversal cost.
    bool isTraceStage(const char* label) {
      return startsWith(label, "GBuffer") || startsWith(label, "DirectIntegration") ||
             std::strcmp(label, "IndirectIntegration") == 0 || std::strcmp(label, "IndirectCachePass") == 0 ||
             std::strcmp(label, "ReSTIRGI") == 0 ||
             std::strcmp(label, "RTXDI") == 0 || std::strcmp(label, "NEECache") == 0;
    }
  }

  void RtxPerfLog::onLiveTraceSample(uint32_t frameId, const char* const* labels, const double* ms, uint32_t count, double measuredMs) {
    LiveTraceState& s = liveTrace();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (int32_t(frameId - s.skipBeforeFrameId) < 0) {
      return;
    }
    for (uint32_t i = 0; i < count; ++i) {
      auto it = std::find_if(s.stages.begin(), s.stages.end(),
        [&](const LiveTraceAccum& a) { return std::strcmp(a.label, labels[i]) == 0; });
      if (it == s.stages.end()) {
        s.stages.push_back({ labels[i], ms[i], 1 });
      } else {
        it->sumMs += ms[i];
        it->count++;
      }
    }
    s.samples++;
    s.measuredSumMs += measuredMs;
  }

  RtxPerfLog::LiveTraceSnapshot RtxPerfLog::liveTraceSnapshot() {
    LiveTraceSnapshot out;
    LiveTraceState& s = liveTrace();
    std::lock_guard<std::mutex> lock(s.mutex);
    out.samples = s.samples;
    out.settling = s.samples == 0 && s.skipBeforeFrameId != 0;
    if (s.samples == 0) {
      return out;
    }
    out.measuredMs = s.measuredSumMs / double(s.samples);
    for (const LiveTraceAccum& a : s.stages) {
      // Average over all samples: a stage missing from some frames counts as 0 there.
      const double avg = a.sumMs / double(s.samples);
      const bool trace = isTraceStage(a.label);
      out.stages.push_back({ a.label, avg, trace });
      if (trace) {
        out.traceMs += avg;
      }
    }
    std::sort(out.stages.begin(), out.stages.end(),
      [](const LiveTraceStage& a, const LiveTraceStage& b) { return a.avgMs > b.avgMs; });
    return out;
  }

  void RtxPerfLog::resetLiveTrace(uint32_t currentFrameId, uint32_t settleFrames) {
    LiveTraceState& s = liveTrace();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.stages.clear();
    s.samples = 0;
    s.measuredSumMs = 0.0;
    s.skipBeforeFrameId = std::max(1u, currentFrameId + settleFrames);
  }

  RtxPerfLog::TlasCounts RtxPerfLog::gatherTlasCounts(SceneManager& scene) {
    const AccelManager& accel = scene.getAccelManager();
    AccelManager::MemoryBreakdown as;
    accel.getMemoryBreakdown(as);
    TlasCounts c;
    c.opaque = accel.getTlasInstanceCount(Tlas::Opaque);
    c.unordered = accel.getTlasInstanceCount(Tlas::Unordered);
    c.sss = accel.getTlasInstanceCount(Tlas::SSS);
    c.piSlots = accel.getPointInstancerSlotCount();
    c.mergedBlas = as.bucketCount;
    c.mergedInstances = as.bucketInstances;
    c.mergedPrims = as.bucketPrims;
    c.perGeomBlas = as.dynamicCount;
    c.tlasBytes = as.tlasBytes;
    return c;
  }

  void RtxPerfLog::logLiveTrace(SceneManager& scene) {
    const TlasCounts c = gatherTlasCounts(scene);
    const LiveTraceSnapshot snap = liveTraceSnapshot();
    std::string line = str::format("[TlasAB] minimizeBlasMerging=", RtxOptions::minimizeBlasMerging() ? 1 : 0,
      " mergedBucketCellSize=", f2(RtxOptions::effectiveMergedBucketCellSize()),
      " fastTraceStaticMerged=", RtxOptions::preferFastTraceForStaticMergedBlas() ? 1 : 0,
      " | tlasInstances opaque=", c.opaque, " unordered=", c.unordered, " sss=", c.sss, " piSlots=", c.piSlots,
      " | mergedBlas=", c.mergedBlas, " mergedInstances=", c.mergedInstances, " mergedPrims=", c.mergedPrims,
      " perGeomBlas=", c.perGeomBlas, " tlasMiB=", f2(double(c.tlasBytes) / (1024.0 * 1024.0)),
      " | samples=", snap.samples, " measuredMs=", f2(snap.measuredMs), " traceMs=", f2(snap.traceMs), " |");
    for (const LiveTraceStage& st : snap.stages) {
      if (st.avgMs >= 0.01) {
        line += str::format(" ", st.label, "=", f2(st.avgMs));
      }
    }
    Logger::info(line);
  }
}
