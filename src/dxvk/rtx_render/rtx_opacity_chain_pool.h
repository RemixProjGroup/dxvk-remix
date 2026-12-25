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
#pragma once

#include <vector>

#include "dxvk_include.h"
#include "../util/xxHash/xxhash.h"

namespace dxvk {
  class DxvkBuffer;
  class DxvkContext;
  class DxvkDevice;
  class DxvkImageView;

  // Holds the min/max opacity chains (rtx/pass/opacity_micromap/opacity_chain_shared.h) that queued micromap bakes read.
  // A chain is built when a bake first asks for it. It is kept for other meshes with the same texture and released when
  // no bake has used it for a while. The pool never holds more than kMaxBytes.
  class OpacityChainPool {
  public:
    enum class Result {
      Ready,
      Wait,    // the bakes of this frame use the whole pool, ask again next frame
      Failed,  // no memory, bake without a chain
    };

    explicit OpacityChainPool(DxvkDevice* device) : m_device(device) { }

    // Returns whether a chain can hold the opacity of the view exactly enough and fits the pool.
    static bool isSupported(const DxvkImageView& view);

    // Returns false for a while after an allocation failed.
    bool isAvailable() const;

    // Finds or builds the chain of mip 0 of the view. The image hash and the texture patch number tell when the texture
    // behind a view has changed. Building takes its cost from the budget, which may leave nothing.
    Result acquire(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& view, XXH64_hash_t imageHash, uint64_t texturePatch,
                   uint32_t& availableBakingBudget, Rc<DxvkBuffer>& chain);

    // Releases the chains no bake has used for a while.
    void onFrameStart();
    void clear();

    uint32_t getChainCount() const { return uint32_t(m_entries.size()); }
    VkDeviceSize getUsedBytes() const { return m_usedBytes; }
    uint32_t getBuiltCount() const { return m_builtCount; }

  private:
    struct Entry {
      uint64_t viewCookie = 0;
      XXH64_hash_t imageHash = 0;
      uint64_t texturePatch = 0;
      VkDeviceSize size = 0;
      uint32_t lastUseFrame = 0;
      Rc<DxvkBuffer> buffer;
    };

    static constexpr VkDeviceSize kMaxBytes = VkDeviceSize(32) << 20;
    static constexpr uint32_t kMaxIdleFrames = 120;
    static constexpr uint32_t kFramesUntilRetry = 600;

    void remove(size_t index);

    DxvkDevice* m_device;
    std::vector<Entry> m_entries;
    VkDeviceSize m_usedBytes = 0;
    uint32_t m_builtCount = 0;
    bool m_hasFailed = false;
    uint32_t m_failedFrame = 0;
  };
}
