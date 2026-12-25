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
#include "rtx_opacity_chain_pool.h"

#include "dxvk_device.h"
#include "dxvk_context.h"
#include "rtx_geometry_utils.h"

#include "rtx/pass/opacity_micromap/bake_opacity_micromap_binding_indices.h"
#include "rtx/pass/opacity_micromap/opacity_chain_shared.h"

namespace dxvk {
  namespace {
    // The bake budget charged per texel of a chain, in units of a micro-triangle without texel taps.
    constexpr float kBudgetPerTexel = 0.4f;

    VkDeviceSize calculateChainSize(const VkExtent3D& extent) {
      const uint32_t cells = opacityChainLevelOffset(extent.width, extent.height, opacityChainLevelCount(extent.width, extent.height));
      return align(VkDeviceSize(cells) * sizeof(uint16_t), 16);
    }

    // A chain stores opacities between 0 and 1 in 8 bits. The tolerances of its rounding need an opacity of at most 16 bits.
    bool hasSupportedOpacity(VkFormat format) {
      switch (format) {
      case VK_FORMAT_R8_UNORM:
      case VK_FORMAT_R8G8_UNORM:
      case VK_FORMAT_R8G8B8A8_UNORM:
      case VK_FORMAT_R8G8B8A8_SRGB:
      case VK_FORMAT_B8G8R8A8_UNORM:
      case VK_FORMAT_B8G8R8A8_SRGB:
      case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
      case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
      case VK_FORMAT_R16_UNORM:
      case VK_FORMAT_R16G16_UNORM:
      case VK_FORMAT_R16G16B16A16_UNORM:
      case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
      case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
      case VK_FORMAT_R4G4B4A4_UNORM_PACK16:
      case VK_FORMAT_B4G4R4A4_UNORM_PACK16:
      case VK_FORMAT_A4R4G4B4_UNORM_PACK16:
      case VK_FORMAT_A4B4G4R4_UNORM_PACK16:
      case VK_FORMAT_R5G5B5A1_UNORM_PACK16:
      case VK_FORMAT_B5G5R5A1_UNORM_PACK16:
      case VK_FORMAT_A1R5G5B5_UNORM_PACK16:
      case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
      case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
      case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
      case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
      case VK_FORMAT_BC2_UNORM_BLOCK:
      case VK_FORMAT_BC2_SRGB_BLOCK:
      case VK_FORMAT_BC3_UNORM_BLOCK:
      case VK_FORMAT_BC3_SRGB_BLOCK:
      case VK_FORMAT_BC4_UNORM_BLOCK:
      case VK_FORMAT_BC5_UNORM_BLOCK:
      case VK_FORMAT_BC7_UNORM_BLOCK:
      case VK_FORMAT_BC7_SRGB_BLOCK:
        return true;
      default:
        return false;
      }
    }
  }

  bool OpacityChainPool::isSupported(const DxvkImageView& view) {
    const VkExtent3D extent = view.mipLevelExtent(0);
    return hasSupportedOpacity(view.info().format) &&
           extent.width >= 1 && extent.width <= BAKE_OPACITY_MICROMAP_MAX_TEXTURE_DIMENSION &&
           extent.height >= 1 && extent.height <= BAKE_OPACITY_MICROMAP_MAX_TEXTURE_DIMENSION &&
           calculateChainSize(extent) <= kMaxBytes;
  }

  bool OpacityChainPool::isAvailable() const {
    return !m_hasFailed || m_device->getCurrentFrameId() - m_failedFrame >= kFramesUntilRetry;
  }

  void OpacityChainPool::remove(size_t index) {
    m_usedBytes -= m_entries[index].size;
    m_entries[index] = std::move(m_entries.back());
    m_entries.pop_back();
  }

  OpacityChainPool::Result OpacityChainPool::acquire(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& view, XXH64_hash_t imageHash,
                                                     uint64_t texturePatch, uint32_t& availableBakingBudget, Rc<DxvkBuffer>& chain) {
    const uint32_t frame = m_device->getCurrentFrameId();
    for (size_t i = 0; i < m_entries.size(); i++) {
      Entry& entry = m_entries[i];
      if (entry.viewCookie != view->cookie()) {
        continue;
      }
      if (entry.imageHash == imageHash && entry.texturePatch == texturePatch) {
        entry.lastUseFrame = frame;
        chain = entry.buffer;
        return Result::Ready;
      }
      remove(i);
      break;
    }

    const VkExtent3D extent = view->mipLevelExtent(0);
    const VkDeviceSize size = calculateChainSize(extent);
    while (m_usedBytes + size > kMaxBytes) {
      size_t oldest = m_entries.size();
      for (size_t i = 0; i < m_entries.size(); i++) {
        if (m_entries[i].lastUseFrame != frame && (oldest == m_entries.size() || frame - m_entries[i].lastUseFrame > frame - m_entries[oldest].lastUseFrame)) {
          oldest = i;
        }
      }
      if (oldest == m_entries.size()) {
        return Result::Wait;
      }
      remove(oldest);
    }

    DxvkBufferCreateInfo info;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    info.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    info.access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    info.size = size;
    Entry entry;
    entry.buffer = m_device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXOpacityMicromap, "OMM min/max opacity chain");
    if (entry.buffer == nullptr) {
      ONCE(Logger::warn("[RTX Opacity Micromap] No memory for a min/max opacity chain. Micromaps are baked without one for a while."));
      m_hasFailed = true;
      m_failedFrame = frame;
      return Result::Failed;
    }
    m_hasFailed = false;

    ctx->getCommonObjects()->metaGeometryUtils().dispatchBuildOpacityChain(ctx, view, entry.buffer);

    const float cost = float(extent.width) * float(extent.height) * kBudgetPerTexel;
    availableBakingBudget -= std::min(availableBakingBudget, uint32_t(std::min(cost, 4.0e9f)));

    entry.viewCookie = view->cookie();
    entry.imageHash = imageHash;
    entry.texturePatch = texturePatch;
    entry.size = size;
    entry.lastUseFrame = frame;
    chain = entry.buffer;
    m_entries.push_back(std::move(entry));
    m_usedBytes += size;
    m_builtCount++;
    return Result::Ready;
  }

  void OpacityChainPool::onFrameStart() {
    const uint32_t frame = m_device->getCurrentFrameId();
    for (size_t i = 0; i < m_entries.size();) {
      if (frame - m_entries[i].lastUseFrame > kMaxIdleFrames) {
        remove(i);
      } else {
        i++;
      }
    }
  }

  void OpacityChainPool::clear() {
    m_entries.clear();
    m_usedBytes = 0;
    m_hasFailed = false;
  }
}
