#pragma once

#include <array>
#include <bitset>
#include <string>
#include <vector>

#include "dxso_decoder.h"

namespace dxvk {

  // An input or output semantic as one number: usage times 16 plus the usage index.
  inline uint32_t dxsoSemanticKey(DxsoUsage usage, uint32_t index) {
    return uint32_t(usage) * 16 + index;
  }

  // Which inputs and samplers can reach each output of a shader (pixel 2.0 or 3.0, vertex 1.1 to 3.0), followed through every instruction without
  // looking at values. See documentation/WorldSpaceShaderCapture.md, "Distance fog passes".
  struct DxsoInputReach {
    bool valid = false;
    // Why the shader was not followed, when valid is false.
    std::string reason;

    struct Reach {
      // Input semantics, by dxsoSemanticKey.
      std::bitset<256> inputs;
      // Sampler registers, one bit each.
      uint32_t samplers = 0;
      // The samplers whose texel's own x, y or z reaches it, not only their alpha or through another texture's
      // coordinates.
      uint32_t texelColours = 0;
      // Those of texelColours that reach it outside a highlight, and those that reach it multiplied by one. A highlight is
      // a power of a dot product. A sampler can be in both, or in neither when its texel only shapes a power.
      uint32_t plainColours = 0;
      uint32_t highlightColours = 0;
      bool written = false;
    };

    // Vertex shader: each output by its semantic.
    std::vector<std::pair<uint32_t, Reach>> outputs;
    // Pixel shader: oC0's colour (x, y and z), its alpha, and the values texkill tests.
    Reach colour;
    Reach alpha;
    Reach kill;

    // Pixel shader: the samplers whose texel reaches oC0's colour channel by channel (scaledColours), and what
    // multiplies each on the way: the other samplers of those products, one bit each, and kVaryingFactor when a dot product such as
    // the sun on a normal is among them. Every light multiplies the paint, while a light map multiplies it alone and a
    // glow is added past them.
    static constexpr uint32_t kVaryingFactor = 1u << 31;
    uint32_t scaledColours = 0;
    std::array<uint32_t, 16> factors = {};
    // For each of scaledColours, the channels of the texels among its factors, one bit each (x = 1 ... w = 8), as of the
    // weight map channel a paint is weighted by.
    std::array<uint8_t, 16> factorChannels = {};
    // The paints of a mix by a weight map and the weight map's sampler, read once with the shader (dxsoWeightedPaints).
    // weightedPaints is 0 for any other form.
    uint32_t weightedPaints = 0;
    uint32_t weightMap = 0;
    // The paints of a mix by vertex weights, read once with the shader (dxsoVertexWeightedPaints). 0 for any other form.
    uint32_t vertexWeightedPaints = 0;
    // The samplers below 16 whose texel, less a number the shader holds itself, is added to another sampler's texel colour
    // in all three channels of oC0. Such a texel makes the other lighter or darker, and shows no colour of its own.
    uint32_t corrections = 0;

    const Reach* output(uint32_t semantic) const;
  };

  DxsoInputReach analyzeInputReach(const DxsoProgramInfo& info, DxsoCodeIter iter);

  // Whether a vertex and pixel shader pair draws only distance or height fog, from both shaders' input reach.
  // Returns an empty string for fog.
  // Returns the first rule the pair breaks otherwise.
  std::string dxsoDistanceFogBreak(const DxsoInputReach& vs, const DxsoInputReach& ps);

  // The samplers a pixel shader's cut reads and its colour does not: those that reach texkill, and those that reach
  // oC0's alpha but not its colour, which an alpha test cuts by. One bit per sampler register.
  // Returns 0 for a shader that could not be followed.
  uint32_t dxsoCutSamplers(const DxsoInputReach& ps);

  // The samplers that reach both a pixel shader's colour and its cut or alpha, as a leaf texture with its outline in
  // alpha does. One bit per sampler register.
  // Returns 0 for a shader that could not be followed.
  uint32_t dxsoColouredCutSamplers(const DxsoInputReach& ps);

  // The samplers that reach texkill and whose texel colour reaches a pixel shader's colour, as a leaf texture's does. A
  // light map or normal map sampled beside it does not cut, and a mask read only by its alpha gives no colour.
  // One bit per sampler register. Returns 0 for a shader that could not be followed.
  uint32_t dxsoLeafSamplers(const DxsoInputReach& ps);

  // The samplers whose texel colour reaches a pixel shader's colour only multiplied by a highlight, as a highlight map's
  // does, when one of the samplers in paints gives its colour outside the highlights. paints holds the samplers that
  // could hold the surface colour. One bit per sampler register. Returns 0 for a shader that could not be followed.
  uint32_t dxsoHighlightSamplers(const DxsoInputReach& ps, uint32_t paints);

  // Of the samplers in paints, those that only correct the colour of another of them (DxsoInputReach::corrections), as a
  // map of a person's own skin tone corrects a skin texture all people share. One bit per sampler register.
  // Returns 0 for a shader that could not be followed, or when nothing else in paints is left to be the colour.
  uint32_t dxsoCorrectionSamplers(const DxsoInputReach& ps, uint32_t paints);

  // Of the samplers in candidates, those whose texel colour the most other samplers and lights multiply, as they do the
  // paint of a lit surface. One bit per sampler register, more than one when they are level. Samplers that only correct
  // another's colour do not count as factors.
  // Returns 0 for a shader that could not be followed, or when nothing multiplies any of them.
  uint32_t dxsoMostLitSamplers(const DxsoInputReach& ps, uint32_t candidates);

  // Of the samplers in candidates, those whose texel colour no light multiplies, such as a glow or a light map, when
  // another of them is lit. lights holds the samplers that can only be light, such as cube maps and shadow maps; a dot
  // product counts as light too. One bit per sampler register. Returns 0 for a shader that could not be followed.
  uint32_t dxsoUnlitSamplers(const DxsoInputReach& ps, uint32_t candidates, uint32_t lights);

  // Of the samplers in candidates, those that light the others, as a light map does: no light multiplies it, a light
  // multiplies another candidate, and the two multiply each other. The light map is then one more term of the sum of lights
  // the paint is multiplied by. A glow is added beside the paint and not multiplied by it, and blended layers, tints and
  // shading are lit themselves. lights as for dxsoUnlitSamplers. One bit per sampler register. Returns 0 for a shader
  // that could not be followed.
  uint32_t dxsoLightMapSamplers(const DxsoInputReach& ps, uint32_t candidates, uint32_t lights);

  // Of the samplers in paints, those painted over another of them by a mask of their own, as road markings are painted
  // over the road's asphalt: the cover's texel weakens the other paint, and the other paint does not weaken the cover.
  // Two paints that multiply each other, such as a colour and its detail, cover neither. One bit per sampler register.
  // Returns 0 for a shader that could not be followed.
  uint32_t dxsoCoveringSamplers(const DxsoInputReach& ps, uint32_t paints);

  // Of the samplers in paints, all those a layered surface is painted with: the covering ones (dxsoCoveringSamplers) and
  // the paints they cover. One bit per sampler register. Returns 0 when nothing covers another paint.
  uint32_t dxsoLayerSamplers(const DxsoInputReach& ps, uint32_t paints);

  // Of the samplers in paints, those a pixel shader mixes by a weight map, as hand-painted ground is mixed: oC0's colour is
  // a sum of at least two paints, each multiplied by its own channel of one more texture and by nothing else, and oC0's
  // alpha comes from that texture alone. No paint is laid over another, which dxsoCoveringSamplers finds instead.
  // One bit per sampler register. pWeight receives the weight map's sampler register when given.
  // Returns 0 when the colour has another form, when a paint of the mix is not in paints, and for a shader that could
  // not be followed.
  uint32_t dxsoWeightedPaints(const DxsoInputReach& ps, uint32_t paints, uint32_t* pWeight = nullptr);

  // Of the samplers in paints, those a pixel shader mixes by weights from the vertices, as terrain is often mixed: oC0's
  // colour is a sum of at least two paints, each multiplied by an interpolated scalar of its own, or cross-faded by one.
  // Everything else that multiplies them, such as the light, a tint or fog, is the same for all of them, and no paint
  // multiplies another. One bit per sampler register.
  // Returns 0 when the colour has another form, when a paint of the mix is not in paints, and for a shader that could
  // not be followed.
  uint32_t dxsoVertexWeightedPaints(const DxsoInputReach& ps, uint32_t paints);

  // The sampler in paints that alone gives a pixel shader its colour, as one bit. Returns 0 when none or several of them do,
  // and for a shader that could not be followed.
  uint32_t dxsoOnlyPaint(const DxsoInputReach& ps, uint32_t paints);

  // Whether every texture that reaches a pixel shader's colour is one of the given samplers, and at least one is.
  // targets holds the samplers bound to a render target or depth buffer, one bit per sampler register.
  // Returns false for a shader that could not be followed.
  bool dxsoColouredOnlyByTargets(const DxsoInputReach& ps, uint32_t targets);

  // Whether a pixel shader writes a lit layer with its coverage in alpha: oC0's alpha comes from textures that also
  // reach the colour, and the colour reads at least one more texture, such as a light map, a shadow map or a light
  // probe. A glow reads the same textures for its colour and its alpha.
  // Returns false for a shader that could not be followed.
  bool dxsoLitCoverageLayer(const DxsoInputReach& ps);

  // The vertex shader output that holds the mesh's normal: the first one, not a color or a position, whose x, y and z all
  // come from it. With plainOnly the output must hold the normal turned or scaled and nothing else: a product with a
  // tangent, a position or the normal itself is another direction. Shader model 2 outputs, which carry no declaration,
  // count only with plainOnly. Returns false when no output holds it.
  bool dxsoNormalOutput(const DxsoProgramInfo& info, DxsoCodeIter iter, bool plainOnly, DxsoUsage& usage, uint32_t& usageIndex);

  // Whether a vertex shader looks constants up by a number in the vertex that is not a bone index, as it does to place
  // many copies of a plant from a table of places.
  bool dxsoPlacesCopiesFromTable(const DxsoProgramInfo& info, DxsoCodeIter iter);

}
