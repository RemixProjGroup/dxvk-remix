/*
* Copyright (c) 2021-2023, NVIDIA CORPORATION. All rights reserved.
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
#include "vulkan_presenter.h"
#include "../dxvk/dxvk_scoped_annotation.h"

#include "../dxvk/dxvk_format.h"
// NV-DXVK start: present pacing diagnostics
#include "../dxvk/dxvk_perf_counters.h"
// NV-DXVK end
#include "../util/util_monitor.h"
#include "../util/util_sentry.h"
#include "../util/util_string.h"

namespace dxvk::vk {

  Presenter::Presenter(
          HWND            window,
    const Rc<InstanceFn>& vki,
    const Rc<DeviceFn>&   vkd,
          PresenterDevice device,
    const PresenterDesc&  desc,
          PresenterHandoff handoff)
  : m_vki(vki), m_vkd(vkd), m_device(device), m_window(window) {
    // As of Wine 5.9, winevulkan provides this extension, but does
    // not filter the pNext chain for VkSwapchainCreateInfoKHR properly
    // before passing it to the Linux sude, which breaks RenderDoc.
    if (m_device.features.fullScreenExclusive && ::GetModuleHandle("winevulkan.dll")) {
      Logger::warn("winevulkan detected, disabling exclusive fullscreen support");
      m_device.features.fullScreenExclusive = false;
    }

    // NV-DXVK start: presenter switches hand the window over
    // A constructor that throws runs no destructor, and a surface or swap chain left behind would keep the
    // window in use for every later presenter.
    if (adoptWindow(handoff) != VK_SUCCESS) {
      destroyOldSwapchain();
      destroySurface();
      throw DxvkError("Failed to create surface");
    }

    if (recreateSwapChain(desc) != VK_SUCCESS) {
      destroySwapchain();
      destroyOldSwapchain();
      destroySurface();
      throw DxvkError("Failed to create swap chain");
    }
    // NV-DXVK end
  }

  
  Presenter::~Presenter() {
    destroySwapchain();
    // NV-DXVK start: presenter switches hand the window over
    destroyOldSwapchain();
    // NV-DXVK end
    destroySurface();
  }

  // NV-DXVK start: FSR FG support - Protected constructor with existing surface
  Presenter::Presenter(
          HWND            window,
    const Rc<InstanceFn>& vki,
    const Rc<DeviceFn>&   vkd,
          PresenterDevice device,
          PresenterHandoff handoff)
  : m_vki(vki), m_vkd(vkd), m_device(device), m_window(window),
    m_surface(handoff.surface), m_oldSwapchain(handoff.swapchain) {
    // As of Wine 5.9, winevulkan provides this extension, but does
    // not filter the pNext chain for VkSwapchainCreateInfoKHR properly
    // before passing it to the Linux side, which breaks RenderDoc.
    if (m_device.features.fullScreenExclusive && ::GetModuleHandle("winevulkan.dll")) {
      Logger::warn("winevulkan detected, disabling exclusive fullscreen support");
      m_device.features.fullScreenExclusive = false;
    }
    // Note: derived class is responsible for calling adoptWindow and recreateSwapChain,
    // since the FFX swapchain proxy needs to be created first. The handles are members
    // already, so the destructor releases them if the derived constructor throws.
  }


  VkResult Presenter::adoptWindow(PresenterHandoff handoff) {
    if (handoff.surface != VK_NULL_HANDLE)
      m_surface = handoff.surface;
    if (handoff.swapchain != VK_NULL_HANDLE)
      m_oldSwapchain = handoff.swapchain;

    if (m_surface == VK_NULL_HANDLE) {
      // A swap chain belongs to its surface, so without one it cannot be retired.
      destroyOldSwapchain();
      return createSurface();
    }

    // The new presenter can present on another queue family than the old one.
    VkBool32 supportStatus = VK_FALSE;
    VkResult status = m_vki->vkGetPhysicalDeviceSurfaceSupportKHR(
      m_device.adapter, m_device.queueFamily, m_surface, &supportStatus);

    if (status != VK_SUCCESS || !supportStatus) {
      Logger::warn(str::format("Presenter: queue family ", m_device.queueFamily,
        " cannot present to the handed-over surface, creating a new one"));
      destroyOldSwapchain();
      destroySurface();
      return createSurface();
    }

    return VK_SUCCESS;
  }


  PresenterHandoff Presenter::releaseWindow() {
    std::lock_guard<dxvk::mutex> presentWaitLock(m_presentWaitMutex);
    m_nextPresentId = 0;
    m_lastAttachedPresentId = 0;
    m_lastPresentId.store(0, std::memory_order_release);
    m_swapchainGeneration.fetch_add(1, std::memory_order_acq_rel);

    // Without a current swap chain, this presenter never replaced the one it was handed, for example because its own create failed.
    if (m_swapchain) {
      retireSwapchain();
    }

    PresenterHandoff handoff;
    handoff.swapchain = std::exchange(m_oldSwapchain, VK_NULL_HANDLE);
    handoff.surface = std::exchange(m_surface, VK_NULL_HANDLE);
    return handoff;
  }


  void Presenter::retireSwapchain() {
    // The views and semaphores belong to this presenter. Only the swap chain itself is kept, as the next create's oldSwapchain.
    releaseFullscreenExclusive();

    for (const auto& img : m_images)
      m_vkd->vkDestroyImageView(m_vkd->device(), img.view, nullptr);

    destroySemaphores();
    m_images.clear();

    // Only one swap chain can be retired per create, and the current one is the one that owns the window.
    destroyOldSwapchain();
    m_oldSwapchain = std::exchange(m_swapchain, VK_NULL_HANDLE);

    // An image acquired from the retired swap chain can't be presented, so the next present acquires again.
    m_imageIndex = 0;
    m_acquireStatus = VK_NOT_READY;
  }


  void Presenter::destroyOldSwapchain() {
    if (m_oldSwapchain != VK_NULL_HANDLE) {
      m_vkd->vkDestroySwapchainKHR(m_vkd->device(), m_oldSwapchain, nullptr);
      m_oldSwapchain = VK_NULL_HANDLE;
    }
  }
  // NV-DXVK end


  PresenterInfo Presenter::info() const {
    return m_info;
  }


  PresenterImage Presenter::getImage(uint32_t index) const {
    return m_images.at(index);
  }

  //VkSemaphore Presenter::getCurrentPresentWaitSemaphore() const {
  //  return m_semaphores.at(m_frameIndex).present;
  //}

  VkResult Presenter::acquireNextImage(PresenterSync& sync, uint32_t& index,
                                       // NV-DXVK start: DLFG integration
                                       bool isDlfgPresenting
                                       // NV-DXVK end
                                       ) {
    ScopedCpuProfileZone();

    // A window with a zero-sized client area, such as a minimized one, has no swap chain and no semaphores. Neither
    // does a presenter whose swap chain could not be created, which tries again at the next present.
    if (!m_swapchain || m_acquireSemaphores.empty())
      return VK_ERROR_OUT_OF_DATE_KHR;

    // NV-DXVK start: DLFG integration
    if (isDlfgPresenting) {
      // DLFG manages swapchain images directly and can have more than one acquire outstanding at a time
      m_acquireStatus = m_vkd->vkAcquireNextImageKHR(m_vkd->device(),
                                                     m_swapchain,
                                                     std::numeric_limits<uint64_t>::max(),
                                                     nextAcquireSemaphore(),
                                                     VK_NULL_HANDLE,
                                                     &index);
      assert(m_acquireStatus != VK_NOT_READY);
    } else {
      // Don't acquire more than one image at a time
      if (m_acquireStatus == VK_NOT_READY) {
        m_acquireStatus = m_vkd->vkAcquireNextImageKHR(m_vkd->device(),
          m_swapchain, std::numeric_limits<uint64_t>::max(),
          nextAcquireSemaphore(), VK_NULL_HANDLE, &m_imageIndex);
      }
    }

    if (m_acquireStatus == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT)
      acquireFullscreenExclusive();

    if (m_acquireStatus != VK_SUCCESS && m_acquireStatus != VK_SUBOPTIMAL_KHR)
      return m_acquireStatus;

    if (!isDlfgPresenting) {
      index = m_imageIndex;
    }

    sync = getSync(index);
    return m_acquireStatus;
  }


  VkSemaphore Presenter::nextAcquireSemaphore() {
    m_acquireIndex = (m_acquireIndex + 1) % m_acquireSemaphores.size();
    return m_acquireSemaphores[m_acquireIndex];
  }


  PresenterSync Presenter::getSync(uint32_t imageIndex) const {
    PresenterSync sync;
    sync.acquire = m_acquireSemaphores.at(m_acquireIndex);
    sync.present = m_presentSemaphores.at(imageIndex);
    return sync;
  }

  VkResult Presenter::presentImage(
    // NV-DXVK start: DLFG integration
    std::atomic<VkResult>*,
    const DxvkPresentInfo&,
    const DxvkFrameInterpolationInfo&,
    std::uint32_t imageIndex,
    bool isDlfgPresenting,
    VkSetPresentConfigNV* presentMetering
    // NV-DXVK end
  ) {
    ScopedCpuProfileZone();
    const VkSemaphore presentSemaphore = m_presentSemaphores.at(isDlfgPresenting ? imageIndex : m_imageIndex);

    VkPresentInfoKHR info;
    info.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.pNext              = presentMetering;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores    = &presentSemaphore;
    info.swapchainCount     = 1;
    info.pSwapchains        = &m_swapchain;
    // NV-DXVK start: DLFG integration
    if (isDlfgPresenting) {
      info.pImageIndices = &imageIndex;
    } else {
      info.pImageIndices = &m_imageIndex;
    }
    // NV-DXVK end
    info.pResults           = nullptr;

    // A present id is attached only while rtx.present.presentWaitPacing is on.
    // Ids are strictly increasing per swapchain, as the spec requires.
    VkPresentIdKHR presentIdInfo = { VK_STRUCTURE_TYPE_PRESENT_ID_KHR };
    uint64_t presentId = 0;
    if (!isDlfgPresenting && presentWaitSupported()
     && perf::g_presentWaitPacing.load(std::memory_order_relaxed) != 0) {
      presentId = ++m_nextPresentId;
      presentIdInfo.pNext = info.pNext;
      presentIdInfo.swapchainCount = 1;
      presentIdInfo.pPresentIds = &presentId;
      info.pNext = &presentIdInfo;
    }
    m_lastAttachedPresentId = presentId;

    // NV-DXVK start: present pacing diagnostics
    const uint64_t presentStartNs = perf::nowNs();
    VkResult status = m_vkd->vkQueuePresentKHR(m_device.queue, &info);
    const uint64_t presentEndNs = perf::nowNs();
    m_lastQueuePresentNs = presentEndNs - presentStartNs;
    m_lastPostPresentAcquireNs = 0;
    // NV-DXVK end

    // A failed present's id is never waited on.
    if (presentId != 0 && (status == VK_SUCCESS || status == VK_SUBOPTIMAL_KHR)) {
      m_lastPresentId.store(presentId, std::memory_order_release);
    }

    if (status != VK_SUCCESS && status != VK_SUBOPTIMAL_KHR)
      return status;

    // NV-DXVK start: App Controlled FSE
    if (status == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT)
      acquireFullscreenExclusive();
    // NV-DXVK end

    // NV-DXVK start: DLFG integration
    if (!isDlfgPresenting) {
    // NV-DXVK end
      // Try to acquire next image already, in order to hide
      // potential delays from the application thread.
      m_acquireStatus = m_vkd->vkAcquireNextImageKHR(m_vkd->device(),
        m_swapchain, std::numeric_limits<uint64_t>::max(),
        nextAcquireSemaphore(), VK_NULL_HANDLE, &m_imageIndex);
      // NV-DXVK start: present pacing diagnostics
      m_lastPostPresentAcquireNs = perf::nowNs() - presentEndNs;
      // NV-DXVK end
    }

    bool vsync = m_info.presentMode == VK_PRESENT_MODE_FIFO_KHR
              || m_info.presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR;

    m_fpsLimiter.delay(vsync);
    return status;
  }

  
  VkResult Presenter::waitForPresent(uint64_t presentId, uint64_t timeoutNs) {
    if (presentId == 0 || !presentWaitSupported()) {
      return VK_NOT_READY;
    }
    std::lock_guard<dxvk::mutex> lock(m_presentWaitMutex);
    // After a recreate the ids restart; an id from the old swapchain is no longer waitable.
    if (!m_swapchain || presentId > m_lastPresentId.load(std::memory_order_acquire)) {
      return VK_NOT_READY;
    }
    return m_vkd->vkWaitForPresentKHR(m_vkd->device(), m_swapchain, presentId, timeoutNs);
  }


  VkResult Presenter::recreateSwapChain(const PresenterDesc& desc) {
    // No wait may use the swapchain while it is replaced; the new one starts at id 1.
    std::lock_guard<dxvk::mutex> presentWaitLock(m_presentWaitMutex);
    m_nextPresentId = 0;
    m_lastAttachedPresentId = 0;
    m_lastPresentId.store(0, std::memory_order_release);
    m_swapchainGeneration.fetch_add(1, std::memory_order_acq_rel);

    // The new swap chain retires the current one. Destroying it first can leave the window in use,
    // and the create then fails with VK_ERROR_NATIVE_WINDOW_IN_USE_KHR.
    if (m_swapchain) {
      retireSwapchain();
    }

    // Query surface capabilities. Some properties might
    // have changed, including the size limits and supported
    // present modes, so we'll just query everything again.
    VkSurfaceCapabilitiesKHR        caps;
    std::vector<VkSurfaceFormatKHR> formats;
    std::vector<VkPresentModeKHR>   modes;

    VkResult status;
    
    if ((status = m_vki->vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
        m_device.adapter, m_surface, &caps)) != VK_SUCCESS) {
      if (status == VK_ERROR_SURFACE_LOST_KHR) {
        // Recreate the surface and try again.
        // NV-DXVK start: presenter switches hand the window over
        // A swap chain must be destroyed before its surface.
        destroyOldSwapchain();
        // NV-DXVK end
        if (m_surface)
          destroySurface();
        if ((status = createSurface()) != VK_SUCCESS) {
          Logger::err(str::format("Presenter: the surface was lost and creating a new one failed, error code: ", status));
          return status;
        }
        status = m_vki->vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
            m_device.adapter, m_surface, &caps);
      }
      if (status != VK_SUCCESS) {
        Logger::err(str::format("Presenter: vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed, error code: ", status));
        return status;
      }
    }

    if ((status = getSupportedFormats(formats, desc)) != VK_SUCCESS) {
      Logger::err(str::format("Presenter: querying the surface formats failed, error code: ", status));
      return status;
    }

    if ((status = getSupportedPresentModes(modes, desc)) != VK_SUCCESS) {
      Logger::err(str::format("Presenter: querying the present modes failed, error code: ", status));
      return status;
    }

    // Select actual swap chain properties and create swap chain
    m_info.format       = pickFormat(formats.size(), formats.data(), desc.numFormats, desc.formats);
    m_info.presentMode  = pickPresentMode(modes.size(), modes.data(), desc.numPresentModes, desc.presentModes);
    m_info.imageExtent  = pickImageExtent(caps, desc.imageExtent);
    m_info.imageCount   = pickImageCount(caps, m_info.presentMode, desc.imageCount);

    // NV-DXVK start: App controlled FSE
    m_info.appOwnedFSE  = m_device.features.fullScreenExclusive && (desc.fullScreenExclusive == VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT);
    // NV-DXVK end

    if (!m_info.imageExtent.width || !m_info.imageExtent.height) {
      // NV-DXVK start: presenter switches hand the window over
      // No swap chain replaces the handed-over one, which shows nothing while the window has no client area.
      destroyOldSwapchain();
      // NV-DXVK end
      m_info.imageCount = 0;
      m_info.format     = { VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
      return VK_SUCCESS;
    }

    // NV-DXVK start: App controlled FSE
    VkSurfaceFullScreenExclusiveInfoEXT fullScreenInfo;
    fullScreenInfo.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
    fullScreenInfo.pNext = nullptr;
    fullScreenInfo.fullScreenExclusive = desc.fullScreenExclusive;

    VkSurfaceFullScreenExclusiveWin32InfoEXT fullScreenInfoWin32;
    if (m_info.appOwnedFSE) {
      fullScreenInfoWin32.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT;
      fullScreenInfoWin32.pNext = nullptr;
      fullScreenInfoWin32.hmonitor = GetDefaultMonitor();
      fullScreenInfo.pNext = &fullScreenInfoWin32;
    }
    // NV-DXVK end

    VkSwapchainCreateInfoKHR swapInfo;
    swapInfo.sType                  = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    swapInfo.pNext                  = nullptr;
    swapInfo.flags                  = 0;
    swapInfo.surface                = m_surface;
    swapInfo.minImageCount          = m_info.imageCount;
    swapInfo.imageFormat            = m_info.format.format;
    swapInfo.imageColorSpace        = m_info.format.colorSpace;
    swapInfo.imageExtent            = m_info.imageExtent;
    swapInfo.imageArrayLayers       = 1;
    swapInfo.imageUsage             = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                                    | VK_IMAGE_USAGE_TRANSFER_DST_BIT
    // NV-DXVK start: Add storage bit for Frameview because it runs computer shader
                                    | VK_IMAGE_USAGE_STORAGE_BIT;
    // NV-DXVK end
    swapInfo.imageSharingMode       = VK_SHARING_MODE_EXCLUSIVE;
    swapInfo.queueFamilyIndexCount  = 0;
    swapInfo.pQueueFamilyIndices    = nullptr;
    swapInfo.preTransform           = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    swapInfo.compositeAlpha         = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    swapInfo.presentMode            = m_info.presentMode;
    swapInfo.clipped                = VK_TRUE;
    // NV-DXVK start: presenter switches hand the window over
    // The swap chain of the presenter this one replaced, if any. The presenter's own swap chain was destroyed above.
    swapInfo.oldSwapchain           = m_oldSwapchain;
    // NV-DXVK end

    if (m_device.features.fullScreenExclusive)
      swapInfo.pNext = &fullScreenInfo;

    // NV-DXVK start: record swap chain properties to Sentry context
    const std::string actualSwapChainText = str::format(
      "Presenter: Actual swap chain properties:"
      "\n  Format:       ", m_info.format.format,
      "\n  Present mode: ", m_info.presentMode,
      "\n  Buffer size:  ", m_info.imageExtent.width, "x", m_info.imageExtent.height,
      "\n  Image count:  ", m_info.imageCount,
      "\n  Exclusive FS: ", desc.fullScreenExclusive);
    Logger::info(actualSwapChainText);
    sentry::setContext("actual_swap_chain", actualSwapChainText);
    // NV-DXVK end

    // NV-DXVK start: presenter switches hand the window over
    // oldSwapchain is retired by the call even when the call fails, so it is passed once and destroyed after it.
    // A failed create can leave the handle set, and the presenter would then use a swap chain without images.
    auto createSwapchain = [&]() {
      VkSwapchainKHR swapchain = VK_NULL_HANDLE;
      const VkResult result = m_vkd->vkCreateSwapchainKHR(m_vkd->device(), &swapInfo, nullptr, &swapchain);
      m_swapchain = result == VK_SUCCESS ? swapchain : VK_NULL_HANDLE;
      if (swapInfo.oldSwapchain != VK_NULL_HANDLE) {
        destroyOldSwapchain();
        swapInfo.oldSwapchain = VK_NULL_HANDLE;
      }
      return result;
    };

    if ((status = createSwapchain()) != VK_SUCCESS) {

      Logger::warn(str::format("Presenter: vkCreateSwapchainKHR failed, error code: ", status));

      if (swapInfo.pNext) {
        Logger::info("Presenter: retrying to create swap chain without Exclusive FS");

        m_info.appOwnedFSE = false;
        swapInfo.pNext = nullptr;

        status = createSwapchain();
      }

      // A window stays in use for a short while after its swap chain is destroyed, for example while the
      // display still shows its last image, so a swap chain created right away can be refused.
      constexpr uint32_t kWindowInUseRetries = 10;
      constexpr uint32_t kWindowInUseRetryMs = 50;
      for (uint32_t retry = 1; status == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR && retry <= kWindowInUseRetries; retry++) {
        Logger::warn(str::format("Presenter: the window is still in use by an earlier swap chain, retry ", retry,
          " of ", kWindowInUseRetries, " in ", kWindowInUseRetryMs, " ms"));
        Sleep(kWindowInUseRetryMs);
        status = createSwapchain();
      }

      if (status != VK_SUCCESS) {
        Logger::err(str::format("Presenter: vkCreateSwapchainKHR failed, error code: ", status, ". Giving up."));
        return status;
      }

      Logger::info("Presenter: the swap chain was created on a later attempt");
    }
    // NV-DXVK end

    // NV-DXVK start: App Controlled FSE
    acquireFullscreenExclusive();
    // NV-DXVK end

    // Acquire images and create views
    std::vector<VkImage> images;

    if ((status = getSwapImages(images)) != VK_SUCCESS)
      return status;
    
    // Update actual image count
    m_info.imageCount = images.size();
    m_images.resize(m_info.imageCount);

    for (uint32_t i = 0; i < m_info.imageCount; i++) {
      m_images[i].image = images[i];

      VkImageViewCreateInfo viewInfo;
      viewInfo.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
      viewInfo.pNext    = nullptr;
      viewInfo.flags    = 0;
      viewInfo.image    = images[i];
      viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
      viewInfo.format   = m_info.format.format;
      viewInfo.components = VkComponentMapping {
        VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
        VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY };
      viewInfo.subresourceRange = {
        VK_IMAGE_ASPECT_COLOR_BIT,
        0, 1, 0, 1 };
      
      if ((status = m_vkd->vkCreateImageView(m_vkd->device(),
          &viewInfo, nullptr, &m_images[i].view)) != VK_SUCCESS)
        return status;
    }

    if ((status = createSemaphores()) != VK_SUCCESS)
      return status;

    // Invalidate indices
    m_imageIndex = 0;
    m_acquireStatus = VK_NOT_READY;
    return VK_SUCCESS;
  }


  VkResult Presenter::createSemaphores() {
    // The submission that renders to an acquired image waits on its acquire semaphore. The swap chain keeps at most
    // four frames in flight, and a frame acquires up to four images (sync intervals or DLFG frames),
    // so the pool outlasts every pending wait.
    constexpr uint32_t kMaxFrameLatency = 4;
    constexpr uint32_t kMaxAcquiresPerFrame = 4;
    const uint32_t acquireSemaphoreCount = m_info.imageCount + kMaxFrameLatency * kMaxAcquiresPerFrame;

    m_acquireSemaphores.resize(acquireSemaphoreCount, VK_NULL_HANDLE);
    m_presentSemaphores.resize(m_info.imageCount, VK_NULL_HANDLE);

    VkSemaphoreCreateInfo semInfo;
    semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    semInfo.pNext = nullptr;
    semInfo.flags = 0;

    auto createSemaphore = [&](VkSemaphore& semaphore, const char* name) {
      VkResult status = m_vkd->vkCreateSemaphore(m_vkd->device(), &semInfo, nullptr, &semaphore);

      if (status == VK_SUCCESS && m_vkd->vkSetDebugUtilsObjectNameEXT) {
        VkDebugUtilsObjectNameInfoEXT nameInfo;
        nameInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
        nameInfo.pNext = nullptr;
        nameInfo.objectType = VK_OBJECT_TYPE_SEMAPHORE;
        nameInfo.objectHandle = (uint64_t) semaphore;
        nameInfo.pObjectName = name;
        m_vkd->vkSetDebugUtilsObjectNameEXT(m_vkd->device(), &nameInfo);
      }

      return status;
    };

    for (VkSemaphore& semaphore : m_acquireSemaphores) {
      VkResult status = createSemaphore(semaphore, "Presenter: acquire semaphore");
      if (status != VK_SUCCESS)
        return status;
    }

    for (VkSemaphore& semaphore : m_presentSemaphores) {
      VkResult status = createSemaphore(semaphore, "Presenter: present semaphore");
      if (status != VK_SUCCESS)
        return status;
    }

    m_acquireIndex = 0;
    return VK_SUCCESS;
  }


  void Presenter::destroySemaphores() {
    for (VkSemaphore semaphore : m_acquireSemaphores)
      m_vkd->vkDestroySemaphore(m_vkd->device(), semaphore, nullptr);

    for (VkSemaphore semaphore : m_presentSemaphores)
      m_vkd->vkDestroySemaphore(m_vkd->device(), semaphore, nullptr);

    m_acquireSemaphores.clear();
    m_presentSemaphores.clear();
  }


  void Presenter::setFrameRateLimit(double frameRate) {
    m_fpsLimiter.setTargetFrameRate(frameRate);
  }


  void Presenter::setFrameRateLimiterRefreshRate(double refreshRate) {
    m_fpsLimiter.setDisplayRefreshRate(refreshRate);
  }


  VkResult Presenter::getSupportedFormats(std::vector<VkSurfaceFormatKHR>& formats, const PresenterDesc& desc) {
    uint32_t numFormats = 0;

    VkSurfaceFullScreenExclusiveInfoEXT fullScreenInfo;
    fullScreenInfo.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
    fullScreenInfo.pNext = nullptr;
    fullScreenInfo.fullScreenExclusive = desc.fullScreenExclusive;

    VkSurfaceFullScreenExclusiveWin32InfoEXT fullScreenInfoWin32;

    if (desc.fullScreenExclusive == VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT) {
      fullScreenInfoWin32.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT;
      fullScreenInfoWin32.pNext = nullptr;
      fullScreenInfoWin32.hmonitor = GetDefaultMonitor();
      fullScreenInfo.pNext = &fullScreenInfoWin32;
    }

    VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo;
    surfaceInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
    surfaceInfo.pNext = &fullScreenInfo;
    surfaceInfo.surface = m_surface;

    VkResult status;
    
    if (m_device.features.fullScreenExclusive) {
      status = m_vki->vkGetPhysicalDeviceSurfaceFormats2KHR(
        m_device.adapter, &surfaceInfo, &numFormats, nullptr);
    } else {
      status = m_vki->vkGetPhysicalDeviceSurfaceFormatsKHR(
        m_device.adapter, m_surface, &numFormats, nullptr);
    }

    if (status != VK_SUCCESS)
      return status;
    
    formats.resize(numFormats);

    if (m_device.features.fullScreenExclusive) {
      std::vector<VkSurfaceFormat2KHR> tmpFormats(numFormats, 
        { VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR, nullptr, VkSurfaceFormatKHR() });

      status = m_vki->vkGetPhysicalDeviceSurfaceFormats2KHR(
        m_device.adapter, &surfaceInfo, &numFormats, tmpFormats.data());

      for (uint32_t i = 0; i < numFormats; i++)
        formats[i] = tmpFormats[i].surfaceFormat;
    } else {
      status = m_vki->vkGetPhysicalDeviceSurfaceFormatsKHR(
        m_device.adapter, m_surface, &numFormats, formats.data());
    }

    return status;
  }

  
  VkResult Presenter::getSupportedPresentModes(std::vector<VkPresentModeKHR>& modes, const PresenterDesc& desc) {
    uint32_t numModes = 0;

    VkSurfaceFullScreenExclusiveInfoEXT fullScreenInfo;
    fullScreenInfo.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
    fullScreenInfo.pNext = nullptr;
    fullScreenInfo.fullScreenExclusive = desc.fullScreenExclusive;
    
    VkSurfaceFullScreenExclusiveWin32InfoEXT fullScreenInfoWin32;

    if (desc.fullScreenExclusive == VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT) {
      fullScreenInfoWin32.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT;
      fullScreenInfoWin32.pNext = nullptr;
      fullScreenInfoWin32.hmonitor = GetDefaultMonitor();
      fullScreenInfo.pNext = &fullScreenInfoWin32;
    }

    VkPhysicalDeviceSurfaceInfo2KHR surfaceInfo;
    surfaceInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
    surfaceInfo.pNext = &fullScreenInfo;
    surfaceInfo.surface = m_surface;

    VkResult status;

    if (m_device.features.fullScreenExclusive) {
      status = m_vki->vkGetPhysicalDeviceSurfacePresentModes2EXT(
        m_device.adapter, &surfaceInfo, &numModes, nullptr);
    } else {
      status = m_vki->vkGetPhysicalDeviceSurfacePresentModesKHR(
        m_device.adapter, m_surface, &numModes, nullptr);
    }

    if (status != VK_SUCCESS)
      return status;
    
    modes.resize(numModes);

    if (m_device.features.fullScreenExclusive) {
      status = m_vki->vkGetPhysicalDeviceSurfacePresentModes2EXT(
        m_device.adapter, &surfaceInfo, &numModes, modes.data());
    } else {
      status = m_vki->vkGetPhysicalDeviceSurfacePresentModesKHR(
        m_device.adapter, m_surface, &numModes, modes.data());
    }

    return status;
  }


  VkResult Presenter::getSwapImages(std::vector<VkImage>& images) {
    uint32_t imageCount = 0;

    VkResult status = m_vkd->vkGetSwapchainImagesKHR(
      m_vkd->device(), m_swapchain, &imageCount, nullptr);
    
    if (status != VK_SUCCESS)
      return status;
    
    images.resize(imageCount);

    return m_vkd->vkGetSwapchainImagesKHR(
      m_vkd->device(), m_swapchain, &imageCount, images.data());
  }


  VkSurfaceFormatKHR Presenter::pickFormat(
          uint32_t                  numSupported,
    const VkSurfaceFormatKHR*       pSupported,
          uint32_t                  numDesired,
    const VkSurfaceFormatKHR*       pDesired) {
    if (numDesired > 0) {
      // If the implementation allows us to freely choose
      // the format, we'll just use the preferred format.
      if (numSupported == 1 && pSupported[0].format == VK_FORMAT_UNDEFINED)
        return pDesired[0];
      
      // If the preferred format is explicitly listed in
      // the array of supported surface formats, use it
      for (uint32_t i = 0; i < numDesired; i++) {
        for (uint32_t j = 0; j < numSupported; j++) {
          if (pSupported[j].format     == pDesired[i].format
           && pSupported[j].colorSpace == pDesired[i].colorSpace)
            return pSupported[j];
        }
      }

      // If that didn't work, we'll fall back to a format
      // which has similar properties to the preferred one
      DxvkFormatFlags prefFlags = imageFormatInfo(pDesired[0].format)->flags;

      for (uint32_t j = 0; j < numSupported; j++) {
        auto currFlags = imageFormatInfo(pSupported[j].format)->flags;

        if ((currFlags & DxvkFormatFlag::ColorSpaceSrgb)
         == (prefFlags & DxvkFormatFlag::ColorSpaceSrgb))
          return pSupported[j];
      }
    }
    
    // Otherwise, fall back to the first supported format
    return pSupported[0];
  }


  VkPresentModeKHR Presenter::pickPresentMode(
          uint32_t                  numSupported,
    const VkPresentModeKHR*         pSupported,
          uint32_t                  numDesired,
    const VkPresentModeKHR*         pDesired) {
    // Just pick the first desired and supported mode
    for (uint32_t i = 0; i < numDesired; i++) {
      for (uint32_t j = 0; j < numSupported; j++) {
        if (pSupported[j] == pDesired[i])
          return pSupported[j];
      }
    }
    
    // Guaranteed to be available
    return VK_PRESENT_MODE_FIFO_KHR;
  }


  VkExtent2D Presenter::pickImageExtent(
    const VkSurfaceCapabilitiesKHR& caps,
          VkExtent2D                desired) {
    if (caps.currentExtent.width != std::numeric_limits<uint32_t>::max())
      return caps.currentExtent;
    
    VkExtent2D actual;
    actual.width  = clamp(desired.width,  caps.minImageExtent.width,  caps.maxImageExtent.width);
    actual.height = clamp(desired.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    return actual;
  }


  uint32_t Presenter::pickImageCount(
    const VkSurfaceCapabilitiesKHR& caps,
          VkPresentModeKHR          presentMode,
          uint32_t                  desired) {
    uint32_t count = caps.minImageCount;
    
    if (presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR)
      count = caps.minImageCount + 1;
    
    if (count < desired)
      count = desired;
    
    if (count > caps.maxImageCount && caps.maxImageCount != 0)
      count = caps.maxImageCount;
    
    return count;
  }


  VkResult Presenter::createSurface() {
    HINSTANCE instance = reinterpret_cast<HINSTANCE>(
      GetWindowLongPtr(m_window, GWLP_HINSTANCE));
    
    VkWin32SurfaceCreateInfoKHR info;
    info.sType      = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    info.pNext      = nullptr;
    info.flags      = 0;
    info.hinstance  = instance;
    info.hwnd       = m_window;
    
    VkResult status = m_vki->vkCreateWin32SurfaceKHR(
      m_vki->instance(), &info, nullptr, &m_surface);
    
    // NV-DXVK start: presenter switches hand the window over
    // The constructor destroys the surface when this fails, so no stale handle may be left behind.
    if (status != VK_SUCCESS) {
      m_surface = VK_NULL_HANDLE;
      return status;
    }
    // NV-DXVK end
    
    VkBool32 supportStatus = VK_FALSE;

    if ((status = m_vki->vkGetPhysicalDeviceSurfaceSupportKHR(m_device.adapter,
        m_device.queueFamily, m_surface, &supportStatus)) != VK_SUCCESS)
      return status;
    
    if (!supportStatus) {
      m_vki->vkDestroySurfaceKHR(m_vki->instance(), m_surface, nullptr);
      // NV-DXVK start: presenter switches hand the window over
      m_surface = VK_NULL_HANDLE;
      // NV-DXVK end
      return VK_ERROR_OUT_OF_HOST_MEMORY; // just abuse this
    }

    return VK_SUCCESS;
  }


  void Presenter::destroySwapchain() {
    releaseFullscreenExclusive();

    for (const auto& img : m_images)
      m_vkd->vkDestroyImageView(m_vkd->device(), img.view, nullptr);
    
    destroySemaphores();

    m_vkd->vkDestroySwapchainKHR(m_vkd->device(), m_swapchain, nullptr);

    m_images.clear();

    m_swapchain = VK_NULL_HANDLE;

    // An image acquired from the destroyed swap chain can't be presented, so the next present acquires again.
    m_imageIndex = 0;
    m_acquireStatus = VK_NOT_READY;
  }


  void Presenter::destroySurface() {
    m_vki->vkDestroySurfaceKHR(m_vki->instance(), m_surface, nullptr);
    // NV-DXVK start: presenter switches hand the window over
    // The constructor and the destructor can both get here when the constructor fails.
    m_surface = VK_NULL_HANDLE;
    // NV-DXVK end
  }

  // NV-DXVK start: App Controlled FSE
  VkResult Presenter::acquireFullscreenExclusive() {
    if (!m_info.appOwnedFSE)
      return VK_SUCCESS;

    if (!m_swapchain)
      return VK_ERROR_UNKNOWN;

    VkResult result = m_vkd->vkAcquireFullScreenExclusiveModeEXT(m_vkd->device(), m_swapchain);

    // Already acquired?
    if (result == VK_ERROR_INITIALIZATION_FAILED)
      return VK_SUCCESS;

    if (result == VK_SUCCESS) {
      Logger::debug("Acquired Fullscreen Exclusive");
    } else {
      Logger::warn("Fullscreen exclusive failed to acquire"); // This is not the end of the world.
    }

    return result;
  }

  VkResult Presenter::releaseFullscreenExclusive() {
    if (!m_info.appOwnedFSE)
      return VK_SUCCESS;

    if (!m_swapchain)
      return VK_ERROR_UNKNOWN;

    VkResult result = m_vkd->vkReleaseFullScreenExclusiveModeEXT(m_vkd->device(), m_swapchain);

    // Already released?
    if (result == VK_ERROR_INITIALIZATION_FAILED)
      return VK_SUCCESS;

    if (result == VK_SUCCESS) {
      Logger::debug("Released Fullscreen Exclusive");
    } else {
      Logger::err("Fullscreen exclusive failed to release"); // This is bad.
    }

    return result;
  }
  // NV-DXVK end
}
