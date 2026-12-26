#pragma once

#include "d3d9_capture_plan.h"
#include "d3d9_shader.h"
#include "../dxso/dxso_colour_form.h"

#include <optional>
#include <unordered_map>

namespace dxvk {

  // The capture plans of the shaders the game draws with. See documentation/WorldSpaceShaderCapture.md, "Capture plans".
  // Used on the D3D9 thread only.
  class D3D9CapturePlans {
  public:
    // What only the vertex and pixel shader together decide. No option has a part in it. Empty until a draw asked for it.
    struct Pair {
      // The sampler of the cube map whose reflection is the whole colour, or -1 (dxsoMirrorSampler).
      std::optional<int> mirrorSampler;
      // The samplers read at the pixel's own place on the screen, one bit each (dxsoPositionSamplers).
      std::optional<uint32_t> positionSamplers;
      // Whether the pair draws only distance fog (dxsoDistanceFogBreak).
      std::optional<bool> distanceFog;
    };

    // Reads the options plans depend on when any option changed. Plans are then rebuilt as they are asked for, in place, so
    // this runs only where no reference to a plan is held. Returns true when a value plans depend on differs.
    bool refreshOptions();
    const capture_plan::OptionValues& options() const { return m_options.values(); }
    // An option changed since the last refresh.
    bool optionsMoved() const;

    // The plans of a shader, built the first time they are asked for. Null stands for no shader and has an empty plan.
    const capture_plan::VertexPlan& vertex(const D3D9CommonShader* pShader);
    const capture_plan::PixelPlan& pixel(const D3D9CommonShader* pShader);
    Pair& pair(const D3D9CommonShader& vertexShader, const D3D9CommonShader& pixelShader);
    // What the pixel shader's constants alone decide of its colour.
    const DxsoColourForm& colourForm(const D3D9CommonShader& pixelShader);

    // The option values as they are now.
    static capture_plan::OptionValues readOptions();
    static capture_plan::VertexShaderView viewOf(const D3D9CommonShader& vertexShader);

  private:
    // The plans of one kind of shader.
    template<typename Plan>
    struct Shaders {
      struct Entry {
        uint32_t version = 0;
        Plan plan;
      };
      // By the hash of the shader's code, 0 for no shader. The entries stay where they are.
      std::unordered_map<uint64_t, Entry> entries;
      // The shader asked for last, which most calls ask for again.
      uint64_t lastHash = 0;
      Entry* pLast = nullptr;
    };
    template<typename Plan, typename Build>
    const Plan& find(Shaders<Plan>& shaders, const D3D9CommonShader* pShader, Build&& build);

    capture_plan::OptionWatch m_options;
    Shaders<capture_plan::VertexPlan> m_vertexShaders;
    Shaders<capture_plan::PixelPlan> m_pixelShaders;
    std::unordered_map<uint64_t, DxsoColourForm> m_colourForms;
    std::unordered_map<capture_plan::ShaderPair, Pair, capture_plan::ShaderPairHash> m_pairs;
  };

}
