#pragma once

#include <array>
#include <functional>
#include <string>
#include <vector>

#include "dxso_input_reach.h"
#include "dxso_output_constants.h"
#include "dxso_shader_math.h"

namespace dxvk {

  // A pixel shader's paint side read as a layer recipe: which textures it mixes, by which shares, times which detail
  // texture. The shader's colour must have the form oC0.rgb = Light x (Detail x Mix) + Added, where Light and Added do not
  // depend on any paint texel. The recipe is everything but Light and Added. The numbers come from running the shader on
  // the CPU with chosen texels, never from names.

  // A pixel shader analysed once: the expression graph and what each sampler can be by structure alone.
  struct DxsoLayerShader {
    bool valid = false;
    std::string reason;
    DxsoShaderMath math;
    DxsoInputReach reach;
    // One bit per sampler register.
    uint32_t read = 0;
    uint32_t twoD = 0;
    uint32_t cube = 0;
    uint32_t volume = 0;
    uint32_t projected = 0;
    // Samplers that only cut pixels, and samplers whose colour reaches the colour while their alpha cuts pixels.
    uint32_t cut = 0;
    uint32_t leaf = 0;
    // The samplers whose texel's red, green and blue reach oC0's colour lane by lane.
    uint32_t paintCandidates = 0;
    // Light maps found by structure (dxsoLightMapSamplers), cube maps, volume textures and projected reads.
    uint32_t structuralLights = 0;
  };

  DxsoLayerShader dxsoAnalyzeLayerShader(const uint32_t* pCode, size_t words);

  // What a draw adds to the shader: its constants and what its stages hold.
  struct DxsoLayerDraw {
    DxsoShaderMath::Constants constants;
    DxsoShaderMath::Bools bools;
    // Stages bound to a render target or a depth texture, and stages a game's configuration names as light. One bit each.
    uint32_t targets = 0;
    uint32_t lightStages = 0;
  };

  enum class DxsoLayerMix : uint8_t { Over, Sum };

  // A layer's share: sat(dot(mask texel, mask) + alpha x paint alpha + bias). A base layer has a share of 1.
  struct DxsoLayerShare {
    std::array<float, 4> mask = {};
    float alpha = 0.f;
    float bias = 1.f;
  };

  // The detail factor: (scale + scaleByInput x g) x texel channel + offset + offsetByInput x g, where g is one lane of
  // one interpolant (gainInput) or 0 when gainInput is -1. Terrain grain is 2 x texel; a lot imposter's grain is
  // 1 + normal.y x (texel - 0.5).
  struct DxsoLayerDetail {
    float scale = 1.f;
    float offset = 0.f;
    float scaleByInput = 0.f;
    float offsetByInput = 0.f;
    // Input register x 4 + lane, or -1.
    int gainInput = -1;
    // Whether the factor's absolute size was read from the graph and agrees with the probe.
    bool fromGraph = false;
  };

  struct DxsoLayerRecipe {
    bool valid = false;
    // The step of the derivation that rejected the shader, and why.
    int step = 0;
    std::string reason;

    DxsoLayerMix mix = DxsoLayerMix::Over;
    uint32_t layerCount = 0;
    // Paint samplers in mixing order. Over: the bottom layer first.
    std::array<uint32_t, 4> paints = {};
    std::array<DxsoLayerShare, 4> shares = {};
    int mask = -1;
    int detail = -1;
    // For each colour lane, the detail texel channel that multiplies it.
    std::array<int, 3> detailChannel = { -1, -1, -1 };
    DxsoLayerDetail detailForm;
    // A paint whose own alpha also cuts pixels (texkill), or -1. The cut is kept with the paint.
    int cutout = -1;
    // Samplers that are light, and samplers that reach the colour but do not change the mix.
    uint32_t lights = 0;
    uint32_t unused = 0;
    // The colour does not depend on interpolants or light textures at all.
    bool unlit = false;
    // oC0's alpha equals the mix's coverage at every proof point.
    bool coverageInAlpha = false;
    // How the absolute size of the shares was fixed: "coverage in alpha", "full coverage" or "unlit".
    const char* scaleFrom = "";
    // The mix at the probe's reference configuration is 1 / scale.
    float scale = 1.f;
    // Of two paint candidates that multiply each other, the later sampler was taken as the detail.
    bool detailByOrder = false;
  };

  // Derives the recipe of one draw of an analysed shader: the shape, the inputs, the shares, the detail and the proof.
  DxsoLayerRecipe dxsoLayerRecipe(const DxsoLayerShader& shader, const DxsoLayerDraw& draw);

  // The proof of step 9: compares the recipe with the shader at points that put every share below, inside and above
  // 0 to 1, alone and in pairs, and at random points. Returns an empty string when every point agrees within 1/1024.
  // Sets coverageInAlpha, when given, to whether the shader's alpha output is the recipe's coverage at every point.
  std::string dxsoProveLayerRecipe(const DxsoLayerShader& shader, const DxsoLayerDraw& draw, const DxsoLayerRecipe& recipe,
                                   bool* pCoverageInAlpha = nullptr);

  // A mix whose shares come from the vertices: oC0.rgb = Light x (weight_1 x paint_1 + weight_2 x paint_2 + ...) + Added.
  // Terrain is often drawn this way, with one weight per vertex for each paint. A tint that multiplies all paints alike,
  // such as a vertex colour, belongs to Light here. The form is a property of the shader alone, so it is worked out once.
  // See documentation/ShaderLayers.md, "Paints mixed by vertex weights".
  constexpr uint32_t kMaxWeightedPaints = 7;
  struct DxsoWeightedPaints {
    bool valid = false;
    std::string reason;
    struct Paint {
      uint32_t sampler = 0;
      // The other textures that act only together with this paint, read at the same coordinate, such as its normal map.
      uint32_t companions = 0;
      // Where the weight comes from: which of sources, and which of its components.
      uint32_t source = 0;
      uint32_t component = 0;
    };
    uint32_t count = 0;
    std::array<Paint, kMaxWeightedPaints> paints = {};
    // The one or two interpolants that hold the weights, as usage << 4 | usage index.
    uint32_t sourceCount = 0;
    std::array<int, 2> sources = { -1, -1 };
  };
  DxsoWeightedPaints dxsoWeightedPaintsRecipe(const DxsoLayerShader& shader);

  // How a value the pixel shader reads from an interpolant is made from the vertex: a fixed affine map of one of the
  // vertex's own texture coordinate sets, of its position, of its normal, or none of them.
  struct DxsoLayerCoordinate {
    enum class Source : uint8_t { None, Texcoord, Position, Normal } source = Source::None;
    std::string reason;
    // The usage index of the texture coordinate set or the normal, for Texcoord and Normal.
    uint32_t set = 0;
    // One row per value over (x, y, z, 1) of the source. Texcoord uses x, y and the last column.
    std::array<std::array<float, 4>, 2> rows = {};
  };

  // Fits the coordinate that the pixel shader's read of `sampler` takes from the vertex shader, with the vertex shader's
  // constants. Both graphs come from analyzeShaderMath with `full`.
  DxsoLayerCoordinate dxsoLayerCoordinate(const DxsoShaderMath& vertexMath, const DxsoShaderMath::Constants& vertexConstants,
                                          const DxsoShaderMath::Bools& vertexBools, const DxsoShaderMath& pixelMath, uint32_t sampler);

  // Fits one lane of a pixel shader input (register x 4 + lane), such as a detail gain, the same way. Only rows[0] is set.
  DxsoLayerCoordinate dxsoLayerInputSource(const DxsoShaderMath& vertexMath, const DxsoShaderMath::Constants& vertexConstants,
                                           const DxsoShaderMath::Bools& vertexBools, const DxsoShaderMath& pixelMath, uint32_t input);

  // How a vertex format holds a direction: each number the vertex shader reads is scale x the direction's + bias. A byte
  // format cannot hold a sign, so a mesh stores (n + 1) / 2 in it and the shader undoes that.
  struct DxsoNormalStorage {
    float scale = 1.f;
    float bias = 0.f;
  };

  // The storage of a normal in a vertex element of this D3DDECLTYPE. Formats with a sign hold the direction as it is.
  DxsoNormalStorage dxsoNormalStorage(uint32_t declType);

  // A draw's vertex shader as the world-space capture replays it. The replay's constants make the shader's position the
  // world position, and the captured texture coordinate is one output of the replay.
  struct DxsoLayerVertex {
    const DxsoShaderMath* pMath = nullptr;
    DxsoShaderMath::Constants constants;
    DxsoShaderMath::Constants replayConstants;
    DxsoShaderMath::Bools bools;
    // The captured texture coordinate: the output semantic (usage << 4 | index) and its two components, or -1.
    int capturedSemantic = -1;
    uint32_t capturedU = 0;
    uint32_t capturedV = 1;
    // The second captured texture coordinate, the same way.
    int secondSemantic = -1;
    uint32_t secondU = 0;
    uint32_t secondV = 1;
    // How the draw's vertex format holds the normal of a usage index. Without it, as it is.
    std::function<DxsoNormalStorage(uint32_t)> normalStorage;
  };

  // A value a pixel shader reads, as an affine map of what a ray hit knows: the captured texture coordinate (u, v), the
  // captured world position, the world normal, or the second captured texture coordinate. One row per value over
  // (x, y, z, 1); a texture coordinate basis uses x, y and the last column. See documentation/ShaderLayers.md, "Coordinates".
  struct DxsoLayerHitMap {
    enum class Basis : uint8_t { None, Texcoord, Position, Normal, SecondTexcoord } basis = Basis::None;
    std::string reason;
    std::array<std::array<float, 4>, 2> rows = {};
  };

  // The coordinate of the pixel shader's read of `sampler`, over the captured texture coordinate, the world position or the
  // second captured texture coordinate, in this order.
  DxsoLayerHitMap dxsoLayerHitCoordinate(const DxsoLayerVertex& vertex, const DxsoShaderMath& pixelMath, uint32_t sampler);

  // Names the interpolant that the pixel shader's read of `sampler` takes as it comes, in the second captured
  // coordinate's fields of `vertex`. Returns false when the read has none or no texture coordinate output holds it.
  bool dxsoLayerSecondCoordinate(DxsoLayerVertex& vertex, const DxsoShaderMath& pixelMath, uint32_t sampler);

  // One lane of a pixel shader input (register x 4 + lane), such as a detail gain, over the captured texture coordinate,
  // the world position or the world normal. Only rows[0] is set.
  DxsoLayerHitMap dxsoLayerHitGain(const DxsoLayerVertex& vertex, const DxsoShaderMath& pixelMath, uint32_t input);

  // The key of what a recipe depends on besides the shader and its constants: the stages bound to render targets and
  // light, each stage's sRGB decode, and the draw's sRGB write. See documentation/ShaderLayers.md, "Colour space".
  uint64_t dxsoLayerStateKey(uint32_t targets, uint32_t lightStages, uint32_t srgbStages, bool srgbWrite);

  // Whether two recipes give a draw the same route and the same layers: the same textures in the same roles, and shares
  // and a detail form equal within 1e-3. The samplers found to be light or unused do not count.
  bool dxsoSameLayerRecipe(const DxsoLayerRecipe& a, const DxsoLayerRecipe& b);
  // Whether two fitted maps give the same values at a hit, within 1e-3.
  bool dxsoSameLayerHitMap(const DxsoLayerHitMap& a, const DxsoLayerHitMap& b);

  // The constants of a pixel shader that its recipes can depend on. See documentation/ShaderLayers.md, "Cache keys".
  struct DxsoLayerKeyConstants {
    // Every constant counts, as in a shader that indexes constants by a register.
    bool all = false;
    // Constant components as register x 4 + component, in ascending order.
    std::vector<uint32_t> components;
  };

  // The constants a recipe can depend on, given the samplers whose texels the recipe varies (its paints, mask and detail)
  // and the interpolant registers its detail gain reads, one bit each. A constant that reaches those only through a sum
  // or a product with a value that also reads another interpolant or texture is light, camera or fog to the recipe and
  // is left out.
  DxsoLayerKeyConstants dxsoLayerKeyConstants(const DxsoLayerShader& shader, uint32_t varied, uint32_t gainInputs);

  // What the recipes of one pixel shader under one state (dxsoLayerStateKey, bools) are keyed by. It learns from the
  // recipes derived for its draws.
  struct DxsoLayerKeyFamily {
    // The samplers and gain interpolants of the valid recipes so far, one bit each. Until one is valid, every sampler
    // the derivation probes counts as varied.
    uint32_t varied = 0;
    uint32_t gains = 0;
    bool learned = false;
    DxsoLayerKeyConstants constants;

    void start(const DxsoLayerShader& shader, uint32_t targets, uint32_t lightStages);
    // Takes in a recipe derived for a draw of the family.
    // Returns true when the key constants changed, so recipes stored under the earlier keys must be dropped.
    bool learn(const DxsoLayerShader& shader, const DxsoLayerRecipe& recipe);
    // Finds key constants that change without changing the recipe, such as a sun that moves a little every frame, and
    // lets them count only in coarse steps from then on. Called with a draw whose key was new and the recipe derived for
    // it. When an earlier draw had the same outcome under constants that differ in a few components, those are moved
    // clearly up and down, and the recipe has to stay the same both times. derive works a recipe out under other
    // constants.
    // Returns true when the key constants changed, as learn does.
    using Derive = std::function<DxsoLayerRecipe(const DxsoShaderMath::Constants&)>;
    bool settle(const DxsoLayerRecipe& recipe, const DxsoShaderMath::Constants& values, const Derive& derive);
    // The key of a draw's recipe: the seed and the values of the key constants.
    uint64_t key(uint64_t seed, const DxsoShaderMath::Constants& constants, uint32_t constantCount) const;

    // The components that count in coarse steps, in ascending order.
    std::vector<uint32_t> coarse;
    // The key constants and outcomes of the last draws given to settle, and the sets of components already tried.
    struct Known {
      std::vector<float> values;
      DxsoLayerRecipe recipe;
    };
    std::vector<Known> known;
    size_t nextKnown = 0;
    std::vector<std::vector<uint32_t>> tried;
  };

  // The pixel shader input registers a recipe's hit maps are fitted from: the coordinates of its paints, mask and detail,
  // and the interpolant of its detail gain. One bit per register.
  uint32_t dxsoLayerMapInputs(const DxsoLayerShader& shader, const DxsoLayerRecipe& recipe);

  // The vertex shader constants a recipe's hit maps can depend on: those that reach the position, the captured texture
  // coordinates (texcoord usage indices, or -1) and the outputs that feed the map inputs. Returns false when the vertex
  // shader could not be analysed, and every constant then counts.
  bool dxsoLayerMapConstants(const DxsoOutputConstants& outputs, const DxsoShaderMath& pixelMath, uint32_t mapInputs,
                             int capturedTexcoord, int secondTexcoord, DxsoKeptConstants& kept);
}
