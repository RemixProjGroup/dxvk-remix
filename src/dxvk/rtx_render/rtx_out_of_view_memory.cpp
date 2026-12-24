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
#include "rtx_out_of_view_memory.h"

#include <chrono>

#include "dxvk_device.h"

namespace dxvk {

  uint64_t OutOfViewMemory::steadyMs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
  }

  void OutOfViewMemory::update(const OutOfViewBudget::Demand& demand, bool isPressing) {
    m_clock.advance(steadyMs());
    if (!keepOutOfView()) {
      disable();
      return;
    }
    m_isActive = true;
    m_isPressing = isPressing;
    m_budget.update(m_device->getCurrentFrameId(), demand);
  }

  void OutOfViewMemory::disable() {
    m_isActive = false;
    m_isPressing = false;
    m_budget = OutOfViewBudget();
  }

  OutOfViewMemory::Counts OutOfViewMemory::counts() const {
    Counts total;
    for (const Counts& kind : m_counts) {
      total.drops += kind.drops;
      total.returns += kind.returns;
      total.returnedBytes += kind.returnedBytes;
    }
    return total;
  }

}
