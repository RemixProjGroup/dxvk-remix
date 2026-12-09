#pragma once

#include <cstdint>

namespace dxvk {
  // The source triangles shared by passes, independent of their shader and material.
  struct ShaderMeshRange {
    uint64_t vertexBuffer = 0, vertexVersion = 0;
    uint64_t indexBuffer = 0, indexVersion = 0;
    uint32_t vertexOffset = 0, vertexStride = 0, indexFormat = 0;
    int32_t baseVertex = 0;
    uint32_t startIndex = 0, primitiveCount = 0, primitiveType = 0;

    // Zero means that the source cannot be identified safely.
    uint64_t key() const;
  };

  enum class ShaderPassBlend { Opaque, Additive, Modulate, Other };
  enum class ShaderPassAction { Keep, LightingOnly, DiffuseMaterial };

  class ShaderMaterialPasses {
  public:
    ShaderPassAction observe(bool normals, bool colors, ShaderPassBlend blend, bool depthTest, bool depthWrite);

  private:
    bool m_hasLightingBase = false;
  };
}
