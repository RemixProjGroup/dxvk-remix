#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

#include "../../../src/d3d9/d3d9_shader_light.h"

namespace dxvk {
  Logger Logger::s_instance("test_shader_light.log");
}

namespace {
  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  bool nearlyEqual(float actual, float expected) {
    return std::abs(actual - expected) < 1e-4f;
  }

  dxvk::ShaderLightData whiteLight() {
    dxvk::ShaderLightData light;
    light.color = dxvk::Vector3(1.f);
    return light;
  }

  void testVolume() {
    dxvk::Matrix4 lightToView;
    lightToView[0] = dxvk::Vector4(0.f, 4.f, 0.f, 0.f);
    lightToView[1] = dxvk::Vector4(-2.f, 0.f, 0.f, 0.f);
    lightToView[2] = dxvk::Vector4(0.f, 0.f, 3.f, 0.f);
    lightToView[3] = dxvk::Vector4(5.f, 6.f, 7.f, 1.f);
    const dxvk::Matrix4 viewToLight = dxvk::inverseAffine(lightToView);
    dxvk::Matrix4 viewToWorld;
    viewToWorld[3] = dxvk::Vector4(10.f, 20.f, 30.f, 1.f);
    auto light = whiteLight();
    require(dxvk::transformShaderLight(light, viewToWorld, &viewToLight), "Valid light volume was rejected.");
    require(nearlyEqual(light.position.x, 15.f) && nearlyEqual(light.position.y, 26.f) && nearlyEqual(light.position.z, 37.f),
            "Light center does not follow the view-to-world transform.");
    require(nearlyEqual(light.range, 4.f), "Nonuniform light volume did not retain its largest radius.");
  }

  void testDirection() {
    dxvk::Matrix4 viewToWorld;
    viewToWorld[0] = dxvk::Vector4(0.f, 1.f, 0.f, 0.f);
    viewToWorld[1] = dxvk::Vector4(-1.f, 0.f, 0.f, 0.f);
    viewToWorld[3] = dxvk::Vector4(100.f, 200.f, 300.f, 1.f);
    auto light = whiteLight();
    light.directional = true;
    light.direction = dxvk::Vector3(4.f, 0.f, 0.f);
    require(dxvk::transformShaderLight(light, viewToWorld), "Valid directional light was rejected.");
    require(nearlyEqual(light.direction.x, 0.f) && nearlyEqual(light.direction.y, 1.f) && nearlyEqual(light.direction.z, 0.f),
            "Light direction was translated or was not normalized.");
  }

  void testInvalidInputs() {
    dxvk::Matrix4 singular;
    singular[0] = dxvk::Vector4(0.f);
    auto light = whiteLight();
    require(!dxvk::transformShaderLight(light, dxvk::Matrix4(), &singular), "Singular light volume was accepted.");
    light = whiteLight();
    light.directional = true;
    require(!dxvk::transformShaderLight(light, dxvk::Matrix4()), "Zero light direction was accepted.");
    light = whiteLight();
    light.range = 1.f;
    light.color.x = std::numeric_limits<float>::quiet_NaN();
    require(!dxvk::transformShaderLight(light, dxvk::Matrix4()), "Nonfinite light color was accepted.");
    light = whiteLight();
    light.range = -1.f;
    require(!dxvk::transformShaderLight(light, dxvk::Matrix4()), "Negative light range was accepted.");
  }

  void testPosition() {
    auto light = whiteLight();
    light.position = dxvk::Vector3(1.f, 2.f, 3.f);
    light.range = 5.f;
    dxvk::Matrix4 toWorld;
    toWorld[3] = dxvk::Vector4(10.f, 20.f, 30.f, 1.f);
    require(dxvk::transformShaderLight(light, toWorld), "Position-and-range light was rejected.");
    require(nearlyEqual(light.position.x, 11.f) && nearlyEqual(light.position.y, 22.f) && nearlyEqual(light.position.z, 33.f) && nearlyEqual(light.range, 5.f),
            "Position-and-range light changed unexpectedly.");
  }
}

int main() {
  try {
    testVolume();
    testDirection();
    testPosition();
    testInvalidInputs();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Shader light volume, direction and validation tests passed." << std::endl;
  return 0;
}
