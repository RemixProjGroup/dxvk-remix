#pragma once

// rtx.profile.detailedLogging support shared by the dxvk, d3d9, d3d11 and rtx_render layers.
// Header-only process globals: lock-free counters that the logging code in
// rtx_render/rtx_perf_log.cpp drains once per frame. Every hot-path hook checks
// g_perfDetailed first, so the cost while logging is off is one relaxed load.

#include <atomic>
#include <chrono>
#include <cstdint>

#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif

namespace dxvk::perf {

  // Mirrors rtx.profile.detailedLogging (set by RtxPerfLog every frame).
  inline std::atomic<bool> g_perfDetailed { false };

  // Mirrors rtx.gpuStallWarnSeconds / rtx.gpuStallTimeoutSeconds (milliseconds; 0 = off).
  inline std::atomic<uint32_t> g_gpuStallWarnMs    { 1000 };
  inline std::atomic<uint32_t> g_gpuStallTimeoutMs { 20000 };
  // Longest fence wait seen since the last drain (milliseconds), and the stall count.
  inline std::atomic<uint32_t> g_gpuStallMaxWaitMs { 0 };
  inline std::atomic<uint32_t> g_gpuStallCount     { 0 };

  inline uint64_t nowNs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
  }

  // The processor's time stamp counter, for steps timed thousands of times a frame. nowNs goes through the system's
  // clock functions and costs several times as much. WorkSnapshot turns its ticks into time.
  inline uint64_t timeStamp() {
    return __rdtsc();
  }

  inline void atomicMax(std::atomic<uint64_t>& a, uint64_t v) {
    uint64_t cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) { }
  }

  // Present pacing, mirrored from rtx.present.* by RtxPerfLog::syncGlobals.
  // g_presentGpuQueueLimit: 0 = off; N = the submission thread holds a Remix present until the GPU
  // has finished the frame presented N-1 presents earlier (1 = this frame's own work).
  // g_presentPacingLogInterval: Remix presents per [PresentPacing] line; 0 = off.
  inline std::atomic<uint32_t> g_presentGpuQueueLimit     { 0 };
  inline std::atomic<uint32_t> g_presentPacingLogInterval { 600 };
  // g_presentGateMaxWaitUs: longest the gate waits per present (rtx.present.gpuQueueLimitMaxWaitMs), microseconds.
  inline std::atomic<uint32_t> g_presentGateMaxWaitUs     { 200000 };
  // g_presentTraceCsv: rtx.present.traceCsv, one row per Remix present to remix-present-trace.csv.
  inline std::atomic<bool>     g_presentTraceCsv          { false };
  // rtx.present.presentWaitPacing / presentWaitLag / presentWaitTimeoutMs.
  // g_presentWaitPacing (after the Wine rule, RtxPerfLog::presentWaitPacingActive): 0 = off (presents carry no id, nothing waits); 1 = before a frame's first ray tracing
  // command list is submitted, the submission thread waits (vkWaitForPresentKHR) for present (last - lag).
  inline std::atomic<uint32_t> g_presentWaitPacing        { 0 };
  inline std::atomic<uint32_t> g_presentWaitLag           { 0 };
  inline std::atomic<uint32_t> g_presentWaitTimeoutUs     { 50000 };

  // Swapchain frame-latency waits (D3D11 and D3D9 SyncFrameLatency), app thread.
  inline std::atomic<uint64_t> g_latencyWaitNs    { 0 };
  inline std::atomic<uint64_t> g_latencyWaitCount { 0 };
  inline std::atomic<uint64_t> g_latencyWaitMaxNs { 0 };

  // Remix API calls made by the host, timed on the calling thread.
  enum class Api : uint32_t {
    DrawInstance,
    CreateMesh,
    CreateMeshBatched,
    DestroyMesh,
    CreateMaterial,
    DestroyMaterial,
    CreateTexture,
    DestroyTexture,
    PrepareD3D11Texture,
    ImportD3D11Texture,
    ReplaceD3D11Texture,
    CreateLight,
    DestroyLight,
    DrawLightInstance,
    CreateRetained,
    UpdateRetained,      // whole-description replace (mesh, bones, blend)
    UpdateRetainedBatch, // batched transform/visibility updates; items = updates
    DestroyRetained,     // items = handles
    DrawRetained,
    SetupCamera,
    SetConfigVariable,
    Present,
    RenderD3D11,
    ConfigLayer,        // items = layers or blends
    UpdateMaterial,
    UpdateTexture,      // items = textures
    // Standard D3D9 draw path (D3D9 app / bridge server thread). D3D9Draw is a whole
    // Draw*Primitive* call; the others are nested stages of D3D9Rtx::PrepareDrawGeometryForRT.
    D3D9Draw,
    D3D9PrepareRT,
    D3D9Index,          // index copy / min-max (processIndexBuffer)
    D3D9Textures,       // processRenderState: transforms, textures, texture categories
    D3D9Vertices,       // processVertices
    D3D9HashSchedule,   // memoization key, hash / AABB / skinning scheduling, material hash
    D3D9VertexCapture,  // prepareVertexCapture
    D3D9Commit,         // CommitGeometryToRT (queue push + EmitCs)
    D3D9PreKey,         // Pre-key + early change test (nested in D3D9PrepareRT)
    D3D9WorldSpace,     // resolveWorldSpaceCapture (nested in D3D9Textures)
    D3D9TextureState,   // processTextures (nested in D3D9Textures)
    D3D9CaptureReuse,   // decideCaptureReuse (nested in D3D9HashSchedule)
    D3D9ReuseCheck,     // a kept capture's self-check over all its vertices (nested in D3D9CaptureReuse)
    D3D9HashSubmit,     // computeHash on the D3D9 thread (nested in D3D9HashSchedule)
    D3D9CaptureInputs,  // capture inputs key and slot bookkeeping after the hashes (nested in D3D9PrepareRT)
    D3D9ReuseSnapshot,  // a capture's snapshot of its inputs and its slot (nested in D3D9CaptureReuse)
    D3D9ReuseTest,      // the sampled run of a kept capture's vertex shader (nested in D3D9CaptureReuse)
    D3D9RelativeFit,    // resolveRelativeClip, the camera-relative fit of a clip matrix (nested in D3D9WorldSpace)
    D3D9EyeRegisters,   // ShaderEyeRegisters::stabilize, world values of camera-relative registers (nested in D3D9RelativeFit)
    D3D9HashKey,        // geometry hash memoization key and capture streams key (nested in D3D9HashSchedule)
    D3D9Bounds,         // bounding box and skinning scheduling (nested in D3D9HashSchedule)
    D3D9NormalMaps,     // followNormalMapDirection: measured or looked up direction of the normal map (nested in D3D9HashSchedule)
    D3D9MaterialHash,   // the material's cached hash (nested in D3D9HashSchedule)
    D3D9TableCopies,    // replaceTableCopies, the models of copies placed from a table (nested in D3D9PrepareRT)
    D3D9MeshPlace,      // findDrawnMeshPlace and replaceInstances, the places of replaced meshes (nested in D3D9PrepareRT)
    Count
  };

  inline constexpr const char* kApiNames[uint32_t(Api::Count)] = {
    "DrawInstance", "CreateMesh", "CreateMeshBatched", "DestroyMesh", "CreateMaterial", "DestroyMaterial",
    "CreateTexture", "DestroyTexture", "PrepareD3D11Texture", "ImportD3D11Texture", "ReplaceD3D11Texture", "CreateLight", "DestroyLight",
    "DrawLightInstance", "CreateRetained", "UpdateRetained", "UpdateRetainedBatch", "DestroyRetained",
    "DrawRetained", "SetupCamera", "SetConfigVariable", "Present", "RenderD3D11", "ConfigLayer", "UpdateMaterial", "UpdateTexture",
    "D3D9Draw", "D3D9PrepareRT", "D3D9Index", "D3D9Textures", "D3D9Vertices", "D3D9HashSchedule",
    "D3D9VertexCapture", "D3D9Commit", "D3D9PreKey", "D3D9WorldSpace", "D3D9TextureState", "D3D9CaptureReuse",
    "D3D9ReuseCheck", "D3D9HashSubmit", "D3D9CaptureInputs", "D3D9ReuseSnapshot", "D3D9ReuseTest", "D3D9RelativeFit",
    "D3D9EyeRegisters", "D3D9HashKey", "D3D9Bounds", "D3D9NormalMaps", "D3D9MaterialHash", "D3D9TableCopies",
    "D3D9MeshPlace"
  };

  struct ApiStat {
    std::atomic<uint64_t> calls { 0 };
    std::atomic<uint64_t> ns    { 0 };
    std::atomic<uint64_t> items { 0 };
    std::atomic<uint64_t> maxNs { 0 };
  };
  inline ApiStat g_api[uint32_t(Api::Count)];

  class ApiScope {
  public:
    explicit ApiScope(Api api, uint64_t items = 1)
    : m_api(api), m_items(items), m_start(g_perfDetailed.load(std::memory_order_relaxed) ? nowNs() : 0) { }
    ~ApiScope() {
      stop();
    }
    // Ends the scope early (records once; the destructor then does nothing).
    void stop() {
      if (m_start == 0) {
        return;
      }
      const uint64_t dt = nowNs() - m_start;
      m_start = 0;
      ApiStat& s = g_api[uint32_t(m_api)];
      s.calls.fetch_add(1, std::memory_order_relaxed);
      s.ns.fetch_add(dt, std::memory_order_relaxed);
      s.items.fetch_add(m_items, std::memory_order_relaxed);
      atomicMax(s.maxNs, dt);
    }
    ApiScope(const ApiScope&) = delete;
    ApiScope& operator=(const ApiScope&) = delete;
  private:
    Api m_api;
    uint64_t m_items;
    uint64_t m_start;
  };

  // Records one frame-latency wait; cheap enough to run unconditionally (two clock reads per present).
  // Returns true when the wait reached rtx.gpuStallWarnSeconds, so the caller logs a [GpuStall] line.
  inline bool recordLatencyWait(uint64_t ns) {
    g_latencyWaitNs.fetch_add(ns, std::memory_order_relaxed);
    g_latencyWaitCount.fetch_add(1, std::memory_order_relaxed);
    atomicMax(g_latencyWaitMaxNs, ns);
    const uint32_t warnMs = g_gpuStallWarnMs.load(std::memory_order_relaxed);
    return warnMs != 0 && ns >= uint64_t(warnMs) * 1000000ull;
  }

  // Standard D3D9 draw path counters ([PerfD3D9] line). Written from the D3D9 thread, the geometry
  // workers and the CS thread; drained per interval by RtxPerfLog.
  enum class D3D9Ctr : uint32_t {
    DrawsRaytraced,       // PrepareDrawGeometryForRT returned CommitToRayTracing
    DrawsRasterized,      // kept as a raster draw only (UI, non-primary RT, post-injection, ...)
    DrawsIgnored,         // removed (ignore texture, invalid, skipped post-injection, ...)
    MemoHits,             // geometry hash memoization
    MemoMisses,
    MemoIneligible,       // memoization on, but the draw had no key (shader capture, inline data)
    MemoSelfCheckRuns,
    MemoSelfCheckMismatches,
    QueueFullSpins,       // Sleep(0) spins pushing into the draw-call-state queue
    CaptureBuffersCreated,
    TexListCacheHits,     // texture category cache (D3D9Rtx::getTextureListInfo)
    TexListCacheMisses,
    TexListCacheResets,
    // CS: DrawCallTracker::findOrCreateReplacementInstance outcome
    TrackerExact,         // L1 identity hash
    TrackerTransform,     // L2 exact transform + vertex position hash
    TrackerSpatial,       // L2 nearest neighbour
    TrackerNew,           // L3 new ReplacementInstance
    TrackerPortal,        // ViewModel portal match replaced a new instance
    HashUsageSkipped,     // mesh/material hash tracking skipped (no hash checker graph read it recently)
    PreKeyHits,           // Draws skipped before preparation (unchanged or moved)
    PreKeyMisses,         // Pre-checked draws prepared as usual
    Count
  };

  inline constexpr const char* kD3D9CtrNames[uint32_t(D3D9Ctr::Count)] = {
    "raytraced", "rasterized", "ignored",
    "memoHit", "memoMiss", "memoIneligible", "memoSelfCheck", "memoSelfCheckMismatch",
    "queueFullSpins", "captureBufCreated",
    "texListHit", "texListMiss", "texListReset",
    "tracker.exact", "tracker.transform", "tracker.spatial", "tracker.new", "tracker.portal",
    "hashUsageSkipped", "preKeyHits", "preKeyMisses"
  };

  inline std::atomic<uint64_t> g_d3d9Ctr[uint32_t(D3D9Ctr::Count)];

  inline void countD3D9(D3D9Ctr c, uint64_t n = 1) {
    if (g_perfDetailed.load(std::memory_order_relaxed)) {
      g_d3d9Ctr[uint32_t(c)].fetch_add(n, std::memory_order_relaxed);
    }
  }

  // D3D9 thread CPU time (GetThreadTimes deltas taken at D3D9Rtx::EndFrame) and the frames they cover.
  inline std::atomic<uint64_t> g_d3d9ThreadCpuNs { 0 };
  inline std::atomic<uint64_t> g_d3d9ThreadFrames { 0 };

  // CPU time of the scene update of changed draws, always on (two timeStamp reads per timed step), for the always-on [Perf]
  // line and, with rtx.profile.detailedLogging, [PerfCpu] and [Spike]. Some steps run inside others (see kWorkNames);
  // a nested step's time is also part of the step around it.
  enum class Work : uint32_t {
    Commit,           // CS thread: one D3D9 frontend commit of a ray traced draw (any mode)
    Handover,         // CS thread: a changed draw described and built again (in Commit)
    HandoverPrepare,  // CS thread: its draw state finalized, hashes and bounds waited for (in Handover)
    CreateMesh,       // CS thread: the scene's copy of the draw's geometry (in Handover)
    BuildNow,         // CS thread: the scene entry built from the description (in Handover)
    GeometryBuild,    // CS thread: geometry built or rebuilt for a new topology (in BuildNow)
    GeometryRefit,    // CS thread: geometry updated in place for a refit (in BuildNow)
    NormalsSkinning,  // CS thread: smooth normal and skinning work recorded after a build or update (in the two above)
    CaptureReplay,    // CS thread: a world-space capture replay recorded
    CaptureBuffer,    // D3D9 thread: a vertex capture buffer created
    LockWaitManaged,  // D3D9 thread: a lock of a buffer with system memory of its own that may have to wait
    LockWaitDirect,   // D3D9 thread: the same for a buffer whose GPU memory the game writes directly
    GroundBake,       // CS thread: a terrain or ground draw baked into the cascades
    Count
  };

  inline constexpr const char* kWorkNames[uint32_t(Work::Count)] = {
    "commit", "handover", "handover.prepare", "handover.createMesh", "handover.buildNow", "buildNow.geometryBuild",
    "buildNow.geometryRefit", "geometry.normalsSkinning", "captureReplay", "captureBuffer", "lockWait.managed",
    "lockWait.direct", "groundBake"
  };

  struct WorkStat {
    std::atomic<uint64_t> calls { 0 };
    std::atomic<uint64_t> ticks { 0 }; // timeStamp
  };
  inline WorkStat g_work[uint32_t(Work::Count)];

  // The kinds the GPU work of a frame before injectRTX is split into, with rtx.profile.detailedLogging
  // (RtxContext::setGpuWork). Each sampled frame stamps a GPU timestamp where the kind changes, so the kinds add up
  // to the BeforeInject stage. Without rtx.profile.serializeGpuStageTimestamps work that overlaps a change is charged
  // to the kind that finishes it.
  enum class GpuWork : uint8_t {
    Other,            // not tagged: clears, copies, texture and buffer uploads, render state
    RasterOffscreen,  // the game's own draws into render targets of another size than the back buffer
    RasterScreen,     // the game's own draws into back-buffer-sized targets before injectRTX
    SceneUpdate,      // a ray traced draw handed to the scene: its mesh copy and buffer uploads
    CaptureReplay,    // world-space capture replays
    BlasBuild,        // geometry built for changed draws before injectRTX
    BlasRefit,        // geometry refit for changed draws before injectRTX
    NormalsSkinning,  // smooth normals and skinning of changed draws
    GroundBake,       // ground and terrain draws baked into the cascades
    MaterialProbe,    // material probe renders and reductions
    WaitForCpu,       // between two command lists of the frame: the GPU waits for the next one
    ListInit,         // the start of a command list: barriers, query resets
    InitFill,         // the start of a command list: new buffers filled
    InitCopy,         // the start of a command list: small buffers replaced by a copy
    InitUpdate,       // the start of a command list: small buffers replaced by data in the command list
    Present,          // between the two command lists around the present: the wait for a swap chain image, the copy and the menu
    Untracked,        // after the per-frame limit of changes: everything else
    Count
  };

  inline constexpr const char* kGpuWorkLabels[uint32_t(GpuWork::Count)] = {
    "BeforeInject.Other", "BeforeInject.RasterOffscreen", "BeforeInject.RasterScreen", "BeforeInject.SceneUpdate",
    "BeforeInject.CaptureReplay", "BeforeInject.BlasBuild", "BeforeInject.BlasRefit", "BeforeInject.NormalsSkinning",
    "BeforeInject.GroundBake", "BeforeInject.MaterialProbe", "BeforeInject.WaitForCpu", "BeforeInject.ListInit",
    "BeforeInject.InitFill", "BeforeInject.InitCopy", "BeforeInject.InitUpdate", "BeforeInject.Present", "BeforeInject.Untracked"
  };

  // The init commands of one kind in a sampled frame.
  struct InitWorkCount {
    uint32_t calls = 0;
    uint64_t bytes = 0;
  };

  // The GPU work kind of a timed CPU step, or Count for steps that leave the kind as it is.
  constexpr GpuWork gpuWorkOf(Work work) {
    switch (work) {
    case Work::Commit:
    case Work::Handover:
    case Work::HandoverPrepare:
    case Work::CreateMesh:
    case Work::BuildNow:        return GpuWork::SceneUpdate;
    case Work::GeometryBuild:   return GpuWork::BlasBuild;
    case Work::GeometryRefit:   return GpuWork::BlasRefit;
    case Work::NormalsSkinning: return GpuWork::NormalsSkinning;
    case Work::CaptureReplay:   return GpuWork::CaptureReplay;
    case Work::GroundBake:      return GpuWork::GroundBake;
    default:                    return GpuWork::Count;
    }
  }

  // Told about every WorkScope of the thread it is installed on. RtxContext installs one on the thread that records
  // its GPU commands, to split the GPU work before injectRTX by the CPU step that recorded it.
  class GpuWorkSink {
  public:
    virtual void enterWork(Work work) = 0;
    virtual void leaveWork(Work work) = 0;
  protected:
    ~GpuWorkSink() = default;
  };
  inline thread_local GpuWorkSink* t_gpuWorkSink = nullptr;

  class WorkScope {
  public:
    explicit WorkScope(Work work) : m_work(work), m_start(timeStamp()) {
      if (GpuWorkSink* sink = t_gpuWorkSink) {
        sink->enterWork(work);
      }
    }
    ~WorkScope() {
      if (GpuWorkSink* sink = t_gpuWorkSink) {
        sink->leaveWork(m_work);
      }
      WorkStat& s = g_work[uint32_t(m_work)];
      s.calls.fetch_add(1, std::memory_order_relaxed);
      // The counters of two processors can differ slightly, so a thread that moved between them could read an earlier value.
      const uint64_t end = timeStamp();
      s.ticks.fetch_add(end > m_start ? end - m_start : 0, std::memory_order_relaxed);
    }
    WorkScope(const WorkScope&) = delete;
    WorkScope& operator=(const WorkScope&) = delete;
  private:
    Work m_work;
    uint64_t m_start;
  };

  // The work counters at one point, to take per-frame or per-window differences.
  struct WorkSnapshot {
    uint64_t calls[uint32_t(Work::Count)] = {};
    uint64_t ticks[uint32_t(Work::Count)] = {};
    // When it was taken, on both clocks. Two snapshots give the length of a tick.
    uint64_t takenTicks = 0;
    uint64_t takenNs = 0;
    static WorkSnapshot take() {
      WorkSnapshot s;
      for (uint32_t i = 0; i < uint32_t(Work::Count); ++i) {
        s.calls[i] = g_work[i].calls.load(std::memory_order_relaxed);
        s.ticks[i] = g_work[i].ticks.load(std::memory_order_relaxed);
      }
      s.takenTicks = timeStamp();
      s.takenNs = nowNs();
      return s;
    }
    // The time spent in a step since an earlier snapshot, in milliseconds.
    double msSince(const WorkSnapshot& earlier, Work work) const {
      const uint32_t i = uint32_t(work);
      if (takenTicks <= earlier.takenTicks || takenNs <= earlier.takenNs || ticks[i] <= earlier.ticks[i]) {
        return 0.0;
      }
      const double msPerTick = double(takenNs - earlier.takenNs) / 1e6 / double(takenTicks - earlier.takenTicks);
      return double(ticks[i] - earlier.ticks[i]) * msPerTick;
    }
  };

}
