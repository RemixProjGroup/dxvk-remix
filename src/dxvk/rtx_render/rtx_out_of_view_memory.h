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

#include <array>

#include "rtx_common_object.h"
#include "rtx_derived_texture_cache.h"
#include "rtx_option.h"
#include "rtx_out_of_view_rules.h"

namespace dxvk {

  // rtx.memory.keepOutOfView: what is only out of view stays in video memory while there is room for it.
  //
  // The caches keep their own objects, each in a LastUseList, and ask here before they drop one for lack of memory.
  // vram_budget::update tells how much memory is in use. What the caches may drop counts as free in every budget that
  // decides about the image, so keeping it costs nothing on screen.
  //
  // CS thread only.
  class OutOfViewMemory : public CommonDeviceObject {
    friend class ImGUI;

    RTX_OPTION("rtx.memory", bool, keepOutOfView, false,
               "Keeps textures, geometry, ray tracing structures and opacity micromaps in video memory while they are only "
               "out of view, so turning back to them costs no loading and no rebuilding. When memory use reaches "
               "rtx.vramBudget.elevatedPercent, the ones that were out of view the longest go, until it is "
               "rtx.vramBudget.hysteresisPercent below that. Nothing that was in view in the last 10 seconds goes. Geometry that "
               "changes all the time, such as animated characters and particles, is not kept. Memory use then stays close to "
               "that limit in a long session, which is no leak: the memory report in the menu shows how much is only kept. "
               "Needs rtx.vramBudget.enable.");

  public:
    explicit OutOfViewMemory(DxvkDevice* device)
      : CommonDeviceObject(device) { }

    // Once per frame. demand holds what the driver reports against the lines of rtx.vramBudget.
    // isPressing tells that memory is short even without the objects that may go.
    void update(const OutOfViewBudget::Demand& demand, bool isPressing);
    // Instead of update while the budget is unknown. Nothing is kept then.
    void disable();

    // False when nothing may be kept. A cache then drops everything that is out of view, as it does without the option.
    bool isActive() const { return m_isActive; }
    bool isPressing() const { return m_isPressing; }
    OutOfViewBudget& budget() { return m_budget; }

    // The time by which objects age.
    uint64_t nowMs() const { return m_clock.now(); }
    static uint64_t steadyMs();

    // What the other caches may drop, which is free memory for this one.
    uint64_t dueBytesOfOthers(OutOfViewBudget::Kind kind) const { return m_budget.dueBytes() - m_budget.dueBytes(kind); }

    // What a cache dropped, and what of it was needed again within a minute.
    struct Counts {
      uint64_t drops = 0;
      uint64_t returns = 0;
      uint64_t returnedBytes = 0;
    };
    Counts counts() const;

    // Once per frame from the cache of this kind. nowMs is the clock of its list.
    template<typename Item, typename Key>
    void note(OutOfViewBudget::Kind kind, const LastUseList<Item>& list, const ReturnCounter<Key>& returns, uint64_t nowMs) {
      m_budget.setDue(kind, list.dueBytes(), list.oldestDueAgeMs(nowMs));
      m_counts[kind] = Counts { returns.drops(), returns.returns(), returns.returnedBytes() };
    }

  private:
    DerivedTextureClock m_clock;
    OutOfViewBudget m_budget;
    std::array<Counts, OutOfViewBudget::KindCount> m_counts;
    bool m_isActive = false;
    bool m_isPressing = false;
  };

}
