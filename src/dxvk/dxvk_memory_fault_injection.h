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

#include "dxvk_memory.h"
#include "rtx_render/rtx_option.h"

namespace dxvk {

  // Makes video memory run out on purpose, to test how the runtime handles it.
  struct DxvkMemoryFaultInjection {
    // Returns true when an allocation of this category has to fail. Logs the first refusals.
    static bool shouldFail(DxvkMemoryStats::Category category, VkDeviceSize size);

    // Returns true when this attempt of a queue submit has to fail for lack of memory. The first attempt is 0.
    static bool shouldFailSubmit(uint32_t attempt);

    // Returns the budget of a heap, lowered to deviceLocalHeapLimitMB on a device-local heap.
    // A budget of 0 means that the heap has no limit.
    static VkDeviceSize limitBudget(VkDeviceSize budget, VkMemoryHeapFlags heapFlags);

    RTX_OPTION_FLAG("rtx.memory.faultInjection", uint32_t, failCategoryMask, 0, RtxOptionFlags::NoSave,
                    "Makes allocations of the selected kinds of memory fail, to test how the runtime handles it. Expect missing objects or a crash. "
                    "A bit mask, where bit N selects kind N. 1: game buffers, 2: game textures, 3: replacement geometry, 4: Remix buffers, "
                    "5: acceleration structures, 6: opacity micromaps, 7: material textures, 8: render targets, 9: scene geometry. 0 turns it off.");
    RTX_OPTION_FLAG("rtx.memory.faultInjection", uint32_t, failAfterCount, 0, RtxOptionFlags::NoSave,
                    "How many allocations of the selected kinds succeed before they start to fail. The count starts again when rtx.memory.faultInjection.failCategoryMask is set to 0.");
    RTX_OPTION_ARGS("rtx.memory.faultInjection", float, failProbability, 1.0f,
                    "The share of the allocations of the selected kinds that fail, from 0 to 1.",
                    args.minValue = 0.0f, args.maxValue = 1.0f, args.flags = RtxOptionFlags::NoSave);
    RTX_OPTION_FLAG("rtx.memory.faultInjection", bool, systemMemoryHasRoom, false, RtxOptionFlags::NoSave,
                    "Lets the allocations that fail go to system memory where the runtime allows that, as when only video memory is full. "
                    "When this is off, they fail as if both were full.");
    RTX_OPTION_FLAG("rtx.memory.faultInjection", uint32_t, deviceLocalHeapLimitMB, 0, RtxOptionFlags::NoSave,
                    "Uses at most this much video memory, in MB, to see how the runtime behaves on a graphics card with less. 0 turns the limit off. "
                    "Set it before the game starts, because memory that is already in use is not given back.");
    RTX_OPTION_FLAG("rtx.memory.faultInjection", uint32_t, failSubmitCount, 0, RtxOptionFlags::NoSave,
                    "Makes every 1000th handover of work to the graphics card fail this many times in a row for lack of memory. "
                    "Up to 20 the game stutters and goes on. With more it ends with a message that says that memory ran out. 0 turns it off.");
  };

}
