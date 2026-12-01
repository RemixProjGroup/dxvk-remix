#include <cmath>
#include <iostream>
#include <stdexcept>

#include "../../../src/d3d9/d3d9_shader_matrix.h"
#include "../../../src/d3d9/d3d9_constant_set.h"
#include "../../../src/d3d9/d3d9_constant_layout.h"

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
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Shader matrix layout, shared capture and camera projection tests passed." << std::endl;
  return 0;
}
