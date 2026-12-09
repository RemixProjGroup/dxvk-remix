#include <iostream>
#include <stdexcept>

#include "../../../src/d3d9/d3d9_shader_material.h"

namespace {
  using namespace dxvk;
  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }
}

int main() {
  try {
    ShaderMeshRange mesh;
    mesh.vertexBuffer = 1;
    mesh.vertexVersion = 10;
    mesh.indexBuffer = 2;
    mesh.indexVersion = 20;
    mesh.vertexStride = 32;
    mesh.primitiveCount = 12;
    mesh.primitiveType = 4;
    const auto firstPass = mesh.key();
    require(firstPass != 0 && firstPass == mesh.key(), "An unchanged mesh did not match its other pass.");
    ShaderMeshRange other = mesh;
    other.indexBuffer = 3;
    require(firstPass != other.key(), "Two meshes sharing a vertex buffer were merged across index buffers.");
    other = mesh;
    other.indexVersion++;
    require(firstPass != other.key(), "A rewritten index ring was mistaken for the earlier mesh.");
    other = mesh;
    other.vertexVersion++;
    require(firstPass != other.key(), "A rewritten vertex ring was mistaken for the earlier mesh.");
    other = mesh;
    other.primitiveType++;
    require(firstPass != other.key(), "Different primitive topologies were merged.");
    other = mesh;
    other.indexFormat++;
    require(firstPass != other.key(), "Different index formats were merged.");
    other = mesh;
    other.vertexBuffer = 0;
    require(other.key() == 0, "Unversioned vertex data established a reusable mesh identity.");

    ShaderMaterialPasses surface;
    require(surface.observe(true, false, ShaderPassBlend::Opaque, true, true) == ShaderPassAction::LightingOnly,
            "A normal-only depth pass became a grey base material.");
    require(surface.observe(true, false, ShaderPassBlend::Additive, true, false) == ShaderPassAction::LightingOnly,
            "An extra normal-lighting pass became a color surface.");
    require(surface.observe(true, true, ShaderPassBlend::Additive, true, false) == ShaderPassAction::LightingOnly,
            "A specular lighting pass became a second opaque material.");
    require(surface.observe(false, true, ShaderPassBlend::Modulate, true, false) == ShaderPassAction::DiffuseMaterial,
            "The later diffuse texture was not recovered as the surface material.");
    ShaderMaterialPasses unrelated;
    require(unrelated.observe(false, true, ShaderPassBlend::Modulate, true, false) == ShaderPassAction::Keep,
            "An unrelated multiply effect became an opaque surface.");
    require(unrelated.observe(true, false, ShaderPassBlend::Opaque, false, true) == ShaderPassAction::Keep,
            "A screen pass established a world lighting surface.");
    require(unrelated.observe(false, true, ShaderPassBlend::Modulate, true, false) == ShaderPassAction::Keep,
            "A screen pass changed later material classification.");
    require(surface.observe(false, true, ShaderPassBlend::Other, true, false) == ShaderPassAction::Keep,
            "An alpha effect was rewritten as an opaque diffuse material.");
    require(surface.observe(false, true, ShaderPassBlend::Modulate, false, false) == ShaderPassAction::Keep,
            "A screen multiply effect was rewritten as a world material.");
    require(surface.observe(false, true, ShaderPassBlend::Opaque, true, true) == ShaderPassAction::Keep,
            "An ordinary textured surface was changed.");
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Shader lighting/diffuse pass sequence regressions passed." << std::endl;
  return 0;
}
