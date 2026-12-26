#pragma once

#include "dxso_decoder.h"
#include "dxso_input_reach.h"
#include "dxso_output_constants.h"
#include "dxso_shader_math.h"
#include "dxso_surface_colour.h"
#include <array>
#include <memory>

namespace dxvk {

  struct DxsoSamplerRoles {
    uint32_t normalMask = 0;
    // Samplers whose channels reach the output color channel by channel. A sampled channel replicated across the
    // color, such as an alpha mask or a shadow term, does not count.
    uint32_t colorMask = 0;
    // Set when the whole shader was followed. The masks are empty and meaningless otherwise.
    bool analyzed = false;
  };

  struct DxsoBaseColor {
    bool valid = false;
    int sampler = -1;
    int constant = -1;
    bool vertexColor = false;
    float gain = 1.f;
    int texcoord = -1;
    uint32_t texcoordSwizzle = 4;
  };

  // The texture coordinate input a sampler reads, when every read of the sampler uses the same input components, or the
  // shader blends two reads of it by an interpolated weight. The blend, as a card fades from one view of a texture atlas
  // to the next, takes the first read's input.
  struct DxsoSamplerTexcoord {
    int texcoord = -1;
    uint32_t swizzle = 4;
  };
  using DxsoSamplerTexcoords = std::array<DxsoSamplerTexcoord, 16>;

  // Also fills pSamplerTexcoords, when given, for every sampler of a shader without flow control.
  DxsoBaseColor analyzeBaseColor(const DxsoProgramInfo& info, DxsoCodeIter iter, bool separateLighting = false,
                                 DxsoSamplerTexcoords* pSamplerTexcoords = nullptr);

  struct DxsoAnalysisInfo {
    uint32_t bytecodeByteLength;

    // Set by DxsoModule::compile for a vertex shader compiled with DxsoOptions::removeVertexLighting, null otherwise.
    std::shared_ptr<const DxsoShaderMath> math;
    bool usesDerivatives = false;
    bool usesKill        = false;

    std::vector<DxsoInstructionContext> coissues;
  };

  DxsoSamplerRoles analyzeSamplerRoles(const DxsoProgramInfo& info, DxsoCodeIter iter);

  uint32_t analyzeTextureModulation(const DxsoProgramInfo& info, DxsoCodeIter iter);

  // What the world-space capture reads from a shader's instructions (DxsoModule::analyzeCapture). It is not part of
  // DxsoAnalysisInfo, which every shader creation fills: only a shader that a capture option asks about is analyzed.
  struct DxsoCaptureAnalysis {
    // RGB multiplier for a single texture times diffuse color, or zero for other programs.
    uint32_t textureModulationScale = 0;
    DxsoSamplerRoles samplerRoles;
    DxsoBaseColor baseColor;
    DxsoBaseColor litBaseColor;
    // Only filled for pixel shaders.
    DxsoSurfaceColour surfaceColour;
    DxsoSamplerTexcoords samplerTexcoords;
    DxsoShaderMath math;
    DxsoInputReach inputReach;
    // Only filled for vertex shaders.
    DxsoOutputConstants outputConstants;
    DxsoPositionW positionW;
  };

  class DxsoAnalyzer {

  public:

    DxsoAnalyzer(
            DxsoAnalysisInfo& analysis);

    /**
     * \brief Processes a single instruction
     * \param [in] ins The instruction
     */
    void processInstruction(
      const DxsoInstructionContext& ctx);

    void finalize(size_t tokenCount);

  private:

    DxsoAnalysisInfo* m_analysis = nullptr;

    DxsoOpcode m_parentOpcode;

  };

}
