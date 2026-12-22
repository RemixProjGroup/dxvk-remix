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
// The lifetime contract of a replacement instance (DrawCallTracker::keepReplacementInstance): an instance its draw
// marked seen in the current frame stays, an unmarked one is collected in the same frame, before the TLAS build, and
// anti-culling keeps an unseen one only when it is stable, out of view and not exempt. SceneManager::submitExternalDraw
// marks every API draw's instance, replaced ones included.

#include <cstdio>

#include "rtx_render/rtx_draw_call_tracker.h"
#include "rtx_render/rtx_option_layer.h"
#include "rtx_render/rtx_types.h"
#include "rtx_render/translator/rtx_translator_lifetime.h"

struct remixapi_Interface;

namespace dxvk {
  Logger Logger::s_instance("", LogLevel::None);

  // MSVC's linker can take an option's inline definition from rtx_remix_api.cpp.obj in libdxvk, which references
  // this function. Its real definition is in the API frontend, which only the d3d9 DLL links, and this test never
  // calls it.
  namespace remix_api {
    void fillDeviceEntries(remixapi_Interface&) { }
  }

  namespace {
    int g_failures = 0;

    void expect(bool condition, const char* what) {
      if (!condition) {
        std::printf("FAILED: %s\n", what);
        ++g_failures;
      }
    }

    // Every object is out of view, so anti-culling would keep any stable, non-exempt object.
    bool nothingInView(void*, const AxisAlignedBoundingBox&, const Matrix4&) {
      return false;
    }

    translator::LifetimeFrame makeFrame(uint32_t currentFrame) {
      translator::LifetimeFrame frame;
      frame.intersectsFrustum = &nothingInView;
      frame.currentFrame = currentFrame;
      frame.framesToKeepObjects = 1;
      frame.framesToKeepLights = 100;
      frame.objectAntiCulling = true;
      frame.lightAntiCulling = true;
      frame.antiCullingSupported = true;
      return frame;
    }

    constexpr uint32_t kCreated = 100;

    // An instance created at kCreated with a valid object-space box, as drawReplacements leaves it. Its drift flags are
    // clear, as a draw of a still object leaves them, because one that moved when last seen is never anti-culled.
    struct TestInstance {
      ReplacementInstance ri { ReplacementInstance::LookupKey {}, 1, kCreated };

      TestInstance() {
        ri.geometryBoundingBox = AxisAlignedBoundingBox { Vector3(-0.5f, -0.5f, -0.5f), Vector3(0.5f, 0.5f, 0.5f) };
        ri.dirtyFlags.clrAll();
      }

      bool kept(uint32_t frame) const {
        return DrawCallTracker::keepReplacementInstance(ri, makeFrame(frame));
      }
    };

    void run() {
      RtxOptionLayer::initializeSystemLayers();
      RtxOptionImpl::setInitialized(true);

      {
        TestInstance t;
        expect(!t.kept(kCreated), "an instance its draw did not mark seen is collected in the frame it was drawn");
      }
      {
        TestInstance t;
        t.ri.frameLastSeen = kCreated;
        expect(t.kept(kCreated), "an instance marked seen this frame stays");
        expect(!t.kept(kCreated + 1), "an instance seen only in its first frame is not stable, so it is collected");
      }
      {
        TestInstance t;
        t.ri.frameLastSeen = kCreated + 5;
        expect(t.kept(kCreated + 6), "a stable instance out of view is kept by anti-culling");

        t.ri.hostInstancedReplacement = true;
        expect(t.kept(kCreated + 5), "a host-instanced replaced draw marked seen this frame stays");
        expect(!t.kept(kCreated + 6), "a host-instanced replaced draw is never kept by anti-culling");
        t.ri.hostInstancedReplacement = false;

        t.ri.isSkinned = true;
        expect(!t.kept(kCreated + 6), "a skinned instance is never kept by anti-culling");
        t.ri.isSkinned = false;

        CategoryFlags categories(0);
        categories.set(InstanceCategories::IgnoreAntiCulling);
        t.ri.categoryFlags = categories.raw();
        expect(!t.kept(kCreated + 6), "an instance tagged IgnoreAntiCulling is never kept by anti-culling");
        t.ri.categoryFlags = 0;

        t.ri.newGeometryEveryFrame = true;
        expect(!t.kept(kCreated + 6), "an instance with new geometry every frame is collected once a frame misses it");
      }
    }
  }
}

int main() {
  dxvk::run();
  if (dxvk::g_failures != 0) {
    std::printf("test_replacement_instance_lifetime: %d FAILED\n", dxvk::g_failures);
    return 1;
  }
  std::printf("test_replacement_instance_lifetime: PASS\n");
  return 0;
}
