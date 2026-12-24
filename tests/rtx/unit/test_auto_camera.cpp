#include <iostream>
#include <limits>
#include <stdexcept>

#include "../../../src/d3d9/d3d9_shader_matrix.h"

namespace dxvk {
  Logger Logger::s_instance("test_auto_camera.log");
}

namespace {
  using namespace dxvk;

  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  Matrix4 projection() {
    Matrix4 p;
    p[0].x = 1.2f;
    p[1].y = 1.6f;
    p[2] = Vector4(0.f, 0.f, 1.001f, 1.f);
    p[3] = Vector4(0.f, 0.f, -5.005f, 0.f);
    return p;
  }

  void testProjectionIsNotCombinedCamera() {
    const auto p = projection();
    require(shaderMatrixIsProjection(p), "A pure projection was not recognized.");
    require(!shaderCameraCombinedCandidate(p), "Projection alone became a combined world camera with an identity view.");
    Matrix4 view;
    view[3] = Vector4(100.f, 20.f, -50.f, 1.f);
    require(shaderCameraCombinedCandidate(p * view), "A real combined view and projection was rejected.");
    require(!shaderCameraCombinedCandidate(view), "An affine object or view transform became a projection.");
    auto invalid = p;
    invalid[0].x = std::numeric_limits<float>::quiet_NaN();
    require(!shaderMatrixIsProjection(invalid) && !shaderCameraCombinedCandidate(invalid), "An invalid matrix became a camera.");
  }

  // A deferred renderer's unprojection matrix, in its declared layout and with its depth block transposed as a
  // shader reading it with the other multiplication order sees it, is never a combined camera.
  void testInverseProjectionIsNotCamera() {
    const auto p = projection();
    const Matrix4 inverseP = inverse(p);
    require(shaderMatrixIsInverseProjection(inverseP), "An inverse projection was not recognized.");
    require(shaderMatrixIsInverseProjection(transpose(inverseP)), "A transposed inverse projection was not recognized.");
    require(!shaderCameraCombinedCandidate(inverseP) && !shaderCameraCombinedCandidate(transpose(inverseP)),
            "An inverse projection became a combined world camera.");
    require(!shaderCameraCombinedCandidate(transpose(p)), "A transposed projection became a combined world camera.");
    Matrix4 view;
    view[0] = Vector4(0.8f, 0.f, -0.6f, 0.f);
    view[2] = Vector4(0.6f, 0.f, 0.8f, 0.f);
    view[3] = Vector4(100.f, 20.f, -50.f, 1.f);
    require(!shaderMatrixIsInverseProjection(p * view), "A real combined camera was taken for an inverse projection.");
    require(shaderCameraCombinedCandidate(p * view), "A real combined camera was rejected.");
    require(!shaderMatrixIsInverseProjection(Matrix4()), "Identity was taken for an inverse projection.");
  }

  dxvk::Matrix4 cameraProjection(float degrees) {
    auto p = projection();
    p[1].y = 1.f / std::tan(degrees * 3.14159265f / 360.f);
    p[0].x = p[1].y / 1.6f;
    return p;
  }

  void testProjectionSeparation(float sceneFov, float weaponFov, bool scaledModels, bool movingWeapon = false) {
    const auto sceneP = cameraProjection(sceneFov);
    const auto weaponP = cameraProjection(weaponFov);
    ShaderProjectionResolver resolver;
    ShaderProjectionResolver::Result result;
    Matrix4 lastClip, lastView, lastWeaponClip;
    for (uint32_t frame = 0; frame < 8; ++frame) {
      resolver.observeProjection(weaponP);
      if (scaledModels) { resolver.observeProjection(sceneP); }
      const float angle = float(frame) * 0.09f;
      Matrix4 view;
      view[0] = Vector4(std::cos(angle), 0.f, -std::sin(angle), 0.f);
      view[2] = Vector4(std::sin(angle), 0.f, std::cos(angle), 0.f);
      view[3] = Vector4(-100.f - frame * 3.f, 20.f, 50.f, 1.f);
      lastView = view;
      for (uint32_t i = 1; i <= 16; ++i) {
        Matrix4 model;
        model[3] = Vector4(float(i) * 100.f, float(i) * -70.f, 20.f, 1.f);
        if (scaledModels) { model[0].x = 0.7f + float(i) * 0.03f; model[1].y = 1.4f; model[2].z = 1.1f; }
        lastClip = sceneP * view * model;
        resolver.observe(i, lastClip);
        resolver.observe(i, lastClip);
      }
      Matrix4 weaponView;
      weaponView[3] = Vector4(0.f, -1.f, 3.f, 1.f);
      Matrix4 weaponModel;
      if (movingWeapon) {
        const float weaponAngle = float(frame) * 0.12f;
        weaponView[0] = Vector4(std::cos(weaponAngle), 0.f, -std::sin(weaponAngle), 0.f);
        weaponView[2] = Vector4(std::sin(weaponAngle), 0.f, std::cos(weaponAngle), 0.f);
        weaponModel[0].x = 0.8f; weaponModel[1].y = 1.3f; weaponModel[2].z = 1.4f;
      }
      lastWeaponClip = weaponP * weaponView * weaponModel;
      resolver.observe(100, lastWeaponClip);
      result = resolver.finishFrame();
      if (frame < 3) {
        require(!result.validated, "One frame changed the scene projection without sustained evidence.");
      }
    }
    if (!scaledModels) {
      require(resolver.supportsView(lastView), "Independent scene meshes did not confirm the camera orientation.");
      require(!resolver.supportsView(Matrix4()), "A different camera orientation was promoted from FOV evidence alone.");
    }
    require(result.validated && resolver.sceneProjection() != nullptr,
            "The scene projection could not be distinguished from a different weapon projection.");
    require(std::abs((*resolver.sceneProjection())[1].y - sceneP[1].y) < 0.001f,
            "Projection selection chose the wider FOV instead of the projection preserving rigid geometry.");
    require(std::abs(resolver.projectionFor(16, lastClip, weaponP)[1].y - sceneP[1].y) < 0.001f,
            "World geometry kept being unprojected through the weapon projection.");
    Matrix4 weaponView;
    weaponView[3] = Vector4(0.f, -1.f, 3.f, 1.f);
    require(std::abs(resolver.projectionFor(100, lastWeaponClip, sceneP)[1].y - weaponP[1].y) < 0.001f,
            "Scene selection overwrote a secondary camera's own projection.");
    resolver.reset();
    require(resolver.sceneProjection() == nullptr && resolver.projectionFor(16, lastClip, weaponP) == weaponP,
            "Reset did not restore the vanilla projection fallback.");
  }

  void testNearbyProjectionCandidates() {
    const auto correct = cameraProjection(66.f);
    ShaderProjectionResolver resolver;
    ShaderProjectionResolver::Result result;
    for (uint32_t frame = 0; frame < 12; ++frame) {
      resolver.observeProjection(correct);
      resolver.observeProjection(cameraProjection(38.f));
      resolver.observeProjection(cameraProjection(66.2f));
      resolver.observeProjection(cameraProjection(65.8f));
      resolver.observeProjection(cameraProjection(66.6f));
      resolver.observeProjection(cameraProjection(65.4f));
      auto offAxis = correct; offAxis[2].x = 0.01f;
      resolver.observeProjection(offAxis);
      offAxis[2].x = -0.01f;
      resolver.observeProjection(offAxis);
      const float angle = float(frame) * 0.08f;
      Matrix4 view;
      view[0] = Vector4(std::cos(angle), 0.f, -std::sin(angle), 0.f);
      view[2] = Vector4(std::sin(angle), 0.f, std::cos(angle), 0.f);
      view[3] = Vector4(float(frame) * -4.f, 15.f, 20.f, 1.f);
      for (uint32_t i = 1; i <= 16; ++i) {
        Matrix4 model; model[3] = Vector4(float(i) * 80.f, -20.f, 50.f, 1.f);
        resolver.observe(i, correct * view * model);
      }
      result = resolver.finishFrame();
    }
    require(result.validated && resolver.sceneProjection() != nullptr,
            "Nearby projection candidates tied at full binary support and blocked validation.");
    require(std::abs((*resolver.sceneProjection())[1].y - correct[1].y) < 1e-4f,
            "Approximate nearby projection displaced the exact rigid-motion solution.");
  }

  void testProjectionTransitions() {
    const auto original = cameraProjection(66.f), changed = cameraProjection(52.f);
    ShaderProjectionResolver resolver;
    for (uint32_t frame = 0; frame < 26; ++frame) {
      resolver.observeProjection(original);
      resolver.observeProjection(cameraProjection(38.f));
      resolver.observeProjection(changed);
      // Inferred model variants cannot displace the independently supplied cameras from the bounded cache.
      for (uint32_t variant = 0; variant < 16; ++variant) {
        resolver.observeProjection(cameraProjection(70.f + variant), false);
      }
      const float angle = float(frame) * 0.09f;
      Matrix4 view;
      view[0] = Vector4(std::cos(angle), 0.f, -std::sin(angle), 0.f);
      view[2] = Vector4(std::sin(angle), 0.f, std::cos(angle), 0.f);
      view[3] = Vector4(-float(frame) * 4.f, 10.f, 20.f, 1.f);
      for (uint32_t i = 1; i <= 16; ++i) {
        Matrix4 model; model[3].x = float(i) * 40.f;
        // One damaged frame makes two bad consecutive deltas (entering and leaving it).
        if (frame == 8) { model[0].x = 2.f; }
        // Sustained non-rigid evidence must still revoke validation.
        if (frame >= 12 && frame <= 16) { model[0].x = std::pow(2.f, float(frame - 11)); }
        resolver.observe(i, (frame >= 18 ? changed : original) * view * model);
      }
      const auto result = resolver.finishFrame();
      require(result.candidates <= 8, "Projection cache exceeded its bound.");
      if (frame >= 4 && frame <= 11) {
        require(result.validated, "A transient bad frame discarded a validated projection.");
      }
      if (frame == 14) {
        require(!result.validated && result.changed, "Sustained non-rigid evidence did not revoke projection validation.");
      }
      if (frame == 25) {
        require(result.validated && std::abs((*resolver.sceneProjection())[1].y - changed[1].y) < 1e-4f,
                "Projection confidence latched permanently and failed to follow a real FOV transition.");
      }
    }
  }

  void testProjectionAmbiguity() {
    const auto sceneP = cameraProjection(68.f), otherP = cameraProjection(37.f);
    ShaderProjectionResolver resolver;
    for (uint32_t frame = 0; frame < 8; ++frame) {
      resolver.observeProjection(sceneP); resolver.observeProjection(otherP);
      for (uint32_t i = 1; i <= 16; ++i) {
        Matrix4 view;
        view[3] = Vector4(float(frame) * -3.f, float(i) * 15.f, 10.f, 1.f);
        resolver.observe(i, sceneP * view);
      }
      require(!resolver.finishFrame().validated,
              "Translation alone identified a projection even though both choices preserve rigid translations.");
    }
    ShaderProjectionResolver onlyOne;
    for (uint32_t frame = 0; frame < 8; ++frame) {
      onlyOne.observeProjection(sceneP);
      for (uint32_t i = 1; i <= 16; ++i) {
        Matrix4 view; view[3].x = float(frame) * -3.f;
        onlyOne.observe(i, sceneP * view);
      }
      require(!onlyOne.finishFrame().validated, "One candidate became a projection-separation proof.");
    }
    ShaderProjectionResolver aliases;
    for (uint32_t frame = 0; frame < 8; ++frame) {
      aliases.observeProjection(sceneP); aliases.observeProjection(otherP);
      for (uint32_t i = 1; i <= 16; ++i) {
        Matrix4 model; model[3].x = float(i) * 100.f;
        aliases.observe(1, sceneP * model);
      }
      require(!aliases.finishFrame().validated, "Repeated instances cast independent camera votes.");
    }
  }

  void testSharedNameWithObjectVariants() {
    ShaderCameraStatistics camera;
    ShaderCameraStatistics objects;
    require(!camera.shared(), "Empty observations established a shared camera.");
    for (uint32_t frame = 0; frame < 90; ++frame) {
      Matrix4 view;
      view[3] = Vector4(float(frame), 20.f, -50.f, 1.f);
      const auto common = projection() * view;
      for (uint32_t draw = 0; draw < 80; ++draw) {
        camera.observe(common);
      }
      for (uint32_t draw = 0; draw < 20; ++draw) {
        auto object = common;
        object[3].x += float(draw) * 3.f + 1.f;
        camera.observe(object);
        objects.observe(object);
      }
      camera.finishFrame();
      objects.finishFrame();
    }
    require(camera.distinctSum > camera.frames * 2.5f, "The fixture did not exercise overloaded constant names.");
    require(camera.shared(), "Object variants hid the repeatedly shared camera under the same constant name.");
    require(!objects.shared(), "Per-object matrices without a dominant camera were treated as shared.");
    require(camera.dominantSum == 90 * 80 && camera.frameValues.empty(), "Per-frame camera counts were not finalized.");
    const auto frames = camera.frames;
    camera.finishFrame();
    require(camera.frames == frames, "An empty frame reused the previous frame's camera observations.");
  }

  void testFrameReference() {
    ShaderCameraPose previous;
    previous.viewToProjection = projection();
    previous.worldToView[3] = Vector4(100.f, 20.f, -50.f, 1.f);
    ShaderCameraPose moved = previous;
    moved.worldToView[3].x += 50.f;
    ShaderCameraReference frame;
    frame.resolve(&moved, previous, true);
    require(frame.current && frame.camera.worldToView == moved.worldToView,
            "A known world draw failed to refresh the camera after fast motion.");
    require(!frame.resolve(nullptr, previous, false) && frame.current && frame.camera.worldToView == moved.worldToView,
            "An effect without a camera discarded a current camera learned from an earlier rejected draw.");
    frame.commit();
    ShaderCameraPose object = moved;
    object.worldToView[3].x += 3000.f;
    object.draws = 200;
    frame.resolve(&object, previous, true);
    require(frame.camera.worldToView == moved.worldToView,
            "A later object changed the capture reference after the frontend camera was submitted.");
    ShaderCameraReference empty;
    empty.commit();
    require(!empty.committed, "An empty reference committed before any camera was resolved.");
    ShaderCameraReference unknown;
    unknown.resolve(&object, previous, false);
    unknown.commit();
    require(!unknown.committed, "An unrecognized effect locked the frame to the previous camera.");
    require(!unknown.current && unknown.camera.worldToView == previous.worldToView,
            "An unknown object's rigid MVP became the scene camera.");
    unknown.resolve(&moved, previous, true);
    require(unknown.current && unknown.camera.worldToView == moved.worldToView,
            "A rejected draw prevented the first accepted world draw from refreshing the camera.");
    unknown.commit();
    unknown.resolve(&object, previous, true);
    require(unknown.camera.worldToView == moved.worldToView,
            "A later object changed the reference after a capture was accepted.");
    const Matrix4 rawCamera = moved.viewToProjection * moved.worldToView;
    require(shaderObjectToWorld(rawCamera, moved.worldToView, moved.viewToProjection, &rawCamera) == Matrix4(),
            "A shared camera acquired a non-identity residual from reconstruction rounding.");
    Matrix4 model;
    model[3].x = 200.f;
    const auto placed = shaderObjectToWorld(rawCamera * model, moved.worldToView, moved.viewToProjection, &rawCamera);
    require(std::abs(placed[3].x - 200.f) < 0.01f,
            "The exact-camera shortcut discarded a real object transform.");
    ShaderCameraPose captured = previous;
    captured.worldToView[3] = Vector4(10000.f, -20000.f, 5000.f, 1.f);
    ShaderCameraPose target = captured;
    target.worldToView[3] = Vector4(10120.f, -19950.f, 5030.f, 1.f);
    target.viewToProjection[0].x *= 1.1f;
    target.viewToProjection[1].y *= 1.1f;
    Matrix4 expectedModel;
    expectedModel[3] = Vector4(30.f, 40.f, 50.f, 1.f);
    const Matrix4 clip = target.viewToProjection * target.worldToView * expectedModel;
    const Matrix4 provisional = shaderObjectToWorld(clip, captured.worldToView, captured.viewToProjection);
    const Matrix4 corrected = shaderCaptureReferenceTransform(captured, target) * provisional;
    require(length(corrected[3].xyz() - expectedModel[3].xyz()) < 0.02f,
            "A pending world capture did not recover its current-frame world position after camera motion and zoom.");
    require(shaderCaptureReferenceTransform(target, target) == Matrix4(),
            "An unchanged world reference acquired a correction from rounding.");
    ShaderCameraReference nearby;
    moved = previous;
    moved.worldToView[3].x += 0.1f;
    nearby.resolve(&moved, previous, false);
    require(nearby.current, "Near-camera bootstrap evidence was rejected.");
    // A fast camera steps further than the default reach in one frame. The caller widens the reach from the camera's last
    // step, while an object's matrix far from the camera stays out.
    moved = previous;
    moved.worldToView[3].x += 1.5f;
    ShaderCameraReference fastDefault;
    fastDefault.resolve(&moved, previous, false);
    require(!fastDefault.current, "A step past the default reach was taken without a wider reach.");
    ShaderCameraReference fast;
    fast.resolve(&moved, previous, false, 2.f * 1.4f, 0.99f);
    require(fast.current && fast.camera.worldToView == moved.worldToView, "A camera moving at its last speed was rejected.");
    ShaderCameraReference fastObject;
    fastObject.resolve(&object, previous, false, 2.f * 1.4f, 0.99f);
    require(!fastObject.current, "An object's matrix was taken for a fast camera.");
    ShaderCameraReference secondary;
    moved.viewToProjection[1].y *= 2.f;
    secondary.resolve(&moved, previous, true);
    require(!secondary.current, "A different projection replaced the main scene camera.");
  }

  void testRegisterConsensus() {
    ShaderCameraStatistics repeatedCamera;
    ShaderCameraStatistics singleShader;
    ShaderCameraStatistics competingObjects;
    Matrix4 lastCamera;
    for (uint32_t frame = 0; frame < 90; ++frame) {
      Matrix4 view;
      view[3] = Vector4(float(frame) * 5.f, 20.f, -50.f, 1.f);
      lastCamera = projection() * view;
      for (uint32_t draw = 0; draw < 100; ++draw) {
        Matrix4 value = lastCamera;
        if (draw >= 44) {
          Matrix4 model;
          model[3].x = draw < 65 ? 10.f : float(draw);
          value = lastCamera * model;
        }
        repeatedCamera.observe(value, draw % 3 + 1);
        singleShader.observe(value, 1);
        Matrix4 competing = lastCamera;
        if (draw >= 44) {
          Matrix4 model;
          model[3].x = draw < 86 ? 10.f : float(draw);
          competing *= model;
        }
        competingObjects.observe(competing, draw % 3 + 1);
      }
      repeatedCamera.finishFrame();
      singleShader.finishFrame();
      competingObjects.finishFrame();
      if (frame < 59) {
        require(!repeatedCamera.hasCameraConsensus(), "Register consensus was accepted before enough frames were observed.");
      }
    }
    require(!repeatedCamera.shared(), "The fixture did not exercise a camera below majority coverage.");
    require(repeatedCamera.hasCameraConsensus(), "A repeated camera shared across shaders was hidden by object matrices.");
    require(!singleShader.hasCameraConsensus(), "One shader's repeated object established register consensus.");
    require(!competingObjects.hasCameraConsensus(), "Nearly tied object matrices established register consensus.");
    require(repeatedCamera.dominantSum == 90 * 44 && repeatedCamera.runnerUpSum == 90 * 21,
            "Dominant and runner-up camera observations were counted incorrectly.");
    require(repeatedCamera.diverseDominantFrames == 90 && repeatedCamera.dominantMatrix == lastCamera,
            "The winning matrix or its independent shader observations were lost.");
  }
}

int main() {
  try {
    testProjectionSeparation(67.f, 39.f, false);
    testProjectionSeparation(41.f, 76.f, false);
    testProjectionSeparation(67.f, 39.f, true);
    testProjectionSeparation(67.f, 39.f, false, true);
    testProjectionAmbiguity();
    testNearbyProjectionCandidates();
    testProjectionTransitions();
    testProjectionIsNotCombinedCamera();
    testInverseProjectionIsNotCamera();
    testSharedNameWithObjectVariants();
    testRegisterConsensus();
    testFrameReference();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Original auto-camera bootstrap projection and shared-name regressions passed." << std::endl;
  return 0;
}
