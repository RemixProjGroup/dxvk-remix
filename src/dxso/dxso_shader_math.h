#pragma once

#include "dxso_decoder.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dxvk {
  enum class DxsoMathOp : uint8_t {
    Unknown, Literal, Constant, Input, Texture, Add, Mul, Neg, Abs, Min, Max,
    Rcp, Rsq, Exp, Log, Frc, Pow, Sin, Cos, Select,
    // Only from the full analysis: a constant register at reg plus the rounded args[0], and args[0] or args[1] by
    // whether the bool constant reg is set.
    Relative, Switch
  };

  struct DxsoMathNode {
    DxsoMathOp op = DxsoMathOp::Unknown;
    std::array<uint32_t, 3> args = {};
    float value = 0;
    uint32_t reg = 0;
    uint32_t component = 0;
    bool uniform = false;
  };

  struct DxsoMathDot {
    std::array<uint32_t, 3> a = {}, b = {};
    uint32_t result = 0;
  };

  struct DxsoVertexPointLight {
    std::array<uint32_t, 3> position = {}, color = {}, surfacePosition = {};
    uint32_t inverseRangeSquared = 0;
    uint32_t falloffOffset = 0, falloffSlope = 0, wrapScale = 0, wrapBias = 0;
  };

  struct DxsoShaderMath {
    using Constants = std::function<std::array<float, 4>(uint32_t)>;
    using Inputs = std::function<bool(uint32_t, std::array<float, 4>&)>;
    using Bools = std::function<bool(uint32_t)>;
    std::vector<DxsoMathNode> nodes;
    std::vector<DxsoMathDot> dots;
    std::array<uint32_t, 4> color = {}, position = {};
    std::vector<DxsoVertexPointLight> pointLights;
    // Every output register's value, and the declared semantics of the input and output registers as usage << 4 |
    // usage index, or -1 when undeclared. A pixel shader's input is traced to the vertex shader output that feeds it
    // by these.
    std::array<std::array<uint32_t, 4>, 16> outputs = {};
    std::array<int16_t, 16> inputSemantics = { -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1 };
    std::array<int16_t, 16> outputSemantics = { -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1 };
    // A vertex shader's clip-space position: the declared position output of shader model 3, or oPos of shader model 2.
    // position holds only the former.
    std::array<uint32_t, 4> clipPosition = {};
    int positionInput = -1;
    int unlitColorInput = -1;
    int lightColorSemantic = 0;
    bool supported = false;
    bool usesKill = false;

    bool evaluate(uint32_t node, const Constants& constants, float& value, const Inputs& inputs = {}, const Inputs& textures = {},
                  const Bools& bools = {}) const;
    // legacyMultiply: a product with a zero factor is zero even when the other factor is not finite, as D3D9 shaders
    // multiply, and only the roots must be finite. A light of zero direction then adds nothing instead of failing.
    bool evaluateMany(const uint32_t* roots, size_t count, const Constants& constants, float* values, const Inputs& inputs = {},
                      const Inputs& textures = {}, const Bools& bools = {}, bool legacyMultiply = false) const;
    bool emission(const Constants& constants, std::array<float, 3>& coefficient, int& sampler, std::string& reason) const;
  };

  // Roots of a shader laid out for many evaluations under the same constants and bools, which are read once. The results
  // are those of DxsoShaderMath::evaluateMany.
  class DxsoShaderEvaluator {
  public:
    using Registers = std::array<std::array<float, 4>, 16>;

    DxsoShaderEvaluator() = default;
    DxsoShaderEvaluator(const DxsoShaderMath& math, std::vector<uint32_t> roots, const DxsoShaderMath::Constants& constants,
                        const DxsoShaderMath::Bools& bools, bool legacyMultiply);
    // Writes one value per root. Not thread safe: the values in between are kept in the object.
    bool evaluate(const Registers& inputs, const Registers& textures, float* results);

  private:
    // The value of a node, with a product of zero as evaluateMany's legacyMultiply has it.
    float multiplied(DxsoMathOp op, float a, float b, float c) const;

    struct Step {
      DxsoMathOp op = DxsoMathOp::Unknown;
      uint32_t node = 0;
      std::array<uint32_t, 3> args = {};
      uint32_t reg = 0;
      uint32_t component = 0;
    };
    std::vector<uint32_t> m_roots;
    // The nodes that depend on inputs or textures, each after its arguments. The others hold their value from the start.
    std::vector<Step> m_steps;
    std::vector<float> m_values;
    // Every constant register, only for a shader that picks one by a value known at evaluation.
    std::vector<std::array<float, 4>> m_registers;
    bool m_legacyMultiply = false;
    bool m_valid = false;
  };

  // `full` follows more instructions, gives every texture read its coordinates as args 0 and 1, and follows shader model
  // 2's texture coordinates, which become registers 8 to 15 with their semantics. It is for evaluating shaders. The
  // light detection was made for the plain form and keeps it.
  DxsoShaderMath analyzeShaderMath(const DxsoProgramInfo& info, DxsoCodeIter iter, bool full = false);

  // Evaluates a vertex shader's clip-space position (DxsoShaderMath::clipPosition) at each of `count` values of its
  // position input, and writes x, y, z and w per point.
  // Returns false when the shader declares no position input, its clip position is not followed, or the position needs
  // any other input.
  bool evaluateClipPositions(const DxsoShaderMath& math, const DxsoShaderMath::Constants& constants,
                             const std::array<float, 4>* points, size_t count, float (*clip)[4]);

  // The selections a shader's constants decide, such as a switch between tinted and plain, in the order of its nodes.
  // It lists 64 at most.
  std::vector<uint32_t> constantChoices(const DxsoShaderMath& math);
  // The float constants these selections are decided by, as sorted register times 4 plus component.
  // Empty when a condition picks its register by address or was not followed.
  std::optional<std::vector<uint32_t>> choiceConstants(const DxsoShaderMath& math, const std::vector<uint32_t>& choices);
  // Which side each of them takes, as one bit per choice, set for the first side. Empty when one cannot be evaluated.
  std::optional<uint64_t> takenChoices(const DxsoShaderMath& math, const std::vector<uint32_t>& choices,
                                       const DxsoShaderMath::Constants& constants, const DxsoShaderMath::Bools& bools);
  // The shader with every choice replaced by the side it takes.
  DxsoShaderMath withChoices(DxsoShaderMath math, const std::vector<uint32_t>& choices, uint64_t taken);

  // The sampler of a surface that has no color texture, for the functions below.
  constexpr uint32_t kNoColourSampler = UINT32_MAX;

  // Which of a pixel shader's input registers hold a vertex colour, as bit masks.
  struct DxsoVertexColorUse {
    // The input's red, green and blue each scale everything the textures add to that channel of oC0, or everything the
    // color of `sampler` adds to it. An input that weighs layers does not, since one weight reaches all three channels.
    uint16_t color = 0;
    // oC0's alpha is the texel's alpha times the input's alpha, scaled by a value that neither of them changes.
    uint16_t alpha = 0;
    // Input components other than an alpha that scale oC0's alpha in the same way, as bits of register times 4 plus component.
    uint64_t fades = 0;
    // The colour could be evaluated, so an input that is not in `color` does not tint the surface.
    bool evaluated = false;
  };
  // Evaluates the shader at made-up constants, inputs and texels, and reports an input only when every sample agrees.
  // `sampler` is the surface's color texture, whose alpha counts too. With kNoColourSampler the input has to scale the
  // colour and the alpha on its own. A colour that a constant switches off is not reported, so the choices are taken out
  // first (withChoices). `math` comes from analyzeShaderMath with `full`.
  DxsoVertexColorUse findVertexColorUse(const DxsoShaderMath& math, uint32_t sampler);

  // A constant colour that a pixel shader mixes into its surface by one component of an input, as one person's hair
  // colour is by the vertex colour. Channel by channel the surface is multiplied by
  // mix(1, gain * constant + offset, weight).
  struct DxsoWeightedTint {
    // The float constant register whose x, y and z are the colour, or -1 when the shader has no such tint.
    int constant = -1;
    // The input register and its component that hold the weight.
    uint32_t input = 0;
    uint32_t component = 0;
    float gain = 0.f;
    float offset = 0.f;
  };
  // Evaluates the shader at made-up values, as findVertexColorUse does, and reports a tint only when every sample agrees
  // on it. `weights` holds the input components that can be the weight, as bits of register times 4 plus component. A
  // light is no tint: it changes the surface also where the weight is zero.
  DxsoWeightedTint findWeightedTint(const DxsoShaderMath& math, uint32_t sampler, uint64_t weights);

  // The registers of a vertex shader's inputs that `lanes` channels of an output read, from `firstLane` on, as a bit mask.
  // All bits are set when the output is not followed.
  uint16_t outputInputs(const DxsoShaderMath& math, int16_t outputSemantic, uint32_t firstLane, uint32_t lanes);
  // The float constants one channel of an output reads, as sorted register times 4 plus component. Empty when the output is
  // not followed or picks a register by address.
  std::optional<std::vector<uint32_t>> outputConstants(const DxsoShaderMath& math, int16_t outputSemantic, uint32_t lane);
  // The registers its clip-space position reads.
  uint16_t positionInputs(const DxsoShaderMath& math);
  // The input register those channels of the output are an unchanged copy of, or -1.
  int copiedInput(const DxsoShaderMath& math, int16_t outputSemantic, uint32_t firstLane, uint32_t lanes);

  // The values of a pixel shader's input registers that do not depend on the draw, and NaN for all others.
  using DxsoKnownInputs = std::array<std::array<float, 4>, 16>;
  // The inputs that get a literal from the vertex shader. Both shaders come from analyzeShaderMath with `full`.
  DxsoKnownInputs literalInputs(const DxsoShaderMath& pixelMath, const DxsoShaderMath& vertexMath);
  // The float constants oC0's alpha reads, in ascending order, each as register times 4 plus the component.
  // Empty when the alpha is not followed or reads one by a computed index.
  std::optional<std::vector<uint32_t>> alphaConstants(const DxsoShaderMath& math);
  // The opacity a draw's constants give its whole surface, such as a puff of smoke at 5 percent: oC0's alpha where the
  // alphas of `sampler`'s texel and of input register `vertexAlpha` (-1 for none) are one. Whatever else the alpha reads
  // is tried at zero and at one, and the largest answer counts, so a fade at the edge of view does not count as the
  // surface's opacity. Empty when the alpha is not the product of these. With kNoColourSampler there is no texel.
  std::optional<float> constantOpacity(const DxsoShaderMath& math, uint32_t sampler, int vertexAlpha, const DxsoKnownInputs& known,
                                       const DxsoShaderMath::Constants& constants, const DxsoShaderMath::Bools& bools);

  // Moves an opacity that a pixel shader multiplies into its colour into oC0's alpha, where the functions above find it.
  // An added sprite does this, since its blend ignores the output alpha. oC0's three colour channels then share one factor
  // that reads the alpha of `sampler`'s texel and not its colour. `keepsAlpha` multiplies that factor by the alpha the
  // shader writes, for a blend that applies it as well.
  // Returns false, and leaves the shader as it is, when there is no such factor or the output alpha reads that texel too.
  bool takeColourOpacity(DxsoShaderMath& math, uint32_t sampler, bool keepsAlpha);
  // Which way a game's shaders take a bump map's X and Y, against the way the map runs over the triangles, which is what
  // the ray tracer takes as X and Y. Games differ in this, and one game's shaders differ among each other.
  enum class BumpDirection : uint8_t {
    Proven, NoNormal, NotFollowed, OtherCoordinates, NotAlongCoordinates, Mixed, NoTriangles
  };
  constexpr uint32_t kBumpDirections = uint32_t(BumpDirection::NoTriangles) + 1;
  const char* bumpDirectionText(BumpDirection direction);

  struct DxsoBumpFrame {
    BumpDirection direction = BumpDirection::NoTriangles;
    // Only with Proven: the shader bends the normal the other way along U or V.
    bool flipX = false;
    bool flipY = false;
  };

  // One vertex as the vertex shader reads it: the values by input register, and a bit per register that is there.
  struct DxsoBumpVertex {
    std::array<std::array<float, 4>, 16> inputs = {};
    uint32_t known = 0;
  };

  struct DxsoBumpDraw {
    // Both from analyzeShaderMath with `full`.
    const DxsoShaderMath* pVertexMath = nullptr;
    const DxsoShaderMath* pPixelMath = nullptr;
    DxsoShaderMath::Constants vertexConstants;
    // The vertex shader's constants for its position alone, when a replay writes other ones. Unset: vertexConstants.
    DxsoShaderMath::Constants positionConstants;
    DxsoShaderMath::Constants pixelConstants;
    DxsoShaderMath::Bools vertexBools;
    DxsoShaderMath::Bools pixelBools;
    // The samplers of the bump map and of the colour whose coordinates the ray tracer uses.
    uint32_t sampler = 0;
    uint32_t colourSampler = 0;
    // The map keeps X in alpha and Y in green (rtx.worldSpaceCapture.normalMapLayout = 1) instead of in red and green.
    bool alphaGreen = false;
    // Turns the vertex shader's clip-space position into the world, as the sum of the columns times x, y, z and w.
    std::array<std::array<float, 4>, 4> clipToWorld = {};
    // Three per triangle. A few triangles from all over the draw are enough.
    std::vector<DxsoBumpVertex> vertices;
  };

  // Runs the draw's own shaders on a few triangles with the map bent each way and compares the normals that come out
  // with the texture coordinates' directions. Proven only when most of the area agrees: the flat map gives the
  // surface's normal, both axes lie along the texture coordinates, and the colour and the map share those. A shader that
  // turns the light to the map's axes instead is measured in the space it turned the light from.
  DxsoBumpFrame measureBumpFrame(const DxsoBumpDraw& draw);

  // Whether the pixel can show the colours of one of the samplers with these constants, for some of the values a vertex
  // shader can hand over. A surface that shows none of them all the same is hidden by its own values, as deep in fog.
  bool canShowTexture(const DxsoShaderMath& pixelMath, uint32_t samplers, const DxsoShaderMath::Constants& constants,
                      const DxsoShaderMath::Bools& bools);
}
