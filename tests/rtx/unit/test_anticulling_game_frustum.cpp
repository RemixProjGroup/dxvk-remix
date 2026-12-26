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
// Anti-culling with the free camera (docs/anticulling-rewrite.md): the gate, the kept-cut rule, and the lifetime
// policy judging objects against the game camera's frustum while a free camera looks elsewhere.

#include <cmath>
#include <cstdio>

#include "../../test_utils.h"

#include "rtx_render/rtx_anti_culling_view.h"
#include "rtx_render/translator/rtx_translator_lifetime.h"

struct remixapi_Interface;

namespace dxvk {
  Logger Logger::s_instance("test_anticulling_game_frustum.log");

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

    // A camera at origin looking down +z with a 90 degree frustum and no far plane, in world space.
    struct TestCamera {
      Vector3 position;

      bool sees(const Vector3& worldPoint) const {
        const Vector3 p = worldPoint - position;
        return p.z > 0.f && std::abs(p.x) <= p.z && std::abs(p.y) <= p.z;
      }
    };

    // The policy's frustum test as the runtime wires it: always the game camera, never the free camera.
    bool gameFrustumTest(void* source, const AxisAlignedBoundingBox& bounds, const Matrix4& objectToWorld) {
      const TestCamera& game = *static_cast<const TestCamera*>(source);
      const Vector3 center = (objectToWorld * Vector4(bounds.getCentroid(), 1.f)).xyz();
      return game.sees(center);
    }

    Matrix4 translation(const Vector3& t) {
      Matrix4 m;
      m[3] = Vector4(t, 1.f);
      return m;
    }

    translator::LifetimeFrame makeFrame(TestCamera& game, bool freeCameraOn, bool enableWithFreeCamera) {
      translator::LifetimeFrame frame;
      frame.intersectsFrustum = &gameFrustumTest;
      frame.frustumSource = &game;
      frame.currentFrame = 100;
      frame.framesToKeepObjects = 1;
      frame.framesToKeepLights = 1000;
      frame.objectAntiCulling = anti_culling::active(true, freeCameraOn, enableWithFreeCamera);
      frame.lightAntiCulling = anti_culling::active(true, freeCameraOn, enableWithFreeCamera);
      frame.antiCullingSupported = true;
      return frame;
    }

    translator::UnseenObject makeObject(const AxisAlignedBoundingBox& bounds, const Matrix4& objectToWorld) {
      translator::UnseenObject object;
      object.frameCreated = 10;
      object.frameLastSeen = 90;
      object.geometryBounds = &bounds;
      object.objectToWorld = &objectToWorld;
      return object;
    }

    void testGate() {
      expect(!anti_culling::active(false, false, true), "disabled anti-culling stays off");
      expect(!anti_culling::active(false, true, true), "disabled anti-culling stays off with the free camera");
      expect(anti_culling::active(true, false, false), "the normal camera ignores enableWithFreeCamera (off)");
      expect(anti_culling::active(true, false, true), "the normal camera ignores enableWithFreeCamera (on)");
      expect(anti_culling::active(true, true, true), "anti-culling stays on with the free camera when allowed");
      expect(!anti_culling::active(true, true, false), "anti-culling stops with the free camera when not allowed");
    }

    void testKeptCut() {
      // The normal camera: only the camera's own cut counts. The game-jump input is ignored without the free camera.
      expect(anti_culling::armKeptCut(true, false, true, true, false, false), "a camera cut arms");
      expect(!anti_culling::armKeptCut(false, false, true, true, false, false), "no camera cut, no free camera: no arm");
      expect(!anti_culling::armKeptCut(true, false, true, true, true, false), "a teleport never arms");
      expect(!anti_culling::armKeptCut(true, false, true, true, false, true), "a returned camera never arms");

      // The free camera: the camera reports no cut, the game camera's jump arms it.
      expect(anti_culling::armKeptCut(false, true, true, true, false, false), "a game camera jump arms with the free camera");
      expect(!anti_culling::armKeptCut(false, true, true, false, false, false), "free camera movement alone never arms");
      expect(!anti_culling::armKeptCut(false, true, false, true, false, false), "no game-jump cut when the option is off");
      expect(!anti_culling::armKeptCut(false, true, true, true, true, false), "a teleport never arms with the free camera");
      expect(!anti_culling::armKeptCut(false, true, true, true, false, true), "a returned game camera never arms");
    }

    void testPolicyFollowsGameCamera() {
      // The frame carries only the game camera. A free camera looking at the object behind the game camera
      // must not change the result, so the results are the same with it off and on.
      TestCamera game{ Vector3(0.f, 0.f, 0.f) };

      AxisAlignedBoundingBox bounds;
      bounds.minPos = Vector3(-0.5f);
      bounds.maxPos = Vector3(0.5f);

      const Matrix4 behindGame = translation(Vector3(0.f, 0.f, -20.f));   // Outside the game frustum.
      const Matrix4 inFrontOfGame = translation(Vector3(0.f, 0.f, 20.f)); // Inside the game frustum.

      for (const bool freeCameraOn : { false, true }) {
        const translator::LifetimeFrame frame = makeFrame(game, freeCameraOn, true);
        const translator::UnseenObject behind = makeObject(bounds, behindGame);
        const translator::UnseenObject inFront = makeObject(bounds, inFrontOfGame);
        expect(translator::LifetimePolicy::isStale(behind, frame), "the object is stale");
        expect(translator::LifetimePolicy::keepUnseen(behind, frame), "an object outside the game frustum is kept");
        expect(!translator::LifetimePolicy::keepUnseen(inFront, frame),
               "an object inside the game frustum the game stopped drawing is collected");
      }

      // The option off with the free camera on: nothing is kept.
      {
        const translator::LifetimeFrame frame = makeFrame(game, true, false);
        const translator::UnseenObject behind = makeObject(bounds, behindGame);
        expect(!translator::LifetimePolicy::keepUnseen(behind, frame), "nothing is kept when the option is off");
      }

      // The game camera moves: the kept set follows it, whatever the free camera does.
      {
        TestCamera turned{ Vector3(0.f, 0.f, -40.f) };  // Now sees the object at z = -20.
        const translator::LifetimeFrame frame = makeFrame(turned, true, true);
        const translator::UnseenObject behind = makeObject(bounds, behindGame);
        expect(!translator::LifetimePolicy::keepUnseen(behind, frame), "an object the moved game camera sees is collected");
      }
    }

    // A captured draw's own transform is the identity. Its vertex shader holds the place.
    void testVertexPlacement() {
      TestCamera game{ Vector3(100.f, 0.f, 0.f) };
      AxisAlignedBoundingBox bounds;
      bounds.minPos = Vector3(-0.5f);
      bounds.maxPos = Vector3(0.5f);
      const Matrix4 identity;
      const Matrix4 inFrontOfGame = translation(Vector3(100.f, 0.f, 20.f));
      const Matrix4 behindGame = translation(Vector3(100.f, 0.f, -20.f));
      const translator::LifetimeFrame frame = makeFrame(game, false, true);

      translator::UnseenObject object = makeObject(bounds, identity);
      object.vertexPlacement = &inFrontOfGame;
      expect(!translator::LifetimePolicy::keepUnseen(object, frame), "a captured object in view is collected");
      object.vertexPlacement = &behindGame;
      expect(translator::LifetimePolicy::keepUnseen(object, frame), "a captured object outside the game frustum is kept");

      const Matrix4 moved = translation(Vector3(0.f, 0.f, 40.f));
      object.objectToWorld = &moved;
      expect(!translator::LifetimePolicy::keepUnseen(object, frame), "the object's own transform moves its placed box");

      object.objectToWorld = &identity;
      object.severalPlaces = true;
      expect(!translator::LifetimePolicy::keepUnseen(object, frame), "a mesh drawn at several places is never kept");
    }

    void testExemptions() {
      TestCamera game{ Vector3(0.f, 0.f, 0.f) };
      AxisAlignedBoundingBox bounds;
      bounds.minPos = Vector3(-0.5f);
      bounds.maxPos = Vector3(0.5f);
      const Matrix4 behindGame = translation(Vector3(0.f, 0.f, -20.f));
      const translator::LifetimeFrame frame = makeFrame(game, true, true);

      translator::UnseenObject object = makeObject(bounds, behindGame);
      object.skinned = true;
      expect(!translator::LifetimePolicy::keepUnseen(object, frame), "skinned objects are never kept");

      object = makeObject(bounds, behindGame);
      object.categories = 1u << static_cast<uint32_t>(InstanceCategories::IgnoreAntiCulling);
      expect(!translator::LifetimePolicy::keepUnseen(object, frame), "IgnoreAntiCulling objects are never kept");

      object = makeObject(bounds, behindGame);
      object.categories = 1u << static_cast<uint32_t>(InstanceCategories::ThirdPersonPlayerModel);
      expect(!translator::LifetimePolicy::keepUnseen(object, frame), "the player model is never kept");

      object = makeObject(bounds, behindGame);
      object.wasMovingWhenLastSeen = true;
      expect(!translator::LifetimePolicy::keepUnseen(object, frame), "objects moving when last seen are never kept");

      object = makeObject(bounds, behindGame);
      object.frameLastSeen = object.frameCreated;
      expect(!translator::LifetimePolicy::keepUnseen(object, frame), "objects never matched after creation are never kept");

      object = makeObject(bounds, behindGame);
      translator::LifetimeFrame capped = frame;
      capped.forceCollect = true;
      expect(!translator::LifetimePolicy::keepUnseen(object, capped), "nothing is kept above the object cap");

      translator::LifetimeFrame unsupported = frame;
      unsupported.antiCullingSupported = false;
      expect(!translator::LifetimePolicy::keepUnseen(object, unsupported), "nothing is kept without a game view matrix");

      translator::LifetimeFrame afterCut = frame;
      afterCut.keptCutFrame = 95;  // The object was last seen on frame 90.
      expect(!translator::LifetimePolicy::keepUnseen(object, afterCut), "objects last seen before a kept cut are collected");
      afterCut.keptCutFrame = 85;
      expect(translator::LifetimePolicy::keepUnseen(object, afterCut), "objects seen after a kept cut are kept");
    }

    void testLights() {
      TestCamera game{ Vector3(0.f, 0.f, 0.f) };
      AxisAlignedBoundingBox lightBounds;
      lightBounds.minPos = Vector3(-1.f);
      lightBounds.maxPos = Vector3(1.f);
      const Matrix4 behindGame = translation(Vector3(0.f, 0.f, -20.f));

      translator::LifetimeFrame frame = makeFrame(game, true, true);
      frame.objectAntiCulling = false;
      translator::UnseenObject light;
      light.frameCreated = 10;
      light.frameLastSeen = 90;
      light.lightBounds = &lightBounds;
      light.objectToWorld = &behindGame;
      expect(translator::LifetimePolicy::keepUnseen(light, frame), "a light outside the game frustum is kept");

      frame.currentFrame = light.frameLastSeen + frame.framesToKeepLights;
      expect(!translator::LifetimePolicy::keepUnseen(light, frame), "a light is kept only for the extended lifetime");
    }
  }
}

int main() {
  dxvk::testGate();
  dxvk::testKeptCut();
  dxvk::testPolicyFollowsGameCamera();
  dxvk::testVertexPlacement();
  dxvk::testExemptions();
  dxvk::testLights();
  if (dxvk::g_failures) {
    std::printf("%d failure(s)\n", dxvk::g_failures);
    return 1;
  }
  std::printf("All anti-culling game frustum tests passed.\n");
  return 0;
}
