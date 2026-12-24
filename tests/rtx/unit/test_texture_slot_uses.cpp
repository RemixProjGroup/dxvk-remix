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
#include <iostream>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_texture_slot_uses.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_texture_slot_uses.log");
}

namespace {
  struct Texture {
    int holds = 0;
  };

  using Uses = dxvk::TextureSlotUses<Texture*>;

  const auto hold = [](Texture* texture) { ++texture->holds; };
  const auto letGo = [](Texture* texture) { --texture->holds; };

  void check(bool condition, const char* message) {
    if (!condition) {
      throw dxvk::DxvkError(message);
    }
  }

  void testHoldsWhileUsed() {
    Uses uses;
    Texture a;
    uses.retain(3, &a, hold, letGo);
    uses.retain(3, &a, hold, letGo);
    check(uses.uses(3) == 2 && a.holds == 1, "a slot holds its texture once");
    check(uses.release(3, letGo) && a.holds == 1, "a slot in use holds its texture");
    check(uses.release(3, letGo) && a.holds == 0 && uses.uses(3) == 0, "a free slot holds nothing");
  }

  void testTwoSlotsOfOneTexture() {
    Uses uses;
    Texture a;
    uses.retain(0, &a, hold, letGo);
    uses.retain(1, &a, hold, letGo);
    uses.release(0, letGo);
    check(a.holds == 1, "the other slot still holds the texture");
    uses.release(1, letGo);
    check(a.holds == 0, "no slot holds the texture");
  }

  void testSlotGivenToAnotherTexture() {
    Uses uses;
    Texture replacement;
    // Three instances draw with an untracked texture that the host then destroys. Its slot goes to the replacement texture.
    for (int i = 0; i < 3; ++i) {
      uses.retain(26, nullptr, hold, letGo);
    }
    uses.retain(26, &replacement, hold, letGo);
    for (int i = 0; i < 3; ++i) {
      check(uses.release(26, letGo), "the old instances release what they retained");
      check(replacement.holds == 1, "the releases of the old instances do not count against the new texture");
    }
    check(uses.release(26, letGo) && replacement.holds == 0, "the last user lets go of the new texture");
  }

  void testTrackedTextureReplaced() {
    Uses uses;
    Texture a;
    Texture b;
    uses.retain(0, &a, hold, letGo);
    uses.retain(0, &b, hold, letGo);
    check(a.holds == 0 && b.holds == 1, "the slot holds the texture of its last retain");
    uses.release(0, letGo);
    uses.release(0, letGo);
    check(a.holds == 0 && b.holds == 0, "both textures are free");
  }

  void testClearedCacheWithLiveInstances() {
    Uses uses;
    Texture a;
    Texture b;
    uses.retain(5, &a, hold, letGo);
    uses.letGoOfTextures(letGo);
    check(a.holds == 0 && uses.uses(5) == 1, "the texture goes, the use stays counted");
    uses.retain(5, &b, hold, letGo);
    check(uses.release(5, letGo) && b.holds == 1, "the old instance's release leaves the new texture in use");
    check(uses.release(5, letGo) && b.holds == 0, "the new instance's release frees it");
  }

  void testReleaseWithoutRetain() {
    Uses uses;
    Texture a;
    check(!uses.release(7, letGo), "a slot that was never used");
    uses.retain(7, &a, hold, letGo);
    uses.release(7, letGo);
    check(!uses.release(7, letGo) && a.holds == 0, "a slot that is free again");
  }

  void testReset() {
    Uses uses;
    Texture a;
    uses.retain(1, &a, hold, letGo);
    uses.reset(letGo);
    check(a.holds == 0 && uses.uses(1) == 0, "nothing is held or counted after a reset");
  }
}

int main() {
  try {
    testHoldsWhileUsed();
    testTwoSlotsOfOneTexture();
    testSlotGivenToAnotherTexture();
    testTrackedTextureReplaced();
    testClearedCacheWithLiveInstances();
    testReleaseWithoutRetain();
    testReset();
  } catch (const dxvk::DxvkError& error) {
    std::cerr << error.message() << std::endl;
    return -1;
  }
  return 0;
}
