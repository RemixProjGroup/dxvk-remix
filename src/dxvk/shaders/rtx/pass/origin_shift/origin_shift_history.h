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

// The history pass of a render origin shift (rtx_origin_shift_history.cpp). It moves the render positions that a texture
// or a buffer keeps from the last frame.

#include "rtx/utility/shader_types.h"

#define ORIGIN_SHIFT_HISTORY_BINDING_POSITIONS 0

// The thread groups in a row of the buffer pass, below the smallest limit of a dispatch that Vulkan allows (65535).
#define ORIGIN_SHIFT_HISTORY_GROUPS_PER_ROW 4096
#define ORIGIN_SHIFT_HISTORY_GROUP_SIZE 256

struct OriginShiftHistoryArgs {
  // The previous origin minus the new one. Adding it to an old render position gives the new one.
  vec3 delta;
  // Buffer: the size of an element, in 16 byte units. Its position is at the start.
  uint stride;
  // Texture: its size in texels.
  uvec2 extent;
  // Buffer: the number of elements.
  uint count;
  uint pad;
};
