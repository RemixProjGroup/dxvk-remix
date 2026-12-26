#include <array>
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
    require(surface.observe(false, true, ShaderPassBlend::Modulate, true, false) == ShaderPassAction::Keep,
            "A shadow multiplied over a textured surface became its material.");

    // A lighting base another rule found, such as a pass whose only colour is a glow.
    ShaderMaterialPasses painted;
    require(!painted.awaitsPaint(), "A surface without a lighting base waits for its texture.");
    painted.noteLightingBase();
    require(painted.awaitsPaint(), "A noted lighting base does not wait for its texture.");
    require(painted.observe(true, false, ShaderPassBlend::Additive, true, false) == ShaderPassAction::LightingOnly,
            "A lamp's pass over a noted lighting base became a surface.");
    require(painted.observe(false, true, ShaderPassBlend::Modulate, true, false) == ShaderPassAction::DiffuseMaterial,
            "The texture over a noted lighting base was not recovered.");
    require(!painted.awaitsPaint(), "A painted surface still waits for its texture.");
    require(painted.observe(false, true, ShaderPassBlend::Modulate, true, false) == ShaderPassAction::Keep,
            "A second multiplying pass replaced the surface's texture.");
    require(painted.observe(true, false, ShaderPassBlend::Additive, true, false) == ShaderPassAction::LightingOnly,
            "A highlight over the painted surface became a surface.");

    // A mesh the game keeps writing: the first four contents, then every third, fifth and so on up to every 65th.
    RemeasurePace pace;
    uint32_t measured = 0;
    const auto run = [&](uint32_t contents) {
      for (uint32_t i = 0; i < contents; ++i) {
        if (pace.due()) {
          pace.measured(measured != 0, 0);
          ++measured;
        }
      }
    };
    run(4);
    require(measured == 4, "A rewritten mesh was not measured until its result was steady.");
    run(2);
    require(measured == 4, "A steady mesh was measured again at once.");
    run(1);
    require(measured == 5, "A steady mesh was never measured again.");
    run(4000);
    require(measured > 60 && measured < 75, "The time between two measurements did not level off at 64 contents.");
    while (!pace.due()) {
    }
    pace.measured(false, 0);
    require(pace.due(), "A different result did not start the measurements over.");

    // Meshes that came into view together, such as the bodies of a crowd.
    std::array<RemeasurePace, 40> crowd;
    uint32_t most = 0, all = 0;
    for (uint32_t content = 0; content < 4000; ++content) {
      uint32_t due = 0;
      for (uint32_t mesh = 0; mesh < crowd.size(); ++mesh) {
        if (crowd[mesh].due()) {
          crowd[mesh].measured(true, (mesh + 1) * 0x9e3779b97f4a7c15ull >> 20);
          ++due;
        }
      }
      if (content >= 400) {
        most = std::max(most, due);
        all += due;
      }
    }
    require(most < crowd.size() / 4, "Meshes that came into view together were measured in the same frames.");
    require(all < crowd.size() * 3600 / 32, "The spread made measurements much more frequent.");
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Shader lighting/diffuse pass sequence regressions passed." << std::endl;
  return 0;
}
