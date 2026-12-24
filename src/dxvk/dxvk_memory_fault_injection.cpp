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
#include "dxvk_memory_fault_injection.h"

#include <algorithm>
#include <atomic>
#include <random>

namespace dxvk {

  namespace {
    constexpr uint32_t kMaxLoggedFailures = 32;

    // Allocations of the selected categories since the injection was turned on.
    std::atomic<uint32_t> s_candidates = { 0u };
    std::atomic<uint32_t> s_failures = { 0u };
    std::atomic<uint32_t> s_submits = { 0u };
  }

  bool DxvkMemoryFaultInjection::shouldFail(DxvkMemoryStats::Category category, VkDeviceSize size) {
    const uint32_t mask = failCategoryMask();
    if (!mask) {
      s_candidates.store(0u, std::memory_order_relaxed);
      return false;
    }
    if ((mask & (1u << category)) == 0 || s_candidates.fetch_add(1u, std::memory_order_relaxed) < failAfterCount()) {
      return false;
    }

    const float probability = failProbability();
    if (probability < 1.0f) {
      thread_local std::minstd_rand random(std::random_device{}());
      if (std::uniform_real_distribution<float>(0.0f, 1.0f)(random) >= probability) {
        return false;
      }
    }

    const uint32_t failure = s_failures.fetch_add(1u, std::memory_order_relaxed) + 1;
    if (failure <= kMaxLoggedFailures) {
      Logger::warn(str::format("[FaultInjection] Refused allocation ", failure, ": ", DxvkMemoryStats::categoryToString(category), ", ", size, " bytes",
                               failure == kMaxLoggedFailures ? ". Further refusals are not logged." : ""));
    }
    return true;
  }

  bool DxvkMemoryFaultInjection::shouldFailSubmit(uint32_t attempt) {
    constexpr uint32_t kFailingSubmitInterval = 1000;
    if (attempt >= failSubmitCount()) {
      return false;
    }
    // Only a submit whose first attempt failed has later ones.
    return attempt != 0 || s_submits.fetch_add(1u, std::memory_order_relaxed) % kFailingSubmitInterval == kFailingSubmitInterval - 1;
  }

  VkDeviceSize DxvkMemoryFaultInjection::limitBudget(VkDeviceSize budget, VkMemoryHeapFlags heapFlags) {
    const VkDeviceSize limit = VkDeviceSize(deviceLocalHeapLimitMB()) << 20;
    if (!limit || (heapFlags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0) {
      return budget;
    }
    return budget ? std::min(budget, limit) : limit;
  }

}
