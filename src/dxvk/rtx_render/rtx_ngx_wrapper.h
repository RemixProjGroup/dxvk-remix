/*
* Copyright (c) 2023-2026, NVIDIA CORPORATION. All rights reserved.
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

// Note: because this header might be included in another module which does not have access
// to the DLSS SDK do not include any SDK headers unconditionally.
#ifdef NVSDK_NGX_H
// Now when we have main NGX header we can include the feature headers
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_defs_dlssd.h>
#include <nvsdk_ngx_defs_dlssg.h>
#ifdef _M_X64
#include <nvsdk_ngx_defs_dlssnr.h>
#endif
#endif

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "../util/rc/util_rc_ptr.h"
#include "../util/thread.h"
#include "rtx_semaphore.h"

// run DLFG in graphics queue for debugging
// note that this incurs heavy CPU serialization and is not meant to be used in general
// it also causes waits on unsignaled semaphores for the first N frames (generally OK on Windows, but will cause VL errors)
#define __DLFG_USE_GRAPHICS_QUEUE 0
// Note: Currently Reflex without its Vulkan extension has no way of marking Vulkan queue submits as belonging to a specific frame, rather just using
// which present end markers it is between to associate with a given frame. This causes issues however when we mark the present on the DLFG thread
// as the DLFG thread may be quite a ways disconnected from where rendering work is being submitted such that occasionally 0 or 2 frames worth of
// work will fall in between the present markers here, which causes Reflex to generate long sleeps where it shouldn't, resulting in stutters.
// Additionally, this only really matters for the Present marker right now, the out-of-band Present marker can stay where it should be without causing issues.
// As such, until this Vulkan extension is used in our Reflex implementation the begin/end Presentation calls are moved from the DLFG thread to the submit
// thread as a hack when this workaround is enabled to ensure they are placed in a more suitable location that will always come after render queue submission.
// Do not disable this workaround without good reason to do so (e.g. implementing the Vulkan extension and testing to ensure no stutters exist).
#define __DLFG_REFLEX_WORKAROUND 1

// Note: Use __DLFG_QUEUE_INFO_CHECK to check for members on DxvkAdapterQueueInfos as it has
// a mix of optional and non-optional types and needs this special logic rather than simply
// checking if the queue family index is VK_QUEUE_FAMILY_IGNORED like was done originally.
#if __DLFG_USE_GRAPHICS_QUEUE
#define __DLFG_QUEUE graphics
// Note: Graphics queue family does not require a check, should always be present.
#define __DLFG_QUEUE_INFO_CHECK(x) (true)
#else
#define __DLFG_QUEUE present
#define __DLFG_QUEUE_INFO_CHECK(x) (x.present.has_value())
#endif

// Forward declarations from NGX library.
struct NVSDK_NGX_Parameter;
struct NVSDK_NGX_Handle;

namespace dxvk {
  class RtCamera;
  class DxvkDevice;
  class DxvkContext;

  class NGXDLSSContext;
  class NGXRayReconstructionContext;
  class NGXDLFGContext;
  class NGXNeuralRenderingContext;

  // Starts NGX on its own thread, because loading the DLSS libraries takes seconds and the game waits for its device.
  // Until NGX has started, the questions that decide what to prepare are answered from the GPU and the installed files,
  // or wait when those do not settle it. The first ray traced frame waits for the start.
  class NGXContext final {
  public:
    explicit NGXContext(DxvkDevice* device);

    ~NGXContext() {
      shutdown();
    }

    NGXContext(const NGXContext&)                = delete;
    NGXContext(NGXContext&&) noexcept            = delete;
    NGXContext& operator=(const NGXContext&)     = delete;
    NGXContext& operator=(NGXContext&&) noexcept = delete;

    void shutdown();

    // Returns true once NGX has started or failed to start.
    bool isStartFinished() const {
      return m_startFinished.load(std::memory_order_acquire);
    }

    // After this call, every question below has its final answer.
    void waitForStart() const;

    // Before the start has finished, this and supportsRayReconstruction() can return true for a GPU
    // that turns out not to support the feature, for example because of an outdated driver.
    bool supportsDLSS() const {
      if (!isStartFinished()) {
        if (m_expectsDLSS) {
          return true;
        }
        waitForStart();
      }
      return m_supportsDLSS;
    }

    bool supportsRayReconstruction() const {
      if (!isStartFinished()) {
        if (m_expectsRayReconstruction) {
          return true;
        }
        waitForStart();
      }
      return m_supportsRayReconstruction;
    }

    // Returns true when a feature that was expected before the start turned out to be unsupported.
    bool wasExpectationWrong() const {
      return isStartFinished() && ((m_expectsDLSS && !m_supportsDLSS) || (m_expectsRayReconstruction && !m_supportsRayReconstruction));
    }

    // Returns false until the start has finished, so a swap chain presents without frame generation until then.
    bool supportsDLFG() const {
      return isStartFinished() && m_supportsDLFG;
    }

    uint32_t dlfgMaxInterpolatedFrames() const {
      return isStartFinished() ? m_dlfgMaxInterpolatedFrames : 0;
    }

    bool supportsDlssNeuralRendering() const {
      return isStartFinished() && m_supportsDlssNeuralRendering;
    }

    bool isDlssNeuralRenderingSupportChecked() const {
      return isStartFinished() && m_dlssNeuralRenderingSupportChecked;
    }

    const std::string& getDLFGNotSupportedReason() const {
      waitForStart();
      return m_dlfgNotSupportedReason;
    }

    // Returns the directories NGX searches for feature DLLs, in search order, joined for display.
    std::string getFeatureSearchPathText() const;

    // Returns true when the nvngx_dlssd.dll that NGX uses accepts the CNN Ray Reconstruction presets A to C.
    // Versions before 310.4 accept them.
    bool rayReconstructionSupportsCnnPresets() const {
      waitForStart();
      return m_rayReconstructionSupportsCnnPresets;
    }

    // Returns the file version of the nvngx_dlssd.dll that NGX uses, such as "310.2.1.0".
    // Returns "unknown" when no copy was found or it has no version resource.
    const std::string& getRayReconstructionLibraryVersion() const {
      waitForStart();
      return m_rayReconstructionLibraryVersion;
    }

    // Looks up which nvngx_dlssd.dll NGX uses and logs it when that changes.
    // Call it again after creating the feature, because NGX loads the DLL only then.
    void updateRayReconstructionLibrary();

    std::unique_ptr<NGXDLSSContext> createDLSSContext();
    std::unique_ptr<NGXRayReconstructionContext> createRayReconstructionContext();
    std::unique_ptr<NGXDLFGContext> createDLFGContext();
    std::unique_ptr<NGXNeuralRenderingContext> createDlssNeuralRenderingContext();
    
  private:
    void findFeatureDirectories();
    void start();
    bool initialize();

    DxvkDevice* m_device = nullptr;
    unsigned long long m_applicationId = 0;

    // The start thread writes the members below up to m_startFinished. Other threads read them only after that is set.
    dxvk::thread m_startThread;
    mutable dxvk::mutex m_startMutex;
    mutable dxvk::condition_variable m_startCondition;
    std::atomic<bool> m_startFinished = { false };

    // Set by the constructor.
    bool m_expectsDLSS = false;
    bool m_expectsRayReconstruction = false;

    bool m_initialized = false;
    bool m_supportsDLSS = false;
    bool m_supportsDLFG = false;
    uint32_t m_dlfgMaxInterpolatedFrames = 0;
    bool m_supportsRayReconstruction = false;
    bool m_supportsDlssNeuralRendering = false;
    bool m_dlssNeuralRenderingSupportChecked = false;

    bool checkDLSSSupport(NVSDK_NGX_Parameter* params);
    bool checkDlssNeuralRenderingSupport(NVSDK_NGX_Parameter* params);
    void logDlssNeuralRenderingLibrary() const;
    void checkDLFGSupport(NVSDK_NGX_Parameter* params);

    std::string m_dlfgNotSupportedReason;

    bool m_rayReconstructionSupportsCnnPresets = false;
    std::string m_rayReconstructionLibraryVersion = "unknown";
    std::wstring m_rayReconstructionLibraryPath;

    // Set up by the constructor and passed to NGX as NVSDK_NGX_FeatureCommonInfo::PathListInfo.
    std::vector<std::wstring> m_featureSearchPaths;
  };

  class NGXFeatureContext {
  public:
    NGXFeatureContext(const NGXFeatureContext&)                = delete;
    NGXFeatureContext(NGXFeatureContext&&) noexcept            = delete;
    NGXFeatureContext& operator=(const NGXFeatureContext&)     = delete;
    NGXFeatureContext& operator=(NGXFeatureContext&&) noexcept = delete;

    virtual ~NGXFeatureContext();
    virtual void releaseNGXFeature() = 0;

    bool hasParameters() const { return m_parameters != nullptr; }

    // Returns true when the last failed call reported that video memory ran out.
    bool ranOutOfVideoMemory() const { return m_outOfVideoMemory; }

  protected:
    explicit NGXFeatureContext(DxvkDevice* device);

    bool m_outOfVideoMemory = false;

    DxvkDevice* m_device = nullptr;
    NVSDK_NGX_Parameter* m_parameters = nullptr;
  };
// Note: enabling features only when we have relevant DLSS SDK headers available.
#ifdef NVSDK_NGX_DEFS_H
  class NGXDLSSContext final : public NGXFeatureContext {
  public:
    struct OptimalSettings {
      uint32_t optimalRenderSize[2] = {};
      uint32_t minRenderSize[2] = {};
      uint32_t maxRenderSize[2] = {};
    };

    struct NGXBuffers {
      const Resources::Resource* pUnresolvedColor;
      const Resources::Resource* pResolvedColor;
      const Resources::Resource* pMotionVectors;
      const Resources::Resource* pDepth;
      const Resources::Resource* pExposure;
      const Resources::Resource* pBiasCurrentColorMask;
    };

    struct NGXSettings
    {
      bool resetAccumulation;
      bool antiGhost;
      float preExposure;
      float jitterOffset[2];
      float motionVectorScale[2];
    };

    // Query optimal DLSS settings for a given resolution and performance/quality profile.
    // Returns false and leaves outSettings unchanged when the query fails.
    bool queryOptimalSettings(const uint32_t displaySize[2], NVSDK_NGX_PerfQuality_Value perfQuality, OptimalSettings& outSettings) const;

    // Creates the DLSS feature.
    // Returns false when NGX cannot create it.
    bool initialize(
      Rc<DxvkContext> renderContext,
      uint32_t maxRenderSize[2],
      uint32_t displayOutSize[2],
      bool isContentHDR,
      bool depthInverted,
      bool autoExposure,
      bool sharpening,
      NVSDK_NGX_DLSS_Hint_Render_Preset dlssPreset,
      NVSDK_NGX_PerfQuality_Value perfQuality = NVSDK_NGX_PerfQuality_Value_MaxPerf);

    /** Release DLSS.
    */
    void releaseNGXFeature() override;

    /** Checks if DLSS is initialized.
    */
    bool isDLSSInitialized() const { return m_initialized && m_featureDLSS != nullptr; }

    // Evaluates DLSS.
    // Returns false when the output was not written.
    bool evaluateDLSS(Rc<DxvkContext> renderContext, const NGXBuffers& buffers, const NGXSettings& settings);

    void setWorldToViewMatrix(const Matrix4& worldToView) {
      m_worldToViewMatrix = worldToView;
    }

    void setViewToProjectionMatrix(const Matrix4& viewToProjection) {
      m_viewToProjectionMatrix = viewToProjection;
    }

  public:
    // note: ctor is public due to make_unique/unique_ptr, but not intended as public --- use NGXWrapper::createDLSSContext instead
    explicit NGXDLSSContext(DxvkDevice* device);
    ~NGXDLSSContext() override;

    NGXDLSSContext(const NGXDLSSContext&)                = delete;
    NGXDLSSContext(NGXDLSSContext&&) noexcept            = delete;
    NGXDLSSContext& operator=(const NGXDLSSContext&)     = delete;
    NGXDLSSContext& operator=(NGXDLSSContext&&) noexcept = delete;

  private:
    bool m_initialized = false;
    NVSDK_NGX_Handle* m_featureDLSS = nullptr;
    Matrix4 m_worldToViewMatrix;
    Matrix4 m_viewToProjectionMatrix;
  };
#endif // NVSDK_NGX_DEFS_H
#ifdef NVSDK_NGX_DEFS_DLSSD_H
  class NGXRayReconstructionContext final : public NGXFeatureContext {
  public:
    struct QuerySettings {
      uint32_t optimalRenderSize[2] = {};
      uint32_t minRenderSize[2] = {};
      uint32_t maxRenderSize[2] = {};
    };

    struct NGXBuffers {
      const Resources::Resource* pUnresolvedColor;
      const Resources::Resource* pResolvedColor;
      const Resources::Resource* pMotionVectors;
      const Resources::Resource* pDepth;
      const Resources::Resource* pDiffuseAlbedo;
      const Resources::Resource* pSpecularAlbedo;
      const Resources::Resource* pExposure;
      const Resources::Resource* pPosition;
      const Resources::Resource* pNormals;
      const Resources::Resource* pRoughness;
      const Resources::Resource* pBiasCurrentColorMask;
      const Resources::Resource* pHitDistance;
      const Resources::Resource* pDisocclusionMask;
    };

    struct NGXSettings {
      bool resetAccumulation;
      bool antiGhost;
      float preExposure;
      float jitterOffset[2];
      float motionVectorScale[2];
      bool autoExposure;
      float frameTimeMilliseconds;
    };

    // Query optimal DLSS-RR settings for a given resolution and performance/quality profile.
    // Returns false and leaves outSettings unchanged when the query fails.
    bool queryOptimalSettings(const uint32_t displaySize[2], NVSDK_NGX_PerfQuality_Value perfQuality, QuerySettings& outSettings) const;

    // Creates the DLSS-RR feature.
    // Returns false when NGX cannot create it.
    bool initialize(
      Rc<DxvkContext> renderContext,
      uint32_t maxRenderSize[2],
      uint32_t displayOutSize[2],
      bool isContentHDR,
      bool depthInverted,
      bool autoExposure,
      bool sharpening,
      NVSDK_NGX_RayReconstruction_Hint_Render_Preset dlssdModel,
      NVSDK_NGX_PerfQuality_Value perfQuality = NVSDK_NGX_PerfQuality_Value_MaxPerf);

    /** Release DLSS-RR
    */
    void releaseNGXFeature() override;

    /** Checks if DLSS is initialized.
    */
    bool isRayReconstructionInitialized() const {
      return m_initialized && m_featureRayReconstruction != nullptr;
    }

    // Evaluates DLSS-RR.
    // Returns false when the output was not written.
    bool evaluateRayReconstruction(Rc<DxvkContext> renderContext, const NGXBuffers& buffers, const NGXSettings& settings);

    void setWorldToViewMatrix(const Matrix4& worldToView) {
      m_worldToViewMatrix = worldToView;
    }

    void setViewToProjectionMatrix(const Matrix4& viewToProjection) {
      m_viewToProjectionMatrix = viewToProjection;
    }

  public:
    // note: ctor is public due to make_unique/unique_ptr, but not intended as public --- use NGXWrapper::createRayReconstructionContext instead
    explicit NGXRayReconstructionContext(DxvkDevice* device);
    ~NGXRayReconstructionContext() override;

    NGXRayReconstructionContext(const NGXRayReconstructionContext&)                = delete;
    NGXRayReconstructionContext(NGXRayReconstructionContext&&) noexcept            = delete;
    NGXRayReconstructionContext& operator=(const NGXRayReconstructionContext&)     = delete;
    NGXRayReconstructionContext& operator=(NGXRayReconstructionContext&&) noexcept = delete;

  private:
    bool m_initialized = false;
    NVSDK_NGX_Handle* m_featureRayReconstruction = nullptr;
    Matrix4 m_worldToViewMatrix;
    Matrix4 m_viewToProjectionMatrix;
  };
#endif // NVSDK_NGX_DEFS_DLSSD_H
#ifdef NVSDK_NGX_DEFS_DLSSG_H
  class NGXDLFGContext final : public NGXFeatureContext {
  public:
    typedef enum {
      Failure,
      Success,
    } EvaluateResult;

    bool initialize(
      Rc<DxvkContext> renderContext,
      VkCommandBuffer commandList,
      uint32_t displayOutSize[2],
      VkFormat outputFormat,
      bool litePreset
      );

    // interpolates one frame
    // DLFG keeps copies of each real frame, so we only need to pass in the current frame here
    // the first kNumWarmUpFrames won't be interpolated so interpolatedOutput may not be valid, this function returns true if interpolation happened
    EvaluateResult evaluate(
      Rc<DxvkContext> renderContext,
      VkCommandBuffer clientCommandList,
      Rc<DxvkImageView> interpolatedOutput,
      Rc<DxvkImageView> compositedColorBuffer,
      Rc<DxvkImageView> motionVectors,
      Rc<DxvkImageView> depth,
      const RtCamera& camera,
      Vector2 motionVectorScale,
      uint32_t interpolatedFrameIndex,
      uint32_t interpolatedFrameCount,
      bool resetHistory);

    void releaseNGXFeature() override;

  public:
    // note: ctor is public due to make_unique/unique_ptr, but not intended as public --- use NGXWrapper::createDLFGContext instead
    explicit NGXDLFGContext(DxvkDevice* device);
    ~NGXDLFGContext() override;

    NGXDLFGContext(const NGXDLFGContext&)                = delete;
    NGXDLFGContext(NGXDLFGContext&&) noexcept            = delete;
    NGXDLFGContext& operator=(const NGXDLFGContext&)     = delete;
    NGXDLFGContext& operator=(NGXDLFGContext&&) noexcept = delete;

  private:
    NVSDK_NGX_Handle* m_feature = nullptr;
  };
#endif // NVSDK_NGX_DEFS_DLSSG_H

#ifdef NVSDK_NGX_DEFS_H
  class NGXNeuralRenderingContext final : public NGXFeatureContext {
  public:
    struct NGXNeuralRenderingBuffers {
      const Resources::Resource* pInColor;
      const Resources::Resource* pOutColor;
      const Resources::Resource* pMotionVectors;
      const Resources::Resource* pDepth;
      const Resources::Resource* pControlMask;
    };

    struct NGXNeuralRenderingSettings {
      bool resetAccumulation;
      float jitterOffset[2];
      float motionVectorScale[2];
      float intensity;
      float toneStrength;
      float structuralStrength;
      uint32_t model;
      bool useAutoMask;
      // An NVSDK_NGX_DLSSNR_Mask_Blend_Mode value.
      uint32_t maskBlendMode;
      float skinStructureStrength;
    };

    // preset is an NVSDK_NGX_DLSSNR_Hint_Render_Preset value, taken as uint32_t so this
    // declaration does not need the DLSS-NR SDK header (which has no arm64 package).
    void initialize(Rc<DxvkContext> renderContext, const uint32_t displaySize[2], uint32_t preset);

    bool evaluateNeuralRendering(Rc<DxvkContext> renderContext, const NGXNeuralRenderingBuffers& buffers, const NGXNeuralRenderingSettings& settings) const;

    void releaseNGXFeature() override;

    bool isNeuralRenderingInitialized() const {
      return m_initialized && m_neuralRenderingFeature != nullptr;
    }

  public:
    // note: ctor is public due to make_unique/unique_ptr, but not intended as public --- use NGXWrapper::createDlssNeuralRenderingContext instead
    explicit NGXNeuralRenderingContext(DxvkDevice* device);
    ~NGXNeuralRenderingContext() override;

    NGXNeuralRenderingContext(const NGXNeuralRenderingContext&) = delete;
    NGXNeuralRenderingContext(NGXNeuralRenderingContext&&) noexcept = delete;
    NGXNeuralRenderingContext& operator=(const NGXNeuralRenderingContext&) = delete;
    NGXNeuralRenderingContext& operator=(NGXNeuralRenderingContext&&) noexcept = delete;

  private:
    bool m_initialized = false;
    NVSDK_NGX_Handle* m_neuralRenderingFeature = nullptr;
  };
#endif // NVSDK_NGX_DEFS_H
}

// -1 while NGX support is unknown, 0 when unavailable, and 1 when available.
extern "C" __declspec(dllexport) int remixinternal_GetDlssNeuralRenderingStatus();
