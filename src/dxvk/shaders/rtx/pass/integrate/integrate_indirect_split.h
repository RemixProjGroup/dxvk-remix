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

// The pixel list of the split SHaRC query (rtx.integrateIndirect.splitSharcQuery, documentation/SharcRadianceCache.md),
// shared by the shaders, the host and the unit test.
//
// The cache pass finishes the paths that end at the sky or in the cache at the first surface they meet. It writes nothing
// for any other pixel and adds it to this list. The query kernel then starts over for the listed pixels only.

#include "rtx/utility/shader_types.h"

#ifdef __cplusplus
#define INDIRECT_SPLIT_INLINE inline
#else
#define INDIRECT_SPLIT_INLINE
#endif

// The threads of a group of the query kernel. A launch over the list uses groups along x only, and neighboring lanes take
// neighboring entries.
#define INDIRECT_SPLIT_GROUP_SIZE_X 16u
#define INDIRECT_SPLIT_GROUP_SIZE_Y 8u
#define INDIRECT_SPLIT_GROUP_SIZE   (INDIRECT_SPLIT_GROUP_SIZE_X * INDIRECT_SPLIT_GROUP_SIZE_Y)

// The list starts with the arguments of the indirect dispatch over it and its number of entries. An entry holds
// a pixel, x in the low and y in the high 16 bits.
#define INDIRECT_SPLIT_LIST_GROUPS_X    0u
#define INDIRECT_SPLIT_LIST_GROUPS_Y    1u
#define INDIRECT_SPLIT_LIST_GROUPS_Z    2u
#define INDIRECT_SPLIT_LIST_COUNT       3u
#define INDIRECT_SPLIT_LIST_HEADER_SIZE 4u

struct IndirectSplitArgs
{
  // 1 for the query kernel's launch over the list, 0 for its launch over all pixels.
  uint launchOverList;
};

// The dwords a list for this many pixels takes.
INDIRECT_SPLIT_INLINE uint indirectSplitListSize(uint pixelCount)
{
  return INDIRECT_SPLIT_LIST_HEADER_SIZE + pixelCount;
}

// The groups that a launch over this many entries needs. The cache pass reaches the same number
// by adding a group for every entry that indirectSplitEntryStartsGroup selects.
INDIRECT_SPLIT_INLINE uint indirectSplitGroupCount(uint entryCount)
{
  return (entryCount + INDIRECT_SPLIT_GROUP_SIZE - 1u) / INDIRECT_SPLIT_GROUP_SIZE;
}

INDIRECT_SPLIT_INLINE bool indirectSplitEntryStartsGroup(uint entryIndex)
{
  return entryIndex % INDIRECT_SPLIT_GROUP_SIZE == 0u;
}

// The list entry a thread of a launch over the list takes, from its dispatch thread ID.
INDIRECT_SPLIT_INLINE uint indirectSplitEntryIndex(uint threadX, uint threadY)
{
  return (threadX / INDIRECT_SPLIT_GROUP_SIZE_X) * INDIRECT_SPLIT_GROUP_SIZE +
         threadY * INDIRECT_SPLIT_GROUP_SIZE_X + threadX % INDIRECT_SPLIT_GROUP_SIZE_X;
}

INDIRECT_SPLIT_INLINE uint indirectSplitPackPixel(uint x, uint y)
{
  return x | (y << 16);
}

INDIRECT_SPLIT_INLINE uint indirectSplitPixelX(uint entry)
{
  return entry & 0xFFFFu;
}

INDIRECT_SPLIT_INLINE uint indirectSplitPixelY(uint entry)
{
  return entry >> 16;
}
