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
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace bridge_util {

  // The server's objects of one kind by the handles the client gives them. The client counts its handles up and a frame
  // names the same few thousand objects over and over, so a table indexed by the low bits of the handle answers most
  // lookups. A walk through the map costs several cache misses when a game keeps a hundred thousand objects.
  // Only one thread may use an instance, also for lookups.
  template<typename T, size_t kSlots>
  class ObjectTable {
    static_assert(kSlots != 0 && (kSlots & (kSlots - 1)) == 0, "The number of slots must be a power of two.");

  public:
    // The object of a handle, or null when there is none. A miss inserts nothing.
    T* find(uint32_t handle) {
      Slot& slot = m_slots[handle & (kSlots - 1)];
      if (slot.pObject != nullptr && slot.handle == handle) {
        return slot.pObject;
      }
      const auto it = m_objects.find(handle);
      if (it == m_objects.end()) {
        return nullptr;
      }
      slot = { handle, it->second };
      return it->second;
    }

    // For assigning the object of a handle. The reference is only valid for that assignment.
    T*& operator[](uint32_t handle) {
      forget(handle);
      return m_objects[handle];
    }

    void erase(uint32_t handle) {
      forget(handle);
      m_objects.erase(handle);
    }

    bool empty() const {
      return m_objects.empty();
    }

    size_t size() const {
      return m_objects.size();
    }

    auto begin() const {
      return m_objects.begin();
    }

    auto end() const {
      return m_objects.end();
    }

  private:
    struct Slot {
      uint32_t handle = 0;
      T* pObject = nullptr;
    };

    void forget(uint32_t handle) {
      Slot& slot = m_slots[handle & (kSlots - 1)];
      if (slot.handle == handle) {
        slot = {};
      }
    }

    std::unordered_map<uint32_t, T*> m_objects;
    std::array<Slot, kSlots> m_slots = {};
  };
}
