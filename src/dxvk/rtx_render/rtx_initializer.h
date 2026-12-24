/*
* Copyright (c) 2022-2023, NVIDIA CORPORATION. All rights reserved.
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
#include <chrono>

#include "../../util/rc/util_rc_ptr.h"
#include "../../util/thread.h"
#include "../dxvk_pipecache.h"
#include "rtx_option.h"
#include "rtx_common_object.h"

namespace dxvk {
  class DxvkDevice;

  class RtxInitializer : public CommonDeviceObject {
  public:
    explicit RtxInitializer(DxvkDevice* device);

    void onDestroy() override;

    void initialize();
    void release();

    void waitForShaderPrewarm();

    bool getWarmupComplete() const {
      return m_warmupComplete;
    }

    struct PrewarmProgress {
      // True while the startup prewarm has pipelines left to compile.
      bool running = false;
      // True once one of its pipelines took longer than a pipeline cache hit, which means the caches were cold.
      bool compiling = false;
      uint32_t done = 0;
      uint32_t total = 0;
      double elapsedSeconds = 0.0;
    };

    // The startup prewarm's progress. Called once per presented frame. The first call that finds every
    // prewarmed pipeline compiled ends the startup prewarm and logs its duration and cache use.
    PrewarmProgress updateStartupPrewarm();

    // Called on the presenting thread once per presented frame, and on the render thread before each frame decides whether
    // to ray trace.
    // After an option change it registers the shaders the new settings can use, which compile in the background.
    // A frame that finds them compiling skips ray tracing instead of waiting for them.
    // Before the first ray traced frame, those compiles reopen the startup prewarm and its wait screen.
    void refreshPrewarm();

    // Called on the render thread before each frame decides whether to ray trace, after refreshPrewarm.
    // The first frame whose materials select the layers kernels (selectsBsdfLayersKernels) registers all of them at once,
    // so they compile in parallel instead of one by one as that frame binds them.
    // Before the first ray traced frame, ray tracing and the wait screen wait for them as for the startup prewarm.
    // Later, frames keep the kernels without the layer code until all of them are ready.
    void updateBsdfLayersPrewarm();

    // False while frames keep the kernels without the layer code. Render thread only.
    bool bsdfLayersReady() const { return m_bsdfLayersPrewarm == BsdfLayersPrewarm::Ready; }

    // Every shader in compilation is a layers kernel that no frame needs yet, so ray tracing can go on. Render thread only.
    bool compilesOnlyBsdfLayers() const {
      return m_bsdfLayersPrewarm == BsdfLayersPrewarm::Compiling && !m_otherShadersQueued;
    }

    // Called once per ray traced frame on the render thread.
    // Logs the pipelines compiled in the first kFirstFramesReportSeconds of ray traced frames.
    void onRaytracedFrame();

  private:
    static constexpr double kFirstFramesReportSeconds = 10.0;

    bool m_warmupComplete = false;
    bool m_assetsLoaded = false;

    // Guards the prewarm state below, which the presenting thread and the render thread both use.
    dxvk::mutex m_prewarmMutex;
    bool m_startupPrewarmRunning = false;
    bool m_startupPrewarmCompiling = false;
    const char* m_startupPrewarmName = "startup prewarm";
    std::chrono::steady_clock::time_point m_startupPrewarmStart;
    uint32_t m_startupPrewarmQueuedBase = 0;
    DxvkPipelineCache::CompileCounts m_startupPrewarmCountsBase;
    uint32_t m_prewarmOptionGeneration = 0;
    std::chrono::steady_clock::time_point m_lastPrewarmRefresh;

    enum class BsdfLayersPrewarm {
      Unused,     // No material selected the layers kernels yet.
      Compiling,  // They compile while frames use the kernels without the layer code.
      Ready,      // Frames bind them once a material selects them.
    };
    BsdfLayersPrewarm m_bsdfLayersPrewarm = BsdfLayersPrewarm::Unused;
    // Set by refreshPrewarm, which registers only the kernels frames use at that time: options changed since the layers
    // kernels were registered, and that change queued shaders.
    std::atomic<bool> m_bsdfLayersOutdated { false };
    std::atomic<bool> m_otherShadersQueued { false };

    bool m_raytracedFrameSeen = false;
    bool m_firstFramesReported = false;
    std::chrono::steady_clock::time_point m_firstRaytracedFrame;
    DxvkPipelineCache::CompileCounts m_firstFramesCountsBase;

    void beginPrewarmTracking(const char* name, uint32_t queuedBase);

    void loadAssets();
    void startPrewarmShaders();
    bool prewarmEnabled() const;
    void registerPrewarmShaders();
    uint32_t registerBsdfLayersShaders();
    void setBsdfLayersPrewarm(BsdfLayersPrewarm state);

    dxvk::thread m_asyncAssetLoadThread;

    RTX_OPTION_ENV("rtx.initializer", bool, asyncShaderPrewarming, true, "RTX_ASYNC_SHADER_PREWARMING",
                   "When set to true, shader prewarming will be enabled, allowing for Remix to start compiling shaders before their first use.\n"
                   "Typically shaders will only begin compilation on their first use, but this is generally undesirable from a user experience perspective as this often causes stalls or wait times while using the application until all shaders have been used at least once.\n"
                   "By prewarming permutations of potentially required shaders in advance this can be avoided by ensuring all required shaders are compiled before they are used.\n"
                   "Additionally, this prewarming work can often be overlapped with an application's existing startup sequence (e.g. the initial loading screen of a game), allowing Remix's shaders to be ready before they are actually used and avoiding any stalls or wait times.\n"
                   "As such this should generally be set to true and is often used in conjunction with rtx.initializer.asyncShaderFinalizing to avoid Remix blocking on initialization for the prewarming to complete, and rtx.shader.enableAsyncCompilation to avoid shaders from blocking if the application starts using Remix shaders before prewarming is complete.\n"
                   "Since prewarming uses shader permutation however a greater amount of shaders will need to be compiled when this option is enabled compared to the minimal required set (mainly to accomodate various runtime situations and user-facing options that may be altered). Setting this option to false may be useful in specific cases where minimizing this compilation cost is important over user experience (e.g. for automated testing).");
    RTX_OPTION("rtx.initializer", bool, asyncShaderFinalizing, true,
               "When set to true, shader prewarming will be finalized asynchronously rather than Remix's initializer blocking synchronously until it is finished.\n"
               "Do note that this only controls if Remix waits for prewarming to finish or not on startup, if shaders are not finished prewarming by the time they are first used by Remix (e.g. once ray tracing starts) they will still block synchronously until finished even with this option set. See rtx.shader.enableAsyncCompilation for true async shader compilation.\n"
               "This option should usually be set to true and is usually combined with async shader compilation to faciliate a better user experience, but can be to set to false to ensure all shaders are loaded to allow for slightly more deterministic behavior when debugging, or if prewarming all shaders before rendering is desired behavior (at the cost of blocking on startup for a while).\n"
               "Finally, this option only takes effect for the most part when shader prewarming is enabled (rtx.initializer.asyncShaderPrewarming) as otherwise there will be no prewarmed shaders to worry about finalizing.");
  };

} // namespace dxvk
