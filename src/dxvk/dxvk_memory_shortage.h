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

#include <algorithm>
#include <cstdint>

// When allocations that video memory could not hold are tried again.
// Has no Vulkan dependencies, so its unit test runs without a device (tests/rtx/unit/test_memory_shortage.cpp).

namespace dxvk {

  // What happens to an allocation when video memory is full.
  enum class DxvkMemoryDemand : uint32_t {
    // Goes to system memory, and throws when that is full too.
    Required,
    // Is refused while the runtime makes room, for at most DxvkMemoryShortage::kLongestWait.
    // It then goes to system memory, so that the object still appears.
    MayWait,
    // Is refused, and never goes to system memory.
    Optional,
  };


  // Follows the failed allocations of one kind of memory. Times are in seconds, from any fixed start.
  // Callers may ask for a refused object every frame, because mayTry keeps the attempts apart.
  class DxvkMemoryShortage {
  public:
    static constexpr double kFirstPause = 0.1;
    static constexpr double kLongestPause = 2.0;
    static constexpr double kLongestWait = 1.0;
    // A shortage is over when no allocation failed for this long,
    // or for kLongestWait once an allocation of the refused size fits again.
    static constexpr double kForgetAfter = 5.0;

    bool isActive(double now) const {
      return m_active && now - m_lastFailure < (m_fitsAgain ? kLongestWait : kForgetAfter);
    }

    // Returns false during the pause after a failure.
    // A smaller allocation than the failed ones may still fit, so it does not wait.
    bool mayTry(DxvkMemoryDemand demand, uint64_t size, double now) const {
      if (demand == DxvkMemoryDemand::Required || !isActive(now) || size < m_smallestFailure || now >= m_nextTry) {
        return true;
      }
      return demand == DxvkMemoryDemand::MayWait && hasWaited(now) && !m_systemMemoryFull;
    }

    // Returns true when the allocation may go to system memory.
    bool mayUseSystemMemory(DxvkMemoryDemand demand, double now) const {
      switch (demand) {
      case DxvkMemoryDemand::Required:
        return true;
      case DxvkMemoryDemand::MayWait:
        return hasWaited(now);
      default:
        return false;
      }
    }

    // Video memory could not hold an allocation of this size.
    // isSystemMemoryFull tells that system memory was tried too and could not hold it either.
    void noteFailure(uint64_t size, double now, bool isSystemMemoryFull) {
      if (!isActive(now)) {
        m_active = true;
        m_start = now;
        m_pause = kFirstPause;
        m_nextTry = now + m_pause;
        m_smallestFailure = size;
      } else if (now >= m_nextTry) {
        m_pause = std::clamp(m_pause * 2.0, kFirstPause, kLongestPause);
        m_nextTry = now + m_pause;
        m_smallestFailure = size;
      } else {
        m_smallestFailure = std::min(m_smallestFailure, size);
      }
      m_lastFailure = now;
      m_fitsAgain = false;
      m_systemMemoryFull = isSystemMemoryFull;
    }

    // Video memory took an allocation of this size.
    // This ends the pause but not the wait. Where objects come and go all the time, some allocations succeed between
    // the failures, and an object that waits would otherwise start its wait again and again.
    void noteSuccess(uint64_t size) {
      if (m_active && size >= m_smallestFailure) {
        m_fitsAgain = true;
        m_pause = 0.0;
        m_nextTry = 0.0;
      }
    }

  private:
    bool m_active = false;
    bool m_fitsAgain = false;
    bool m_systemMemoryFull = false;
    double m_start = 0.0;
    double m_lastFailure = 0.0;
    double m_nextTry = 0.0;
    double m_pause = 0.0;
    uint64_t m_smallestFailure = 0;

    // The first failure of the shortage is long enough ago for the runtime to have made room.
    bool hasWaited(double now) const {
      return isActive(now) && now - m_start >= kLongestWait;
    }
  };

}
