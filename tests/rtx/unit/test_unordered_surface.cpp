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
  Logger Logger::s_instance("test_unordered_surface.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    RtSurface::AlphaState solid() {
      RtSurface::AlphaState state;
      state.isFullyOpaque = true;
      return state;
    }

    void testSorting() {
      RtSurface surface;
      surface.alphaState = solid();
      require(!surface.isUnordered(false), "A solid surface is ordered.");
      require(!surface.isUnordered(true), "A solid surface of the player model is ordered.");

      surface.alphaState.isParticle = true;
      require(!surface.isUnordered(false), "An opaque particle is ordered.");
      surface.alphaState.isFullyOpaque = false;
      require(surface.isUnordered(false), "A particle that is not opaque is unordered.");

      surface.alphaState = solid();
      surface.alphaState.isDecal = true;
      require(surface.isUnordered(false), "A decal is unordered.");

      surface.alphaState = RtSurface::AlphaState();
      surface.alphaState.isBlendingDisabled = false;
      require(!surface.isUnordered(false), "Alpha blended geometry is ordered.");
      require(surface.isUnordered(true), "Alpha blended geometry of the player model is unordered.");
      surface.alphaState.emissiveBlend = true;
      require(surface.isUnordered(false), "A blend that adds light is unordered.");
    }

    void testSurfaceTurnsSolid() {
      // A surface that was a glow in one frame and is solid in the next goes back to the ordered TLAS.
      RtSurface surface;
      surface.alphaState.isBlendingDisabled = false;
      surface.alphaState.emissiveBlend = true;
      require(surface.isUnordered(false), "The glow is unordered.");
      surface.alphaState = solid();
      require(!surface.isUnordered(false), "The same surface is ordered once it is solid.");
    }
  }
}

int main() {
  try {
    dxvk::RtxOptionImpl::setInitialized(true);
    dxvk::testSorting();
    dxvk::testSurfaceTurnsSolid();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
