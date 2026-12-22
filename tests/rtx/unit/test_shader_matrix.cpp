#include <algorithm>
#include <cmath>
#include <iostream>
#include <optional>
#include <stdexcept>

#include "../../../src/d3d9/d3d9_shader_matrix.h"
#include "../../../src/d3d9/d3d9_constant_set.h"
#include "../../../src/d3d9/d3d9_constant_layout.h"
#include "../../../src/util/xxHash/xxhash.h"

namespace dxvk {
  Logger Logger::s_instance("test_shader_matrix.log");
}

namespace {
  static_assert(offsetof(dxvk::D3D9ShaderConstantsVSHardware, bConsts) ==
                offsetof(dxvk::D3D9ShaderConstantsVSHardware, fConsts) + sizeof(dxvk::D3D9ShaderConstantsVSHardware::fConsts),
                "World capture must validate through the float registers, without the unused bool member.");

  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  dxvk::Matrix4 projection(float fov, float nearPlane) {
    const float scale = 1.f / std::tan(fov * 3.14159265f / 360.f);
    const float farPlane = 10000.f;
    dxvk::Matrix4 matrix;
    matrix[0] = dxvk::Vector4(scale, 0.f, 0.f, 0.f);
    matrix[1] = dxvk::Vector4(0.f, scale, 0.f, 0.f);
    matrix[2] = dxvk::Vector4(0.f, 0.f, farPlane / (farPlane - nearPlane), 1.f);
    matrix[3] = dxvk::Vector4(0.f, 0.f, -nearPlane * farPlane / (farPlane - nearPlane), 0.f);
    return matrix;
  }

  void requireMatrix(const dxvk::Matrix4& a, const dxvk::Matrix4& b) {
    for (uint32_t row = 0; row < 4; ++row) {
      for (uint32_t column = 0; column < 4; ++column) {
        require(std::abs(a[row][column] - b[row][column]) < 1e-3f, "Matrix changed during shader register conversion.");
      }
    }
  }

  void testSceneMotion() {
    using namespace dxvk;
    ShaderSceneMotion scene;
    Matrix4 placements[8];
    for (uint32_t i = 0; i < 8; ++i) {
      placements[i][3] = Vector4(float(i) * 120.f, float(i) * -60.f, 20.f, 1.f);
      scene.observe(i + 1, placements[i]);
      scene.observe(i + 1, placements[i]);
    }
    auto first = scene.finishFrame();
    require(first.sources == 8 && first.matched == 0 && !first.commonMotion,
            "One frame or repeated passes established shared camera movement.");
    Matrix4 motion;
    const float angle = 0.07f;
    motion[0] = Vector4(std::cos(angle), 0.f, -std::sin(angle), 0.f);
    motion[2] = Vector4(std::sin(angle), 0.f, std::cos(angle), 0.f);
    motion[3] = Vector4(-3.f, 1.f, 2.f, 1.f);
    for (uint32_t i = 0; i < 8; ++i) {
      scene.observe(i + 1, motion * placements[i]);
    }
    auto common = scene.finishFrame();
    require(common.commonMotion && common.matched == 8 && common.motionVotes == 8,
            "Shared camera rotation and translation were lost across different object placements.");
    requireMatrix(common.motion, motion);
    scene.reset();
    for (uint32_t i = 0; i < 8; ++i) { scene.observe(i + 1, placements[i]); }
    scene.finishFrame();
    for (uint32_t i = 0; i < 8; ++i) {
      Matrix4 now = placements[i];
      if (i == 7) { now[3].x += 300.f; }
      scene.observe(i + 1, now);
    }
    auto outlier = scene.finishFrame();
    require(outlier.commonMotion && outlier.motionVotes == 7,
            "An animated object outvoted the stationary level geometry.");
    requireMatrix(outlier.motion, Matrix4());
    scene.reset();
    for (uint32_t i = 0; i < 4; ++i) { scene.observe(i + 1, placements[i]); }
    scene.finishFrame();
    for (uint32_t i = 0; i < 4; ++i) {
      Matrix4 now = placements[i];
      now[3].x += float(i + 1) * 100.f;
      scene.observe(i + 1, now);
    }
    require(!scene.finishFrame().commonMotion, "Independent object motion became a camera consensus.");
    scene.observe(100, placements[0]);
    scene.observe(100, placements[1]);
    auto ambiguous = scene.finishFrame();
    require(ambiguous.ambiguous == 1 && ambiguous.motionVotes == 0,
            "Instances sharing a source mesh cast independent or incorrect motion votes.");
    Matrix4 invalid;
    invalid[0] = Vector4(0.f);
    scene.observe(101, invalid);
    require(scene.finishFrame().sources == 0, "A singular placement entered the frame matcher.");
    scene.reset();
    scene.observe(1, placements[0]);
    require(scene.finishFrame().matched == 0, "Reset retained earlier motion evidence.");
  }

  void testLayout(bool transposed) {
    dxvk::Matrix4 view;
    view[0] = dxvk::Vector4(0.f, 0.f, -1.f, 0.f);
    view[2] = dxvk::Vector4(1.f, 0.f, 0.f, 0.f);
    view[3] = dxvk::Vector4(10.f, 20.f, 30.f, 1.f);
    const dxvk::Matrix4 sceneProjection = projection(64.3664f, 1.f);
    const dxvk::Matrix4 objectToProjection = sceneProjection * view;
    const dxvk::Matrix4 registers = transposed ? dxvk::transpose(objectToProjection) : objectToProjection;
    const dxvk::Matrix4 loaded = dxvk::loadShaderMatrix(&registers[0], 4, transposed);
    require(dxvk::shaderMatrixHasPerspective(loaded), "World geometry lost its perspective matrix.");
    requireMatrix(loaded, objectToProjection);
    requireMatrix(dxvk::inverse(sceneProjection) * loaded, view);

    dxvk::Matrix4 screenTransform;
    screenTransform[3] = dxvk::Vector4(100.f, 200.f, 0.f, 1.f);
    const dxvk::Matrix4 screenRegisters = transposed ? dxvk::transpose(screenTransform) : screenTransform;
    const auto screen = dxvk::loadShaderMatrix(&screenRegisters[0], 4, transposed);
    require(!dxvk::shaderMatrixHasPerspective(screen), "A translated screen pass was mistaken for a perspective draw.");
    requireMatrix(screen, screenTransform);

    if (transposed) {
      const dxvk::Matrix4 compact = dxvk::transpose(view);
      requireMatrix(dxvk::loadShaderMatrix(&compact[0], 3, true), view);
    }
  }

  void testCameraProjection() {
    const dxvk::Matrix4 world = projection(64.3664f, 1.f);
    const dxvk::Matrix4 weapon = projection(45.1484f, 0.1f);
    require(!dxvk::similarShaderProjection(world, weapon), "Weapon projection was allowed to replace the world projection.");
    require(dxvk::similarShaderProjection(world, projection(64.5f, 1.f)), "Small camera projection changes were rejected.");
    require(dxvk::similarShaderProjection(world, world), "Identical camera projections did not match.");
    requireMatrix(dxvk::loadShaderMatrix(nullptr, 0, false), dxvk::Matrix4());
  }

  void testCombinedCameraSplit() {
    for (const float sign : { 1.f, -1.f }) {
      auto p = projection(65.f, 5.f);
      p[2] = dxvk::Vector4(0.12f, -0.2f, p[2].z * sign, sign);
      dxvk::Matrix4 view;
      view[0] = dxvk::Vector4(std::cos(0.4f), 0.f, -std::sin(0.4f), 0.f);
      view[2] = dxvk::Vector4(std::sin(0.4f), 0.f, std::cos(0.4f), 0.f);
      view[3] = dxvk::Vector4(100.f, 20.f, -50.f, 1.f);
      dxvk::Matrix4 recoveredView;
      dxvk::Matrix4 recoveredProjection;
      require(dxvk::splitShaderCamera(p * view, recoveredView, recoveredProjection), "A valid combined camera was rejected.");
      requireMatrix(recoveredView, view);
      requireMatrix(recoveredProjection, p);
      requireMatrix(recoveredProjection * recoveredView, p * view);
      require(dxvk::determinant(recoveredView) > 0.99, "Camera decomposition moved projection handedness into a mirrored view.");
      require(recoveredProjection[2].w == sign, "Camera decomposition changed projection handedness.");
    }
    dxvk::Matrix4 view;
    dxvk::Matrix4 p;
    require(!dxvk::splitShaderCamera(dxvk::Matrix4(), view, p), "An affine matrix was accepted as a combined camera.");
  }

  void testRecoveredSkyTransform() {
    dxvk::Matrix4 view;
    view[3] = dxvk::Vector4(-100.f, -200.f, -300.f, 1.f);
    dxvk::Matrix4 sky;
    sky[3] = dxvk::Vector4(100.f, 200.f, 300.f, 1.f);
    require(dxvk::shaderObjectFollowsCamera(sky, view), "A recovered sky transform centered on the camera was rejected.");
    require(!dxvk::shaderObjectFollowsCamera(dxvk::Matrix4(), view), "An ordinary world transform was classified as camera-following.");
    sky[3].x += 1.f;
    require(!dxvk::shaderObjectFollowsCamera(sky, view), "A nearby object was classified as centered on the camera.");
    require(!dxvk::shaderObjectFollowsCamera(dxvk::Matrix4(), dxvk::Matrix4()), "Identity placeholders established a sky transform.");
  }

  void testSubGridReplayMotion() {
    dxvk::Matrix4 model;
    const float angle = 0.00006f;
    model[0] = dxvk::Vector4(std::cos(angle), 0.f, -std::sin(angle), 0.f);
    model[2] = dxvk::Vector4(std::sin(angle), 0.f, std::cos(angle), 0.f);
    model[3] = dxvk::Vector4(0.001f, -0.001f, 0.0015f, 1.f);
    const dxvk::Vector4 point(50000.f, 10.f, 30000.f, 1.f);
    const auto expected = model * point;
    require(dxvk::length(expected.xyz() - point.xyz()) > 1.f,
            "Precision regression did not exercise a small rotation amplified by distant vertices.");
    for (uint32_t frame = 0; frame < 120; ++frame) {
      const float a = 0.1f + float(frame) * 0.00013f;
      dxvk::Matrix4 view;
      view[0] = dxvk::Vector4(std::cos(a), 0.f, -std::sin(a), 0.f);
      view[2] = dxvk::Vector4(std::sin(a), 0.f, std::cos(a), 0.f);
      view[3] = dxvk::Vector4(10.f + frame * 0.031f, 4.f, -20.f, 1.f);
      const auto p = projection(61.f, 0.1f);
      const auto recovered = dxvk::shaderObjectToWorld(p * view * model, view, p);
      require(std::abs(recovered[3].x - model[3].x) < 0.00002f,
              "A sub-grid object translation was lost during world capture recovery.");
      const auto actual = recovered * point;
      require(dxvk::length(actual.xyz() - expected.xyz()) < 0.02f,
              "A small residual rotation moved distant captured vertices while the camera moved.");
    }
  }

  void testWorldReplayResidual(bool packedRightHandedCamera) {
    dxvk::Matrix4 model;
    model[0].x = 1.5f;
    model[1].y = 0.8f;
    model[3] = dxvk::Vector4(30.f, -10.f, 40.f, 1.f);
    const dxvk::Vector4 point(1.f, 2.f, 3.f, 1.f);
    for (uint32_t frame = 0; frame < 20; ++frame) {
      const float angle = float(frame) * 0.03f;
      dxvk::Matrix4 view;
      view[0] = dxvk::Vector4(std::cos(angle), 0.f, -std::sin(angle), 0.f);
      view[2] = dxvk::Vector4(std::sin(angle), 0.f, std::cos(angle), 0.f);
      view[3] = dxvk::Vector4(-12000.f - float(frame) * 4.f, 5000.f, -8000.f, 1.f);
      auto cameraProjection = projection(65.f, 0.1f);
      if (packedRightHandedCamera) {
        cameraProjection[2].z = -cameraProjection[2].z;
        cameraProjection[2].w = -1.f;
        const auto registers = dxvk::transpose(view);
        const auto loaded = dxvk::loadShaderMatrix(&registers[0], 3, true);
        requireMatrix(loaded, view);
        view = loaded;
      }
      const auto combined = cameraProjection * view * model;
      dxvk::Matrix4 recoveredView;
      dxvk::Matrix4 recoveredProjection;
      require(dxvk::splitShaderCamera(cameraProjection * view, recoveredView, recoveredProjection),
              "A moving combined camera could not be decomposed.");
      const auto world = dxvk::shaderObjectToWorld(combined, recoveredView, recoveredProjection) * point;
      require(dxvk::length(world.xyz() - (model * point).xyz()) < 0.02f,
              "Removing the camera from a shared matrix moved the replay's world position.");
    }
  }

  dxvk::Matrix4 cameraView(const dxvk::Vector3& eye, float yaw) {
    dxvk::Matrix4 rotation;
    rotation[0] = dxvk::Vector4(std::cos(yaw), 0.f, std::sin(yaw), 0.f);
    rotation[2] = dxvk::Vector4(-std::sin(yaw), 0.f, std::cos(yaw), 0.f);
    return rotation * dxvk::Matrix4(-eye);
  }

  void testRelativeClip() {
    using namespace dxvk;
    const Vector3 eye(812.25f, 41.5f, -603.75f);
    const Matrix4 view = cameraView(eye, 0.6f);
    const Matrix4 cameraProjection = projection(60.f, 0.1f);

    // The game subtracts the camera position from the world position, so its clip matrix is the camera times a translation.
    const Matrix4 localToClip = cameraProjection * view * Matrix4(eye);
    const ShaderRelativeClip exact = solveShaderRelativeClip(localToClip, view, cameraProjection);
    require(exact.accepted && exact.exact, "A camera-relative clip matrix was not solved as a translation.");
    const Vector3 local(-12.f, 0.5f, 30.f);
    require(length((exact.objectToWorld * Vector4(local, 1.f)).xyz() - (local + eye)) < 2e-3f,
            "The replay transform of a camera-relative draw does not give the world position.");
    require(solveShaderRelativeClip(localToClip * 2.f, view, cameraProjection).accepted, "A clip matrix scaled as a whole was rejected.");

    // An object transform inside the clip matrix is found by the general test.
    Matrix4 object = cameraView(Vector3(0.f), 1.5707963f);
    object[3] = Vector4(5.f, 2.f, -7.f, 1.f);
    const ShaderRelativeClip general = solveShaderRelativeClip(localToClip * object, view, cameraProjection);
    require(general.accepted && !general.exact, "A clip matrix with an object transform was not solved by the general test.");
    requireMatrix(general.objectToWorld, Matrix4(eye) * object);

    require(!solveShaderRelativeClip(projection(60.f, 5.f) * view * Matrix4(eye), view, cameraProjection).accepted,
            "A draw with its own near plane was accepted.");
    require(!solveShaderRelativeClip(projection(40.f, 0.1f) * view * Matrix4(eye), view, cameraProjection).accepted,
            "A draw with another field of view was accepted, which stretches its mesh toward the camera.");
    Matrix4 sheared = object;
    sheared[1] = sheared[1] + object[0] * 0.2f;
    require(!solveShaderRelativeClip(localToClip * sheared, view, cameraProjection).accepted, "A sheared placement was accepted.");
    require(!solveShaderRelativeClip(Matrix4(), view, cameraProjection).accepted, "A matrix without perspective was accepted.");
  }

  // A clip matrix built in single precision differs from the camera times its transform by rounding that grows with the
  // camera's distance from the origin.
  void testRelativeClipFarFromOrigin() {
    using namespace dxvk;
    const Vector3 eye(61250.5f, 12.25f, -40500.75f);
    const Matrix4 view = cameraView(eye, 0.6f);
    const Matrix4 cameraProjection = projection(60.f, 0.1f);
    Matrix4 object = cameraView(Vector3(0.f), 1.5707963f);
    object[3] = Vector4(5.f, 2.f, -7.f, 1.f);
    const ShaderRelativeClip fit = solveShaderRelativeClip(cameraProjection * view * Matrix4(eye) * object, view, cameraProjection);
    require(fit.accepted, "Float rounding far from the origin failed a camera-relative fit.");
    require(length(fit.objectToWorld[3].xyz() - (eye + Vector3(5.f, 2.f, -7.f))) < 1e-5f * length(eye),
            "The far camera-relative transform is not the camera position plus the object's.");
    require(!solveShaderRelativeClip(projection(60.f, 1.f) * view * Matrix4(eye) * object, view, cameraProjection).accepted,
            "A draw with its own near plane passed far from the origin.");

    // The register holds the camera position the game subtracted. The one read back from the matrix is rounded.
    Vector4 registers[8];
    const uint64_t everyRegister = 0xFF;
    registers[5] = Vector4(eye, 1.f);
    const Vector3 rounded = eye + Vector3(0.2f, 0.f, -0.3f);
    require(findShaderEyeRegister(registers, 8, &everyRegister, rounded, false) == 5, "The camera position register was not found.");
    // A register no shader of this frame reads can hold the camera position of an earlier frame.
    registers[1] = Vector4(eye + Vector3(0.9f, 0.f, 0.f), 1.f);
    require(findShaderEyeRegister(registers, 8, &everyRegister, rounded, false) == 5, "An earlier camera position was taken for this frame's.");
    require(findShaderEyeRegister(registers, 8, &everyRegister, rounded, true) == -1, "Two different camera positions count as one.");
    const uint64_t withoutEye = 0xFF & ~(uint64_t(1) << 5);
    registers[1] = Vector4(eye + Vector3(2.f, 0.f, 0.f), 1.f);
    require(findShaderEyeRegister(registers, 8, &withoutEye, rounded, false) == -1, "A register outside the mask or 2 units off was taken.");
    require(findShaderEyeRegister(registers, 8, &withoutEye, Vector3(0.f), false) == -1, "An unused register counts as a camera at the origin.");

    require(shaderCameraAtOrigin(cameraProjection * cameraView(Vector3(0.f), 0.6f), eye), "A camera-relative matrix passes for an object's.");
    require(!shaderCameraAtOrigin(cameraProjection * view, eye), "The scene's camera passes for a camera-relative matrix.");
  }

  // A wrong camera position leaves the view direction and the projection right, so only a camera that another shader gave
  // in the same frame confirms a draw's own.
  void testFrameCameras() {
    using namespace dxvk;
    constexpr uint64_t kNamed = 1;
    constexpr uint64_t kRelative = 2;
    constexpr uint64_t kOther = 3;
    const Matrix4 lens = projection(60.f, 0.1f);
    const auto pose = [&](const Vector3& eye, float yaw) {
      ShaderCameraPose camera;
      camera.worldToView = cameraView(eye, yaw);
      camera.viewToProjection = lens;
      return camera;
    };
    const auto eyeOf = [](const ShaderCameraPose& camera) { return inverseAffine(camera.worldToView)[3].xyz(); };
    Vector4 registers[8];
    const uint64_t everyRegister = 0xFF;
    ShaderCameraPose own;
    ShaderFrameCameras cameras;
    const auto confirm = [&](float yaw, int32_t learned) {
      return cameras.confirmEye(lens * cameraView(Vector3(0.f), yaw), kRelative, registers, 8, &everyRegister, learned, own);
    };

    const Vector3 eye(812.f, 31.f, 1040.f);
    registers[2] = Vector4(3.f, 0.5f, -2.f, 1.f);
    require(confirm(0.7f, 2) == -1, "A register is trusted without a second source.");
    cameras.record(pose(eye, 0.7f), kNamed);
    require(confirm(0.7f, 2) == -1, "A register 1,000 units off is trusted.");
    registers[5] = Vector4(eye, 0.f);
    require(confirm(0.7f, 2) == 5 && length(eyeOf(own) - eye) < 0.01f, "The register that holds the confirmed position is not found.");
    require(confirm(0.7f, 5) == 5, "The right learned register is refused.");
    require(cameras.confirmEye(lens * cameraView(eye, 0.7f), kRelative, registers, 8, &everyRegister, 5, own) == -1,
            "A draw with world positions is placed relative to the camera.");

    // A move of 300 units in one frame counts as soon as this frame's camera is known, and not before.
    const Vector3 moved(600.f, 180.f, 890.f);
    registers[5] = Vector4(moved, 0.f);
    require(confirm(0.8f, 5) == -1, "The last frame's camera confirms this frame's.");
    cameras.reset();
    cameras.record(pose(moved, 0.8f), kNamed);
    require(confirm(0.8f, 5) == 5 && length(eyeOf(own) - moved) < 0.01f, "A fast move with a second source is refused.");
    registers[5] = Vector4(moved + Vector3(2.f, 0.f, 0.f), 0.f);
    require(confirm(0.8f, 5) == -1, "A position 2 units off the confirmed camera is trusted.");

    registers[5] = Vector4(moved, 0.f);
    cameras.reset();
    cameras.record(pose(moved, 0.8f), kRelative);
    require(confirm(0.8f, 5) == -1, "A shader confirms itself.");
    cameras.record(pose(moved, 0.8f), kOther);
    require(confirm(0.8f, 5) == 5, "Two shaders do not confirm a camera.");
    cameras.reset();
    cameras.record(pose(moved, 2.f), kNamed);
    require(confirm(0.8f, 5) == -1, "Another view at the same place confirms the camera.");
  }

  dxvk::ShaderCameraPose cameraPose(const dxvk::Vector3& eye, float yaw, float nearPlane) {
    dxvk::ShaderCameraPose camera;
    camera.worldToView = cameraView(eye, yaw);
    camera.viewToProjection = projection(60.f, nearPlane);
    return camera;
  }

  void testCameraHandover() {
    using namespace dxvk;
    const ShaderCameraPose before = cameraPose(Vector3(840.f, 40.f, 1000.f), 0.f, 0.1f);
    const ShaderCameraPose after = cameraPose(Vector3(840.f, 40.f, 900.f), 0.f, 0.2f);
    const ShaderCameraPose other = cameraPose(Vector3(840.f, 40.f, 300.f), 0.f, 0.2f);
    require(!similarShaderProjection(before.viewToProjection, after.viewToProjection), "A near plane twice as far is the same projection.");
    const Matrix4 relative = after.viewToProjection * cameraView(Vector3(0.f), 0.f);
    require(!solveShaderRelativeClip(relative, before.worldToView, before.viewToProjection).accepted,
            "A camera-relative draw behind a moved near plane fits the old camera.");
    require(solveShaderRelativeClip(relative, after.worldToView, after.viewToProjection).exact,
            "A camera-relative draw behind a moved near plane does not fit its own camera.");

    ShaderCameraHandover handover;
    const auto draw = [&](const ShaderCameraPose& camera, uint32_t count, uint32_t shaders, bool mainProjection) {
      for (uint32_t i = 0; i < count; ++i) {
        handover.record(camera, 1 + i % shaders, mainProjection);
      }
    };
    // Ends the frame and returns whether the camera takes over.
    const auto takesOver = [&](const ShaderCameraPose& camera) {
      const ShaderDrawnCamera* pNext = handover.finishFrame();
      const bool taken = pNext != nullptr;
      require(!taken || pNext->camera.worldToView == camera.worldToView, "Another camera takes over.");
      handover.reset();
      return taken;
    };
    require(!takesOver(after), "A frame without draws hands the camera over.");
    draw(after, 2, 1, false);
    require(!takesOver(after), "One shader alone hands the camera over.");
    draw(after, 5, 2, false);
    draw(other, 2, 2, false);
    require(takesOver(after), "The camera most draws agree on does not take over.");
    draw(after, 3, 2, false);
    draw(other, 3, 2, false);
    require(!takesOver(after), "A camera without more than half of the draws takes over.");

    // All draws have the moved near plane at once.
    handover = ShaderCameraHandover();
    draw(before, 650, 5, true);
    require(!takesOver(after), "The main camera is handed over while its draws go on.");
    draw(after, 640, 5, false);
    require(takesOver(after), "A moved near plane waits although every draw has it.");

    // A small preview shown for a moment does not take over from the scene. Shown alone for a while, it is the scene.
    const auto framesUntil = [&](const ShaderCameraPose& camera, const auto& drawFrame) {
      uint32_t frames = 0;
      do {
        drawFrame();
        ++frames;
      } while (!takesOver(camera) && frames < 100);
      return frames;
    };
    handover = ShaderCameraHandover();
    draw(before, 650, 5, true);
    takesOver(after);
    draw(after, 10, 2, false);
    require(!takesOver(after), "Ten draws take over from 650.");
    draw(before, 650, 5, true);
    require(!takesOver(after), "The main camera is lost after a frame without its draws.");
    require(framesUntil(after, [&]() { draw(after, 10, 2, false); }) == ShaderCameraHandover::kFewDrawsFrames,
            "A small scene shown alone does not become the main one in time.");
    // A few draws still have the preview's projection when the scene is back.
    require(framesUntil(before, [&]() { draw(after, 10, 2, true); draw(before, 650, 5, false); }) == ShaderCameraHandover::kMajorityFrames,
            "A wrong main camera with a few draws keeps the scene out.");

    // A weapon has a near plane of its own and is often drawn first.
    handover = ShaderCameraHandover();
    for (uint32_t frame = 0; frame < 200; ++frame) {
      draw(after, 10, 2, false);
      require(frame == 0 || handover.movedPlanes(before) == nullptr, "A weapon's projection passes for a moved near plane.");
      draw(before, 100, 3, true);
      require(!takesOver(after), "A weapon takes the main camera over.");
    }
  }

  // The first draws of a frame already show that the near plane moved.
  void testNearPlaneMovesWithinFrame() {
    using namespace dxvk;
    const ShaderCameraPose before = cameraPose(Vector3(840.f, 40.f, 1000.f), 0.f, 0.1f);
    const ShaderCameraPose after = cameraPose(Vector3(840.f, 40.f, 900.f), 0.f, 0.2f);
    const ShaderCameraPose later = cameraPose(Vector3(840.f, 40.f, 880.f), 0.f, 0.3f);
    ShaderCameraHandover handover;
    const auto draw = [&](const ShaderCameraPose& camera, uint32_t count, uint32_t shaders, bool mainProjection) {
      for (uint32_t i = 0; i < count; ++i) {
        handover.record(camera, 1 + i % shaders, mainProjection);
      }
    };
    draw(before, 650, 5, true);
    handover.finishFrame();
    handover.reset();
    draw(after, 3, 2, false);
    require(handover.movedPlanes(before) == nullptr, "Three draws are enough to move the near plane.");
    draw(after, 1, 2, false);
    require(handover.movedPlanes(before) != nullptr, "A moved near plane is not seen within the frame.");
    handover.takeMovedPlanes();
    require(handover.movedPlanes(after) == nullptr, "A taken near plane is found again.");
    draw(after, 600, 5, true);
    require(handover.finishFrame() == nullptr, "A near plane taken within the frame is handed over again.");
    handover.reset();

    draw(later, 4, 2, false);
    require(handover.movedPlanes(after) != nullptr, "The next step of the near plane is not seen.");
    handover.reset();
    ShaderCameraPose lens = later;
    lens.viewToProjection[0].x *= 1.2f;
    draw(lens, 8, 2, false);
    require(handover.movedPlanes(after) == nullptr, "Another field of view passes for a moved near plane.");
    handover.reset();
    draw(later, 8, 2, false);
    draw(after, 1, 1, false);
    require(handover.movedPlanes(after) == nullptr, "Draws that disagree move the near plane.");
  }

  void testObjectsVoteForMainCamera() {
    using namespace dxvk;
    constexpr uint64_t kTerrain = 1;
    constexpr uint64_t kRoad = 2;
    const Vector3 eye(812.f, 41.f, 1040.f);
    const ShaderCameraPose still = cameraPose(eye, 0.5f, 0.25f);
    ShaderCameraHandover handover;
    handover.record(still, kTerrain, true);
    handover.record(still, kTerrain, true);
    require(handover.mainVotes().empty(), "One shader alone moves the main camera.");
    handover.record(still, kRoad, true);
    require(handover.mainVotes().size() == 1 && handover.mainVotes()[0].draws == 3, "The objects' draws do not agree on one camera.");
    handover.finishFrame();
    handover.reset();
    require(handover.mainVotes().empty(), "A frame's cameras stay for the next.");

    // The camera of a water reflection is mirrored, which its projection shows.
    Matrix4 mirror;
    mirror[1].y = -1.f;
    ShaderCameraPose reflected;
    require(splitShaderCamera(still.viewToProjection * still.worldToView * mirror, reflected.worldToView, reflected.viewToProjection) &&
            !similarShaderProjection(reflected.viewToProjection, still.viewToProjection), "A mirrored view passes for the main camera's.");

    // The first step after a still frame is larger than the motion test follows.
    const ShaderCameraPose jumped = cameraPose(eye + Vector3(1.2f, 0.f, 1.3f), 0.5f, 0.25f);
    const ShaderCameraPose second = cameraPose(eye + Vector3(90.f, 0.f, 10.f), 0.5f, 0.25f);
    require(!shaderCameraInMotion(jumped.worldToView, still.worldToView, &still.worldToView), "The first step is too small to show the fault.");
    for (const bool twoViews : { false, true }) {
      ShaderCameraHandover views;
      views.record(still, kTerrain, true);
      views.record(still, kRoad, true);
      if (twoViews) {
        views.record(second, kTerrain, true);
      }
      views.finishFrame();
      views.reset();
      require(!views.onlyView(jumped), "A camera that no draw of this frame gave is followed.");
      views.record(jumped, kTerrain, true);
      require(views.onlyView(jumped) != twoViews, "The first frame of a fast move is refused, or a second view is followed.");
      views.record(second, kRoad, true);
      require(!views.onlyView(jumped) && !views.onlyView(second), "A frame with two views still counts as one.");
    }
  }

  // A house, a piece of terrain and a tree under a moving camera, with no draw that holds the whole camera in one constant.
  // Each has to stand where the game draws it. The picture is seen through the camera of the first draw.
  void testSceneUnderMovingCamera() {
    using namespace dxvk;
    constexpr uint32_t kFrames = 40;
    constexpr uint32_t kHouse = 0;
    constexpr uint32_t kTerrain = 1;
    constexpr uint32_t kTree = 2;
    // Still for five frames, then a large first step and an even pan.
    const auto eyeAt = [](uint32_t frame) {
      const float pan = frame < 5 ? 0.f : 1.4f + 0.2f * float(frame - 5);
      return Vector3(850.f + pan, 40.f, 1090.f);
    };
    const auto screen = [](const Matrix4& clip, const Vector3& world) {
      const Vector4 at = clip * Vector4(world, 1.f);
      return Vector3(at.x / at.w, at.y / at.w, 0.f);
    };
    Matrix4 places[2] = { cameraView(Vector3(0.f), 0.3f), Matrix4(Vector3(848.f, 0.f, 1080.f)) };
    places[kHouse][3] = Vector4(856.f, 36.f, 1125.f, 1.f);
    const Vector3 locals[2] = { Vector3(1.f, 2.f, 0.5f), Vector3(4.f, 35.f, 40.f) };
    const Vector3 treeTop(846.f, 43.f, 1122.f);

    struct Seen {
      float off[3] = {};
      // Frames in which only the tree is off its place.
      uint32_t treeAlone = 0;
    };
    const auto play = [&](bool followObjects, bool treeFirst) {
      Seen seen;
      ShaderCameraPose main = cameraPose(eyeAt(0), 0.f, 0.25f);
      ShaderCameraPose previous = main;
      const Matrix4 treeClip = main.viewToProjection * cameraView(Vector3(0.f), 0.f);
      ShaderCameraHandover handover;
      for (uint32_t frame = 1; frame < kFrames; ++frame) {
        const Vector3 eye = eyeAt(frame);
        const ShaderCameraPose truth = cameraPose(eye, 0.f, 0.25f);
        const Matrix4 trueClip = truth.viewToProjection * truth.worldToView;
        // A register that no shader of this frame sets keeps the camera position of an earlier one.
        Vector4 registers[8];
        registers[1] = Vector4(frame < 8 ? eyeAt(0) - Vector3(0.6f, 0.f, 0.f) : eyeAt(frame / 8 * 8 - 1), 1.f);
        registers[4] = Vector4(eye, 1.f);
        const uint64_t everyRegister = 0xFF;

        ShaderFrameCameras cameras;
        std::optional<ShaderCameraPose> frameCamera;
        std::optional<ShaderCameraPose> picture;
        struct Placed {
          Vector3 world;
          ShaderCameraPose reference;
          // The capture is placed again once the frame's camera is known.
          bool waits = false;
        } placed[3];
        const auto drawObject = [&](uint32_t which) {
          const Matrix4 clip = trueClip * places[which];
          ShaderCameraPose camera;
          require(splitShaderCamera(clip * inverseAffine(places[which]), camera.worldToView, camera.viewToProjection) &&
                  similarShaderProjection(camera.viewToProjection, main.viewToProjection), "An object gives no camera.");
          handover.record(camera, which, true);
          cameras.record(camera, which);
          Matrix4 objectToWorld = places[which];
          if (shaderCameraInMotion(camera.worldToView, main.worldToView, &previous.worldToView) ||
              (followObjects && handover.onlyView(camera))) {
            frameCamera = frameCamera.has_value() ? frameCamera : camera;
          } else {
            camera = frameCamera.has_value() ? *frameCamera : main;
            objectToWorld = shaderObjectToWorld(clip, camera.worldToView, camera.viewToProjection);
          }
          placed[which] = { (objectToWorld * Vector4(locals[which], 1.f)).xyz(), camera };
        };
        const auto drawTree = [&]() {
          ShaderCameraPose camera;
          int32_t eyeRegister = cameras.confirmEye(treeClip, kTree, registers, 8, &everyRegister, -1, camera);
          const bool own = eyeRegister >= 0;
          Vector3 fitted;
          if (!own) {
            camera = frameCamera.has_value() ? *frameCamera : main;
            const ShaderRelativeClip fit = solveShaderRelativeClip(treeClip, camera.worldToView, camera.viewToProjection);
            require(fit.exact, "The tree does not fit the camera.");
            fitted = fit.objectToWorld[3].xyz();
            eyeRegister = findShaderEyeRegister(registers, 8, &everyRegister, fitted, false);
          }
          const Vector3 at = eyeRegister >= 0 ? registers[eyeRegister].xyz() : fitted;
          const bool moving = main.worldToView[3] != previous.worldToView[3];
          placed[kTree] = { treeTop - eye + at, camera, !own && (moving || eyeRegister < 0) };
        };
        const auto draw = [&](uint32_t which) {
          if (which == kTree) {
            drawTree();
          } else {
            drawObject(which);
          }
          if (!placed[which].waits && !picture.has_value()) {
            picture = placed[which].reference;
          }
        };
        for (uint32_t i = 0; i < 3; ++i) {
          draw(treeFirst ? (i + kTree) % 3 : i);
        }
        require(handover.finishFrame() == nullptr, "The main camera is handed over while its draws go on.");
        const std::vector<ShaderDrawnCamera> votes = handover.mainVotes();
        handover.reset();
        require(picture.has_value() && votes.size() == 1, "The scene gives no camera.");

        float off[3];
        for (uint32_t which = 0; which < 3; ++which) {
          Vector3 world = placed[which].world;
          if (placed[which].waits && frameCamera.has_value()) {
            world = (shaderCaptureReferenceTransform(placed[which].reference, *frameCamera) * Vector4(world, 1.f)).xyz();
          }
          const Vector3 trueWorld = which == kTree ? treeTop : (places[which] * Vector4(locals[which], 1.f)).xyz();
          off[which] = length(screen(picture->viewToProjection * picture->worldToView, world) - screen(trueClip, trueWorld));
          seen.off[which] = std::max(seen.off[which], off[which]);
        }
        seen.treeAlone += off[kTree] > 0.01f && off[kHouse] < 1e-3f && off[kTerrain] < 1e-3f ? 1 : 0;
        if (followObjects) {
          previous = main;
          main = votes[0].camera;
        }
      }
      return seen;
    };
    for (const bool treeFirst : { false, true }) {
      const Seen seen = play(true, treeFirst);
      require(seen.off[kHouse] < 2e-3f, "The house leaves its place on screen while the camera moves.");
      require(seen.off[kTerrain] < 2e-3f, "The terrain leaves its place on screen while the camera moves.");
      require(seen.off[kTree] < 2e-3f, "The tree leaves its place on screen while the camera moves.");
    }
    // Without the objects' votes, only the tree leaves its place.
    require(play(false, false).treeAlone > 20, "The test does not show the fault of a main camera that stands still.");
  }

  // The hash a draw's identity takes from its constants.
  uint64_t stableIdentity(dxvk::ShaderEyeRegisters& eyes, const dxvk::Vector3& eye, std::vector<dxvk::Vector4>& registers) {
    const uint64_t everyRegister = ~uint64_t(0);
    int32_t last = -1;
    for (const auto& [reg, value] : eyes.stabilize(7, 42, eye, registers.data(), uint32_t(registers.size()), &everyRegister)) {
      require(int32_t(reg) > last, "The registers that follow the camera are out of order.");
      last = int32_t(reg);
      registers[reg] = value;
    }
    return XXH3_64bits(registers.data(), registers.size() * sizeof(dxvk::Vector4));
  }

  void testEyeRegistersKeepIdentity() {
    using namespace dxvk;
    ShaderEyeRegisters eyes;
    const Vector3 plants[2] = { Vector3(803.1f, 40.2f, -590.7f), Vector3(820.6f, 39.8f, -611.3f) };
    // One draw places a batch of plants relative to the camera.
    const auto batch = [&](const Vector3& eye, const Vector3& moved) {
      return std::vector<Vector4> { Vector4(eye, 1.f), Vector4(0.8f, 0.f, 0.6f, 0.f), Vector4(plants[0] - eye, 1.f),
                                    Vector4(1.f, 1.f, 1.f, 0.f), Vector4(plants[1] + moved - eye, 2.f) };
    };
    uint64_t first = 0;
    for (uint32_t frame = 0; frame < 12; ++frame) {
      const Vector3 eye(812.25f + 0.37f * frame, 41.5f + 0.01f * frame, -603.75f - 0.29f * frame);
      // A camera position solved from a clip matrix has rounding of its own.
      const Vector3 solved = eye + Vector3(float(frame % 3) * 1e-4f, -float(frame % 2) * 1e-4f, 5e-5f);
      std::vector<Vector4> registers = batch(eye, Vector3(0.f));
      const uint64_t identity = stableIdentity(eyes, solved, registers);
      // The first camera movement shows which registers follow the camera.
      if (frame == 1) {
        first = identity;
      }
      require(frame < 2 || identity == first, "A moving camera changed the identity of a camera-relative draw.");
      eyes.finishFrame();
    }

    std::vector<Vector4> registers = batch(Vector3(820.f, 41.6f, -610.f), Vector3(0.5f, 0.f, 0.f));
    require(stableIdentity(eyes, Vector3(820.f, 41.6f, -610.f), registers) != first, "A plant that moved kept its identity.");
    require(length(registers[2].xyz() - plants[0]) < 1e-2f && length(registers[4].xyz() - plants[1] - Vector3(0.5f, 0.f, 0.f)) < 1e-2f,
            "A camera-relative register does not give its place in the world.");
    require(length(registers[0].xyz()) < 1e-2f, "The camera position itself does not count as following the camera.");
    require(registers[1].x == 0.8f && registers[3].x == 1.f && registers[4].w == 2.f, "A value that does not follow the camera changed.");

    // A register left out of the mask can hold another draw's value.
    const uint64_t masked = 0x1F & ~(uint64_t(1) << 4);
    eyes.finishFrame();
    registers = batch(Vector3(821.f, 41.6f, -610.f), Vector3(0.f));
    const auto stable = eyes.stabilize(7, 42, Vector3(821.f, 41.6f, -610.f), registers.data(), 5, &masked);
    require(stable.size() == 2 && stable[0].first == 0 && stable[1].first == 2, "A register outside the mask was followed.");
  }

  // Many games sort their draws by distance, so the copies of a mesh change their order while the camera turns.
  void testEyeRegistersTellCopiesApartByPlace() {
    using namespace dxvk;
    const Vector3 plants[3] = { Vector3(803.1f, 40.2f, -590.7f), Vector3(820.6f, 39.8f, -611.3f), Vector3(790.4f, 41.1f, -620.9f) };
    ShaderEyeRegisters eyes;
    uint64_t first[3] = {};
    for (uint32_t frame = 0; frame < 16; ++frame) {
      const Vector3 eye(812.25f + 0.37f * frame, 41.5f + 0.01f * frame, -603.75f - 0.29f * frame);
      const Vector3 solved = eye + Vector3(float(frame % 3) * 1e-4f, -float(frame % 2) * 1e-4f, 5e-5f);
      // The order holds for the first frames, in which the camera movement shows which register follows it.
      constexpr uint32_t kOrders[3][3] = { { 0, 1, 2 }, { 2, 0, 1 }, { 1, 0, 2 } };
      for (const uint32_t plant : kOrders[frame < 4 ? 0 : frame % 3]) {
        std::vector<Vector4> registers = { Vector4(plants[plant] - eye, 1.f), Vector4(0.8f, 0.f, 0.6f, 0.f) };
        const uint64_t identity = stableIdentity(eyes, solved, registers);
        if (frame == 2) {
          first[plant] = identity;
        }
        require(frame < 2 || identity == first[plant], "A copy drawn in another order changed its identity.");
        require(frame < 2 || length(registers[0].xyz() - plants[plant]) < 1e-2f, "A copy took another copy's place.");
      }
      eyes.finishFrame();
    }
  }

}

int main() {
  try {
    testSceneMotion();
    testLayout(false);
    testLayout(true);
    testCameraProjection();
    testCombinedCameraSplit();
    testRecoveredSkyTransform();
    testSubGridReplayMotion();
    testWorldReplayResidual(false);
    testWorldReplayResidual(true);
    testRelativeClip();
    testRelativeClipFarFromOrigin();
    testFrameCameras();
    testCameraHandover();
    testNearPlaneMovesWithinFrame();
    testObjectsVoteForMainCamera();
    testSceneUnderMovingCamera();
    testEyeRegistersKeepIdentity();
    testEyeRegistersTellCopiesApartByPlace();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Shader matrix layout, shared capture and camera projection tests passed." << std::endl;
  return 0;
}
