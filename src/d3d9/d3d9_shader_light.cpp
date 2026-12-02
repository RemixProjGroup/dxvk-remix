#include <algorithm>
#include <cmath>

#include "d3d9_shader_light.h"

namespace dxvk {
  namespace {
    bool finiteVector(const Vector3& value) {
      return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    bool finiteAffine(const Matrix4& matrix) {
      for (uint32_t row = 0; row < 4; ++row) {
        for (uint32_t column = 0; column < 4; ++column) {
          if (!std::isfinite(matrix[row][column])) {
            return false;
          }
        }
      }
      return std::abs(matrix[0].w) < 1e-5f && std::abs(matrix[1].w) < 1e-5f &&
             std::abs(matrix[2].w) < 1e-5f && std::abs(matrix[3].w - 1.f) < 1e-5f;
    }
  }

  bool transformShaderLight(ShaderLightData& light, const Matrix4& toWorld, const Matrix4* pPositionToLight) {
    if (!finiteAffine(toWorld) || !finiteVector(light.color) ||
        std::min({ light.color.x, light.color.y, light.color.z }) < 0.f ||
        std::max({ light.color.x, light.color.y, light.color.z }) <= 0.f) {
      return false;
    }
    if (light.directional) {
      light.direction = (toWorld * Vector4(light.direction, 0.f)).xyz();
      const float magnitude = length(light.direction);
      if (!finiteVector(light.direction) || !std::isfinite(magnitude) || magnitude <= 1e-6f) {
        return false;
      }
      light.direction /= magnitude;
      return true;
    }
    if (pPositionToLight != nullptr) {
      if (!finiteAffine(*pPositionToLight) || determinant(*pPositionToLight) == 0.0) {
        return false;
      }
      const Matrix4 lightToWorld = toWorld * inverseAffine(*pPositionToLight);
      light.position = lightToWorld[3].xyz();
      light.range = std::max({ length(lightToWorld[0].xyz()), length(lightToWorld[1].xyz()), length(lightToWorld[2].xyz()) });
    } else {
      light.position = (toWorld * Vector4(light.position, 1.f)).xyz();
      light.range *= std::max({ length(toWorld[0].xyz()), length(toWorld[1].xyz()), length(toWorld[2].xyz()) });
    }
    return finiteVector(light.position) && std::isfinite(light.range) && light.range > 0.f;
  }
}
