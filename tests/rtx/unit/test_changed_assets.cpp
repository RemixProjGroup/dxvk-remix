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
// Every reader of ChangedAssets sees every change once, whatever the other readers do.

#include <cstdio>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_changed_assets.h"

namespace {
  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  using dxvk::ChangedAssets;
  using Handles = std::vector<uint64_t>;

  void testReaders() {
    ChangedAssets changes;
    Handles out { 99 };
    expect(changes.take(ChangedAssets::Reader::RetainedScene, out) && out.empty(), "nothing changed at first");
    changes.note(1);
    changes.note(2);
    expect(changes.take(ChangedAssets::Reader::RetainedScene, out) && out == Handles({ 1, 2 }), "a reader gets the changes in order");
    expect(changes.take(ChangedAssets::Reader::RetainedScene, out) && out.empty(), "a reader gets a change only once");
    changes.note(3);
    expect(changes.take(ChangedAssets::Reader::RetainedScene, out) && out == Handles({ 3 }),
           "a reader that never looks does not bring back old changes for another");
    expect(changes.take(ChangedAssets::Reader::RetainedReplay, out) && out == Handles({ 1, 2, 3 }), "the other reader still gets all of them");
  }

  void testOverflow() {
    ChangedAssets changes;
    Handles out;
    for (uint64_t handle = 0; handle < ChangedAssets::kMaxUnread; ++handle) {
      changes.note(handle);
    }
    expect(changes.take(ChangedAssets::Reader::RetainedScene, out) && out.size() == ChangedAssets::kMaxUnread, "as many changes as allowed are listed");
    changes.note(7);
    changes.note(8);
    expect(changes.take(ChangedAssets::Reader::RetainedScene, out) && out == Handles({ 7, 8 }), "a reader that looks in time never overflows");
    expect(!changes.take(ChangedAssets::Reader::RetainedReplay, out) && out.empty(), "one that does not look is told that everything changed");
    expect(changes.take(ChangedAssets::Reader::RetainedReplay, out) && out.empty(), "it is told so once");
    changes.note(9);
    expect(changes.take(ChangedAssets::Reader::RetainedReplay, out) && out == Handles({ 9 }), "later changes are listed again");
  }
}

int main() {
  testReaders();
  testOverflow();
  if (g_failures == 0) {
    std::printf("test_changed_assets: all tests passed\n");
  }
  return g_failures == 0 ? 0 : 1;
}
