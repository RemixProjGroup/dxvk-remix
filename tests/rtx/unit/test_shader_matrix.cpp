#include <cmath>
#include <limits>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <optional>
#include <string>
#include <vector>

#include "../../../src/d3d9/d3d9_capture_inputs.h"
#include "../../../src/d3d9/d3d9_game_sky.h"
#include "../../../src/d3d9/d3d9_lamp_lights.h"
#include "../../../src/d3d9/d3d9_shader_matrix.h"
#include "../../../src/d3d9/d3d9_texture_draw.h"
#include "../../../src/d3d9/d3d9_water_walls.h"
#include "../../../src/dxvk/rtx_render/rtx_numos_sun.h"
#include "../../../src/dxvk/rtx_render/rtx_blas_refit.h"
#include "../../../src/d3d9/d3d9_constant_set.h"
#include "../../../src/d3d9/d3d9_constant_layout.h"
#include "../../../src/util/xxHash/xxhash.h"
#include "../../../src/dxvk/rtx_render/rtx_depth_check_math.h"
#include "../../../src/frontends/translator/place_history.h"
#include "../../../src/frontends/translator/instance_matcher.cpp"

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

  void testSkyOfTheFrameBefore() {
    // The camera has moved on by three units since the game placed its sky.
    dxvk::Matrix4 view;
    view[3] = dxvk::Vector4(-103.f, -200.f, -300.f, 1.f);
    dxvk::Matrix4 sky;
    sky[3] = dxvk::Vector4(100.f, 200.f, 300.f, 1.f);
    require(!dxvk::shaderDrawIsSky(false, &sky, view), "A dome off the camera that is not on the far plane was taken as sky.");
    require(dxvk::shaderDrawIsSky(true, &sky, view), "A far plane dome placed with the last camera was not taken as sky.");
    require(dxvk::shaderDrawIsSky(true, nullptr, view), "A far plane draw without an object matrix was not taken as sky.");

    // A distant hill, a stand-in model and a sheet of water.
    dxvk::Matrix4 hill;
    hill[3] = dxvk::Vector4(4000.f, 50.f, 900.f, 1.f);
    dxvk::Matrix4 standIn;
    standIn[0].x = standIn[1].y = standIn[2].z = 20.f;
    standIn[3] = dxvk::Vector4(1100.f, 210.f, 300.f, 1.f);
    require(!dxvk::shaderDrawIsSky(false, &hill, view), "A distant hill was taken as sky.");
    require(!dxvk::shaderDrawIsSky(false, &standIn, view), "A distant stand-in model was taken as sky.");
    require(!dxvk::shaderDrawIsSky(false, nullptr, view), "Water without an object matrix was taken as sky.");
  }

  void testClipAtCamera() {
    // A camera at (100, 200, 300) that looks along z, with a wide picture.
    dxvk::Matrix4 projection;
    projection[0] = dxvk::Vector4(1.1f, 0.f, 0.f, 0.f);
    projection[1] = dxvk::Vector4(0.f, 1.7f, 0.f, 0.f);
    projection[2] = dxvk::Vector4(0.f, 0.f, 1.f, 1.f);
    projection[3] = dxvk::Vector4(0.f, 0.f, -5.f, 0.f);
    dxvk::Matrix4 view;
    view[3] = dxvk::Vector4(-100.f, -200.f, -300.f, 1.f);
    const auto placed = [](float x, float y, float z, float scale) {
      dxvk::Matrix4 object;
      object[0].x = object[1].y = object[2].z = scale;
      object[3] = dxvk::Vector4(x, y, z, 1.f);
      return object;
    };
    require(dxvk::shaderClipIsAtCamera(projection * view * placed(100.f, 200.f, 300.f, 1.f)), "A sky dome at the camera was not found.");
    require(dxvk::shaderClipIsAtCamera(projection * view * placed(100.01f, 200.f, 299.99f, 1.f)), "Rounding hid a sky dome.");
    dxvk::Matrix4 ownDepth = projection * view * placed(100.f, 200.f, 300.f, 1.f);
    ownDepth[2].z = 0.f;
    ownDepth[3].z = 0.f;
    require(dxvk::shaderClipIsAtCamera(ownDepth), "A sky dome with a depth row of its own was not found.");
    require(!dxvk::shaderClipIsAtCamera(projection * view * placed(101.f, 200.f, 300.f, 1.f)), "An object beside the camera was taken as sky.");
    require(!dxvk::shaderClipIsAtCamera(projection * view * placed(100.f, 200.f, 310.f, 1.f)), "An object straight ahead was taken as sky.");
    require(!dxvk::shaderClipIsAtCamera(projection * view), "The world itself was taken as sky.");
    require(!dxvk::shaderClipIsAtCamera(dxvk::Matrix4()), "A matrix without a camera was taken as sky.");
  }

  void testSkyFaceClip() {
    // A camera at (100, 200, 300) turned a quarter to the right, so it looks along x.
    dxvk::Matrix4 view;
    view[0] = dxvk::Vector4(0.f, 0.f, 1.f, 0.f);
    view[2] = dxvk::Vector4(-1.f, 0.f, 0.f, 0.f);
    view[3] = dxvk::Vector4(300.f, -200.f, -100.f, 1.f);
    const auto projection = [](float nearPlane, float farPlane) {
      const float depth = farPlane / (farPlane - nearPlane);
      return dxvk::Matrix4 { dxvk::Vector4(1.1f, 0.f, 0.f, 0.f), dxvk::Vector4(0.f, 1.7f, 0.f, 0.f),
                             dxvk::Vector4(0.f, 0.f, depth, 1.f), dxvk::Vector4(0.f, 0.f, -nearPlane * depth, 0.f) };
    };
    dxvk::Matrix4 dome;
    dome[3] = dxvk::Vector4(100.f, 200.f, 300.f, 1.f);
    // The game draws its sky with depth planes of its own.
    const dxvk::Matrix4 objectToClip = projection(10.f, 900000.f) * view * dome;
    // Two faces that look along +z and along -x, the second behind the camera.
    dxvk::Matrix4 ahead;
    dxvk::Matrix4 behind;
    behind[0] = dxvk::Vector4(0.f, 0.f, -1.f, 0.f);
    behind[2] = dxvk::Vector4(1.f, 0.f, 0.f, 0.f);
    const auto lands = [&](const dxvk::Matrix4& face, const dxvk::Vector3& direction, float x, float y) {
      const dxvk::Matrix4 clip = dxvk::skyFaceClip(objectToClip, view, projection(5.f, 200000.f), face);
      const dxvk::Vector4 position = clip * dxvk::Vector4(direction.x, direction.y, direction.z, 1.f);
      return position.w > 0.f && std::abs(position.x / position.w - x) < 1e-3f && std::abs(position.y / position.w - y) < 1e-3f &&
             std::abs(position.z / position.w - 0.5f) < 1e-3f;
    };
    require(lands(ahead, dxvk::Vector3(250.f, 100.f, 1000.f), 0.25f, 0.1f), "A sky point landed at another place of the face ahead.");
    require(lands(behind, dxvk::Vector3(-1000.f, 300.f, 500.f), 0.5f, 0.3f), "A sky point behind the camera landed at another place of its face.");
    const dxvk::Matrix4 clip = dxvk::skyFaceClip(objectToClip, view, projection(5.f, 200000.f), ahead);
    require((clip * dxvk::Vector4(0.f, 0.f, -1000.f, 1.f)).w < 0.f, "A sky point behind a face landed on it.");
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
    // The engine's local space is world minus the camera position, so its clip matrix is the camera times a translation.
    const Matrix4 localToClip = cameraProjection * view * Matrix4(eye);
    const ShaderRelativeClip exact = solveShaderRelativeClip(localToClip, view, cameraProjection);
    require(exact.accepted && exact.exact, "A camera-relative clip matrix was not solved as a translation.");
    require(length(exact.objectToWorld[3].xyz() - eye) < 2e-3f, "The camera-relative translation is not the camera position.");
    const Vector4 local(-12.f, 0.5f, 30.f, 1.f);
    const Vector4 world = exact.objectToWorld * local;
    require(length(world.xyz() - (local.xyz() + eye)) < 2e-3f, "The replay transform does not give the world position.");

    // Only a translation by the camera's position belongs to the camera. An unturned object's place is its own.
    const ShaderRelativeClipCamera clipCamera(view, cameraProjection);
    require(shaderClipFollowsCamera(exact, clipCamera), "A translation by the camera position is taken for an object's place.");
    for (const Vector3& place : { Vector3(790.f, 40.f, -600.f), Vector3(812.25f, 41.5f, -603.5f), Vector3(0.f) }) {
      const ShaderRelativeClip placed = solveShaderRelativeClip(cameraProjection * view * Matrix4(place), clipCamera);
      require(placed.accepted && placed.exact, "An unturned object was not solved as a translation.");
      require(length(placed.objectToWorld[3].xyz() - place) < 2e-3f, "An unturned object is not at its place.");
      require(!shaderClipFollowsCamera(placed, clipCamera), "An unturned object's place is taken for the camera position.");
    }

    // An object transform inside the clip matrix is found by the general test.
    Matrix4 object;
    object[0] = Vector4(0.f, 0.f, -1.f, 0.f);
    object[2] = Vector4(1.f, 0.f, 0.f, 0.f);
    object[3] = Vector4(5.f, 2.f, -7.f, 1.f);
    const Matrix4 objectToClip = cameraProjection * view * Matrix4(eye) * object;
    const ShaderRelativeClip general = solveShaderRelativeClip(objectToClip, view, cameraProjection);
    require(general.accepted && !general.exact, "A clip matrix with an object transform was not solved by the general test.");
    requireMatrix(general.objectToWorld, Matrix4(eye) * object);

    // A clip matrix scaled as a whole draws the same positions.
    const ShaderRelativeClip scaled = solveShaderRelativeClip(localToClip * 2.f, view, cameraProjection);
    require(scaled.accepted && length(scaled.objectToWorld[3].xyz() - eye) < 2e-3f, "A scaled clip matrix was rejected.");

    // A projection with its own near plane, as a sky or a view model has, stays raster.
    const Matrix4 ownProjection = projection(60.f, 5.f) * view * Matrix4(eye);
    require(!solveShaderRelativeClip(ownProjection, view, cameraProjection).accepted, "A draw with its own projection was accepted.");
    // Another field of view with the same depth range is the camera times a scale about the camera position, which the
    // general test accepts: the main camera then sees the replayed positions where the game drew them.
    const Matrix4 otherFov = projection(40.f, 0.1f) * view * Matrix4(eye);
    const ShaderRelativeClip scaledView = solveShaderRelativeClip(otherFov, view, cameraProjection);
    require(scaledView.accepted && !scaledView.exact, "Another field of view is not the camera times a transform.");
    // That scale is no placement. A first-person weapon is fitted to the scene's view with its own pass's projection, and
    // a draw of the scene does not fit that camera either.
    const Matrix4 weaponProjection = projection(40.f, 5.f);
    require(!isRigidPlacement(scaledView.objectToWorld), "Another field of view was taken for a placement.");
    require(differentFieldOfView(weaponProjection, cameraProjection) && !differentFieldOfView(projection(60.f, 5.f), cameraProjection),
            "Fields of view were compared wrongly.");
    const ShaderRelativeClip weapon = solveShaderRelativeClip(weaponProjection * view * Matrix4(eye) * object, view, weaponProjection);
    require(weapon.accepted && isRigidPlacement(weapon.objectToWorld), "A weapon did not fit its own pass's camera.");
    requireMatrix(weapon.objectToWorld, Matrix4(eye) * object);
    const ShaderRelativeClip sceneDraw = solveShaderRelativeClip(objectToClip, view, projection(40.f, 0.1f));
    require(!sceneDraw.accepted || !isRigidPlacement(sceneDraw.objectToWorld), "A draw of the scene fitted the weapon's camera.");
    // A screen-space matrix has no perspective.
    require(!solveShaderRelativeClip(Matrix4(), view, cameraProjection).accepted, "A matrix without perspective was accepted.");

    // Far from the origin, a clip matrix built in single precision differs from the camera times its transform by
    // rounding alone, which the general test allows for, while a projection of its own still fails.
    {
      const Vector3 farEye(61250.5f, 12.25f, -40500.75f);
      const Matrix4 farView = cameraView(farEye, 0.6f);
      const Matrix4 farClip = cameraProjection * farView * Matrix4(farEye) * object;
      ShaderRelativeClipResidual farResidual;
      const ShaderRelativeClip farFit = solveShaderRelativeClip(farClip, farView, cameraProjection, &farResidual);
      require(farFit.accepted, "Float rounding far from the origin failed a camera-relative fit.");
      // A clip matrix in single precision places the object only within its own rounding of the camera distance.
      require(length(farFit.objectToWorld[3].xyz() - (farEye + Vector3(5.f, 2.f, -7.f))) < 1e-5f * length(farEye),
              "The far camera-relative transform is not the camera position plus the object's.");
      const Matrix4 farSky = projection(60.f, 1.f) * farView * Matrix4(farEye) * object;
      require(!solveShaderRelativeClip(farSky, farView, cameraProjection).accepted,
              "A draw with its own near plane passed far from the origin.");
    }

    // A camera-relative water surface 131072 units away, with a near plane of 5, as a game set them: the clip matrix's
    // depth row is its w row to six digits, so a full inverse places the surface tens of units off.
    {
      Matrix4 gameView;
      gameView[0] = Vector4(1.f, 2.90096e-08f, -2.44497e-15f, 0.f);
      gameView[1] = Vector4(-2.44497e-15f, 1.68563e-07f, 1.f, 0.f);
      gameView[2] = Vector4(-2.90096e-08f, 1.f, -1.68563e-07f, 0.f);
      gameView[3] = Vector4(72151.3906f, -8402.17090f, -639.258972f, 1.f);
      Matrix4 gameProjection;
      gameProjection[0] = Vector4(1.08602f, 0.f, 0.f, 0.f);
      gameProjection[1] = Vector4(0.f, 1.73763f, 0.f, 0.f);
      gameProjection[2] = Vector4(0.f, 0.f, 1.00001526f, 1.f);
      gameProjection[3] = Vector4(0.f, 0.f, -5.00007629f, 0.f);
      // The water's translation relative to the camera, and the clip matrix the game built from it in single precision.
      const Vector3 relative(-58920.6172f, 130432.742f, -8402.16699f);
      const Vector3 cameraPosition(-72151.3906f, 639.258972f, 8402.17090f);
      const Matrix4 waterClip = gameProjection * gameView * Matrix4(cameraPosition) * Matrix4(relative);
      const ShaderRelativeClip water = solveShaderRelativeClip(waterClip, gameView, gameProjection);
      require(water.accepted, "A far camera-relative surface was not fitted.");
      require(length(water.objectToWorld[3].xyz() - (cameraPosition + relative)) < 0.05f,
              "A far camera-relative surface was placed off its position.");
    }

    // Grass with world positions, 65000 units from the origin with a near plane of 5. The game multiplies the matrices in
    // single precision, and at some view angles the rounding of the depth row moves a full inverse's scale by over 1e-3.
    {
      const Vector3 farEye(58502.875f, -29736.496f, 4417.41406f);
      Matrix4 gameProjection;
      gameProjection[0] = Vector4(1.08602118f, 0.f, 0.f, 0.f);
      gameProjection[1] = Vector4(0.f, 1.73763382f, 0.f, 0.f);
      gameProjection[2] = Vector4(0.f, 0.f, 1.00001419f, 1.f);
      gameProjection[3] = Vector4(0.f, 0.f, -5.00007057f, 0.f);
      for (uint32_t step = 0; step < 720; ++step) {
        const float yaw = float(step) * 0.5f * 3.14159265f / 180.f;
        Matrix4 turn;
        turn[0] = Vector4(std::cos(yaw), 0.f, std::sin(yaw), 0.f);
        turn[1] = Vector4(-std::sin(yaw), 0.f, std::cos(yaw), 0.f);
        turn[2] = Vector4(0.f, 1.f, 0.f, 0.f);
        turn[3] = Vector4(0.f, 0.f, 0.f, 1.f);
        const Matrix4 turnToClip = gameProjection * turn;
        const Matrix4 grassClip = turnToClip * Matrix4(-farEye);
        const ShaderRelativeClip grass = solveShaderRelativeClip(grassClip, turn * Matrix4(-farEye), gameProjection);
        require(grass.accepted && grass.exact, "Grass far from the origin was not solved as a translation at every view angle.");
        require(length(grass.objectToWorld[3].xyz()) < 0.05f, "Grass far from the origin moves at some view angles.");
      }
    }

    // A camera position constant confirms the translation.
    Vector4 registers[24] = {};
    registers[16] = Vector4(eye.x, eye.y, eye.z, 1.f);
    require(findShaderTransformRegister(registers, 24, exact.objectToWorld) == 16, "The camera position register was not found.");
    registers[16] = Vector4(0.f);
    require(findShaderTransformRegister(registers, 24, exact.objectToWorld) == -1, "A missing camera position was confirmed.");
  }

  void testRelativeClipResidual() {
    using namespace dxvk;
    const Vector3 eye(812.25f, 41.5f, -603.75f);
    const Matrix4 view = cameraView(eye, 0.6f);
    const Matrix4 cameraProjection = projection(60.f, 0.1f);
    const Matrix4 localToClip = cameraProjection * view * Matrix4(eye);
    ShaderRelativeClipResidual residual;
    require(solveShaderRelativeClip(localToClip, view, cameraProjection, &residual).accepted &&
            residual.stage == ShaderRelativeClipResidual::Stage::Fits && residual.ratio <= 1.0 && residual.axes <= 1e-5,
            "A fitting matrix reported a residual.");

    // Tested against the previous frame's camera, turned and with another near plane, the matrix fails the row test.
    const Matrix4 previousView = cameraView(eye - Vector3(0.4f, 0.f, 0.2f), 0.55f);
    const Matrix4 previousProjection = projection(60.f, 0.5f);
    require(!solveShaderRelativeClip(localToClip, previousView, previousProjection, &residual).accepted, "A stale camera fitted.");
    require(residual.stage == ShaderRelativeClipResidual::Stage::Rows && residual.ratio > 1.0 && residual.row < 4 && residual.column < 4,
            "A stale camera with another near plane did not fail the row test.");
    require(residual.axes > 1e-5, "A turned camera reported the same axes.");
    // A matrix without perspective fails first of all.
    require(!solveShaderRelativeClip(Matrix4(), view, cameraProjection, &residual).accepted &&
            residual.stage == ShaderRelativeClipResidual::Stage::NoPerspective, "A flat matrix was not reported as such.");

    // The draw's own camera comes from its clip matrix and its camera position register, whatever camera came before.
    Matrix4 ownView;
    Matrix4 ownProjection;
    require(shaderRelativeOwnCamera(localToClip, eye, ownView, ownProjection), "The draw's own camera did not split.");
    const Matrix4 ownClip = ownProjection * ownView;
    const Matrix4 trueClip = cameraProjection * view;
    for (uint32_t column = 0; column < 4; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        require(std::abs(ownClip[column][row] - trueClip[column][row]) <= 1e-4f * std::max(1.f, std::abs(trueClip[column][row])),
                "The draw's own camera is not the camera the clip matrix was made with.");
      }
    }
    const ShaderRelativeClip own = solveShaderRelativeClip(localToClip, ownView, ownProjection);
    require(own.accepted && own.exact && length(own.objectToWorld[3].xyz() - eye) < 2e-2f,
            "The clip matrix is not the draw's own camera times the camera position.");

    // The camera position register is the one near the expected eye. A second point within reach is ambiguous.
    Vector4 registers[24] = {};
    registers[3] = Vector4(eye.x + 300.f, eye.y, eye.z, 1.f);
    registers[16] = Vector4(eye.x, eye.y, eye.z, 1.f);
    const Vector3 expected = eye + Vector3(0.3f, 0.f, -0.2f);
    require(findShaderEyeRegister(registers, 24, nullptr, expected, 4.f) == 16, "The camera position register was not found by value.");
    uint64_t mask[1] = { ~(uint64_t(1) << 16) };
    require(findShaderEyeRegister(registers, 24, mask, expected, 4.f) == -1, "A masked register was taken.");
    registers[5] = Vector4(eye.x + 1.f, eye.y, eye.z, 1.f);
    require(findShaderEyeRegister(registers, 24, nullptr, expected, 4.f) == -2, "Two points near the eye were not ambiguous.");
    registers[5] = registers[16];
    require(findShaderEyeRegister(registers, 24, nullptr, expected, 4.f) >= 0, "The same point in two registers was ambiguous.");
  }

  void testUnprojectedCapture() {
    using namespace dxvk;
    // A draw captured with the unpatched shader is unprojected with the camera known at capture time. The correction at
    // the flush moves those provisional positions to where this frame's camera puts the game's clip positions.
    const Matrix4 cameraProjection = projection(60.f, 0.1f);
    const ShaderCameraPose provisional { cameraView(Vector3(812.25f, 41.5f, -603.75f), 0.6f), cameraProjection };
    const ShaderCameraPose frame { cameraView(Vector3(818.f, 42.f, -600.5f), 0.68f), cameraProjection };
    const Matrix4 correction = shaderCaptureReferenceTransform(provisional, frame);
    const Vector3 points[3] = { Vector3(830.f, 40.f, -560.f), Vector3(790.5f, 45.25f, -540.f), Vector3(845.f, 30.f, -580.f) };
    for (const Vector3& point : points) {
      const Vector4 clip = frame.viewToProjection * frame.worldToView * Vector4(point.x, point.y, point.z, 1.f);
      require(clip.w > 0.f, "A test point is behind the camera.");
      const std::optional<Vector3> captured =
        unprojectClipXYW(provisional.viewToProjection * provisional.worldToView, Vector3(clip.x, clip.y, clip.w));
      require(captured.has_value(), "The provisional camera did not unproject.");
      require(length(*captured - point) > 1.f, "The provisional camera already placed the point.");
      const Vector4 corrected = correction * Vector4(captured->x, captured->y, captured->z, 1.f);
      require(length(corrected.xyz() / corrected.w - point) < 2e-2f, "The flush correction did not place the unprojected point.");
    }
    require(shaderCaptureReferenceTransform(frame, frame) == Matrix4(), "The frame camera corrected its own capture.");

    // The scene camera times a rigid placement uses the scene's projection, also with a camera a frame old.
    Matrix4 object;
    object[0] = Vector4(0.f, 0.f, -2.f, 0.f);
    object[1] = Vector4(0.f, 2.f, 0.f, 0.f);
    object[2] = Vector4(2.f, 0.f, 0.f, 0.f);
    object[3] = Vector4(5.f, 2.f, -7.f, 1.f);
    require(shaderClipUsesProjection(cameraProjection * frame.worldToView * object, cameraProjection),
            "The scene camera with a rigid placement was not the scene's projection.");
    require(shaderClipUsesProjection(cameraProjection * provisional.worldToView, cameraProjection),
            "The previous frame's camera was not the scene's projection.");
    // Another field of view, an orthographic projection and a non-uniform scale are another view.
    require(!shaderClipUsesProjection(projection(40.f, 0.1f) * frame.worldToView, cameraProjection),
            "Another field of view was taken for the scene's projection.");
    Matrix4 orthographic;
    orthographic[0] = Vector4(0.01f, 0.f, 0.f, 0.f);
    orthographic[1] = Vector4(0.f, 0.01f, 0.f, 0.f);
    orthographic[2] = Vector4(0.f, 0.f, 1e-4f, 0.f);
    require(!shaderClipUsesProjection(orthographic * frame.worldToView, cameraProjection), "An orthographic view was accepted.");
    Matrix4 stretched;
    stretched[0] = Vector4(3.f, 0.f, 0.f, 0.f);
    require(!shaderClipUsesProjection(cameraProjection * frame.worldToView * stretched, cameraProjection),
            "A non-uniform scale was accepted.");
  }

  uint64_t hashRegisters(const dxvk::Vector4* pRegisters, uint32_t count) {
    return XXH3_64bits(pRegisters, count * sizeof(dxvk::Vector4));
  }

  void testEyeRegistersStableIdentity() {
    using namespace dxvk;
    ShaderEyeRegisters eyes;
    constexpr uint32_t kCount = 8;
    const Vector3 plants[2] = { Vector3(803.1f, 40.2f, -590.7f), Vector3(820.6f, 39.8f, -611.3f) };
    uint64_t firstStable = 0;
    for (uint32_t frame = 0; frame < 12; ++frame) {
      const Vector3 eye(812.25f + 0.37f * frame, 41.5f + 0.01f * frame, -603.75f - 0.29f * frame);
      // The game subtracts in float, and the eye is solved from the clip matrix with its own rounding.
      const Vector3 solved = eye + Vector3(float(frame % 3) * 1e-4f, -float(frame % 2) * 1e-4f, 5e-5f);
      Vector4 registers[kCount] = {};
      registers[0] = Vector4(eye.x, eye.y, eye.z, 1.f);
      for (uint32_t plant = 0; plant < 2; ++plant) {
        const Vector3 offset = plants[plant] - eye;
        registers[2 + plant * 3] = Vector4(offset.x, offset.y, offset.z, 1.f);
        registers[3 + plant * 3] = Vector4(0.8f, 0.f, 0.6f, 0.f);
        registers[4 + plant * 3] = Vector4(1.f, 1.f, 1.f, 0.f);
      }
      Vector4 replayed[kCount];
      std::copy_n(registers, kCount, replayed);
      std::vector<std::pair<uint32_t, Vector4>> rewritten;
      eyes.stabilize(7, 42, solved, registers, kCount, &rewritten);
      for (const auto& [reg, value] : rewritten) {
        replayed[reg] = value;
      }
      require(hashRegisters(replayed, kCount) == hashRegisters(registers, kCount), "The rewritten registers were not all listed.");
      const uint64_t hash = hashRegisters(registers, kCount);
      if (frame == 1) {
        firstStable = hash;
      } else if (frame > 1) {
        require(hash == firstStable, "A moving camera changed the identity of a camera-relative draw.");
      }
      eyes.finishFrame();
    }

    // A plant that moves in the world changes the identity.
    const Vector3 eye(820.f, 41.6f, -610.f);
    Vector4 registers[kCount] = {};
    registers[0] = Vector4(eye.x, eye.y, eye.z, 1.f);
    for (uint32_t plant = 0; plant < 2; ++plant) {
      const Vector3 offset = plants[plant] + Vector3(plant == 1 ? 0.5f : 0.f, 0.f, 0.f) - eye;
      registers[2 + plant * 3] = Vector4(offset.x, offset.y, offset.z, 1.f);
      registers[3 + plant * 3] = Vector4(0.8f, 0.f, 0.6f, 0.f);
      registers[4 + plant * 3] = Vector4(1.f, 1.f, 1.f, 0.f);
    }
    eyes.stabilize(7, 42, eye, registers, kCount);
    require(hashRegisters(registers, kCount) != firstStable, "A plant that moved kept its identity.");
    require(std::abs(registers[5].x - (plants[1].x + 0.5f)) < 1e-2f, "A camera-relative register was not rewritten as its world value.");
    require(registers[3].x == 0.8f && registers[4].x == 1.f, "A register that does not follow the camera was rewritten.");
  }

  // Copies drawn in a changing order keep their identities, since each is matched to its sample by place.
  void testEyeRegistersCopiesInAnyOrder() {
    using namespace dxvk;
    constexpr uint32_t kCount = 4;
    const Vector3 plants[3] = { Vector3(803.1f, 40.2f, -590.7f), Vector3(820.6f, 39.8f, -611.3f), Vector3(790.4f, 41.1f, -620.9f) };
    ShaderEyeRegisters eyes;
    uint64_t firstStable[3] = {};
    for (uint32_t frame = 0; frame < 16; ++frame) {
      const Vector3 eye(812.25f + 0.37f * frame, 41.5f + 0.01f * frame, -603.75f - 0.29f * frame);
      // The eye is solved from the clip matrix with its own rounding.
      const Vector3 solved = eye + Vector3(float(frame % 3) * 1e-4f, -float(frame % 2) * 1e-4f, 5e-5f);
      // The first frames draw in one order, so the following registers are learned. Later frames rotate the order.
      const uint32_t start = frame < 4 ? 0 : frame % 3;
      for (uint32_t n = 0; n < 3; ++n) {
        const uint32_t plant = (start + n) % 3;
        Vector4 registers[kCount] = {};
        const Vector3 offset = plants[plant] - eye;
        registers[0] = Vector4(offset.x, offset.y, offset.z, 1.f);
        registers[1] = Vector4(0.8f, 0.f, 0.6f, 0.f);
        registers[2] = Vector4(float(plant), 1.f, 1.f, 0.f);
        eyes.stabilize(9, 77, solved, registers, kCount);
        const uint64_t hash = hashRegisters(registers, kCount);
        if (frame == 2) {
          firstStable[plant] = hash;
        } else if (frame > 2) {
          require(hash == firstStable[plant], "A copy drawn in another order changed its identity.");
          require(std::abs(registers[0].x - plants[plant].x) < 1e-2f, "A copy took another copy's world value.");
        }
      }
      eyes.finishFrame();
    }
  }

  // The capture check finds used slots the capture left unwritten and measures the distance to the game's own clip
  // positions, which stays finite for vertices near and behind the camera.
  void testCaptureCheck() {
    using namespace dxvk;
    constexpr uint32_t kStride = 48;
    constexpr uint32_t kVertices = 64;
    std::vector<uint8_t> captured(kVertices * kStride, 0);
    std::vector<uint8_t> own(kVertices * kStride, 0);
    const auto store = [&](std::vector<uint8_t>& buffer, uint32_t slot, Vector3 value) {
      std::memcpy(buffer.data() + slot * kStride, &value, sizeof(value));
    };
    const auto mark = [&](std::vector<uint8_t>& buffer, uint32_t slot) {
      const uint32_t marker[3] = { kCaptureCheckMarker, kCaptureCheckMarker, kCaptureCheckMarker };
      std::memcpy(buffer.data() + slot * kStride, marker, sizeof(marker));
    };

    // The camera looks down +z from z = -10 with a perspective divide, its near plane at w = 0.5.
    Matrix4 drawCamera;
    drawCamera[0] = Vector4(1.f, 0.f, 0.f, 0.f);
    drawCamera[1] = Vector4(0.f, 1.f, 0.f, 0.f);
    drawCamera[2] = Vector4(0.f, 0.f, 1.f, 1.f);
    drawCamera[3] = Vector4(0.f, 0.f, 0.f, 10.f);
    Matrix4 objectToWorld;
    objectToWorld[3] = Vector4(100.f, -50.f, 7.f, 1.f);
    Matrix4 worldOffset;
    worldOffset[3] = Vector4(-100.f, 50.f, -7.f, 1.f);
    const Matrix4 worldToClip = drawCamera * worldOffset;
    const auto clipOf = [&](const Vector3& object) {
      const Vector4 clip = worldToClip * (objectToWorld * Vector4(object.x, object.y, object.z, 1.f));
      return Vector3(clip.x, clip.y, clip.w);
    };
    std::vector<Vector3> objects(kVertices);
    for (uint32_t slot = 0; slot < kVertices; ++slot) {
      objects[slot] = Vector3(float(slot % 4) - 1.5f, float((slot / 4) % 4) - 1.5f, float(slot / 16));
      store(captured, slot, objects[slot]);
      store(own, slot, clipOf(objects[slot]));
    }

    CaptureCheckInput input;
    input.pCaptured = captured.data();
    input.pOwnClip = own.data();
    input.stride = kStride;
    input.vertexCount = kVertices;
    input.objectToWorld = objectToWorld;
    input.worldToClip = worldToClip;
    input.nearW = 0.5f;
    input.viewportWidth = 200.f;
    input.viewportHeight = 100.f;
    CaptureCheckResult result = checkCapture(input);
    require(result.referenced == kVertices && result.unwritten == 0 && result.compared == kVertices,
            "A complete capture was not compared in full.");
    require(result.maxPixels < 1e-2f, "A correct capture differs on screen.");
    require(result.boundsMin.x <= result.boundsMax.x && result.boundsMin.y <= result.boundsMax.y && result.boundsMin.z <= result.boundsMax.z,
            "A complete capture has no bounds.");
    require(result.placed == kVertices && result.maxPlacement < 1e-3f,
            "Unprojecting the game's clip positions does not place a correct capture where the replay does.");
    // The cross-check measures the full 3D distance to the replay, and the object's size is its box diagonal.
    {
      CaptureCheckInput cross = input;
      cross.crossCheck = true;
      cross.crossCheckWorldToClip = worldToClip;
      const CaptureCheckResult same = checkCapture(cross);
      float largest = 0.f;
      for (const float offset : same.crossOffsets) {
        largest = std::max(largest, offset);
      }
      require(same.crossOffsets.size() == kVertices && largest < 1e-3f, "The cross-check moved a correct capture.");
      require(std::abs(same.objectSize - std::sqrt(27.f)) < 1e-3f, "The cross-check object size is not the box diagonal.");
      std::vector<uint8_t> raised(kVertices * kStride, 0);
      for (uint32_t slot = 0; slot < kVertices; ++slot) {
        store(raised, slot, clipOf(objects[slot] + Vector3(0.f, 0.f, 0.5f)));
      }
      cross.pOwnClip = raised.data();
      const CaptureCheckResult moved = checkCapture(cross);
      bool allHalf = moved.crossOffsets.size() == kVertices;
      for (const float offset : moved.crossOffsets) {
        allHalf = allHalf && std::abs(offset - 0.5f) < 1e-3f;
      }
      require(allHalf, "The cross-check did not measure a shift along the up axis.");

      // The followed point is the compared slot lowest along the up axis, and later checks report the same slot.
      CaptureCheckInput anchored = input;
      anchored.crossCheckSecond = true;
      anchored.crossCheckSecondWorldToClip = worldToClip;
      anchored.anchor = -1;
      const CaptureCheckResult chosen = checkCapture(anchored);
      require(chosen.anchor >= 0 && objects[chosen.anchor].z == 0.f && chosen.anchorSecondValid &&
              length(chosen.anchorSecond - chosen.anchorReplay) < 1e-3f, "The followed point is not the lowest compared slot.");
      anchored.anchor = 5;
      const CaptureCheckResult again = checkCapture(anchored);
      require(again.anchor == 5, "A later check did not report the chosen slot.");
      anchored.anchor = -2;
      require(checkCapture(anchored).anchor == -1, "A check without a followed point reported one.");
    }

    // A game camera half a unit off along x places every vertex half a unit off across the up axis (z), and a shift
    // along the up axis is not counted.
    {
      std::vector<uint8_t> shifted(kVertices * kStride, 0);
      for (uint32_t slot = 0; slot < kVertices; ++slot) {
        store(shifted, slot, clipOf(objects[slot] + Vector3(0.5f, 0.f, 0.f)));
      }
      CaptureCheckInput moved = input;
      moved.pOwnClip = shifted.data();
      const CaptureCheckResult offset = checkCapture(moved);
      require(std::abs(offset.medianPlacement - 0.5f) < 1e-3f && std::abs(offset.maxPlacement - 0.5f) < 1e-3f,
              "A placement half a unit off across the up axis was not measured as such.");
      for (uint32_t slot = 0; slot < kVertices; ++slot) {
        store(shifted, slot, clipOf(objects[slot] + Vector3(0.f, 0.f, 0.5f)));
      }
      require(checkCapture(moved).maxPlacement < 1e-3f, "A placement off along the up axis was counted across it.");
      const std::optional<Vector3> back = unprojectClipXYW(worldToClip, clipOf(Vector3(1.f, 2.f, 3.f)));
      const Vector4 expected = objectToWorld * Vector4(1.f, 2.f, 3.f, 1.f);
      require(back.has_value() && length(*back - Vector3(expected.x, expected.y, expected.z)) < 1e-3f,
              "Clip x, y and w were not unprojected to their world position.");
    }

    // Slot 3 is unused, so its marker does not count. Slots 5 and 9 are used and unwritten, and index 70 is out of range.
    // Slot 10 of the replay lies one unit off in x.
    std::vector<uint32_t> indices;
    for (uint32_t slot = 0; slot < kVertices; ++slot) {
      if (slot != 3) {
        indices.push_back(slot);
      }
    }
    indices.push_back(70);
    input.indices = indices;
    mark(captured, 3);
    mark(captured, 5);
    mark(captured, 9);
    store(captured, 10, objects[10] + Vector3(1.f, 0.f, 0.f));
    result = checkCapture(input);
    require(result.referenced == kVertices - 1 && result.unwritten == 2 && result.firstUnwritten == 5 && result.lastUnwritten == 9 &&
            result.outOfRange == 1, "Unwritten or out-of-range slots were miscounted.");
    const float expected = 0.5f * 200.f * (1.f / (objects[10].z + 10.f));
    require(result.compared == kVertices - 3 && std::abs(result.maxPixels - expected) < 0.05f * expected,
            "The screen distance of a moved vertex is wrong.");
    require(result.medianPixels < 1e-2f, "One moved vertex changed the other distances.");

    // A slot the game's own capture left unwritten counts on its own. A vertex behind the camera is counted and still
    // compared, with its distance scaled by the near plane instead of its w.
    store(captured, 10, objects[10]);
    mark(own, 0);
    objects[1] = Vector3(0.f, 0.f, -10.5f);
    store(captured, 1, objects[1]);
    store(own, 1, clipOf(objects[1]) + Vector3(0.01f, 0.f, 0.f));
    result = checkCapture(input);
    require(result.ownUnwritten == 1 && result.behindOwn == 1 && result.behindReplay == 1, "Own unwritten or behind slots were miscounted.");
    require(result.compared == kVertices - 4 && std::abs(result.maxPixels - 0.5f * 200.f * 0.01f / 0.5f) < 1e-2f,
            "A vertex behind the camera was not compared with the near plane's scale.");

    // A perspective projection with depth 0 at view z = 0.5 has its near plane at w = 0.5.
    Matrix4 perspective;
    perspective[2] = Vector4(0.f, 0.f, 100.f / 99.5f, 1.f);
    perspective[3] = Vector4(0.f, 0.f, -50.f / 99.5f, 0.f);
    require(std::abs(projectionNearW(perspective) - 0.5f) < 1e-4f, "The near plane's w is wrong.");

    // A second replay that matches the first differs nowhere, and one changed position counts once.
    std::vector<uint8_t> repeat = captured;
    input.pRepeat = repeat.data();
    result = checkCapture(input);
    require(result.repeatDiffers == 0, "A repeated replay that matches the first was counted as different.");
    store(repeat, 12, Vector3(0.3f, 0.f, 0.5f));
    result = checkCapture(input);
    require(result.repeatDiffers == 1, "A repeated replay with one moved vertex was miscounted.");

    require(drawInstanceCount(0, 34) == 1 && drawInstanceCount(2, 34) == 34 && drawInstanceCount(2, 0) == 1 &&
            drawInstanceCount(1, 0x40000005u) == 5, "The draw's instance count is wrong.");
  }

  // The replay scales the placing matrix by kHiddenTagScale. A vertex the shader moves to a fixed clip position, as
  // clip + weight * (constant - clip) does, keeps the constant's w, while placed and skinned vertices keep the scale.
  // A floor over the terrain chunk under a house is stacked; one that sits on it, or that the chunk covers too little
  // of, is not. A box over a corner of the chunk overlaps it across the up axis, one beside it does not.
  void testBoxStackedAbove() {
    using namespace dxvk;
    const Vector3 chunkMin(822.8f, 32.53f, 1042.8f);
    const Vector3 chunkMax(857.8f, 32.84f, 1071.9f);
    require(boxStackedAbove(Vector3(838.9f, 33.367f, 1052.9f), Vector3(848.2f, 33.367f, 1061.7f), chunkMin, chunkMax, 1, 0.3f),
            "stacked: a floor half a unit above the chunk");
    require(!boxStackedAbove(Vector3(840.2f, 32.62f, 1070.6f), Vector3(854.3f, 32.62f, 1080.1f), chunkMin, chunkMax, 1, 0.3f),
            "stacked: a floor within the chunk's height range");
    require(!boxStackedAbove(Vector3(850.f, 33.367f, 1065.f), Vector3(870.f, 33.367f, 1090.f), chunkMin, chunkMax, 1, 0.3f),
            "stacked: the chunk under less than half of the floor");
    require(boxFootprintsOverlap(Vector3(850.f, 33.f, 1065.f), Vector3(870.f, 34.f, 1090.f), chunkMin, chunkMax, 1),
            "footprints: a box over a corner of the chunk overlaps it");
    require(!boxFootprintsOverlap(Vector3(860.f, 32.f, 1065.f), Vector3(870.f, 34.f, 1090.f), chunkMin, chunkMax, 1),
            "footprints: a box beside the chunk does not overlap it");
  }

  // Two floors at one height lie in one plane, and so does a mesh drawn twice. Two pieces of uneven ground with the same
  // bounds do not.
  void testSamePlane() {
    using namespace dxvk;
    constexpr float kTolerance = 0.00025f;
    const auto mesh = [](uint32_t triangles, const Vector3& minPos, const Vector3& maxPos) {
      GroundFacing facing;
      facing.meshTriangles = triangles;
      facing.minPos = minPos;
      facing.maxPos = maxPos;
      return facing;
    };
    const Vector3 chunkMin(768.f, 30.6244f, 768.f);
    const Vector3 chunkMax(1024.f, 88.974f, 1024.f);
    const GroundFacing piece = mesh(1423, chunkMin, chunkMax);
    require(!liesInSamePlane(piece, mesh(1074, chunkMin, chunkMax), 1, kTolerance), "same plane: two pieces of one uneven chunk");
    require(liesInSamePlane(piece, mesh(1423, chunkMin, chunkMax), 1, kTolerance), "same plane: an uneven mesh drawn twice");
    require(!liesInSamePlane(piece, mesh(1423, chunkMin, Vector3(1000.f, 88.974f, 1024.f)), 1, kTolerance),
            "same plane: uneven meshes with other bounds");
    const GroundFacing floor = mesh(59, Vector3(824.2f, 33.3694f, 1020.f), Vector3(830.6f, 33.3694f, 1027.4f));
    require(liesInSamePlane(floor, mesh(79, Vector3(826.2f, 33.3694f, 1022.4f), Vector3(836.4f, 33.3694f, 1030.4f)), 1, kTolerance),
            "same plane: two overlapping floors at one height");
    require(!liesInSamePlane(floor, mesh(79, Vector3(826.2f, 33.3704f, 1022.4f), Vector3(836.4f, 33.3704f, 1030.4f)), 1, kTolerance),
            "same plane: a floor a millimetre above another");
    require(!liesInSamePlane(floor, mesh(79, Vector3(840.f, 33.3694f, 1022.4f), Vector3(850.f, 33.3694f, 1030.4f)), 1, kTolerance),
            "same plane: two floors beside each other");
  }

  // A texture that is written again frame after frame, and one that is filled now and then.
  void testTextureRewrites() {
    dxvk::TextureRewrites painted;
    require(!painted.note(3, 100) && !painted.note(3, 101), "texture rewrites: a texture at rest");
    require(!painted.note(4, 102), "texture rewrites: one upload");
    require(!painted.note(5, 102), "texture rewrites: two uploads in one frame");
    require(painted.note(6, 103) && painted.note(6, 103) && painted.note(7, 104), "texture rewrites: an upload in every frame");
    for (uint32_t frame = 105; frame < 104 + dxvk::TextureRewrites::kRestFrames; ++frame) {
      require(painted.note(7, frame), "texture rewrites: the texture has not rested long enough");
    }
    require(!painted.note(7, 104 + dxvk::TextureRewrites::kRestFrames), "texture rewrites: the texture rests again");

    dxvk::TextureRewrites streamed;
    for (uint32_t i = 0; i < 20; ++i) {
      require(!streamed.note(i, 200 + 3 * i), "texture rewrites: an upload every third frame");
    }
    dxvk::TextureRewrites unseen;
    require(!unseen.note(1, 10) && !unseen.note(9, 400), "texture rewrites: uploads while no draw read the texture");
  }

  // Seen from above, a floor over a lot and a deck or a carport roof over it are stacked. A lot over a distant slope, whose
  // box reaches under the lot but whose triangles leave its place free, is not.
  void testCoverStackedAbove() {
    using namespace dxvk;
    static constexpr uint32_t kStride = 48;
    constexpr float kGap = 0.3f;
    struct Quad {
      float x0, z0, x1, z1;
      float y0, y1;   // the height at x0 and at x1
    };
    const auto cover = [](const std::vector<Quad>& quads) {
      std::vector<uint8_t> vertices(quads.size() * 4 * kStride, 0);
      std::vector<uint32_t> indices;
      for (uint32_t i = 0; i < quads.size(); ++i) {
        const Quad& q = quads[i];
        const Vector3 corners[4] = { Vector3(q.x0, q.y0, q.z0), Vector3(q.x1, q.y1, q.z0), Vector3(q.x1, q.y1, q.z1), Vector3(q.x0, q.y0, q.z1) };
        for (uint32_t c = 0; c < 4; ++c) {
          std::memcpy(vertices.data() + size_t(i * 4 + c) * kStride, &corners[c], sizeof(Vector3));
        }
        for (const uint32_t c : { 0u, 1u, 2u, 0u, 2u, 3u }) {
          indices.push_back(i * 4 + c);
        }
      }
      const uint32_t count = uint32_t(quads.size() * 4);
      const GroundFacing facing = measureGroundFacing(vertices.data(), kStride, count, indices, Vector3(0.f, 1.f, 0.f), 0.3f);
      return measureGroundCover(vertices.data(), kStride, count, indices, facing.minPos, facing.maxPos, 1);
    };
    const GroundCover lot = cover({ { 823.f, 1043.f, 858.f, 1072.f, 32.6f, 32.8f } });
    const GroundCover floor = cover({ { 839.f, 1053.f, 848.f, 1062.f, 33.4f, 33.4f } });
    const GroundCover deck = cover({ { 836.f, 1060.f, 850.f, 1070.f, 33.1f, 33.1f } });
    const GroundCover carport = cover({ { 824.f, 1044.f, 832.f, 1050.f, 35.5f, 35.5f } });
    require(coverStackedAbove(floor, lot, 1, kGap) && !coverStackedAbove(lot, floor, 1, kGap), "cover: a floor over the lot");
    require(coverStackedAbove(deck, lot, 1, kGap) && !coverStackedAbove(lot, deck, 1, kGap), "cover: a deck over the lot");
    require(coverStackedAbove(carport, lot, 1, kGap) && !coverStackedAbove(lot, carport, 1, kGap), "cover: a carport roof over the lot");
    // The slope runs around the lot's place, up to 30 units high, all of its box below the lot.
    const GroundCover slope = cover({ { 768.f, 1024.f, 823.f, 1088.f, -17.f, 30.f }, { 858.f, 1024.f, 896.f, 1088.f, 30.f, 30.f },
                                      { 823.f, 1024.f, 858.f, 1043.f, 30.f, 30.f }, { 823.f, 1072.f, 858.f, 1088.f, 30.f, 30.f } });
    require(boxStackedAbove(lot.minPos, lot.maxPos, slope.minPos, slope.maxPos, 1, kGap), "cover: the boxes alone stack the lot");
    require(!coverStackedAbove(lot, slope, 1, kGap), "cover: a lot in a gap of the distant slope's triangles");
    // A path on the lot within the gap, and a floor with half of it over the lot's edge.
    require(!coverStackedAbove(cover({ { 830.f, 1050.f, 840.f, 1052.f, 32.9f, 32.9f } }), lot, 1, kGap), "cover: a path on the lot");
    require(!coverStackedAbove(cover({ { 850.f, 1050.f, 880.f, 1060.f, 33.4f, 33.4f } }), lot, 1, kGap), "cover: a floor mostly beside the lot");
    require(!coverStackedAbove(GroundCover(), lot, 1, kGap) && !coverStackedAbove(lot, GroundCover(), 1, kGap), "cover: nothing measured");

    // A line on the lot, one across the edge of two lots, and one along a steep hill rest on their ground.
    const auto rests = [&](const GroundCover& mesh, const std::vector<const GroundCover*>& grounds) { return coverRestsOn(mesh, grounds, 1, kGap); };
    const GroundCover nextLot = cover({ { 858.f, 1043.f, 893.f, 1072.f, 32.8f, 32.6f } });
    const GroundCover hill = cover({ { 0.f, 0.f, 64.f, 64.f, 0.f, 64.f } });
    require(rests(cover({ { 830.f, 1050.f, 840.f, 1052.f, 32.7f, 32.8f } }), { &lot }) == true, "rests: a line on the lot");
    require(rests(cover({ { 848.f, 1050.f, 868.f, 1052.f, 32.8f, 32.8f } }), { &lot, &nextLot }) == true, "rests: a line across two lots");
    require(rests(cover({ { 848.f, 1050.f, 888.f, 1052.f, 32.8f, 32.8f } }), { &lot }) == false, "rests: a line mostly beside its ground");
    require(rests(cover({ { 10.f, 10.f, 50.f, 12.f, 10.1f, 50.1f } }), { &hill }) == true, "rests: a line up a hill");
    // A sheet over the foot of the hill floats, although the hill's box reaches above it.
    const GroundCover sheet = cover({ { 2.f, 4.f, 30.f, 40.f, 40.f, 42.f } });
    require(hill.maxPos.y > sheet.minPos.y && rests(sheet, { &hill }) == false, "rests: a sheet that floats over the foot of a hill");
    require(rests(sheet, {}) == false, "rests: no ground at all");
    require(!rests(GroundCover(), { &lot }).has_value(), "rests: nothing measured");
  }

  // The measured sun's direction becomes NUMOS's sun angles in its Y-up frame, for Y-up and Z-up engines and with the
  // sky's up axis flipped.
  void testNumosSunAngles() {
    using namespace dxvk;
    constexpr float kRadians = 3.14159265358979f / 180.f;
    const auto agrees = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    const float cases[][2] = { { 60.f, 17.f }, { -10.f, 250.f }, { 5.f, 359.f }, { 45.f, 180.f } };
    for (const auto& c : cases) {
      const float e = c[0] * kRadians;
      const float a = c[1] * kRadians;
      const float east = std::cos(e) * std::sin(a);
      const float up = std::sin(e);
      const float north = std::cos(e) * std::cos(a);
      const struct { Vector3 engine; bool zUp; bool flip; } forms[] = {
        { Vector3(east, up, north), false, false },
        { Vector3(east, north, up), true, false },
        { Vector3(east, -up, north), false, true },
        { Vector3(east, north, -up), true, true },
        { Vector3(east, up, north) * 5.f, false, false },
      };
      for (const auto& form : forms) {
        NumosSunAngles angles;
        require(numosSunAngles(form.engine, form.zUp, form.flip, angles), "NUMOS sun: a valid direction is refused.");
        require(agrees(angles.elevationDeg, c[0]), "NUMOS sun: wrong elevation.");
        require(agrees(angles.rotationDeg, c[1]), "NUMOS sun: wrong rotation.");
      }
    }
    NumosSunAngles angles;
    require(!numosSunAngles(Vector3(0.f, 0.f, 0.f), false, false, angles), "NUMOS sun: a zero direction is accepted.");
    // The axis measured in a Y-up test scene, the light travelling down: the sun stands about 60 degrees high.
    require(numosSunAngles(-Vector3(-0.2673f, -0.8701f, -0.414f), false, false, angles) && agrees(angles.elevationDeg, 60.47f) &&
            std::fabs(angles.rotationDeg - 32.85f) < 0.05f, "NUMOS sun: the measured scene axis gives the wrong angles.");
  }

  void testGameSkyNames() {
    using namespace dxvk;
    const GameSkyConstant plain = parseGameSkyConstant(" SunVector ");
    require(plain.name == "SunVector" && plain.component == -1, "game sky: a plain name is misread.");
    const GameSkyConstant x = parseGameSkyConstant("ShaderDayNightParameters.x");
    require(x.name == "ShaderDayNightParameters" && x.component == 0, "game sky: Name.x is misread.");
    const GameSkyConstant w = parseGameSkyConstant("TimeData.w");
    require(w.name == "TimeData" && w.component == 3, "game sky: Name.w is misread.");
    const GameSkyConstant other = parseGameSkyConstant("Struct.q");
    require(other.name == "Struct.q" && other.component == -1, "game sky: a dot without a component cuts the name.");
    require(parseGameSkyConstant("").name.empty(), "game sky: an empty option gives a name.");
  }

  void testGameSkyMajority() {
    using namespace dxvk;
    // The sky dome's pixel shader can hold the sun of a few frames ago while every other shader has the current one.
    const Vector4 stale(-0.913f, 0.222f, 0.342f, 0.f);
    const Vector4 current(-0.764f, -0.547f, 0.342f, 0.f);
    GameSkyVotes votes;
    require(!votes.winner().has_value(), "game sky: an empty frame has a winner.");
    votes.add(stale);
    for (int i = 0; i < 40; ++i) {
      votes.add(current);
    }
    const std::optional<Vector4> winner = votes.winner();
    require(winner.has_value() && winner->x == current.x && winner->y == current.y, "game sky: the stale value wins the vote.");
    require(votes.draws() == 41 && votes.distinctValues() == 2, "game sky: the votes are miscounted.");
    GameSkyVotes tie;
    tie.add(current);
    tie.add(stale);
    require(tie.winner()->x == current.x, "game sky: a tie does not go to the value seen first.");
    votes.clear();
    require(!votes.winner().has_value() && votes.draws() == 0, "game sky: clear keeps votes.");
  }

  void testGameSkyFallback() {
    using namespace dxvk;
    GameSkyTracker tracker;
    GameSkyFrame drawn;
    drawn.drew = true;
    tracker.update(drawn, 1.f, 24.f);
    require(tracker.source() == GameSkySource::None, "game sky: a frame without the sun finds one.");
    require(gameSkyRoute(tracker.source()) == GameSkyRoute::Settings, "game sky: no source does not leave the settings.");

    GameSkyFrame withSun = drawn;
    withSun.sun = Vector4(0.f, 2.f, 0.f, 7.f);
    tracker.update(withSun, 1.f / 60.f, 24.f);
    require(tracker.source() == GameSkySource::Game, "game sky: the sun is not taken.");
    require(std::fabs(tracker.towardSun()->y - 1.f) < 1e-6f, "game sky: the sun is not normalized.");
    require(gameSkyRoute(tracker.source()) == GameSkyRoute::Game, "game sky: the found sun does not place the sky's sun.");

    // Loading screens draw nothing and hold without a limit.
    GameSkyFrame empty;
    for (int i = 0; i < 100; ++i) {
      tracker.update(empty, 1.f, 24.f);
    }
    require(tracker.source() == GameSkySource::Game, "game sky: frames without draws lose the sun.");

    // Drawn frames without the sun lose it after the hold time.
    tracker.update(drawn, 4.f, 24.f);
    require(tracker.source() == GameSkySource::Game, "game sky: the sun is lost before the hold time.");
    tracker.update(drawn, 2.f, 24.f);
    require(tracker.source() == GameSkySource::Lost, "game sky: the sun is held past the hold time.");
    require(tracker.towardSun().has_value(), "game sky: a lost sun forgets its last direction.");
    require(gameSkyRoute(tracker.source()) == GameSkyRoute::HeldGame, "game sky: a lost sun is dropped.");
    tracker.update(withSun, 1.f / 60.f, 24.f);
    require(tracker.source() == GameSkySource::Game, "game sky: a returning sun is not taken back.");

    // A zero vector is no sun.
    GameSkyFrame zero = drawn;
    zero.sun = Vector4(0.f, 0.f, 0.f, 0.f);
    tracker.update(zero, 6.f, 24.f);
    require(tracker.source() == GameSkySource::Lost, "game sky: a zero vector counts as a sun.");
  }

  void testGameSkyMoonAndClock() {
    using namespace dxvk;
    constexpr float kHoursPerDay = 24.f;
    GameSkyTracker tracker;
    GameSkyFrame frame;
    frame.drew = true;
    frame.sun = Vector4(-0.9f, -0.26f, 0.342f, 0.f);
    frame.moonSwitch = Vector4(0.2f, 1.f, 0.f, 0.f);
    frame.moonSwitchComponent = 0;
    tracker.update(frame, 0.1f, kHoursPerDay);
    require(!tracker.moonIsDominant(), "game sky: the moon lights the night without a moon direction.");
    frame.moon = Vector4(0.92f, 0.18f, -0.35f, 0.f);
    tracker.update(frame, 0.1f, kHoursPerDay);
    require(!tracker.moonIsDominant(), "game sky: the moon lights the night below the switch level.");
    frame.moonSwitch = Vector4(1.f, 1.f, 0.f, 0.f);
    tracker.update(frame, 0.1f, kHoursPerDay);
    require(tracker.moonIsDominant(), "game sky: the switch above its level does not give the moon.");
    // The y component (the night blend) is 1 all the while; only the configured component counts.
    frame.moonSwitch = Vector4(0.f, 1.f, 0.f, 0.f);
    tracker.update(frame, 0.1f, kHoursPerDay);
    require(!tracker.moonIsDominant(), "game sky: the switch reads the wrong component.");
    frame.moonSwitch = Vector4(1.f, 1.f, 0.f, 0.f);
    tracker.update(frame, 0.1f, kHoursPerDay);
    frame.moonSwitch.reset();
    tracker.update(frame, 0.1f, kHoursPerDay);
    require(tracker.moonIsDominant(), "game sky: a frame without the switch drops the moon.");

    // The clock: a fraction of the day times 24, running while it moves, standing still while paused.
    frame.clock = Vector4(152.f, 0.27f, 1.f, 0.85f);
    frame.clockComponent = 3;
    tracker.update(frame, 0.1f, kHoursPerDay);
    require(tracker.timeOfDayHours().has_value() && std::fabs(*tracker.timeOfDayHours() - 20.4f) < 1e-4f,
            "game sky: the clock is misread.");
    tracker.update(frame, 0.1f, kHoursPerDay);
    require(!tracker.clockRunning(), "game sky: a paused clock runs.");
    frame.clock->w = 0.851f;
    tracker.update(frame, 0.1f, kHoursPerDay);
    require(tracker.clockRunning(), "game sky: a moving clock stands still.");
    frame.clock->w = 1.25f;
    tracker.update(frame, 0.1f, kHoursPerDay);
    require(std::fabs(*tracker.timeOfDayHours() - 6.f) < 1e-4f, "game sky: the clock does not wrap at 24 hours.");
  }

  // A mirror's view is cut by its own plane and the sides of its outline; a water reflection by one plane only.
  void testWindowView() {
    using namespace dxvk;
    const Vector4 mirror[] = { Vector4(0.298061f, 0.0523603f, 35.0701f, -34.3994f), Vector4(1.f, 0.f, 0.f, 0.202257f),
                               Vector4(-1.f, 0.f, 0.f, -0.159064f), Vector4(0.f, 1.f, 0.f, 0.3f), Vector4(0.f, -1.f, 0.f, 0.1f) };
    require(isWindowView(mirror, 5), "A mirror view is not found.");
    require(!isWindowView(mirror, 1), "One clip plane counts as a mirror view.");
    require(!isWindowView(mirror + 1, 4), "Four screen sides without a mirror plane count as a mirror view.");
    require(!isWindowView(mirror, 3), "Two sides count as a window.");
    require(!isWindowView(nullptr, 0), "No clip plane counts as a mirror view.");
    const Vector4 unset[] = { mirror[1], mirror[2], mirror[3], Vector4(0.f, 0.f, 0.f, 0.f) };
    require(!isWindowView(unset, 4), "An unset plane counts as the mirror's plane.");
  }

  // A clip plane given in clip space keeps the same world points once it is moved into world space.
  void testClipPlaneToWorld() {
    using namespace dxvk;
    Matrix4 worldToView;
    worldToView[0] = Vector4(0.8f, 0.f, -0.6f, 0.f);
    worldToView[1] = Vector4(0.f, 1.f, 0.f, 0.f);
    worldToView[2] = Vector4(0.6f, 0.f, 0.8f, 0.f);
    worldToView[3] = Vector4(-3.f, -1.5f, 7.f, 1.f);
    Matrix4 viewToProjection;
    viewToProjection[0] = Vector4(1.2f, 0.f, 0.f, 0.f);
    viewToProjection[1] = Vector4(0.f, 1.6f, 0.f, 0.f);
    viewToProjection[2] = Vector4(0.f, 0.f, 1.001f, 1.f);
    viewToProjection[3] = Vector4(0.f, 0.f, -0.1f, 0.f);
    const Matrix4 worldToClip = viewToProjection * worldToView;
    const Vector4 clipPlane(0.3f, -0.7f, 0.2f, 0.4f);
    const Vector4 world = clipPlaneToWorld(worldToClip, clipPlane);
    require(std::abs(length(world.xyz()) - 1.f) < 1e-4f, "A world clip plane is not scaled to a unit normal.");
    const Vector4 points[] = { Vector4(1.f, 2.f, 3.f, 1.f), Vector4(-4.f, 0.5f, 9.f, 1.f), Vector4(10.f, -3.f, -2.f, 1.f),
                               Vector4(0.f, 0.f, 20.f, 1.f), Vector4(-7.f, 8.f, 1.f, 1.f) };
    uint32_t kept = 0;
    for (const Vector4& point : points) {
      const float inClip = dot(clipPlane, worldToClip * point);
      const float inWorld = dot(world, point);
      require((inClip >= 0.f) == (inWorld >= 0.f), "A world clip plane moved a point to the other side.");
      kept += inWorld >= 0.f ? 1 : 0;
    }
    require(kept > 0 && kept < 5, "The clip plane test points all lie on one side.");
  }

  // The ground facing of a captured mesh comes from its face normals: a flat quad faces up either way round, a wall does
  // not, and a triangle with a hidden corner is left out.
  void testGroundFacing() {
    using namespace dxvk;
    constexpr uint32_t kStride = 48;
    std::vector<uint8_t> vertices(9 * kStride, 0);
    const auto store = [&](uint32_t slot, Vector3 value) {
      std::memcpy(vertices.data() + slot * kStride, &value, sizeof(value));
    };
    // A 2 x 2 ground quad at z = 1 (up is z), a 2 x 1 wall in the xz plane, and a triangle with a hidden corner.
    store(0, Vector3(0.f, 0.f, 1.f));
    store(1, Vector3(2.f, 0.f, 1.f));
    store(2, Vector3(2.f, 2.f, 1.f));
    store(3, Vector3(0.f, 2.f, 1.f));
    store(4, Vector3(0.f, 5.f, 0.f));
    store(5, Vector3(2.f, 5.f, 0.f));
    store(6, Vector3(2.f, 5.f, 1.f));
    store(7, Vector3(0.f, 5.f, 1.f));
    const uint32_t hidden = kHiddenVertexMarker;
    std::memcpy(vertices.data() + 8 * kStride, &hidden, sizeof(hidden));
    const std::vector<uint32_t> indices = { 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 0, 1, 8, 0, 1, 40 };
    const GroundFacing facing = measureGroundFacing(vertices.data(), kStride, 9, indices, Vector3(0.f, 0.f, 1.f), 0.3f);
    require(facing.triangles == 4, "Triangles with a hidden corner or an index out of range were measured.");
    require(std::abs(facing.area - 6.0) < 1e-4 && std::abs(facing.upArea - 4.0) < 1e-4 && facing.downArea == 0.0 &&
            std::abs(facing.footprint - 4.0) < 1e-4, "The ground quad faces up and the wall faces neither way.");
    // Wound the other way round, the quad still faces up: the larger side counts as up.
    const std::vector<uint32_t> flipped = { 0, 2, 1, 0, 3, 2 };
    const GroundFacing other = measureGroundFacing(vertices.data(), kStride, 9, flipped, Vector3(0.f, 0.f, 1.f), 0.3f);
    require(std::abs(other.upArea - 4.0) < 1e-4 && other.downArea == 0.0, "The winding decided which side faces up.");
    // A triangle facing the other way from the rest, as an overhang does, counts as facing down.
    const GroundFacing folded = measureGroundFacing(vertices.data(), kStride, 9, { 0, 1, 2, 0, 2, 3, 0, 2, 1 },
                                                    Vector3(0.f, 0.f, 1.f), 0.3f);
    require(std::abs(folded.upArea - 4.0) < 1e-4 && std::abs(folded.downArea - 2.0) < 1e-4, "A folded-back triangle did not face down.");
    require(std::abs(folded.footprint - 4.0) < 1e-4, "The folded-back triangle's projection counted on the up side.");

    require(facing.minPos.x == 0.f && facing.minPos.y == 0.f && facing.minPos.z == 0.f &&
            facing.maxPos.x == 2.f && facing.maxPos.y == 5.f && facing.maxPos.z == 1.f, "The measured triangles' bounds are wrong.");

    // The same ground quad and wall as one strip, joined by triangles that use a corner twice, and the quad as a fan.
    const std::vector<uint32_t> strip = triangleListIndices({ 0, 1, 3, 2, 2, 4, 4, 5, 7, 6 }, 9, false);
    require(strip == std::vector<uint32_t>({ 0, 1, 3, 1, 2, 3, 4, 5, 7, 5, 6, 7 }), "A strip's triangles or their windings are wrong.");
    const GroundFacing stripFacing = measureGroundFacing(vertices.data(), kStride, 9, strip, Vector3(0.f, 0.f, 1.f), 0.3f);
    require(stripFacing.triangles == 4 && stripFacing.meshTriangles == 4 && std::abs(stripFacing.area - 6.0) < 1e-4 &&
            std::abs(stripFacing.upArea - 4.0) < 1e-4 && stripFacing.downArea == 0.0, "A strip measures differently from its list.");
    require(triangleListIndices({}, 4, true) == std::vector<uint32_t>({ 0, 1, 2, 0, 2, 3 }), "A fan without indices is wrong.");
    require(triangleListIndices({ 0, 1 }, 9, false).empty() && triangleListIndices({}, 0, true).empty(), "Two corners made a triangle.");

    // The dump writes the same four triangles, each corner once, with OBJ's 1-based indices.
    uint32_t dumped = 0;
    const std::string obj = capturedTrianglesObj(vertices.data(), kStride, 9, indices, dumped);
    require(dumped == 4, "The dump wrote triangles with a hidden corner or an index out of range.");
    require(obj.rfind("v 0.000000 0.000000 1.000000\n", 0) == 0 && obj.find("f 1 2 3\nf 1 3 4\nf 5 6 7\nf 5 7 8\n") != std::string::npos &&
            obj.find("v 0.000000 5.000000 1.000000\n") != std::string::npos, "The dump's lines are wrong.");
  }

  // The vertical strips at a ground tile's edges do not make it steep. A steep slope, a wall, also one built of short
  // rows, a low wall with a flat top, a box and an overhang are still no ground.
  void testGroundSkirts() {
    using namespace dxvk;
    static constexpr uint32_t kStride = 48;
    constexpr float kSkirt = 2.1f;
    using Quad = std::array<Vector3, 4>;
    const auto facing = [](const std::vector<Quad>& quads, float skirt) {
      std::vector<uint8_t> vertices(quads.size() * 4 * kStride, 0);
      std::vector<uint32_t> indices;
      for (uint32_t i = 0; i < quads.size(); ++i) {
        for (uint32_t c = 0; c < 4; ++c) {
          std::memcpy(vertices.data() + (i * 4 + c) * kStride, &quads[i][c], sizeof(Vector3));
        }
        for (const uint32_t c : { 0u, 1u, 2u, 0u, 2u, 3u }) {
          indices.push_back(i * 4 + c);
        }
      }
      return measureGroundFacing(vertices.data(), kStride, uint32_t(quads.size() * 4), indices, Vector3(0.f, 1.f, 0.f), 0.3f, skirt);
    };
    // Up is y. flat faces up, under faces down, and wall stands between two heights along x.
    const auto flat = [](float x0, float z0, float x1, float z1, float y) {
      return Quad { Vector3(x0, y, z0), Vector3(x0, y, z1), Vector3(x1, y, z1), Vector3(x1, y, z0) };
    };
    const auto under = [](float x0, float z0, float x1, float z1, float y) {
      return Quad { Vector3(x0, y, z0), Vector3(x1, y, z0), Vector3(x1, y, z1), Vector3(x0, y, z1) };
    };
    const auto wall = [](float x0, float x1, float z, float low, float high) {
      return Quad { Vector3(x0, high, z), Vector3(x1, high, z), Vector3(x1, low, z), Vector3(x0, low, z) };
    };
    // A strip of ground 20 long and 1 wide, with a skirt of 2 at both long sides: a fifth of its area faces up.
    const std::vector<Quad> tile = { flat(0.f, 0.f, 20.f, 1.f, 30.f), wall(0.f, 20.f, 0.f, 28.f, 30.f), wall(0.f, 20.f, 1.f, 28.f, 30.f) };
    require(!liesLikeGround(facing(tile, 0.f)), "skirts: a tile with skirts is ground without the option");
    const GroundFacing measured = facing(tile, kSkirt);
    require(std::abs(measured.skirtArea - 80.0) < 1e-3 && std::abs(measured.area - 100.0) < 1e-3 && liesLikeGround(measured),
            "skirts: a tile with skirts is no ground");
    require(liesLikeGround(facing({ flat(0.f, 0.f, 20.f, 1.f, 30.f) }, kSkirt)), "skirts: a flat tile is no ground");
    // The tile's ground rises by 3 over its length, so its whole skirt spans more than the height, but no place of it does.
    const Quad ramp = { Vector3(0.f, 30.f, 0.f), Vector3(0.f, 30.f, 1.f), Vector3(20.f, 33.f, 1.f), Vector3(20.f, 33.f, 0.f) };
    const Quad rampSkirt = { Vector3(0.f, 30.f, 0.f), Vector3(20.f, 33.f, 0.f), Vector3(20.f, 31.f, 0.f), Vector3(0.f, 28.f, 0.f) };
    require(liesLikeGround(facing({ ramp, rampSkirt }, kSkirt)), "skirts: a rising tile with a skirt is no ground");

    // A slope of 80 degrees, alone and with a flat top as wide as the slope.
    const Quad slope = { Vector3(0.f, 0.f, 0.f), Vector3(0.f, 5.67f, 1.f), Vector3(20.f, 5.67f, 1.f), Vector3(20.f, 0.f, 0.f) };
    require(!liesLikeGround(facing({ slope }, kSkirt)), "skirts: a steep slope is ground");
    require(!liesLikeGround(facing({ slope, flat(0.f, 1.f, 20.f, 2.f, 5.67f) }, kSkirt)), "skirts: a steep slope with a ledge is ground");
    // A wall of 3 with a floor as large, in one piece and in three rows.
    require(!liesLikeGround(facing({ wall(0.f, 20.f, 0.f, 0.f, 3.f) }, kSkirt)), "skirts: a wall is ground");
    require(!liesLikeGround(facing({ wall(0.f, 20.f, 0.f, 0.f, 1.5f) }, kSkirt)), "skirts: a low wall is ground");
    require(!liesLikeGround(facing({ wall(0.f, 20.f, 0.f, 0.f, 3.f), flat(0.f, 0.f, 20.f, 3.f, 0.f) }, kSkirt)), "skirts: a wall on a floor is ground");
    require(!liesLikeGround(facing({ wall(0.f, 20.f, 0.f, 0.f, 1.f), wall(0.f, 20.f, 0.f, 1.f, 2.f), wall(0.f, 20.f, 0.f, 2.f, 3.f),
                                     flat(0.f, 0.f, 20.f, 3.f, 0.f) }, kSkirt)), "skirts: a wall of short rows is ground");
    // A garden wall 1.8 high and 0.2 thick with a flat top.
    require(!liesLikeGround(facing({ wall(0.f, 20.f, 0.f, 0.f, 1.8f), wall(0.f, 20.f, 0.2f, 0.f, 1.8f), flat(0.f, 0.f, 20.f, 0.2f, 1.8f) }, kSkirt)),
            "skirts: a low wall with a flat top is ground");
    // An overhang, and a closed box no taller than a skirt.
    require(!liesLikeGround(facing({ flat(0.f, 0.f, 20.f, 2.f, 0.f), under(0.f, 0.f, 20.f, 1.f, 1.5f), wall(0.f, 20.f, 2.f, 0.f, 1.5f) }, kSkirt)),
            "skirts: an overhang is ground");
    require(!liesLikeGround(facing({ flat(0.f, 0.f, 2.f, 2.f, 1.f), under(0.f, 0.f, 2.f, 2.f, 0.f), wall(0.f, 2.f, 0.f, 0.f, 1.f),
                                     wall(0.f, 2.f, 2.f, 0.f, 1.f) }, kSkirt)), "skirts: a box is ground");
    require(!liesLikeGround(GroundFacing()), "skirts: nothing measured is ground");

    // Next to other ground of the same mesh, a steep slope, a wall and a small piece of skirt belong to the ground. A piece
    // with an overhang and one that was not measured do not.
    require(continuesGround(facing({ slope }, kSkirt)) && continuesGround(facing({ wall(0.f, 20.f, 0.f, 0.f, 3.f) }, kSkirt)) &&
            continuesGround(facing({ wall(0.f, 1.f, 0.f, 28.f, 30.f) }, kSkirt)) && continuesGround(facing(tile, 0.f)),
            "mesh pieces: a steep piece of a ground mesh is left out");
    require(!continuesGround(facing({ flat(0.f, 0.f, 20.f, 2.f, 0.f), under(0.f, 0.f, 20.f, 1.f, 1.5f) }, kSkirt)),
            "mesh pieces: an overhang belongs to the ground");
    require(!continuesGround(GroundFacing()), "mesh pieces: nothing measured belongs to the ground");
  }

  // Ground whose shader shows its layers is baked with them before its answer comes. The answer changes nothing when it
  // names the same ones, and bakes the pass anew once when it names others.
  void testGroundBeforeAnswer() {
    using namespace dxvk;
    constexpr uint32_t kShader = 0x5c;
    constexpr uint32_t kOther = 0x1c;
    constexpr uint32_t kDelay = 30;
    struct Frame {
      GroundAnswer answer;
      uint32_t paints;
      bool provisional;
    };
    // Returns the sets the pass baked with, one entry per change, and checks that it never left the bake.
    const auto play = [&](const std::vector<Frame>& frames) {
      GroundRoute route;
      HeldClass shown;
      std::vector<uint32_t> bakes;
      for (uint32_t i = 0; i < frames.size(); ++i) {
        // The verdict comes from the triangles alone, so an answer holds nothing back.
        constexpr uint8_t kGround = 1;
        require(!followClass(shown, kGround, i != 0, i, kDelay), "answer: a late answer started the delay");
        followAnswer(route, frames[i].answer, i);
        const uint32_t paints = groundPaints(kShader, frames[i].answer == GroundAnswer::Colour ? frames[i].paints : 0, frames[i].provisional);
        require(paints != 0 && (paints & (paints - 1)) != 0, "answer: the pass waited or showed a single layer");
        route.settled = true;
        route.bakedFrame = i;
        if (bakes.empty() || bakes.back() != paints) {
          bakes.push_back(paints);
        }
      }
      return bakes;
    };
    std::vector<Frame> late(500, { GroundAnswer::None, 0, false });
    std::vector<Frame> same = late;
    same.insert(same.end(), 100, { GroundAnswer::Colour, kShader, false });
    require(play(same) == std::vector<uint32_t> { kShader }, "answer: the same layers baked the ground anew");
    // A first partial measurement names one texture and is not final.
    std::vector<Frame> partial = late;
    partial.insert(partial.end(), 40, { GroundAnswer::Colour, 0x40, true });
    partial.insert(partial.end(), 100, { GroundAnswer::Colour, kShader, false });
    require(play(partial) == std::vector<uint32_t> { kShader }, "answer: a partial answer changed the ground");
    std::vector<Frame> differs = late;
    differs.insert(differs.end(), 100, { GroundAnswer::Colour, kOther, false });
    require(play(differs) == std::vector<uint32_t> { kShader, kOther }, "answer: other layers did not bake once");
    // Without layers in the shader the pass waits, and any answer counts as before.
    require(groundPaints(0, 0, false) == 0 && groundPaints(0, 0x40, true) == 0x40 && groundPaints(0, kOther, false) == kOther,
            "answer: a shader that shows no layers changed the answer");
    // The wait on a new tile ends after a few frames, also when the tile is out of view for some of them.
    uint32_t since = UINT32_MAX;
    require(waitsForGround(since, 100) && since == 100 && waitsForGround(since, 100 + GroundRoute::kKeepFrames - 1) &&
            !waitsForGround(since, 100 + GroundRoute::kKeepFrames) && !waitsForGround(since, 5000), "answer: a new tile waits for good");
  }

  // A tile first read back with a part of its triangles, as while the shader hides the rest, gets the bounds and the
  // facing of the whole tile once that is read back, and a later part does not shrink it.
  void testGroundMeasurement() {
    using namespace dxvk;
    const auto tile = [](uint32_t triangles, float maxZ) {
      GroundFacing facing;
      facing.triangles = triangles;
      facing.meshTriangles = 784;
      facing.area = facing.upArea = facing.footprint = triangles * 0.5;
      facing.minPos = Vector3(823.f, 32.6f, 1008.f);
      facing.maxPos = Vector3(852.f, 32.7f, maxZ);
      return facing;
    };
    constexpr float kTolerance = 0.02f;
    GroundMeasurement measurement;
    require(!addGroundFacing(measurement, GroundFacing(), false, kTolerance) && !measurement.measured,
            "measurement: a read-back without triangles is no measurement");
    require(addGroundFacing(measurement, tile(320, 1020.f), false, kTolerance) && measurement.measured && measurement.maxPos.z == 1020.f,
            "measurement: the first read-back with triangles counts at once");
    require(addGroundFacing(measurement, tile(784, 1032.f), false, kTolerance) && measurement.maxPos.z == 1032.f &&
            measurement.facing.triangles == 784, "measurement: the whole tile grows the bounds and gives the facing");
    require(!addGroundFacing(measurement, tile(320, 1020.f), false, kTolerance) && measurement.maxPos.z == 1032.f &&
            measurement.facing.triangles == 784, "measurement: a part of the tile shrinks nothing");
    require(!addGroundFacing(measurement, tile(784, 1032.01f), false, kTolerance) && measurement.maxPos.z == 1032.f,
            "measurement: a difference within the tolerance is none");
    // Another part of the tile grows the bounds without replacing the facing of more triangles.
    GroundFacing left = tile(100, 1032.f);
    left.minPos.x = 815.f;
    require(addGroundFacing(measurement, left, false, kTolerance) && measurement.minPos.x == 815.f && measurement.maxPos.x == 852.f &&
            measurement.facing.triangles == 784, "measurement: the bounds are the union of all parts");
    // A wrong first facing leaves after repeated contradictions in a row, not after a single one.
    const GroundFacing other = tile(784, 1032.f);
    for (uint32_t i = 1; i < GroundMeasurement::kContradictions; ++i) {
      require(!addGroundFacing(measurement, other, true, kTolerance), "measurement: a single contradiction changes nothing");
    }
    require(!addGroundFacing(measurement, other, false, kTolerance) && measurement.contradictions == 0,
            "measurement: an agreeing read-back ends the contradictions");
    for (uint32_t i = 1; i < GroundMeasurement::kContradictions; ++i) {
      addGroundFacing(measurement, other, true, kTolerance);
    }
    require(addGroundFacing(measurement, other, true, kTolerance) && measurement.contradictions == 0,
            "measurement: repeated contradictions replace the facing");
  }

  // A tile's first measured verdict shows in the frame it is known, and a later change only once it held. The draws of a
  // turning camera come and go, so frames without the tile count too.
  void testFollowClass() {
    using namespace dxvk;
    constexpr uint8_t kUnmeasured = 0;
    constexpr uint8_t kGround = 1;
    constexpr uint8_t kStacked = 5;
    constexpr uint32_t kDelay = 30;
    HeldClass tile;
    require(!followClass(tile, kUnmeasured, false, 100, kDelay) && tile.shown == kUnmeasured, "class: nothing is known yet");
    require(!followClass(tile, kGround, false, 103, kDelay) && tile.shown == kGround, "class: the first verdict waited for the delay");
    require(followClass(tile, kStacked, true, 110, kDelay) && tile.shown == kGround, "class: a change showed at once");
    require(!followClass(tile, kGround, true, 115, kDelay) && tile.shown == kGround, "class: a change that went back was counted");
    require(followClass(tile, kStacked, true, 139, kDelay) && followClass(tile, kStacked, true, 168, kDelay) && tile.shown == kGround,
            "class: the delay did not start again");
    require(!followClass(tile, kStacked, true, 169, kDelay) && tile.shown == kStacked, "class: a change that held did not show");
    // The tile leaves the view while a change is held, and shows it when it is drawn again after the delay.
    require(followClass(tile, kGround, true, 200, kDelay) && !followClass(tile, kGround, true, 500, kDelay) && tile.shown == kGround,
            "class: a change held while the tile was out of view did not show");
    require(!followClass(tile, kStacked, true, 501, 0) && tile.shown == kStacked, "class: without a delay a change waited");
  }

  // A baked pass stays baked while its answer or the camera is missing for some frames, also when other draws of the frame
  // come and go, and leaves after enough frames that deny its colour.
  void testGroundRoute() {
    using namespace dxvk;
    GroundRoute route;
    require(!followAnswer(route, GroundAnswer::None, 1) && !followAnswer(route, GroundAnswer::NotColour, 2) && !showsLastBake(route, 2),
            "route: a pass that was never baked has no route to keep");
    require(followAnswer(route, GroundAnswer::Colour, 3), "route: a colour answer joins");
    route.settled = true;
    route.bakedFrame = 3;
    require(followAnswer(route, GroundAnswer::None, 4) && followAnswer(route, GroundAnswer::None, 5000), "route: a missing answer denied it");
    require(showsLastBake(route, 3 + GroundRoute::kKeepFrames) && !showsLastBake(route, 4 + GroundRoute::kKeepFrames),
            "route: the last bake shows for the wrong time");
    // The tile is drawn in every third frame only, and twice in each.
    uint32_t frame = 6000;
    for (uint32_t i = 1; i < GroundRoute::kDenials; ++i, frame += 3) {
      require(followAnswer(route, GroundAnswer::NotColour, frame) && followAnswer(route, GroundAnswer::NotColour, frame),
              "route: it left before enough frames denied it");
    }
    require(followAnswer(route, GroundAnswer::Colour, frame) && route.denials == 0, "route: a colour answer did not end the denials");
    for (uint32_t i = 1; i < GroundRoute::kDenials; ++i) {
      followAnswer(route, GroundAnswer::NotColour, ++frame);
    }
    require(route.settled && !followAnswer(route, GroundAnswer::NotColour, ++frame) && !route.settled, "route: a wrong route stayed for good");
  }

  void testHiddenTag() {
    using namespace dxvk;
    Matrix4 objectToWorld;
    objectToWorld[0] = Vector4(0.9396933f, 0.f, -0.3420183f, 0.f);
    objectToWorld[2] = Vector4(0.3420183f, 0.f, 0.9396933f, 0.f);
    objectToWorld[3] = Vector4(811.856f, 32.62329f, 1023.025f, 1.f);
    Matrix4 tagged;
    for (uint32_t row = 0; row < 4; ++row) {
      tagged[row] = objectToWorld[row] * kHiddenTagScale;
    }
    const Vector4 hiddenClip(0.f, 0.f, -10000.f, 1.f);
    for (uint32_t i = 0; i < 64; ++i) {
      const Vector4 position(float(i % 8) * 3.7f - 12.f, float(i / 8) * 0.25f, float(i) * -1.3f + 40.f, 1.f);
      const Vector4 world = objectToWorld * position;
      const Vector4 placed = tagged * position;
      require(placed.w == kHiddenTagScale && !isHiddenClipW(placed.w, kHiddenTagScale), "A placed vertex was tagged as hidden.");
      require(placed.x / placed.w == world.x && placed.y / placed.w == world.y && placed.z / placed.w == world.z,
              "Scaling the placing matrix changed the replayed world position.");

      // The shader's own blend: weight 0 keeps the vertex, weight 1 moves it to the constant within rounding.
      for (const float weight : { 0.f, 1.f }) {
        const Vector4 blended = placed + (hiddenClip - placed) * weight;
        require(isHiddenClipW(blended.w, kHiddenTagScale) == (weight == 1.f), "A blended vertex was tagged wrongly.");
      }
    }

    // Skinned vertices whose bone weights sum to slightly more or less than one stay placed.
    require(!isHiddenClipW(kHiddenTagScale * 1.0004f, kHiddenTagScale) && !isHiddenClipW(kHiddenTagScale * 0.9996f, kHiddenTagScale),
            "A skinned vertex with rounded weights was tagged as hidden.");
    require(isHiddenClipW(kHiddenTagScale * 1.01f, kHiddenTagScale) && isHiddenClipW(0.f, kHiddenTagScale),
            "A vertex far from the tag was not tagged as hidden.");
    require(!isHiddenClipW(1.f, 0.f) && !isHiddenClipW(std::nanf(""), kHiddenTagScale), "An untagged draw or a NaN w was tagged.");

    // Only a shader whose position reads constants the replay does not replace is tagged.
    CaptureRegisterMask position = {};
    CaptureRegisterMask replaced = {};
    for (uint32_t reg = 0; reg < 4; ++reg) {
      position[0] |= uint64_t(1) << reg;
      replaced[0] |= uint64_t(1) << reg;
    }
    require(!hiddenTagWanted(true, position, replaced), "A shader placed by the replaced matrix alone was tagged.");
    position[0] |= uint64_t(1) << 10;
    require(hiddenTagWanted(true, position, replaced), "A shader whose position reads a region register was not tagged.");
    require(hiddenTagWanted(false, {}, replaced), "A shader that could not be analysed was not tagged.");

    // Geometry whose hidden set may change is refit only when it hides what the structure was written with, and other
    // geometry is always refit.
    require(blasRefitAllowed(false) && !blasRefitAllowed(true), "The refit rule is wrong.");
    require(blasRefitAllowed(false, 5, 7), "Geometry that hides no vertices was not refit.");
    require(blasRefitAllowed(true, 9, 9), "Geometry that hides the same vertices was not refit.");
    require(!blasRefitAllowed(true, 9, 8), "Geometry that hides other vertices was refit.");
    require(!blasRefitAllowed(true, 0, 0), "Geometry with an unknown hidden set was refit.");

    // A mesh whose second stream holds a flag per vertex: rewriting the flags moves the vertices, with the positions, the
    // shader and its constants unchanged, so the shader part of the geometry hash has to follow the flags.
    const auto flagHash = [](uint8_t raised, uint64_t flagVersion, uint64_t flagOffset) {
      std::vector<uint8_t> flags;
      for (uint32_t vertex = 0; vertex < 24; ++vertex) {
        flags.insert(flags.end(), { raised, 1, 1, 0x40 });
      }
      CaptureStream positions { 0, 44, 0, 100, 7 };
      CaptureStream second { 1, 4, flagOffset, 101, flagVersion, XXH3_64bits(flags.data(), flags.size()) };
      return captureShaderHash(0x1234, mixCaptureStream(mixCaptureStream(0, positions), second));
    };
    require(flagHash(1, 8, 0) != flagHash(0, 9, 0), "Rewritten vertex flags keep the geometry hash.");
    require(flagHash(1, 8, 0) == flagHash(1, 9, 256), "The same vertex flags written again change the geometry hash.");
    // A buffer the game does not refill counts by its version.
    const CaptureStream before { 1, 4, 0, 101, 8 };
    const CaptureStream after { 1, 4, 0, 101, 9 };
    require(captureShaderHash(0x1234, mixCaptureStream(0, before)) != captureShaderHash(0x1234, mixCaptureStream(0, after)),
            "A rewritten static stream keeps the geometry hash.");
    require(captureShaderHash(0x1234, 0) == 0x1234, "A draw without a world-space capture has another geometry hash.");

    // The check counts hidden vertices and their triangles on their own, and compares only the others.
    constexpr uint32_t kStride = 48;
    std::vector<uint8_t> captured(6 * kStride, 0);
    std::vector<uint8_t> own(6 * kStride, 0);
    for (uint32_t slot = 0; slot < 6; ++slot) {
      const Vector3 value(float(slot), 1.f, 1.f);
      std::memcpy(captured.data() + slot * kStride, &value, sizeof(value));
      std::memcpy(own.data() + slot * kStride, &value, sizeof(value));
    }
    const uint32_t marker[3] = { kHiddenVertexMarker, kHiddenVertexMarker, kHiddenVertexMarker };
    std::memcpy(captured.data() + 4 * kStride, marker, sizeof(marker));
    CaptureCheckInput input;
    input.pCaptured = captured.data();
    input.pOwnClip = own.data();
    input.stride = kStride;
    input.vertexCount = 6;
    input.nearW = 0.5f;
    input.viewportWidth = 100.f;
    input.viewportHeight = 100.f;
    input.triangleList = true;
    const CaptureCheckResult result = checkCapture(input);
    require(result.hidden == 1 && result.hiddenTriangles == 1 && result.notFinite == 0 && result.compared == 5 && result.maxPixels < 1e-3f,
            "The check miscounted hidden vertices.");
  }

  // The lamp light sits at the mask-weighted centre of the glowing vertices, and a lamp without a colour is off.
  void testLampLights() {
    using namespace dxvk;
    std::array<float, 4> value;
    const uint8_t color[4] = { 0x10, 0x80, 0xff, 0x40 };  // B, G, R, A
    require(decodeVertexElement(uint32_t(LampElementType::Color), color, value) && std::abs(value[0] - 1.f) < 1e-6f &&
            std::abs(value[3] - 64.f / 255.f) < 1e-6f, "A colour element was not read as R, G, B, A.");
    const float normal[3] = { 0.f, 0.f, 1.f };
    require(decodeVertexElement(uint32_t(LampElementType::Float3), reinterpret_cast<const uint8_t*>(normal), value) && value[3] == 1.f,
            "A float3 element's missing w is not 1.");
    const uint16_t half[4] = { 0x3c00, 0x3800, 0x0000, 0xbc00 };  // 1, 0.5, 0, -1
    require(decodeVertexElement(uint32_t(LampElementType::Float16x4), reinterpret_cast<const uint8_t*>(half), value) &&
            std::abs(value[1] - 0.5f) < 1e-6f && value[3] == -1.f, "A half element was misread.");
    require(!decodeVertexElement(17u, color, value) && lampElementSize(17u) == 0, "An unused element was decoded.");

    // Three float3 positions, two glowing by 1 and 3, one not glowing.
    const float positions[9] = { 0.f, 0.f, 0.f, 4.f, 0.f, 0.f, 100.f, 100.f, 100.f };
    const float glow[3] = { 1.f, 3.f, 0.f };
    const uint8_t* pBase = reinterpret_cast<const uint8_t*>(positions);
    const LampCentre centre = lampMaskCentre(pBase, 12, uint32_t(LampElementType::Float3), glow, 3);
    require(centre.glowing == 2 && std::abs(centre.weight - 4.f) < 1e-6f && std::abs(centre.centre.x - 3.f) < 1e-6f &&
            std::abs(centre.centre.y) < 1e-6f, "The lamp centre is not the glow-weighted mean of the glowing vertices.");
    const LampCentre dark = lampMaskCentre(pBase + 24, 12, uint32_t(LampElementType::Float3), glow + 2, 1);
    require(dark.glowing == 0 && dark.weight == 0.f, "A mesh without a glowing vertex has a lamp centre.");

    // A packed short4 position whose w is its scale.
    const int16_t packed[4] = { 100, 200, -300, 100 };
    Vector3 position;
    require(readLampPosition(uint32_t(LampElementType::Short4), reinterpret_cast<const uint8_t*>(packed), position) &&
            position.x == 1.f && position.y == 2.f && position.z == -3.f, "A short4 position was not divided by its w.");

    // The glow is the largest output difference over the lamp colour's luminance, without the position.
    std::array<std::array<float, 4>, 3> lit {};
    std::array<std::array<float, 4>, 3> unlit {};
    lit[0] = { 50.f, 50.f, 50.f, 1.f };
    lit[1] = { 1.f, 0.975f, 0.85f, 0.f };
    const float luminance = lampLuminance(Vector3(2.f, 1.95f, 1.7f));
    require(std::abs(lampGlow(lit, unlit, 0, luminance) - 0.5f) < 1e-4f, "The glow is not the output difference over the lamp luminance.");

    require(lampBrightness(Vector3(2.f, 1.95f, 1.7f)) == 2.f, "The lamp brightness is not the largest channel.");
    require(lampBrightness(Vector3(0.f)) == 0.f, "A lamp without a colour is not off.");

    // The light conversion's intensity for a pure quadratic falloff, 0.01 x d^2 where peak / (a x d^2) = 1/255, is the
    // lamp colour's luminance times the factor.
    const Vector3 lamp(2.f, 1.95f, 1.7f);
    const float a = lampAttenuation2(lampBrightness(lamp), lampLuminance(lamp), 0.35f);
    const float converted = 0.01f * (lampBrightness(lamp) / (a / 255.f));
    require(std::abs(converted - lampLuminance(lamp) * 0.35f) < 1e-4f && std::abs(lampLuminance(lamp) - 1.9426f) < 1e-3f,
            "The lamp's converted intensity is not its luminance times the factor.");
    require(lampAttenuation2(2.f, 1.9f, 0.f) == 0.f, "A lamp with no strength gives a light.");
  }

  // A lamp turned around the vertical axis: rings of 12 points at (height, radius) joined from one to the next.
  void addLampRings(const std::vector<std::array<float, 3>>& rings, std::vector<dxvk::Vector3>& positions,
                    std::vector<uint32_t>& triangles, std::vector<float>& glow) {
    constexpr uint32_t kSides = 12;
    const uint32_t first = uint32_t(positions.size());
    for (uint32_t r = 0; r < rings.size(); ++r) {
      for (uint32_t s = 0; s < kSides; ++s) {
        const float turn = 6.2831853f * float(s) / float(kSides);
        positions.emplace_back(rings[r][1] * std::cos(turn), rings[r][0], rings[r][1] * std::sin(turn));
        glow.push_back(rings[r][2]);
        if (r + 1 < rings.size()) {
          const uint32_t a = first + r * kSides + s, b = first + r * kSides + (s + 1) % kSides;
          const uint32_t quad[6] = { a, b, a + kSides, b, b + kSides, a + kSides };
          triangles.insert(triangles.end(), quad, quad + 6);
        }
      }
    }
  }

  dxvk::LampLight lampAt(const dxvk::Vector3& position) {
    return { position, dxvk::Vector3(1.f, 0.8f, 0.6f), 2.f, 10.f };
  }

  void testLampSwitch() {
    using namespace dxvk;
    const Vector3 floorLamp(4.f, 0.f, 2.f);
    const Vector3 table(6.f, 0.f, 2.f);
    const Vector3 floorLight(4.f, 1.4f, 2.f);
    const Vector3 tableLight(6.f, 0.9f, 2.f);
    LampLightFrame lamps;
    lamps.lit(floorLamp, lampAt(floorLight));
    lamps.lit(table, lampAt(tableLight));
    LampLightFrame::Lights sent = lamps.endFrame();
    require(sent.lights.size() == 2 && sent.released.empty(), "A lit lamp loses its light.");
    require(lamps.endFrame().released.empty(), "A lamp that is not drawn loses its light.");

    // One lamp is drawn switched off, the other is out of view.
    lamps.off(floorLamp);
    sent = lamps.submit();
    require(sent.lights.empty() && sent.released.size() == 1 && sent.released[0] == floorLight,
            "A lamp drawn switched off keeps its light in that frame, or another one loses its own.");
    lamps.endFrame();
    lamps.off(floorLamp);
    require(lamps.endFrame().released.empty(), "A released light is released twice.");

    // A second pass of a lit lamp without its colour, in either order.
    lamps.off(table);
    lamps.lit(table, lampAt(tableLight));
    lamps.off(table);
    sent = lamps.endFrame();
    require(sent.lights.size() == 1 && sent.released.empty(), "A pass without the lamp colour takes the light of a lamp that is lit in the same frame.");

    // Switched on again and off again.
    lamps.lit(floorLamp, lampAt(floorLight));
    lamps.endFrame();
    lamps.off(floorLamp);
    require(lamps.endFrame().released.size() == 1, "A lamp switched on again does not lose its light when it goes off.");

    // Meshes stored in world space share one placement, so they tell no lamps apart.
    lamps.lit(Vector3(0.f), lampAt(floorLight));
    lamps.lit(Vector3(0.f), lampAt(tableLight));
    require(lamps.endFrame().lights.size() == 2, "Two world space lamp meshes share a light.");
    lamps.off(Vector3(0.f));
    require(lamps.endFrame().released.empty(), "A mesh without a placement releases a light.");
  }

  void testLampPlacements() {
    using namespace dxvk;
    const Vector3 lamp(847.1f, 33.4f, 1051.2f);
    const Vector3 fine(847.1f, 34.6f, 1051.2f);
    const Vector3 coarse(847.1f, 34.626f, 1051.2f);
    LampLightFrame lamps;
    lamps.lit(lamp, lampAt(fine));
    lamps.endFrame();
    // Another detail mesh of the same lamp, alone and together with the first one.
    lamps.lit(lamp, lampAt(coarse));
    LampLightFrame::Lights sent = lamps.endFrame();
    require(sent.lights.size() == 1 && sent.lights[0].position == fine && sent.released.empty(), "Another detail mesh moved the lamp's light.");
    lamps.lit(lamp, lampAt(coarse));
    lamps.lit(lamp, lampAt(fine));
    sent = lamps.endFrame();
    require(sent.lights.size() == 1 && sent.lights[0].position == fine, "A lamp drawn with two detail meshes got two lights.");
    // Another lamp in the same place.
    const Vector3 taller(847.1f, 35.4f, 1051.2f);
    lamps.lit(lamp, lampAt(taller));
    sent = lamps.endFrame();
    require(sent.lights.size() == 1 && sent.lights[0].position == taller && sent.released.size() == 1 && sent.released[0] == fine,
            "The light of a lamp that was replaced by another one stayed.");
    // Two lamps side by side.
    lamps.lit(lamp, lampAt(taller));
    lamps.lit(lamp + Vector3(0.1f, 0.f, 0.f), lampAt(taller + Vector3(0.1f, 0.f, 0.f)));
    require(lamps.endFrame().lights.size() == 2, "Two lamps close together share a light.");
  }

  void testLampsAfterTheRayTracing() {
    using namespace dxvk;
    const Vector3 early(4.f, 0.f, 2.f);
    const Vector3 late(6.f, 0.f, 2.f);
    LampLightFrame lamps;
    for (uint32_t frame = 0; frame < 4; ++frame) {
      lamps.lit(early, lampAt(early));
      const size_t expected = frame == 0 ? 1 : 2;
      require(lamps.submit().lights.size() == expected, "A lamp drawn after the ray tracing is missing in the next frame.");
      require(lamps.submit().lights.empty(), "A frame sent its lights twice.");
      lamps.lit(late, lampAt(late));
      const LampLightFrame::Lights end = lamps.endFrame();
      require(end.lights.empty() && end.released.empty(), "The frame end sent lights again.");
    }
    // Switched off before it is drawn late again: the light of the last frame's late draw does not come back.
    lamps.off(late);
    const LampLightFrame::Lights sent = lamps.submit();
    require(sent.lights.empty() && sent.released.size() == 1 && sent.released[0] == late, "A lamp drawn late kept its light after it was switched off.");
  }

  // The rules by which the scene keeps, pairs and removes game point lights (LightManager).
  struct SceneLights {
    struct Light {
      dxvk::Vector3 position;
      uint32_t touched = 0;
      uint32_t still = 0;
      bool known = false;
      bool moving = false;
    };
    std::vector<Light> lights;

    static float distance(const dxvk::Vector3& a, const dxvk::Vector3& b) { return dxvk::length(a - b); }

    void add(const dxvk::Vector3& position, uint32_t frame) {
      for (Light& light : lights) {
        if (light.position == position) {
          light.still += light.touched != frame ? 1 : 0;
          light.touched = frame;
          return;
        }
      }
      Light added { position, frame };
      for (size_t i = 0; i < lights.size(); ++i) {
        if (distance(lights[i].position, position) <= 0.02f) {
          added.known = lights[i].known;
          lights.erase(lights.begin() + i);
          break;
        }
      }
      lights.push_back(added);
    }

    size_t trace(uint32_t frame) {
      constexpr uint32_t kKeep = 100;
      constexpr uint32_t kSleep = 50;
      constexpr float kMoved = 300.f;
      for (size_t i = 0; i < lights.size();) {
        const Light& light = lights[i];
        const bool gone = light.moving ? light.touched < frame : light.still < kSleep && light.touched + kKeep <= frame;
        gone ? void(lights.erase(lights.begin() + i)) : void(++i);
      }
      for (size_t i = 0; i < lights.size();) {
        if (lights[i].touched + 1 != frame || !lights[i].known) {
          ++i;
          continue;
        }
        size_t best = lights.size();
        for (size_t j = 0; j < lights.size(); ++j) {
          const float apart = distance(lights[i].position, lights[j].position);
          if (!lights[j].known && apart <= kMoved && (best == lights.size() || apart < distance(lights[i].position, lights[best].position))) {
            best = j;
          }
        }
        if (best == lights.size()) {
          ++i;
          continue;
        }
        lights[best].moving = true;
        lights[best].known = true;
        lights[best].still = 0;
        lights.erase(lights.begin() + i);
      }
      for (Light& light : lights) {
        light.known = true;
      }
      return lights.size();
    }
  };

  // The fewest lights of a ray traced frame after a seventh lamp joins six that stood still.
  size_t fewestLampLights(bool beforeRayTracing) {
    using namespace dxvk;
    LampLightFrame lamps;
    SceneLights scene;
    size_t fewest = 7;
    for (uint32_t frame = 1; frame < 140; ++frame) {
      const size_t drawn = frame < 60 ? 6 : 7;
      for (size_t i = 0; i < drawn; ++i) {
        lamps.lit(Vector3(1.f + 5.f * float(i), 0.f, 2.f), lampAt(Vector3(1.f + 5.f * float(i), 1.f, 2.f)));
      }
      const auto send = [&](const LampLightFrame::Lights& sent) {
        for (const LampLight& light : sent.lights) {
          scene.add(light.position, frame);
        }
      };
      if (beforeRayTracing) {
        send(lamps.submit());
      }
      const size_t traced = scene.trace(frame);
      if (frame > 61) {
        fewest = (std::min)(fewest, traced);
      }
      send(lamps.endFrame());
    }
    return fewest;
  }

  void testLampLightsStay() {
    require(fewestLampLights(false) < 7, "The scene's rules changed: lights sent after the ray tracing no longer delete each other.");
    require(fewestLampLights(true) == 7, "A new lamp took the light of one that stands still.");
  }

  void testLampLightPoint() {
    using namespace dxvk;
    const Vector3 up(0.f, 1.f, 0.f);
    // A dome hanging on a rod: height, radius, glow.
    std::vector<Vector3> dome;
    std::vector<uint32_t> domeTriangles;
    std::vector<float> domeGlow;
    addLampRings({ { 0.9f, 0.01f, 0.f }, { 0.25f, 0.01f, 0.f }, { 0.24f, 0.08f, 1.f }, { 0.1f, 0.2f, 1.f } }, dome, domeTriangles, domeGlow);
    const Vector3 inDome(0.f, 0.19f, 0.f);
    const float trapped = lampStoppedShare(dome, domeTriangles, inDome, 0.04f);
    const Vector3 below = lampLightPoint(dome, domeTriangles, domeGlow.data(), inDome, up, 0.04f);
    require(trapped > 0.5f && std::abs(below.y - 0.04f) < 1e-4f && below.x == 0.f && below.z == 0.f,
            "The light of a hanging dome does not move to just below its rim.");
    require(lampStoppedShare(dome, domeTriangles, below, 0.04f) < trapped - 0.2f, "Below the dome the light is no freer.");

    // The same dome lying the other way round in its own space gives the mirrored place.
    std::vector<Vector3> turned = dome;
    for (Vector3& point : turned) {
      point = point * -1.f;
    }
    require(std::abs(lampLightPoint(turned, domeTriangles, domeGlow.data(), inDome * -1.f, up * -1.f, 0.04f).y + 0.04f) < 1e-4f,
            "The light does not move along the scene's down direction.");

    // A standing lamp whose closed shade traps the light and whose foot glows a little keeps its light in the shade.
    std::vector<Vector3> standing;
    std::vector<uint32_t> standingTriangles;
    std::vector<float> standingGlow;
    addLampRings({ { 0.f, 0.1f, 0.2f }, { 0.28f, 0.02f, 0.2f }, { 0.3f, 0.15f, 1.f }, { 0.5f, 0.09f, 1.f }, { 0.51f, 0.f, 1.f } },
                 standing, standingTriangles, standingGlow);
    const Vector3 inShade(0.f, 0.36f, 0.f);
    require(lampStoppedShare(standing, standingTriangles, inShade, 0.04f) > 0.5f &&
            lampLightPoint(standing, standingTriangles, standingGlow.data(), inShade, up, 0.04f).y == inShade.y,
            "The light of a standing lamp moves into what it stands on.");

    // A hanging bare bulb traps nothing, and a mesh without readable triangles is not measured.
    require(lampLightPoint(dome, {}, domeGlow.data(), inDome, up, 0.04f).y == inDome.y, "A mesh without triangles moves its light.");
    std::vector<Vector3> bulb;
    std::vector<uint32_t> bulbTriangles;
    std::vector<float> bulbGlow;
    addLampRings({ { 0.9f, 0.01f, 0.f }, { 0.1f, 0.01f, 0.f }, { 0.05f, 0.02f, 1.f }, { 0.02f, 0.f, 1.f } }, bulb, bulbTriangles, bulbGlow);
    require(lampLightPoint(bulb, bulbTriangles, bulbGlow.data(), Vector3(0.f, 0.04f, 0.f), up, 0.04f).y == 0.04f,
            "The light of a bare hanging bulb moves.");
  }


  // rtx.worldSpaceCapture.untexturedUi: which untextured draws are UI, and when.
  void testUntexturedUi() {
    using namespace dxvk;
    const auto at = [](float x, float y) { return Vector4(x / 512.f - 1.f, 1.f - y / 384.f, 0.f, 1.f); };
    // A light beam from a head-up marker to a place in the scene, in pixels of a 1024 x 768 picture.
    const Vector4 beam[3] = { at(804.f, 541.f), at(793.f, 552.f), at(1204.f, 925.f) };
    const Vector4 whole[4] = { at(0.f, 0.f), at(1024.f, 0.f), at(0.f, 768.f), at(1024.f, 768.f) };
    const Vector4 oneTriangle[3] = { at(0.f, 0.f), at(2048.f, 0.f), at(0.f, 1536.f) };
    const Vector4 bordered[4] = { at(8.f, 8.f), at(1016.f, 8.f), at(8.f, 760.f), at(1016.f, 760.f) };
    const Vector4 bar[4] = { at(0.f, 0.f), at(1024.f, 0.f), at(0.f, 90.f), at(1024.f, 90.f) };
    ScreenDraw draw;
    draw.blended = true;
    draw.space = ShaderDrawSpace::Screen;
    draw.pPositions = beam;
    draw.count = 3;
    draw.viewportWidth = draw.targetWidth = 1024.f;
    draw.viewportHeight = draw.targetHeight = 768.f;
    const ScreenDraw shape = draw;
    require(isUntexturedUiShape(draw), "A beam on the screen is UI.");
    const auto with = [&](const Vector4* pPositions, uint32_t count) {
      ScreenDraw other = shape;
      other.pPositions = pPositions;
      other.count = count;
      return other;
    };
    require(isUntexturedUiShape(with(bar, 4)), "A bar across the screen is UI.");
    require(!isUntexturedUiShape(with(whole, 4)), "A fade over the whole screen is not UI.");
    require(!isUntexturedUiShape(with(oneTriangle, 3)), "A fade drawn as one large triangle is not UI.");
    require(!isUntexturedUiShape(with(bordered, 4)), "A fade with a thin border is not UI.");
    require(!isUntexturedUiShape(with(nullptr, 0)), "A draw with unknown vertices is not UI.");
    // A shadow or light pass reads the scene's depth or a shadow map, or counts in the stencil buffer.
    draw = shape;
    draw.textured = true;
    require(!isUntexturedUiShape(draw), "A light pass that reads a texture is not untextured UI.");
    draw = with(whole, 4);
    draw.textured = true;
    require(!isUntexturedUiShape(draw), "A shadow pass over the screen is not UI.");
    draw = shape;
    draw.usesStencil = true;
    require(!isUntexturedUiShape(draw), "A shadow volume pass is not UI.");
    draw = shape;
    draw.usesDepth = true;
    require(!isUntexturedUiShape(draw), "A draw that tests depth is part of the scene.");
    draw = shape;
    draw.blended = false;
    require(!isUntexturedUiShape(draw), "A solid draw is not UI.");
    draw = shape;
    draw.space = ShaderDrawSpace::Perspective;
    require(!isUntexturedUiShape(draw), "A perspective draw is not UI.");
    draw.space = ShaderDrawSpace::Unknown;
    require(!isUntexturedUiShape(draw), "A draw whose place is unknown is not UI.");
    Vector4 behind[3] = { beam[0], beam[1], beam[2] };
    behind[2].w = 0.f;
    require(!isUntexturedUiShape(with(behind, 3)), "A vertex at the eye has no place on the screen.");
    const Vector4 outside[3] = { at(1100.f, 20.f), at(1200.f, 20.f), at(1100.f, 90.f) };
    require(!isUntexturedUiShape(with(outside, 3)), "A draw beside the screen does not end the scene.");
    // A viewport that is a part of the target makes the same clip positions a small shape.
    draw = with(whole, 4);
    draw.viewportWidth = 256.f;
    draw.viewportHeight = 256.f;
    require(isUntexturedUiShape(draw), "A shape that fills a small viewport is UI.");

    const int scene = 0;
    const int other = 0;
    const uint64_t beamKey = 1;
    const uint64_t earlyKey = 2;
    ScreenDrawOrder order;
    const auto frame = [&](bool& early, bool& late) {
      early = order.screenDraw(earlyKey, &scene);
      order.sceneDraw(&scene);
      early |= order.screenDraw(earlyKey, &scene);
      order.sceneDraw(&scene);
      late = order.screenDraw(beamKey, &scene);
      order.finishFrame();
    };
    bool early = false;
    bool late = false;
    frame(early, late);
    require(!early && !late, "A new kind of draw is watched for one frame.");
    for (uint32_t i = 0; i < 3; ++i) {
      frame(early, late);
      require(late, "A draw after the scene counts from the second frame on.");
      require(!early, "A screen triangle before the scene's last draw never counts.");
    }
    require(!order.screenDraw(beamKey, &scene), "A draw before the frame's first scene draw does not count.");
    order.sceneDraw(&scene);
    require(!order.screenDraw(beamKey, &other), "A draw into another target does not count.");
    require(order.screenDraw(beamKey, &scene), "The same draw into the scene's target counts.");
    order.sceneDraw(&scene);
    order.finishFrame();
    frame(early, late);
    require(!late, "A kind that a scene draw followed once stops counting.");
    frame(early, late);
    require(!late, "It does not start counting again.");

    // A reflection is drawn first, into a target of its own, and a second picture of the scene after the interface.
    ScreenDrawOrder pictures;
    for (uint32_t i = 0; i < 3; ++i) {
      pictures.sceneDraw(&other);
      require(pictures.wantsSceneDraws(&scene), "A draw into another target is still looked at.");
      pictures.sceneDraw(&scene);
      require(!pictures.wantsSceneDraws(&scene), "Further scene draws change nothing before a screen draw.");
      require(pictures.screenDraw(beamKey, &scene) == (i != 0), "The scene's own target decides.");
      require(pictures.wantsSceneDraws(&scene), "After a screen draw a scene draw matters again.");
      pictures.sceneDraw(&other);
      pictures.finishFrame();
    }

    // Returns whether the beam counts in a frame with a scene.
    const auto counts = [&]() {
      pictures.sceneDraw(&scene);
      const bool result = pictures.screenDraw(beamKey, &scene);
      pictures.finishFrame();
      return result;
    };
    pictures.finishFrame();
    require(counts(), "One frame without a scene forgets nothing.");
    for (uint32_t i = 0; i < 30; ++i) {
      pictures.finishFrame();
    }
    require(!counts() && counts(), "After a loading screen a draw is watched for a frame again.");
    pictures.reset();
    require(!counts() && counts(), "After a reset a draw is watched for a frame again.");
    for (uint32_t i = 0; i < 30; ++i) {
      order.finishFrame();
    }
    frame(early, late);
    frame(early, late);
    require(late, "A kind that stopped counting can count again after a loading screen.");
  }

  void testDrawSpaceAndRigidity() {
    using namespace dxvk;
    // A camera's clip w is the view depth, so it changes between probes; a screen-space pass keeps it.
    Matrix4 perspective;
    perspective[0] = Vector4(1.2f, 0.f, 0.f, 0.f);
    perspective[1] = Vector4(0.f, 1.6f, 0.f, 0.f);
    perspective[2] = Vector4(0.f, 0.f, 1.f, 1.f);
    perspective[3] = Vector4(0.f, 0.f, -0.1f, 0.f);
    Matrix4 view;
    view[3] = Vector4(-800.f, -30.f, -1000.f, 1.f);
    const Matrix4 clip = perspective * view;
    const float step = 100.f;
    Vector4 probes[4];
    probes[0] = clip * Vector4(0.f, 0.f, 0.f, 1.f);
    probes[1] = clip * Vector4(step, 0.f, 0.f, 1.f);
    probes[2] = clip * Vector4(0.f, step, 0.f, 1.f);
    probes[3] = clip * Vector4(0.f, 0.f, step, 1.f);
    Matrix4 found;
    require(probeShaderDrawSpace(probes, step, &found) == ShaderDrawSpace::Perspective, "A camera's draw is perspective.");
    for (uint32_t column = 0; column < 4; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        require(std::abs(found[column][row] - clip[column][row]) < 1e-3f, "The probes give back the clip matrix.");
      }
    }
    // A screen quad in pixels, as UI and a far-plane halo with an orthographic matrix are.
    for (uint32_t i = 0; i < 4; ++i) {
      probes[i] = Vector4(-1.f + (i == 1 ? 0.2f : 0.f), 1.f - (i == 2 ? 0.25f : 0.f), 1.f, 1.f);
    }
    require(probeShaderDrawSpace(probes, step) == ShaderDrawSpace::Screen, "A draw whose clip w is fixed is screen space.");
    probes[3].w = std::numeric_limits<float>::quiet_NaN();
    require(probeShaderDrawSpace(probes, step) == ShaderDrawSpace::Unknown, "A NaN output is unknown.");

    // A rotation with one scale and any translation is rigid; a scale across the view only is not.
    Matrix4 rigid;
    const float c = std::cos(0.7f) * 2.f;
    const float sn = std::sin(0.7f) * 2.f;
    rigid[0] = Vector4(c, 0.f, -sn, 0.f);
    rigid[1] = Vector4(0.f, 2.f, 0.f, 0.f);
    rigid[2] = Vector4(sn, 0.f, c, 0.f);
    rigid[3] = Vector4(812.f, 31.f, 1040.f, 1.f);
    require(isRigidPlacement(rigid), "A rotation with uniform scale is rigid.");
    Matrix4 zoom = rigid;
    zoom[0] = zoom[0] * 1.3f;
    zoom[1] = zoom[1] * 1.3f;
    require(!isRigidPlacement(zoom), "A field-of-view change leaves a non-rigid transform.");
    Matrix4 sheared = rigid;
    sheared[1] = sheared[1] + rigid[0] * 0.2f;
    require(!isRigidPlacement(sheared), "A sheared transform is not rigid.");
    Matrix4 flat = rigid;
    flat[2] = Vector4(0.f);
    require(!isRigidPlacement(flat), "A flat transform is not rigid.");
  }

  void testFrameCameras() {
    using namespace dxvk;
    constexpr uint64_t kNamed = 1;
    constexpr uint64_t kRelative = 2;
    constexpr uint64_t kOther = 3;
    Matrix4 projection;
    projection[0] = Vector4(1.2f, 0.f, 0.f, 0.f);
    projection[1] = Vector4(0.f, 1.6f, 0.f, 0.f);
    projection[2] = Vector4(0.f, 0.f, 1.f, 1.f);
    projection[3] = Vector4(0.f, 0.f, -0.1f, 0.f);
    const auto pose = [&](const Vector3& eye, float yaw) {
      Matrix4 view;
      view[0] = Vector4(std::cos(yaw), 0.f, std::sin(yaw), 0.f);
      view[2] = Vector4(-std::sin(yaw), 0.f, std::cos(yaw), 0.f);
      Matrix4 toEye;
      toEye[3] = Vector4(-eye.x, -eye.y, -eye.z, 1.f);
      ShaderCameraPose camera;
      camera.worldToView = view * toEye;
      camera.viewToProjection = projection;
      return camera;
    };
    // The clip matrix of a draw whose positions are relative to the eye: the camera without its position.
    const auto relativeClip = [&](const ShaderCameraPose& camera) {
      Matrix4 view = camera.worldToView;
      view[3] = Vector4(0.f, 0.f, 0.f, 1.f);
      return projection * view;
    };
    const auto eyeOf = [](const ShaderCameraPose& camera) { return inverseAffine(camera.worldToView)[3].xyz(); };
    const Vector3 eye(812.f, 31.f, 1040.f);
    const ShaderCameraPose scene = pose(eye, 0.7f);
    const Matrix4 clip = relativeClip(scene);
    Vector4 registers[8];
    registers[2] = Vector4(3.f, 0.5f, -2.f, 1.f);
    const uint64_t everyRegister = 0xFF;
    ShaderCameraPose own;

    // The learned register holds another point 1,000 m off. The view direction and the projection it gives are right.
    Matrix4 wrongView;
    Matrix4 wrongProjection;
    require(shaderRelativeOwnCamera(clip, registers[2].xyz(), wrongView, wrongProjection) &&
            similarShaderProjection(wrongProjection, projection) && length(wrongView[2].xyz() - scene.worldToView[2].xyz()) < 1e-3f,
            "The wrong register does not pass the direction and projection checks.");
    ShaderFrameCameras cameras;
    require(cameras.confirmEye(clip, kRelative, registers, 8, &everyRegister, 2, own) == -1, "A register is trusted without a second source.");
    cameras.record(scene, kNamed);
    require(cameras.confirmEye(clip, kRelative, registers, 8, &everyRegister, 2, own) == -1, "A register 1,000 m off is trusted.");
    // The search takes over from a wrong learned register.
    registers[5] = Vector4(eye.x, eye.y, eye.z, 0.f);
    require(cameras.confirmEye(clip, kRelative, registers, 8, &everyRegister, 2, own) == 5 && length(eyeOf(own) - eye) < 0.01f,
            "The register that holds the confirmed position is not found.");
    require(cameras.confirmEye(clip, kRelative, registers, 8, &everyRegister, 5, own) == 5, "The right learned register is refused.");

    // A zoom of 300 m in one frame with a second source. Only the new frame's cameras count.
    const Vector3 zoomed(600.f, 180.f, 890.f);
    const ShaderCameraPose after = pose(zoomed, 0.8f);
    registers[5] = Vector4(zoomed.x, zoomed.y, zoomed.z, 0.f);
    require(cameras.confirmEye(relativeClip(after), kRelative, registers, 8, &everyRegister, 5, own) == -1,
            "The last frame's camera confirms this frame's.");
    cameras.reset();
    cameras.record(after, kNamed);
    require(cameras.confirmEye(relativeClip(after), kRelative, registers, 8, &everyRegister, 5, own) == 5 &&
            length(eyeOf(own) - zoomed) < 0.01f, "A fast zoom with a second source is refused.");
    // The last frame's position, a few metres off, is another camera.
    registers[5] = Vector4(zoomed.x + 2.f, zoomed.y, zoomed.z, 0.f);
    require(cameras.confirmEye(relativeClip(after), kRelative, registers, 8, &everyRegister, 5, own) == -1,
            "A position 2 m off the confirmed camera is trusted.");

    // A shader does not confirm itself, and a camera two shaders gave confirms both.
    registers[5] = Vector4(zoomed.x, zoomed.y, zoomed.z, 0.f);
    cameras.reset();
    cameras.record(after, kRelative);
    require(cameras.confirmEye(relativeClip(after), kRelative, registers, 8, &everyRegister, 5, own) == -1, "A shader confirms itself.");
    cameras.record(after, kOther);
    require(cameras.confirmEye(relativeClip(after), kRelative, registers, 8, &everyRegister, 5, own) == 5, "Two shaders do not confirm a camera.");
    // Another view at the same position, as a reflection's, confirms nothing.
    cameras.reset();
    cameras.record(pose(zoomed, 2.f), kNamed);
    require(cameras.confirmEye(relativeClip(after), kRelative, registers, 8, &everyRegister, 5, own) == -1, "Another view confirms the camera.");
  }

  // A game that moves its near plane while the view zooms out leaves the main camera without a vote.
  void testCameraHandover() {
    using namespace dxvk;
    const auto pose = [](float distance, float nearZ) {
      ShaderCameraPose camera;
      camera.viewToProjection[0] = Vector4(1.2f, 0.f, 0.f, 0.f);
      camera.viewToProjection[1] = Vector4(0.f, 1.6f, 0.f, 0.f);
      constexpr float kFar = 10000.f;
      camera.viewToProjection[2] = Vector4(0.f, 0.f, kFar / (kFar - nearZ), 1.f);
      camera.viewToProjection[3] = Vector4(0.f, 0.f, -nearZ * kFar / (kFar - nearZ), 0.f);
      camera.worldToView[3] = Vector4(-840.f, -40.f, distance, 1.f);
      return camera;
    };
    const ShaderCameraPose close = pose(-1000.f, 0.1f);
    const ShaderCameraPose far1 = pose(-900.f, 0.2f);
    const ShaderCameraPose other = pose(-300.f, 0.2f);
    require(!similarShaderProjection(close.viewToProjection, far1.viewToProjection), "A near plane twice as far is the same projection.");

    // The axes are the old camera's, but the near plane leaves an error that grows with the distance from
    // the origin, so the draw fits no camera until the main camera takes the new near plane.
    ShaderRelativeClipResidual residual;
    Matrix4 relative = far1.worldToView;
    relative[3] = Vector4(0.f, 0.f, 0.f, 1.f);
    require(!solveShaderRelativeClip(far1.viewToProjection * relative, close.worldToView, close.viewToProjection, &residual).accepted &&
            residual.axes <= 1e-5 && residual.column == 2 && residual.ratio > 10.0, "A draw behind a moved near plane fits the old camera.");
    require(solveShaderRelativeClip(far1.viewToProjection * relative, far1.worldToView, far1.viewToProjection).exact,
            "A draw behind a moved near plane does not fit its own camera.");

    ShaderCameraHandover handover;
    const auto draw = [&](const ShaderCameraPose& camera, uint32_t count, uint32_t shaders, bool mainProjection) {
      for (uint32_t i = 0; i < count; ++i) {
        handover.record(camera, 1 + i % shaders, mainProjection);
      }
    };
    const auto finish = [&]() {
      const ShaderCameraHandover::Result result = handover.finishFrame();
      const float nearZ = result.camera != nullptr ? -result.camera->viewToProjection[3].z : 0.f;
      handover.reset();
      return nearZ;
    };
    const auto isFar = [](float nearZ) { return nearZ > 0.19f && nearZ < 0.21f; };
    require(finish() == 0.f, "A frame without draws hands the camera over.");
    draw(far1, 2, 1, false);
    require(finish() == 0.f, "One shader alone hands the camera over.");
    draw(far1, 5, 2, false);
    draw(other, 2, 2, false);
    require(isFar(finish()), "The camera most draws agree on is not the next one.");
    draw(far1, 3, 2, false);
    draw(other, 3, 2, false);
    require(finish() == 0.f, "A camera without more than half of the draws takes over.");

    // A moved near plane: the main camera had 650 draws, and all of them have the new one at once.
    handover = ShaderCameraHandover();
    draw(close, 650, 5, true);
    require(finish() == 0.f, "The main camera is handed over while its draws go on.");
    draw(far1, 640, 5, false);
    require(isFar(finish()), "A moved near plane waits although every draw has it.");

    // Ten draws of a small preview in one frame do not take over from 650, and the next frame goes on as before.
    handover = ShaderCameraHandover();
    draw(close, 650, 5, true);
    finish();
    draw(far1, 10, 2, false);
    require(finish() == 0.f, "Ten draws take over from 650.");
    draw(close, 650, 5, true);
    require(finish() == 0.f, "The main camera is lost after a frame without its draws.");
    // Shown alone for a while, the preview is the scene.
    uint32_t frames = 0;
    do {
      draw(far1, 10, 2, false);
      ++frames;
    } while (finish() == 0.f && frames < 100);
    require(frames == ShaderCameraHandover::kFewDrawsFrames, "A small scene shown alone does not become the main one in time.");
    // The main camera is now the wrong one and ten draws still have it. The scene is back, and takes over by itself.
    frames = 0;
    do {
      draw(far1, 10, 2, true);
      draw(close, 650, 5, false);
      ++frames;
    } while (finish() == 0.f && frames < 100);
    require(frames == ShaderCameraHandover::kMajorityFrames, "A wrong main camera with a few draws keeps the scene out.");

    // A weapon with a near plane of its own stays beside the main camera for any time.
    handover = ShaderCameraHandover();
    for (uint32_t frame = 0; frame < 200; ++frame) {
      draw(far1, 10, 2, false);
      require(handover.movedPlanes(close) == nullptr || frame == 0, "A weapon's projection passes for a moved near plane.");
      draw(close, 100, 3, true);
      require(finish() == 0.f, "A weapon takes the main camera over.");
    }

    // Within the frame: the first draws all have the main camera's lens and another near plane.
    handover = ShaderCameraHandover();
    draw(close, 650, 5, true);
    finish();
    draw(far1, 3, 2, false);
    require(handover.movedPlanes(close) == nullptr, "Three draws are enough to move the near plane.");
    draw(far1, 1, 2, false);
    require(handover.movedPlanes(close) != nullptr, "A moved near plane is not seen within the frame.");
    handover.takeMovedPlanes();
    require(handover.movedPlanes(far1) == nullptr, "A taken near plane is found again.");
    draw(far1, 600, 5, true);
    require(finish() == 0.f, "A near plane taken within the frame is handed over again.");
    const ShaderCameraPose farther = pose(-880.f, 0.3f);
    draw(farther, 4, 2, false);
    require(handover.movedPlanes(far1) != nullptr, "The next step of the near plane is not seen.");
    handover.reset();
    ShaderCameraPose lens = farther;
    lens.viewToProjection[0].x = 1.5f;
    draw(lens, 8, 2, false);
    require(handover.movedPlanes(far1) == nullptr, "Another lens passes for a moved near plane.");
    handover.reset();
    draw(farther, 8, 2, false);
    draw(other, 1, 1, false);
    require(handover.movedPlanes(far1) == nullptr, "Draws that disagree move the near plane.");
  }

  // The camera moves over a view in which no draw holds the whole camera in one named constant. The main camera has to
  // follow what the objects' draws agree on, or ground is refused and trees are seen from a camera that stands still.
  void testCameraWithoutVotes() {
    using namespace dxvk;
    constexpr uint64_t kTerrain = 1;
    constexpr uint64_t kRoad = 2;
    constexpr uint64_t kTree = 3;
    constexpr uint32_t kFrames = 60;
    Matrix4 projection;
    projection[0] = Vector4(1.2f, 0.f, 0.f, 0.f);
    projection[1] = Vector4(0.f, 1.6f, 0.f, 0.f);
    projection[2] = Vector4(0.f, 0.f, 1.f, 1.f);
    projection[3] = Vector4(0.f, 0.f, -0.25f, 0.f);
    const auto turned = [](float yaw) {
      Matrix4 view;
      view[0] = Vector4(std::cos(yaw), 0.f, std::sin(yaw), 0.f);
      view[2] = Vector4(-std::sin(yaw), 0.f, std::cos(yaw), 0.f);
      return view;
    };
    const auto moved = [](const Vector3& by) {
      Matrix4 matrix;
      matrix[3] = Vector4(by.x, by.y, by.z, 1.f);
      return matrix;
    };
    const auto eyeAt = [](uint32_t frame) { return Vector3(812.f + 0.4f * frame, 41.f, 1040.f - 0.3f * frame); };
    const auto screen = [](const Matrix4& clip, const Vector3& world) {
      const Vector4 at = clip * Vector4(world.x, world.y, world.z, 1.f);
      return Vector3(at.x / at.w, at.y / at.w, 0.f);
    };
    // Lot terrain is turned and moved by its object transform. The tree takes positions relative to the eye.
    Matrix4 lot = turned(0.6f);
    lot[3] = Vector4(830.f, 25.f, 1090.f, 1.f);
    const Vector3 treeTop(835.f, 38.f, 1085.f);

    // Returns the frames in which terrain was refused, and the largest distance on screen between where the tree is seen
    // and where the game draws it.
    const auto play = [&](bool follow, float& treeOff) {
      ShaderCameraPose main;
      main.worldToView = turned(0.5f) * moved(-eyeAt(0));
      main.viewToProjection = projection;
      ShaderCameraPose previous = main;
      ShaderCameraHandover handover;
      uint32_t refused = 0;
      treeOff = 0.f;
      for (uint32_t frame = 1; frame <= kFrames; ++frame) {
        const Vector3 eye = eyeAt(frame);
        const Matrix4 trueClip = projection * (turned(0.5f) * moved(-eye));
        ShaderFrameCameras cameras;
        for (uint32_t i = 0; i < 4; ++i) {
          const Matrix4 object = i == 3 ? moved(Vector3(800.f, 0.f, 1000.f)) : lot;
          ShaderCameraPose camera;
          require(splitShaderCamera(trueClip * object * inverseAffine(object), camera.worldToView, camera.viewToProjection) &&
                  similarShaderProjection(camera.viewToProjection, main.viewToProjection), "A terrain draw gives no camera.");
          const uint64_t shader = i < 2 ? kTerrain : kRoad;
          handover.record(camera, shader, true);
          cameras.record(camera, shader);
          refused += shaderCameraInMotion(camera.worldToView, main.worldToView, &previous.worldToView) ? 0 : 1;
        }
        Vector4 registers[8];
        registers[4] = Vector4(eye.x, eye.y, eye.z, 1.f);
        const uint64_t mask = 0xFF;
        ShaderCameraPose own;
        require(cameras.confirmEye(projection * turned(0.5f), kTree, registers, 8, &mask, -1, own) == 4, "The tree's own camera is not found.");

        require(handover.finishFrame().camera == nullptr, "The main camera is handed over while its draws go on.");
        const std::vector<ShaderCameraHandover::Vote> votes = handover.mainVotes();
        require(votes.size() == 1 && votes[0].draws == 4, "The objects' draws do not agree on one camera.");
        if (follow) {
          previous = main;
          main = votes[0].camera;
        }
        handover.reset();
        require(handover.mainVotes().empty(), "A frame's cameras stay for the next.");
        // The tree stands at its place in the world and is seen through the main camera.
        treeOff = std::max(treeOff, length(screen(main.viewToProjection * main.worldToView, treeTop) - screen(trueClip, treeTop)));
      }
      return refused;
    };
    float treeOff = 0.f;
    require(play(true, treeOff) == 0, "Terrain is refused although the main camera follows the objects.");
    require(treeOff < 1e-3f, "A tree moves apart from the game's picture although the main camera follows the objects.");
    // The fault itself: the main camera stands still, so terrain is refused and the tree sticks to the screen.
    require(play(false, treeOff) > 3 * kFrames && treeOff > 0.2f, "The test does not show the fault of a camera that stands still.");

    // The camera stood still and moves by more than the motion test follows in its first frame. The scene's only camera
    // is followed at once. With a second view in the last frame, the limit holds.
    const auto poseAt = [&](const Vector3& eye) {
      ShaderCameraPose camera;
      camera.worldToView = turned(0.5f) * moved(-eye);
      camera.viewToProjection = projection;
      return camera;
    };
    const ShaderCameraPose still = poseAt(eyeAt(0));
    const ShaderCameraPose jumped = poseAt(eyeAt(0) + Vector3(1.2f, 0.f, 1.3f));
    const ShaderCameraPose second = poseAt(eyeAt(0) + Vector3(90.f, 0.f, 10.f));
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
      require(!views.onlyView(jumped), "A camera no draw of this frame gave is followed.");
      views.record(jumped, kTerrain, true);
      require(views.onlyView(jumped) != twoViews, "The first frame of a fast move is refused, or a second view is followed.");
      views.record(second, kRoad, true);
      require(!views.onlyView(jumped) && !views.onlyView(second), "A frame with two views still counts as one.");
    }

    // One shader alone is no vote, and a water reflection's mirrored view does not have the main camera's projection.
    ShaderCameraHandover handover;
    ShaderCameraPose camera;
    camera.worldToView = turned(0.5f) * moved(-eyeAt(0));
    camera.viewToProjection = projection;
    handover.record(camera, kTerrain, true);
    handover.record(camera, kTerrain, true);
    require(handover.mainVotes().empty(), "One shader alone moves the main camera.");
    Matrix4 mirror;
    mirror[1].y = -1.f;
    ShaderCameraPose reflected;
    require(splitShaderCamera(projection * camera.worldToView * mirror, reflected.worldToView, reflected.viewToProjection) &&
            !similarShaderProjection(reflected.viewToProjection, projection), "A mirrored view passes for the main camera's.");

    // Terrain placed by a translation alone also has an eye register, but its clip matrix takes world positions. Read as
    // camera-relative it would be bound to the camera.
    ShaderFrameCameras cameras;
    cameras.record(camera, kRoad);
    Vector4 registers[8];
    registers[4] = Vector4(eyeAt(0).x, eyeAt(0).y, eyeAt(0).z, 1.f);
    const uint64_t mask = 0xFF;
    ShaderCameraPose own;
    require(cameras.confirmEye(projection * camera.worldToView, kTerrain, registers, 8, &mask, 4, own) == -1,
            "A draw with world positions is placed relative to the eye.");
    require(cameras.confirmEye(projection * turned(0.5f), kTree, registers, 8, &mask, 4, own) == 4, "A camera-relative draw loses its own camera.");

    // A register left over from an earlier draw holds an earlier camera position. The one nearest to the fit is the camera's.
    registers[1] = Vector4(eyeAt(2).x, eyeAt(2).y, eyeAt(2).z, 1.f);
    require(findShaderTransformRegister(registers, 8, moved(eyeAt(0))) == 4, "An earlier camera position is taken for this frame's.");
  }

  // One scene of a house, a piece of terrain and a tree under a moving camera, with no draw that holds the whole camera.
  // Each of them has to stand where the game draws it. The picture is seen through the first draw's camera.
  void testSceneUnderMovingCamera() {
    using namespace dxvk;
    constexpr uint32_t kFrames = 40;
    constexpr uint32_t kHouse = 0;
    constexpr uint32_t kTerrain = 1;
    constexpr uint32_t kTree = 2;
    const Matrix4 lens = projection(45.f, 0.25f);
    const auto moved = [](const Vector3& by) {
      Matrix4 matrix;
      matrix[3] = Vector4(by.x, by.y, by.z, 1.f);
      return matrix;
    };
    const auto screen = [](const Matrix4& clip, const Vector3& world) {
      const Vector4 at = clip * Vector4(world.x, world.y, world.z, 1.f);
      return Vector3(at.x / at.w, at.y / at.w, 0.f);
    };
    // Still for five frames, then a large first step and an even pan.
    const auto eyeAt = [](uint32_t frame) {
      const float pan = frame < 5 ? 0.f : 1.4f + 0.2f * float(frame - 5);
      return Vector3(850.f + pan, 40.f, 1090.f);
    };
    Matrix4 places[2] = { cameraView(Vector3(0.f), 0.3f), moved(Vector3(848.f, 0.f, 1080.f)) };
    places[kHouse][3] = Vector4(856.f, 36.f, 1125.f, 1.f);
    const Vector3 locals[2] = { Vector3(1.f, 2.f, 0.5f), Vector3(4.f, 35.f, 40.f) };
    const Vector3 treeTop(846.f, 43.f, 1122.f);

    // The register rule that takes the first value near the fit, such as one left over from an earlier draw.
    const auto firstNear = [](const Vector4* pRegisters, uint32_t count, const Vector3& eye) {
      for (uint32_t reg = 0; reg < count; ++reg) {
        if (length(pRegisters[reg].xyz() - eye) <= 1e-3f * (1.f + length(eye))) {
          return int32_t(reg);
        }
      }
      return -1;
    };
    struct Seen {
      float off[3] = {};
      // Frames in which the tree alone is off its place.
      uint32_t treeAlone = 0;
    };
    const auto play = [&](bool followObjects, bool nearestRegister, bool treeFirst) {
      Seen seen;
      const Matrix4 viewAxes = cameraView(Vector3(0.f), 0.f);
      ShaderCameraPose main;
      main.worldToView = viewAxes * moved(-eyeAt(0));
      main.viewToProjection = lens;
      ShaderCameraPose previous = main;
      ShaderCameraHandover handover;
      for (uint32_t frame = 1; frame < kFrames; ++frame) {
        const Vector3 eye = eyeAt(frame);
        const Matrix4 trueClip = lens * (viewAxes * moved(-eye));
        // A register no shader of the frame sets keeps the camera position of an earlier frame.
        Vector4 registers[8];
        registers[1] = Vector4(frame < 8 ? eyeAt(0) - Vector3(0.6f, 0.f, 0.f) : eyeAt(frame / 8 * 8 - 1), 1.f);
        registers[4] = Vector4(eye, 1.f);
        const uint64_t mask = 0xFF;

        ShaderFrameCameras cameras;
        std::optional<ShaderCameraPose> frameCamera;
        std::optional<ShaderCameraPose> picture;
        // A capture that waits is placed again once the frame's camera is known.
        struct Placed {
          Vector3 world;
          ShaderCameraPose reference;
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
            if (!frameCamera.has_value()) {
              frameCamera = camera;
            }
          } else {
            camera = frameCamera.has_value() ? *frameCamera : main;
            objectToWorld = shaderObjectToWorld(clip, camera.worldToView, camera.viewToProjection);
          }
          placed[which] = { (objectToWorld * Vector4(locals[which], 1.f)).xyz(), camera };
        };
        const auto drawTree = [&]() {
          const Matrix4 clip = lens * viewAxes;
          require(shaderCameraAtOrigin(clip, eye) && !shaderCameraAtOrigin(trueClip, eye), "A camera-relative matrix is not told from a camera.");
          ShaderCameraPose camera;
          const int32_t ownRegister = cameras.confirmEye(clip, kTree, registers, 8, &mask, -1, camera);
          const bool own = ownRegister >= 0;
          Vector3 at;
          if (own) {
            at = registers[ownRegister].xyz();
          } else {
            camera = frameCamera.has_value() ? *frameCamera : main;
            const ShaderRelativeClip fit = solveShaderRelativeClip(clip, camera.worldToView, camera.viewToProjection);
            require(fit.accepted && fit.exact, "The tree does not fit the camera.");
            at = fit.objectToWorld[3].xyz();
          }
          const int32_t confirmed = nearestRegister ? findShaderTransformRegister(registers, 8, moved(at), true) : firstNear(registers, 8, at);
          if (confirmed >= 0) {
            at = registers[confirmed].xyz();
          }
          const bool moving = length(main.worldToView[3].xyz() - previous.worldToView[3].xyz()) > 0.f;
          placed[kTree] = { treeTop - eye + at, camera, !own && (moving || (nearestRegister && confirmed < 0)) };
        };
        const auto see = [&](uint32_t which) {
          if (!placed[which].waits && !picture.has_value()) {
            picture = placed[which].reference;
          }
        };
        if (treeFirst) {
          drawTree();
          see(kTree);
        }
        for (const uint32_t which : { kHouse, kTerrain }) {
          drawObject(which);
          see(which);
        }
        if (!treeFirst) {
          drawTree();
          see(kTree);
        }
        handover.finishFrame();
        const std::vector<ShaderCameraHandover::Vote> votes = handover.mainVotes();
        handover.reset();
        require(picture.has_value(), "No draw gives the picture a camera.");
        float off[3];
        for (uint32_t which = 0; which < 3; ++which) {
          Vector3 world = placed[which].world;
          if (placed[which].waits && frameCamera.has_value()) {
            world = (shaderCaptureReferenceTransform(placed[which].reference, *frameCamera) * Vector4(world, 1.f)).xyz();
          }
          const Vector3 truth = which == kTree ? treeTop : (places[which] * Vector4(locals[which], 1.f)).xyz();
          off[which] = length(screen(picture->viewToProjection * picture->worldToView, world) - screen(trueClip, truth));
          seen.off[which] = std::max(seen.off[which], off[which]);
        }
        seen.treeAlone += off[kTree] > 0.01f && off[kHouse] < 1e-3f && off[kTerrain] < 1e-3f ? 1 : 0;
        if (followObjects && !votes.empty()) {
          previous = main;
          main = votes[0].camera;
        }
      }
      return seen;
    };
    for (const bool treeFirst : { false, true }) {
      const Seen seen = play(true, true, treeFirst);
      require(seen.off[kHouse] < 2e-3f, "The house leaves its place on screen while the camera moves.");
      require(seen.off[kTerrain] < 2e-3f, "The terrain leaves its place on screen while the camera moves.");
      require(seen.off[kTree] < 2e-3f, "The tree leaves its place on screen while the camera moves.");
    }
    // Each rule alone leaves a fault in which only the tree is off and house and terrain are right.
    const Seen oldCamera = play(false, true, false);
    require(oldCamera.treeAlone > 20, "The test does not show a tree that sticks while the main camera stands still.");
    const Seen oldRegister = play(true, false, false);
    require(oldRegister.treeAlone > 20, "The test does not show a tree that takes an earlier camera position.");
  }

  // A draw into a texture the game made for itself is never dropped.
  void testViewInsideThePicture() {
    using namespace dxvk;
    using Extent = ShaderSceneViewport::Extent;
    const Extent screen { 2560, 1440 };
    const Extent portrait { 160, 160 };
    ShaderSceneViewport scene;
    require(!scene.inset(screen, portrait), "A draw was left out before any scene was known.");
    scene.note(screen, portrait);
    scene.note(screen, screen);
    scene.note({ 4096, 4096 }, { 4096, 4096 });
    scene.finishFrame();
    require(scene.inset(screen, portrait), "A portrait was taken for the scene.");
    require(!scene.inset(screen, screen), "The scene was taken for a view inside it.");
    require(!scene.inset({ 512, 512 }, { 512, 512 }), "A draw into another target was compared with the scene's viewport.");
    // A frame without a scene keeps the last answer.
    scene.finishFrame();
    require(scene.inset(screen, portrait), "A frame without a scene lost its viewport.");
    // A game that draws its scene into a part of the target, as with a split screen or a lower resolution.
    const Extent half { 1280, 1440 };
    scene.note(screen, half);
    scene.note(screen, half);
    scene.finishFrame();
    require(!scene.inset(screen, half), "A scene drawn into a part of the target was left out.");
  }

  // Why the viewport decides: a portrait's own matrix, divided by the scene's camera, covers the scene's whole picture.
  void testPortraitFillsThePicture() {
    using namespace dxvk;
    Matrix4 sceneView;
    sceneView[3] = Vector4(-800.f, -60.f, -900.f, 1.f);
    const Matrix4 sceneProjection = projection(45.f, 0.25f);
    Matrix4 portraitView;
    portraitView[3] = Vector4(0.f, -1.6f, 0.8f, 1.f);
    const Matrix4 portraitClip = projection(20.f, 0.25f) * portraitView;
    const Matrix4 placement = shaderObjectToWorld(portraitClip, sceneView, sceneProjection);
    require(std::abs(placement[0].w) + std::abs(placement[1].w) + std::abs(placement[2].w) < 1e-4f && std::abs(placement[3].w - 1.f) < 1e-3f,
            "The test's portrait no longer fits the scene's camera.");
    const Vector4 side(0.14f, 1.6f, 0.f, 1.f);
    const Vector4 own = portraitClip * side;
    const Vector4 placed = sceneProjection * (sceneView * (placement * side));
    require(std::abs(own.x / own.w) > 0.9f && std::abs(own.x / own.w - placed.x / placed.w) < 1e-2f,
            "A portrait divided by the scene's camera no longer fills the picture.");
  }

  void testTextureDraws() {
    using namespace dxvk;
    TextureDrawTarget target;
    target.hasImage = true;
    target.drawsSomething = true;
    for (const uint32_t mask : { 0x1u, 0x2u, 0x4u, 0x8u, 0x7u, 0xfu }) {
      target.colourWriteMask = mask;
      require(drawsIntoGameTexture(target), "A draw into one channel of the game's texture may be dropped.");
    }
    target.colourWriteMask = 0;
    require(!drawsIntoGameTexture(target), "A draw that writes depth alone counts as a texture draw.");
    target.colourWriteMask = 0xf;
    for (bool TextureDrawTarget::* flag : { &TextureDrawTarget::primary, &TextureDrawTarget::scene, &TextureDrawTarget::rayTraced }) {
      TextureDrawTarget scene = target;
      scene.*flag = true;
      require(!drawsIntoGameTexture(scene), "A draw into the scene counts as a texture draw.");
    }
    target.hasImage = false;
    require(!drawsIntoGameTexture(target), "A draw without a colour target counts as a texture draw.");
    require(isSceneSizedTarget(2560, 720, 2560, 1440) && !isSceneSizedTarget(1024, 512, 2560, 1440) && !isSceneSizedTarget(2048, 2048, 2560, 1440),
            "The size of a scene target changed.");
  }

  void testDepthCheck() {
    using namespace dxvk;
    // A D3D projection with near 0.1 and far 1000: clip z = view z * f / (f - n) - n f / (f - n), clip w = view z.
    const float zScale = 1000.f / (1000.f - 0.1f);
    const float zOffset = -0.1f * 1000.f / (1000.f - 0.1f);
    const auto depthAt = [&](float viewZ) { return zScale + zOffset / viewZ; };
    require(std::abs(depthBufferToViewZ(depthAt(25.f), zScale, zOffset) - 25.f) < 0.05f, "The depth buffer value turns back into its view depth.");
    DepthCheckCounts counts;
    const float miss = 500001.f;
    require(std::abs(addDepthCheckSample(counts, depthAt(25.f), 25.5f, miss, zScale, zOffset, 0.1f) - 1.02f) < 0.01f, "Close depths agree.");
    addDepthCheckSample(counts, depthAt(25.f), 40.f, miss, zScale, zOffset, 0.1f);
    addDepthCheckSample(counts, 1.f, miss, miss, zScale, zOffset, 0.1f);
    addDepthCheckSample(counts, depthAt(25.f), miss, miss, zScale, zOffset, 0.1f);
    addDepthCheckSample(counts, 1.f, 12.f, miss, zScale, zOffset, 0.1f);
    require(counts.samples == 5 && counts.bothHit == 2 && counts.disagree == 1 && counts.bothEmpty == 1 && counts.gameOnly == 1 &&
            counts.pathTracedOnly == 1, "Each pixel is sorted into one depth check class.");
  }

  // One frame of the draws of one mesh, as the D3D9 frontend asks for their objects. Returns each draw's object.
  std::vector<XXH64_hash_t> matchCopies(dxvk::translator::InstanceMatcher& matcher, uint32_t frame, const std::vector<dxvk::Vector3>& places) {
    using namespace dxvk;
    const Vector3 eye(0.f, 0.f, 0.f);
    std::vector<XXH64_hash_t> keys;
    for (const Vector3& place : places) {
      translator::InstanceMatcher::Query query;
      query.material = 7;
      query.uniqueDistanceSqr = 300.f * 300.f;
      query.staleDistanceSqr = query.uniqueDistanceSqr;
      query.reach = translator::startReach(place, eye);
      keys.push_back(matcher.match(1, place, 5, query, frame));
    }
    matcher.endFrame();
    return keys;
  }

  void testCopiesKeepTheirObjects() {
    using namespace dxvk;
    const Vector3 a(40.f, 0.f, 10.f);
    const Vector3 b(64.f, 0.f, 10.f);
    const Vector3 c(88.f, 0.f, 10.f);
    const Vector3 d(52.f, 0.f, 30.f);
    translator::InstanceMatcher matcher;
    matchCopies(matcher, 1, { a, b, c });
    const std::vector<XXH64_hash_t> all = matchCopies(matcher, 2, { a, b, c });
    require(all[0] != all[1] && all[1] != all[2] && all[0] != all[2], "Three copies shared an object.");
    const std::vector<XXH64_hash_t> without = matchCopies(matcher, 3, { b, c });
    require(without[0] == all[1] && without[1] == all[2], "A copy took the object of the one that left the view.");
    // A new copy drawn first must not take the object of a copy that stood still.
    const std::vector<XXH64_hash_t> added = matchCopies(matcher, 4, { d, b, c });
    require(added[1] == all[1] && added[2] == all[2], "A copy that came into view took a still copy's object.");
    require(added[0] != all[0] && added[0] != all[1] && added[0] != all[2], "A new copy got another copy's history.");
    const std::vector<XXH64_hash_t> back = matchCopies(matcher, 5, { a, d, b, c });
    require(back[0] == all[0] && back[1] == added[0] && back[2] == all[1] && back[3] == all[2],
            "A copy that came back did not find its own object.");
  }

  void testMovingCopyAmongStillOnes() {
    using namespace dxvk;
    const Vector3 left(40.f, 0.f, 10.f);
    const Vector3 right(60.f, 0.f, 10.f);
    translator::InstanceMatcher matcher;
    Vector3 car(50.f, 0.f, 0.f);
    matchCopies(matcher, 1, { left, car, right });
    const std::vector<XXH64_hash_t> first = matchCopies(matcher, 2, { left, car, right });
    float step = 0.f;
    for (uint32_t frame = 3; frame < 60; ++frame) {
      // The car speeds up to half a unit a frame and passes between the still copies.
      step = (std::min)(step + 0.05f, 0.5f);
      car.z += step;
      const std::vector<XXH64_hash_t> now = frame % 2 == 0 ? matchCopies(matcher, frame, { left, car, right })
                                                           : matchCopies(matcher, frame, { car, left, right });
      const size_t carIndex = frame % 2 == 0 ? 1 : 0;
      require(now[carIndex] == first[1], "A moving object lost its identity.");
      require(now[1 - carIndex] == first[0] && now[2] == first[2], "A still copy lost its identity to a moving one.");
    }
  }

  void testBatchPlaces() {
    using namespace dxvk;
    using Places = std::vector<std::pair<uint32_t, Vector4>>;
    const Vector4 a(40.f, 0.f, 10.f, 1.f);
    const Vector4 b(64.f, 0.f, 10.f, 1.f);
    const Vector4 c(88.f, 0.f, 10.f, 1.f);
    const Vector4 d(99.f, 0.f, 40.f, 1.f);
    const auto follow = [](translator::PlaceHistory& history, const Places& places) {
      translator::PlaceList list;
      list.pPlaces = places.data();
      list.count = places.size();
      return history.follow(list);
    };
    translator::PlaceHistory history;
    require(history.empty(), "A new object had places.");
    follow(history, { { 10, a }, { 11, b }, { 12, c } });
    require(follow(history, { { 10, a }, { 11, b }, { 12, c } }), "An unchanged batch lost its vertex history.");
    // The second tree leaves: the first place is unchanged and every later index holds another tree.
    require(!follow(history, { { 10, a }, { 11, c }, { 12, d } }), "A list that shifts after its first place kept another tree's history.");
    require(follow(history, { { 10, a }, { 11, c }, { 12, d } }), "A batch did not settle on its new list.");
    require(!follow(history, { { 10, a }, { 11, c } }), "A shorter list kept the longer one's history.");
    // An object that moves keeps its vertex history, also while it speeds up.
    Vector4 car(50.f, 0.f, 0.f, 1.f);
    follow(history, { { 10, car } });
    for (float step = 0.1f; step < 8.f; step *= 1.5f) {
      car.x += step;
      require(follow(history, { { 10, car } }), "A moving object's history was dropped.");
    }

    translator::PlaceList one;
    const Places abc { { 10, a }, { 11, b }, { 12, c } };
    const Places acb { { 10, a }, { 11, c }, { 12, b } };
    require(one.key() == 0, "An empty list has a key.");
    one.pPlaces = abc.data();
    one.count = abc.size();
    const uint64_t key = one.key();
    one.pPlaces = acb.data();
    require(key != 0 && one.key() != key, "Two batches of the same trees in another order have one key.");
  }

  void testContinuedPlace() {
    using namespace dxvk;
    translator::PlacedDraw last;
    last.mesh = 11;
    last.centre = Vector3(40.f, 2.f, 10.f);
    last.extent = 6.f;
    translator::PlacedDraw now = last;
    require(translator::continuedDistanceSqr(last, now, false) == 0.f, "A change of the vertex shader in place lost the history.");
    now.centre.x += 24.f;
    require(translator::continuedDistanceSqr(last, now, true) < 0.f, "Another copy of the mesh took over the history.");
    now = last;
    now.mesh = 12;
    require(translator::continuedDistanceSqr(last, now, false) < 0.f, "Another mesh in the same place took over the history.");
    require(translator::continuedDistanceSqr(last, now, true) == 0.f, "The same look from another range of a buffer lost the history.");
    last.places = 21;
    now = last;
    require(translator::continuedDistanceSqr(last, now, false) == 0.f, "A batch with another shader lost the history.");
    now.places = 23;
    require(translator::continuedDistanceSqr(last, now, true) < 0.f, "A batch of other trees took over the history.");
  }

  void testViewEye() {
    using namespace dxvk;
    const float c = std::cos(0.7f);
    const float s = std::sin(0.7f);
    Matrix4 viewToWorld;
    viewToWorld[0] = Vector4(c, 0.f, -s, 0.f);
    viewToWorld[2] = Vector4(s, 0.f, c, 0.f);
    viewToWorld[3] = Vector4(12.f, 3.f, -40.f, 1.f);
    const Vector3 eye = translator::viewEye(inverseAffine(viewToWorld));
    require(length(eye - Vector3(12.f, 3.f, -40.f)) < 1e-3f, "The camera's place was not read from its view matrix.");
  }
}

namespace {
  // Only walls below a level surface are left out.
  void testWaterWalls() {
    using dxvk::Vector3;
    // A level square at height -20 whose edge at y = 0 has a wall down to -500, once in one piece and once in two rows.
    const std::vector<Vector3> positions = { Vector3(0, 0, -20), Vector3(100, 0, -20), Vector3(100, 100, -20), Vector3(0, 100, -20),
                                             Vector3(0, 0, -500), Vector3(100, 0, -500), Vector3(0, 0, -260), Vector3(100, 0, -260),
                                             Vector3(0, 100, -500), Vector3(100, 100, -500), Vector3(100, 200, -120) };
    const std::vector<uint32_t> level = { 0, 1, 2, 0, 2, 3 };
    const auto with = [&](std::vector<uint32_t> more) {
      more.insert(more.begin(), level.begin(), level.end());
      return dxvk::waterWallFloor(positions, more, 2);
    };
    require(!with({}).has_value(), "Water walls: a level surface has none");
    require(with({ 0, 1, 4, 1, 5, 4 }) == -260.f, "Water walls: a wall was missed");
    require(with({ 0, 1, 6, 1, 7, 6, 6, 7, 4, 7, 5, 4 }) == -140.f, "Water walls: a wall of two rows was missed");
    require(!with({ 0, 1, 4, 1, 5, 4, 4, 5, 8, 5, 9, 8 }).has_value(), "Water walls: a closed body of water lost its sides");
    require(!with({ 2, 3, 10 }).has_value(), "Water walls: a slope was taken for a wall");
    require(!dxvk::waterWallFloor(positions, {}, 2).has_value(), "Water walls: an empty mesh has none");
  }
}

int main() {
  try {
    testWaterWalls();
    testCopiesKeepTheirObjects();
    testMovingCopyAmongStillOnes();
    testBatchPlaces();
    testContinuedPlace();
    testViewEye();
    testSceneMotion();
    testLayout(false);
    testLayout(true);
    testCameraProjection();
    testCombinedCameraSplit();
    testRecoveredSkyTransform();
    testSkyOfTheFrameBefore();
    testClipAtCamera();
    testSkyFaceClip();
    testSubGridReplayMotion();
    testWorldReplayResidual(false);
    testWorldReplayResidual(true);
    testRelativeClip();
    testRelativeClipResidual();
    testUnprojectedCapture();
    testEyeRegistersStableIdentity();
    testEyeRegistersCopiesInAnyOrder();
    testCaptureCheck();
    testHiddenTag();
    testGroundFacing();
    testGroundSkirts();
    testGroundBeforeAnswer();
    testGroundMeasurement();
    testFollowClass();
    testGroundRoute();
    testBoxStackedAbove();
    testSamePlane();
    testTextureRewrites();
    testCoverStackedAbove();
    testClipPlaneToWorld();
    testWindowView();
    testNumosSunAngles();
    testGameSkyNames();
    testGameSkyMajority();
    testGameSkyFallback();
    testGameSkyMoonAndClock();
    testLampLights();
    testLampLightPoint();
    testLampSwitch();
    testLampPlacements();
    testLampsAfterTheRayTracing();
    testLampLightsStay();
    testDrawSpaceAndRigidity();
    testUntexturedUi();
    testFrameCameras();
    testCameraHandover();
    testCameraWithoutVotes();
    testSceneUnderMovingCamera();
    testTextureDraws();
    testViewInsideThePicture();
    testPortraitFillsThePicture();
    testDepthCheck();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Shader matrix layout, shared capture and camera projection tests passed." << std::endl;
  return 0;
}
