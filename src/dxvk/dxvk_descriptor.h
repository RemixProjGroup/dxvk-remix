/*
* Copyright (c) 2021-2022, NVIDIA CORPORATION. All rights reserved.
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
#include <unordered_map>
#include <vector>

#include "dxvk_include.h"

namespace dxvk {

  class DxvkDevice;
  class DxvkImageView;
  class DxvkBuffer;
  
  /**
   * \brief Descriptor info
   * 
   * Stores information that is required to
   * update a single resource descriptor.
   */
  union DxvkDescriptorInfo {
    VkDescriptorImageInfo  image;
    VkDescriptorBufferInfo buffer;
    VkBufferView           texelBuffer;
    VkAccelerationStructureKHR accelerationStructure;
  };
  
  
  /**
   * \brief Descriptor pool
   * 
   * Wrapper around a Vulkan descriptor pool that
   * descriptor sets can be allocated from.
   */
  class DxvkDescriptorPool : public RcObject {
    
  public:
    
    // NV-DXVK start: use EXT_debug_utils
    DxvkDescriptorPool(
      const Rc<vk::InstanceFn>& vki,
      const Rc<vk::DeviceFn>& vkd
    );
    // NV-DXVK end

    // NV-DXVK start: Adding global bindless resources
    DxvkDescriptorPool(
      const Rc<vk::InstanceFn>& vki,
      const Rc<vk::DeviceFn>& vkd,
      const VkDescriptorPoolCreateInfo& info);
    // NV-DXVK end

    ~DxvkDescriptorPool();
    
    // NV-DXVK start: Adding global bindless resources
    /**
     * \brief Allocates a descriptor set
     * 
     * Takes a set of the same layout that was allocated
     * before the last reset, or a new one from the driver.
     * \param [in] layout Descriptor set layout
     * \param [out] result The driver's result, when not null
     * \returns The descriptor set, or VK_NULL_HANDLE when the driver refused it
     */
    VkDescriptorSet alloc(VkDescriptorSetLayout layout, const char *name, VkResult* result = nullptr);
    // NV-DXVK end

    /**
     * \brief Resets descriptor set allocator
     * 
     * Makes all descriptor sets available again. The
     * Vulkan descriptor pool is reset only when its
     * sets no longer fit what is allocated from it.
     */
    void reset();

    /**
     * \brief Announces that a set layout goes away
     *
     * Called before a descriptor set layout is destroyed
     * whose sets come from the pools of a context. A new
     * layout can get the same handle, so no pool hands out
     * a set it allocated before this call again. Layouts
     * that live as long as the device need no call.
     */
    static void noteSetLayoutDestroyed() {
      s_destroyedSetLayouts.fetch_add(1, std::memory_order_acq_rel);
    }
    
  private:
    // The sets of one layout. The first used ones were handed out since the last reset.
    struct SetList {
      std::vector<VkDescriptorSet> sets;
      size_t used = 0;
    };

    inline static std::atomic<uint32_t> s_destroyedSetLayouts { 0 };

    void dropSetsOfDestroyedLayouts();
    void freeSets();

    // NV-DXVK start: use EXT_debug_utils
    Rc<vk::InstanceFn> m_vki;
    // NV-DXVK end
    Rc<vk::DeviceFn> m_vkd;
    VkDescriptorPool m_pool;

    std::unordered_map<VkDescriptorSetLayout, SetList> m_setLists;
    // The list of the last allocation, since passes allocate many sets of one layout in a row.
    VkDescriptorSetLayout m_lastLayout = VK_NULL_HANDLE;
    SetList* m_lastList = nullptr;
    // s_destroyedSetLayouts when m_setLists was last known to match its layouts.
    uint32_t m_layoutEpoch = s_destroyedSetLayouts.load(std::memory_order_acquire);
    // The driver's pool holds sets that m_setLists dropped, so the next reset frees them.
    bool m_droppedSets = false;
    // The sets the driver's pool holds, and those handed out since the last reset.
    size_t m_setsHeld = 0;
    size_t m_setsUsed = 0;
    
  };


  /**
   * \brief Descriptor pool tracker
   * 
   * Tracks descriptor pools that are either full
   * or no longer needed by the DXVK context. The
   * command list will reset and recycle all pools
   * once it has completed execution on the GPU.
   */
  class DxvkDescriptorPoolTracker {

  public:

    DxvkDescriptorPoolTracker(DxvkDevice* device);
    ~DxvkDescriptorPoolTracker();

    /**
     * \brief Adds a descriptor pool to track
     * \param [in] pool The descriptor pool
     */
    void trackDescriptorPool(Rc<DxvkDescriptorPool> pool);
    
    /**
     * \brief Resets event tracker
     * 
     * Resets all tracked descriptor pools
     * and returns them to the device.
     */
    void reset();

  private:

    DxvkDevice* m_device;

    std::vector<Rc<DxvkDescriptorPool>> m_pools;

  };

  struct DxvkDescriptor
  {
    // Note:  'bufferInfo' must have the same or longer lifetime than returned VkWriteDescriptorSet
    static VkWriteDescriptorSet buffer(const VkDescriptorSet& set, const VkDescriptorBufferInfo* bufferInfo, const VkDescriptorType t, const uint32_t bindingIdx);
    // Note: 'stagingInfo' must have the same or longer lifetime than returned VkWriteDescriptorSet
    static VkWriteDescriptorSet buffer(const VkDescriptorSet& set, VkDescriptorBufferInfo* stagingInfo, const DxvkBuffer& bufferView, const VkDescriptorType t, const uint32_t bindingIdx);
    // Note:   'imageInfo' must have the same or longer lifetime than returned VkWriteDescriptorSet
    static VkWriteDescriptorSet texture(const VkDescriptorSet& set, const VkDescriptorImageInfo* imageInfo, const VkDescriptorType t, const uint32_t bindingIdx);
    // Note: 'stagingInfo' must have the same or longer lifetime than returned VkWriteDescriptorSet
    static VkWriteDescriptorSet texture(const VkDescriptorSet& set, VkDescriptorImageInfo* stagingInfo, const DxvkImageView& imageView, const VkDescriptorType t, const uint32_t bindingIdx, VkSampler sampler = VK_NULL_HANDLE);
  };
  
}