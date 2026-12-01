#pragma once

#include "../util/util_matrix.h"

namespace dxvk {
  struct ShaderLightData {
    bool directional = false;
    Vector3 position = Vector3(0.f);
    Vector3 direction = Vector3(0.f);
    Vector3 color = Vector3(0.f);
    float range = 0.f;
  };

  // A light volume maps positions to a unit sphere centered at the origin.
  // Nonuniform volumes use their largest radius as the sphere's reach.
  bool transformShaderLight(ShaderLightData& light, const Matrix4& toWorld, const Matrix4* pPositionToLight = nullptr);
}
