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
#include <vector>

namespace dxvk {

  // The API meshes and materials that were registered, refreshed or destroyed, for readers that look at different times
  // or not at all. Each reader sees every change once.
  //
  // Not thread safe. No runtime dependencies, so its unit test runs without a device
  // (tests/rtx/unit/test_changed_assets.cpp).
  class ChangedAssets {
  public:
    enum class Reader : uint32_t {
      RetainedScene,
      RetainedReplay,  // Does not look while the host has no retained instances.
      Count
    };

    // For a reader that did not look for this many changes, everything counts as changed.
    static constexpr size_t kMaxUnread = 65536;

    void note(uint64_t handle) {
      for (Unread& unread : m_unread) {
        if (unread.handles.size() >= kMaxUnread) {
          unread.handles.clear();
          unread.isEverything = true;
        }
        if (!unread.isEverything) {
          unread.handles.push_back(handle);
        }
      }
    }

    // Moves what changed since this reader's last call into out.
    // Returns false when everything counts as changed. Out is empty then.
    bool take(Reader reader, std::vector<uint64_t>& out) {
      Unread& unread = m_unread[static_cast<uint32_t>(reader)];
      out.clear();
      out.swap(unread.handles);
      const bool isListed = !unread.isEverything;
      unread.isEverything = false;
      return isListed;
    }

  private:
    struct Unread {
      std::vector<uint64_t> handles;
      bool isEverything = false;
    };

    std::array<Unread, static_cast<size_t>(Reader::Count)> m_unread;
  };

}
