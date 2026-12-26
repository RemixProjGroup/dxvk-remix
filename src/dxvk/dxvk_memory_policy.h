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
#include <vector>

// Allocator pieces without Vulkan dependencies, shared by DxvkMemoryAllocator and its unit test
// (tests/rtx/unit/test_memory_block_reuse.cpp).

namespace dxvk::memory_policy {

  // Free slices smaller than this rarely take a scene-content allocation, so they do not count as
  // headroom (FreeList::usableBytes).
  constexpr uint64_t kUsableFreeSliceBytes = uint64_t(1) << 20;

  // Device memory left for allocations of their own is half of maxMemoryAllocationCount.
  // Past that, large allocations go into chunks.
  inline bool allocatesOwnMemory(uint64_t size, uint64_t ownMemoryMinSize, uint32_t liveAllocations, uint32_t maxAllocations) {
    return ownMemoryMinSize != 0 && size >= ownMemoryMinSize && liveAllocations < maxAllocations / 2;
  }

  // The sub-allocator of one chunk: a best-fit free list whose freed ranges merge with their neighbours.
  class FreeList {
  public:
    static constexpr uint64_t kInvalid = ~uint64_t(0);

    explicit FreeList(uint64_t size)
    : m_size(size), m_freeBytes(size) {
      m_slices.push_back({ 0, size });
    }

    // Returns the aligned offset, and the aligned length in allocLength.
    // Returns kInvalid when no slice holds the allocation.
    uint64_t alloc(uint64_t size, uint64_t align, uint64_t& allocLength) {
      if (m_slices.empty() || m_freeBytes < size) {
        return kInvalid;
      }

      // Large free ranges stay whole, so freed regions can merge until the chunk empties.
      auto best = m_slices.end();
      for (auto slice = m_slices.begin(); slice != m_slices.end(); slice++) {
        const uint64_t start = alignUp(slice->offset, align);
        const uint64_t end = alignUp(start + size, align);
        if (end > slice->offset + slice->length) {
          continue;
        }
        if (best == m_slices.end() || slice->length < best->length) {
          best = slice;
          if (slice->length == size) {
            break;
          }
        }
      }
      if (best == m_slices.end()) {
        return kInvalid;
      }

      const uint64_t sliceStart = best->offset;
      const uint64_t sliceEnd = best->offset + best->length;
      const uint64_t allocStart = alignUp(sliceStart, align);
      const uint64_t allocEnd = alignUp(allocStart + size, align);

      m_slices.erase(best);
      if (allocStart != sliceStart) {
        m_slices.push_back({ sliceStart, allocStart - sliceStart });
      }
      if (allocEnd != sliceEnd) {
        m_slices.push_back({ allocEnd, sliceEnd - allocEnd });
      }
      m_freeBytes -= allocEnd - allocStart;
      allocLength = allocEnd - allocStart;
      return allocStart;
    }

    void free(uint64_t offset, uint64_t length) {
      m_freeBytes += length;
      auto curr = m_slices.begin();
      while (curr != m_slices.end()) {
        if (curr->offset == offset + length) {
          length += curr->length;
          curr = m_slices.erase(curr);
        } else if (curr->offset + curr->length == offset) {
          offset -= curr->length;
          length += curr->length;
          curr = m_slices.erase(curr);
        } else {
          curr++;
        }
      }
      m_slices.push_back({ offset, length });
    }

    uint64_t size() const { return m_size; }
    uint64_t freeBytes() const { return m_freeBytes; }
    bool isEmpty() const { return m_freeBytes == m_size; }

    uint64_t largestSlice() const {
      uint64_t largest = 0;
      for (const Slice& slice : m_slices) {
        largest = std::max(largest, slice.length);
      }
      return largest;
    }

    // Free bytes in slices of at least minSlice bytes.
    uint64_t usableBytes(uint64_t minSlice) const {
      uint64_t usable = 0;
      for (const Slice& slice : m_slices) {
        usable += slice.length >= minSlice ? slice.length : 0;
      }
      return usable;
    }

  private:
    struct Slice {
      uint64_t offset;
      uint64_t length;
    };

    static uint64_t alignUp(uint64_t value, uint64_t align) {
      return align > 1 ? (value + align - 1) & ~(align - 1) : value;
    }

    uint64_t m_size;
    uint64_t m_freeBytes;
    std::vector<Slice> m_slices;
  };

}
