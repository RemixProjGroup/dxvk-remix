#include "d3d9_shader_material.h"

#include "../util/xxHash/xxhash.h"

namespace dxvk {
  uint64_t ShaderMeshRange::key() const {
    if (vertexBuffer == 0) {
      return 0;
    }
    const uint64_t parts[] = { vertexBuffer, vertexVersion, indexBuffer, indexVersion,
      vertexOffset, vertexStride, indexFormat, uint64_t(int64_t(baseVertex)), startIndex, primitiveCount, primitiveType };
    const uint64_t hash = XXH3_64bits(parts, sizeof(parts));
    return hash != 0 ? hash : 1;
  }

  ShaderPassAction ShaderMaterialPasses::observe(bool normals, bool colors, ShaderPassBlend blend, bool depthTest, bool depthWrite) {
    if (depthTest && depthWrite && blend == ShaderPassBlend::Opaque) {
      m_hasLightingBase = normals && !colors;
      m_painted = false;
      return m_hasLightingBase ? ShaderPassAction::LightingOnly : ShaderPassAction::Keep;
    }
    if (m_hasLightingBase && depthTest && !depthWrite) {
      if (normals && blend == ShaderPassBlend::Additive) {
        return ShaderPassAction::LightingOnly;
      }
      if (colors && blend == ShaderPassBlend::Modulate && !m_painted) {
        m_painted = true;
        return ShaderPassAction::DiffuseMaterial;
      }
    }
    return ShaderPassAction::Keep;
  }
}
