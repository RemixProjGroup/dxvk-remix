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

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_materials.h"

namespace dxvk {
  Logger Logger::s_instance("test_rendered_picture.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    void testIdentityOfRenderedPictures() {
      constexpr XXH64_hash_t kDescription = 0x1234u;
      constexpr XXH64_hash_t kOtherDescription = 0x5678u;

      LegacyMaterialData plain;
      plain.updateCachedHash();
      require(!plain.showsRenderedPicture(), "A material shows a rendered picture only when the frontend says so.");
      require(plain.getHash() == plain.getColorTexture().getImageHash(), "A plain material is named by its color texture.");

      LegacyMaterialData first;
      first.setRenderedPicture(kDescription);
      first.updateCachedHash();
      require(first.showsRenderedPicture(), "The mark must be readable.");
      require(first.getHash() == kDescription, "A rendered picture is named by its target's description.");

      // The next frame's target is another one of the same description.
      LegacyMaterialData second;
      second.setRenderedPicture(kDescription);
      second.updateCachedHash();
      require(second.getHash() == first.getHash(), "A new target of the same description must keep the material's name.");

      LegacyMaterialData other;
      other.setRenderedPicture(kOtherDescription);
      other.updateCachedHash();
      require(other.getHash() != first.getHash(), "Targets of different descriptions must not share a name.");

      const LegacyMaterialData copy = first;
      require(copy.showsRenderedPicture() && copy.getHash() == first.getHash(), "A copied draw keeps the mark.");
    }
  }
}

int main() {
  try {
    dxvk::RtxOptionImpl::setInitialized(true);
    dxvk::testIdentityOfRenderedPictures();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
