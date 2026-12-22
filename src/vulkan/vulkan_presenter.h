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

#include <atomic>
#include <utility>
#include <cstdint>
#include <mutex>
#include <vector>

#include "../util/log/log.h"

#include "../util/util_error.h"
#include "../util/util_fps_limiter.h"
#include "../util/util_math.h"
#include "../util/util_string.h"

#include "vulkan_loader.h"

// NV-DXVK start: DLFG integration
namespace dxvk {
  struct DxvkPresentInfo;
  struct DxvkFrameInterpolationInfo;
};
// NV-DXVK end

namespace dxvk::vk {

  /**
   * \brief Presenter description
   * 
   * Contains the desired properties of
   * the swap chain. This is passed as
   * an input during swap chain creation.
   */
  struct PresenterDesc {
    VkExtent2D          imageExtent;
    uint32_t            imageCount;
    uint32_t            numFormats;
    // Up to 2 HDR10 entries (d3d9 rtx.tonemap.hdrEnabled) ahead of up to 5 SDR ones (16-bit back buffers).
    VkSurfaceFormatKHR  formats[8];
    uint32_t            numPresentModes;
    VkPresentModeKHR    presentModes[4];
    VkFullScreenExclusiveEXT fullScreenExclusive;
  };

  /**
   * \brief Presenter properties
   * 
   * Contains the actual properties
   * of the underlying swap chain.
   */
  struct PresenterInfo {
    VkSurfaceFormatKHR  format;
    VkPresentModeKHR    presentMode;
    VkExtent2D          imageExtent;
    uint32_t            imageCount;
    // NV-DXVK start: App controlled FSE
    bool                appOwnedFSE;
    // NV-DXVK end
  };

  /**
   * \brief Presenter features
   */
  struct PresenterFeatures {
    bool                fullScreenExclusive : 1;
    // VK_KHR_present_id + VK_KHR_present_wait enabled on the device
    bool                presentWait : 1;
  };
  
  /**
   * \brief Adapter and queue
   */
  struct PresenterDevice {
    uint32_t            queueFamily = 0;
    VkQueue             queue       = VK_NULL_HANDLE;
    VkPhysicalDevice    adapter     = VK_NULL_HANDLE;
    PresenterFeatures   features    = { };
  };

  /**
   * \brief Swap image and view
   */
  struct PresenterImage {
    VkImage     image = VK_NULL_HANDLE;
    VkImageView view  = VK_NULL_HANDLE;
  };

  /**
   * \brief Presenter semaphores
   * 
   * Pair of semaphores used for acquire and present
   * operations, including the command buffers used
   * in between. Also stores a fence to signal on
   * image acquisition.
   */
  struct PresenterSync {
    VkSemaphore acquire;
    VkSemaphore present;
  };

  // NV-DXVK start: presenter switches hand the window over
  /**
   * \brief A window's surface and swap chain, passed from one presenter to the next
   */
  struct PresenterHandoff {
    VkSurfaceKHR   surface   = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  };
  // NV-DXVK end

  /**
   * \brief Vulkan presenter
   * 
   * Provides abstractions for some of the
   * more complicated aspects of Vulkan's
   * window system integration.
   */
  class Presenter : public RcObject {

  public:

    // NV-DXVK start: presenter switches hand the window over
    /**
     * \brief Creates a presenter
     *
     * With a handoff from the presenter this one replaces, the window's surface is
     * reused and the old swap chain is passed as \c oldSwapchain, so the window is
     * never without a swap chain that owns it. The presenter owns the handoff from
     * here on, also when the constructor throws.
     */
    Presenter(
            HWND            window,
      const Rc<InstanceFn>& vki,
      const Rc<DeviceFn>&   vkd,
            PresenterDevice device,
      const PresenterDesc&  desc,
            PresenterHandoff handoff = { });
    // NV-DXVK end

    // NV-DXVK start: DLFG integration
    virtual
      // NV-DXVK end
    ~Presenter();

    // NV-DXVK start: presenter switches hand the window over
    /**
     * \brief Gives up the window's surface and swap chain
     *
     * Used when another presenter replaces this one on the same window. Destroying
     * the swap chain and creating the next one right away can fail with
     * VK_ERROR_NATIVE_WINDOW_IN_USE_KHR, because the window can stay in use for a
     * while after its swap chain is destroyed. The next presenter retires the
     * swap chain instead. The caller must have idled the presenter.
     * \returns The surface and swap chain. The caller takes ownership.
     */
    virtual PresenterHandoff releaseWindow();
    // NV-DXVK end

    /**
     * \brief Actual presenter info
     * \returns Swap chain properties
     */
    // NV-DXVK start: DLFG integration
    virtual
    // NV-DXVK end
    PresenterInfo info() const;

    /**
     * \brief Retrieves image by index
     * 
     * Can be used to create per-image objects.
     * \param [in] index Image index
     * \returns Image handle
     */
    // NV-DXVK start: DLFG integration
    virtual
    // NV-DXVK end
    PresenterImage getImage(
            uint32_t        index) const;

    // NV-DXVK start: DLFG integration
    /**
     * \brief Retrieves the current present wait semaphore
     *
     * Used when injecting work at present time from the
     * submit thread, for frame interpolation.
     */
    //VkSemaphore getCurrentPresentWaitSemaphore() const;
    // NV-DXVK end

    /**
     * \brief Acquires next image
     * 
     * Potentially blocks the calling thread.
     * If this returns an error, the swap chain
     * must be recreated and a new image must
     * be acquired before proceeding.
     * \param [out] sync Synchronization semaphores
     * \param [out] index Acquired image index
     * \returns Status of the operation
     */
    // NV-DXVK start: DLFG integration
    virtual
    // NV-DXVK end
    VkResult acquireNextImage(
            PresenterSync&  sync,
            uint32_t&       index,
            // NV-DXVK start: DLFG integration
            bool isDlfgPresenting = false
            // NV-DXVK end
      );
    
    /**
     * \brief Presents current image
     * 
     * Presents the current image. If this returns
     * an error, the swap chain must be recreated,
     * but do not present before acquiring an image.
     *
     * DLFG integration: this may result VK_EVENT_SET if present was queued for execution in a separate thread,
     * status will be updated once the corresponding present operation has landed
     *
     * \param [in] waitSemaphore Semaphore to wait on before present (if not present, uses the internal present semaphore)
     * \returns Status of the operation
     */
    // NV-DXVK start: DLFG integration
    virtual
    // NV-DXVK end
    VkResult presentImage(
      // NV-DXVK start: DLFG integration
      // xxxnsubtil: these are never used by vk::Presenter, only the DLFG presenter needs them --- split this method!
      std::atomic<VkResult>* presentStatus,
      const DxvkPresentInfo& presentInfo,
      const DxvkFrameInterpolationInfo& frameInterpolationInfo,
      // used by vk::Presenter if not -1
      std::uint32_t acquiredImageIndex = std::uint32_t(-1),
      bool isDlfgPresenting = false,
      VkSetPresentConfigNV* presentMetering = nullptr
      // NV-DXVK end
    );
    
    /**
     * \brief Changes presenter properties
     * 
     * Recreates the swap chain immediately. Note that
     * no swap chain resources must be in use by the
     * GPU at the time this is called.
     * \param [in] desc Swap chain description
     */
    // NV-DXVK start: DLFG integration
    virtual
    // NV-DXVK end
    VkResult recreateSwapChain(
      const PresenterDesc&  desc);

    /**
     * \brief Changes maximum frame rate
     *
     * \param [in] frameRate Target frame rate. Set
     *    to 0 in order to disable the limiter.
     */
    void setFrameRateLimit(double frameRate);

    /**
     * \brief Notifies frame rate limiter about the display refresh rate
     *
     * Used to dynamically disable the frame rate limiter in case
     * vertical synchronization is used and the target frame rate
     * roughly equals the display's refresh rate.
     * \param [in] refresnRate Current refresh rate
     */
    void setFrameRateLimiterRefreshRate(double refreshRate);

    /**
     * \brief Checks whether a Vulkan swap chain exists
     *
     * On Windows, there are situations where we cannot create
     * a swap chain as the surface size can reach zero, and no
     * presentation can be performed.
     * \returns \c true if the presenter has a swap chain.
     */
    bool hasSwapChain() const {
      return m_swapchain;
    }

    // NV-DXVK start: present pacing diagnostics
    // Duration of the last vkQueuePresentKHR call and of the image acquire that
    // presentImage() issues right after it, in nanoseconds (non-DLFG path).
    uint64_t lastQueuePresentNs() const { return m_lastQueuePresentNs; }
    uint64_t lastPostPresentAcquireNs() const { return m_lastPostPresentAcquireNs; }
    // NV-DXVK end

    // Used by rtx.present.presentWaitPacing.
    // True when presents on this swapchain can carry a VkPresentIdKHR and be waited on.
    bool presentWaitSupported() const {
      return m_device.features.presentWait && m_vkd->vkWaitForPresentKHR != nullptr;
    }
    // Id of the last present that was accepted (VK_SUCCESS / VK_SUBOPTIMAL_KHR) with an id attached; 0 = none
    // on the current swapchain. Ids restart at 1 on every swapchain (re)creation.
    uint64_t lastPresentId() const { return m_lastPresentId.load(std::memory_order_acquire); }
    // Id attached to the most recent presentImage call (0 = none attached). Submission thread only.
    uint64_t lastAttachedPresentId() const { return m_lastAttachedPresentId; }
    // Bumped on every swapchain (re)creation.
    uint32_t swapchainGeneration() const { return m_swapchainGeneration.load(std::memory_order_acquire); }
    // vkWaitForPresentKHR on the current swapchain. Returns VK_NOT_READY without waiting when the id is 0, is not
    // (or no longer) a present of the current swapchain, or waiting is unsupported.
    VkResult waitForPresent(uint64_t presentId, uint64_t timeoutNs);

    /**
     * \brief Acquires FSE
     *
     * When using app-controlled FSE, this function acquires the
     * FSE monitor context.
     */
    VkResult acquireFullscreenExclusive();

    /**
     * \brief Acquires FSE
     *
     * When using app-controlled FSE, this function releases the
     * FSE monitor context.
     */
    VkResult releaseFullscreenExclusive();

    // NV-DXVK start: Global window handle accessor
    HWND getWindowHandle() const {
      return m_window;
    }
    // NV-DXVK end

  // NV-DXVK start: DLFG integration
    virtual void synchronize() { }

    /**
     * rief Layout of an image when it is presented
     *
     * Rendering to a presenter image leaves the image in this layout.
     */
    virtual VkImageLayout presentLayout() const {
      return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }

  protected:
  // NV-DXVK end

    // NV-DXVK start: FSR FG support - Protected constructor for derived classes
    /**
     * \brief Protected constructor for derived classes
     *
     * Takes over the window from the presenter this one replaces (see
     * releaseWindow) or creates a surface, but creates no swap chain:
     * the derived class calls recreateSwapChain, since the FFX swap chain
     * proxy needs to be created right after it.
     */
    Presenter(
            HWND            window,
      const Rc<InstanceFn>& vki,
      const Rc<DeviceFn>&   vkd,
            PresenterDevice device,
            PresenterHandoff handoff);

    /**
     * \brief Takes over a handoff, or creates a surface without one
     *
     * The old swap chain is kept for the next recreateSwapChain call.
     */
    VkResult adoptWindow(PresenterHandoff handoff);

    /**
     * \brief Keeps the current swap chain as the next create's oldSwapchain
     *
     * Releases the views, the semaphores and app-owned exclusive fullscreen.
     */
    void retireSwapchain();

    /**
     * \brief Destroys a handed-over swap chain that was never retired
     */
    void destroyOldSwapchain();
    // NV-DXVK end

    Rc<InstanceFn>    m_vki;
    Rc<DeviceFn>      m_vkd;

    PresenterDevice   m_device;
    PresenterInfo     m_info;

    HWND              m_window      = nullptr;
    VkSurfaceKHR      m_surface     = VK_NULL_HANDLE;
    VkSwapchainKHR    m_swapchain   = VK_NULL_HANDLE;
    // NV-DXVK start: presenter switches hand the window over
    // The previous presenter's swap chain, passed as oldSwapchain by the next recreateSwapChain.
    VkSwapchainKHR    m_oldSwapchain = VK_NULL_HANDLE;
    // NV-DXVK end

    std::vector<PresenterImage> m_images;

    // Acquire semaphores rotate per acquire. Present semaphores belong to one swap image each, since a present
    // semaphore is only free again once its image has been re-acquired.
    std::vector<VkSemaphore>    m_acquireSemaphores;
    std::vector<VkSemaphore>    m_presentSemaphores;

    uint32_t m_imageIndex = 0;
    uint32_t m_acquireIndex = 0;

    VkResult m_acquireStatus = VK_NOT_READY;

    // NV-DXVK start: present pacing diagnostics
    uint64_t m_lastQueuePresentNs = 0;
    uint64_t m_lastPostPresentAcquireNs = 0;
    // NV-DXVK end

    // m_presentWaitMutex orders waitForPresent against swapchain (re)creation.
    uint64_t              m_nextPresentId = 0;
    uint64_t              m_lastAttachedPresentId = 0;
    std::atomic<uint64_t> m_lastPresentId = { 0 };
    std::atomic<uint32_t> m_swapchainGeneration = { 0 };
    dxvk::mutex           m_presentWaitMutex;

    FpsLimiter m_fpsLimiter;

    VkResult getSupportedFormats(
            std::vector<VkSurfaceFormatKHR>& formats,
      const PresenterDesc&            desc);
    
    VkResult getSupportedPresentModes(
            std::vector<VkPresentModeKHR>& modes,
      const PresenterDesc&            desc);
    
    VkResult getSwapImages(
            std::vector<VkImage>&     images);
    
    VkSurfaceFormatKHR pickFormat(
            uint32_t                  numSupported,
      const VkSurfaceFormatKHR*       pSupported,
            uint32_t                  numDesired,
      const VkSurfaceFormatKHR*       pDesired);

    VkPresentModeKHR pickPresentMode(
            uint32_t                  numSupported,
      const VkPresentModeKHR*         pSupported,
            uint32_t                  numDesired,
      const VkPresentModeKHR*         pDesired);

    VkExtent2D pickImageExtent(
      const VkSurfaceCapabilitiesKHR& caps,
            VkExtent2D                desired);

    // NV-DXVK start: DLFG integration
    virtual
    // NV-DXVK end
    uint32_t pickImageCount(
      const VkSurfaceCapabilitiesKHR& caps,
            VkPresentModeKHR          presentMode,
            uint32_t                  desired);

    VkResult createSurface();

    /**
     * \brief Creates the acquire and present semaphores
     *
     * Creates one present semaphore per swap image in
     * m_info.imageCount and enough acquire semaphores
     * that one is never reused while a wait on it is
     * still pending.
     */
    VkResult createSemaphores();

    void destroySemaphores();

    /**
     * \brief Advances to the next acquire semaphore
     * \returns The semaphore to pass to the next image acquire
     */
    VkSemaphore nextAcquireSemaphore();

    /**
     * \brief Semaphores for an acquired image
     *
     * \param [in] imageIndex Index of the acquired swap image
     * \returns The semaphore of the latest acquire and the image's present semaphore
     */
    PresenterSync getSync(uint32_t imageIndex) const;

    void destroySwapchain();

    void destroySurface();
  };

}
