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

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dxvk {
  // Counts the instance materials that use each slot of the texture cache.
  // A used slot holds the texture that its last retain found there, so that texture counts as used until the slot is free.
  // The cache can give a slot to another texture while instances still use it, for example when a host destroys a texture
  // it draws with. The releases of those instances then never count against the new texture.
  // TextureHandle is a pointer or smart pointer. A null handle is a slot whose texture needs no tracking.
  template<typename TextureHandle>
  class TextureSlotUses {
  public:
    // hold(texture) is called when a slot starts to hold a texture, and letGo(texture) when it stops.
    template<typename Hold, typename LetGo>
    void retain(uint32_t slot, const TextureHandle& texture, Hold&& hold, LetGo&& letGo) {
      if (slot >= m_slots.size()) {
        m_slots.resize(size_t(slot) + 1);
      }
      Slot& entry = m_slots[slot];
      ++entry.uses;
      if (entry.texture == texture) {
        return;
      }
      const TextureHandle previous = entry.texture;
      entry.texture = texture;
      if (entry.texture != nullptr) {
        hold(entry.texture);
      }
      if (previous != nullptr) {
        letGo(previous);
      }
    }

    // Returns false when nothing uses the slot, which is a release without a retain.
    template<typename LetGo>
    bool release(uint32_t slot, LetGo&& letGo) {
      if (uses(slot) == 0) {
        return false;
      }
      Slot& entry = m_slots[slot];
      if (--entry.uses == 0) {
        letGoOf(entry, letGo);
      }
      return true;
    }

    uint32_t uses(uint32_t slot) const {
      return slot < m_slots.size() ? m_slots[slot].uses : 0;
    }

    // For an emptied cache whose instances still exist. Their uses stay counted until they release them.
    template<typename LetGo>
    void letGoOfTextures(LetGo&& letGo) {
      for (Slot& entry : m_slots) {
        letGoOf(entry, letGo);
      }
    }

    // For when no instance exists any more.
    template<typename LetGo>
    void reset(LetGo&& letGo) {
      letGoOfTextures(letGo);
      m_slots.clear();
    }

  private:
    struct Slot {
      uint32_t uses = 0;
      TextureHandle texture = nullptr;
    };

    template<typename LetGo>
    static void letGoOf(Slot& entry, LetGo& letGo) {
      const TextureHandle texture = entry.texture;
      entry.texture = nullptr;
      if (texture != nullptr) {
        letGo(texture);
      }
    }

    std::vector<Slot> m_slots;
  };
} // namespace dxvk
