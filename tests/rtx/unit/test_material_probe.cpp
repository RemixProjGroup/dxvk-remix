/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

// The material probe's role and group reading (rtx_material_probe_math.cpp) on made-up draws. Each case is a small
// shading function of the candidates' colours; the test renders every pass of both stages through it into uniform
// tiles and checks the roles, the groups and the rung.

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_material_probe_math.h"
#include "../../../src/dxvk/rtx_render/rtx_material_probe_schedule.h"
#include "../../../src/dxvk/rtx_render/rtx_ground_ratio.h"

namespace {
  using namespace dxvk::material_probe;
  using Rgba = std::array<float, 4>;

  struct Output {
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;
    float a = 1.f;
    uint32_t count = 1000;
  };

  // A draw: its candidates' real texels and its shading. keptBlack is true in the passes that force the kept
  // colour-format textures black.
  struct Draw {
    std::vector<Rgba> textures;
    std::function<Output(const std::vector<Rgba>&, bool keptBlack)> shade;
    uint32_t flagged = 0;
    bool sourceAlpha = false;
    BlendClass blend = BlendClass::Opaque;
    uint32_t keptTextures = 1;
  };

  struct Result {
    Stage1Reading stage1;
    Decision decision;
  };

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  Rgba forced(const Rgba& texel, Op op) {
    switch (op) {
    case Op::Real: return texel;
    case Op::White: return { 1.f, 1.f, 1.f, texel[3] };
    case Op::Black: return { 0.f, 0.f, 0.f, texel[3] };
    case Op::Red: return { 1.f, 0.f, 0.f, texel[3] };
    case Op::Green: return { 0.f, 1.f, 0.f, texel[3] };
    case Op::Blue: return { 0.f, 0.f, 1.f, texel[3] };
    }
    return texel;
  }

  std::vector<Tile> render(const Draw& draw, const std::vector<Pass>& passes) {
    std::vector<Tile> tiles;
    for (const Pass& pass : passes) {
      std::vector<Rgba> textures = draw.textures;
      for (size_t i = 0; i < textures.size(); ++i) {
        textures[i] = forced(textures[i], pass.ops[i]);
      }
      const Output out = draw.shade(textures, pass.keptBlack);
      Tile tile;
      const float n = float(out.count);
      tile.sum = { out.r * n, out.g * n, out.b * n, out.a * n };
      tile.minimum = { out.r, out.g, out.b, out.a };
      tile.maximum = tile.minimum;
      tile.count = out.count;
      tile.box = { 10, 10, 100, 80 };
      tiles.push_back(tile);
    }
    return tiles;
  }

  Result probe(const Draw& draw) {
    Result result;
    const uint32_t k = uint32_t(draw.textures.size());
    const std::vector<Tile> tiles1 = render(draw, stage1Passes(k));
    require(tiles1.size() <= kTiles, "stage 1 fits the atlas");
    result.stage1 = readStage1(tiles1.data(), k, draw.blend, draw.sourceAlpha, draw.flagged);
    if (result.stage1.status != Status::Valid) {
      result.decision.status = result.stage1.status;
      return result;
    }
    if (result.stage1.colour.empty()) {
      result.decision = decideWithoutColour(result.stage1, draw.blend);
      return result;
    }
    const std::vector<Pass> passes2 = stage2Passes(result.stage1);
    require(passes2.size() <= kTiles, "stage 2 fits the atlas");
    // Stage 2 keeps cut and blend candidates real.
    for (const Pass& pass : passes2) {
      for (uint32_t i = 0; i < k; ++i) {
        require(!((result.stage1.keptMask >> i) & 1) || pass.ops[i] == Op::Real, "a kept candidate is never forced");
      }
    }
    const std::vector<Tile> tiles2 = render(draw, passes2);
    result.decision = readStage2(result.stage1, tiles2.data(), draw.keptTextures, draw.blend);
    return result;
  }

  // Light from a kept texture (a light map or shadow the probe never swaps), gone when it is forced black.
  constexpr Rgba kLight { 0.7f, 0.6f, 0.5f, 1.f };
  float lit(float value, uint32_t channel, bool keptBlack) {
    return keptBlack ? 0.f : value * kLight[channel];
  }

  void testSingle() {
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      return Output { lit(t[0][0], 0, kb), lit(t[0][1], 1, kb), lit(t[0][2], 2, kb) };
    };
    const Result r = probe(draw);
    require(r.stage1.reading[0].role == Role::Colour, "single: colour role");
    require(r.decision.status == Status::Valid && r.decision.rung == Rung::Single && r.decision.albedo == 0, "single: rung 1, candidate 0");
    require(!r.decision.provenUnlit, "single: lit");
  }

  void testProduct() {
    // Two colour textures multiplied, both art: one product group, answered as its dominant member alone.
    Draw draw;
    draw.textures = { { 0.8f, 0.7f, 0.6f, 1.f }, { 0.3f, 0.5f, 0.2f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      return Output { lit(t[0][0] * t[1][0], 0, kb), lit(t[0][1] * t[1][1], 1, kb), lit(t[0][2] * t[1][2], 2, kb) };
    };
    const Result r = probe(draw);
    require(r.stage1.reading[0].role == Role::Colour && r.stage1.reading[1].role == Role::Colour, "product: both colour");
    require(r.decision.groups.size() == 1, "product: one group");
    require(r.decision.rung == Rung::Single && r.decision.members == 1u << r.decision.albedo, "product: its dominant member alone");
    require(r.decision.rule == PickRule::Only && r.decision.strong, "product: one group is a strong vote");
  }

  void testFlaggedPartner() {
    // A light map (flagged) times the colour texture: the flagged member leaves the group.
    Draw draw;
    draw.textures = { { 0.9f, 0.8f, 0.7f, 1.f }, { 0.3f, 0.5f, 0.2f, 1.f } };
    draw.flagged = 1u << 0;
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      return Output { lit(t[0][0] * t[1][0], 0, kb), lit(t[0][1] * t[1][1], 1, kb), lit(t[0][2] * t[1][2], 2, kb) };
    };
    const Result r = probe(draw);
    require(r.decision.rung == Rung::Single && r.decision.albedo == 1, "flagged partner: the unflagged texture alone");
  }

  void testSum() {
    // Colour times light plus an unlit glow: two terms, the lit one wins by rule 1.
    Draw draw;
    draw.textures = { { 0.2f, 0.25f, 0.3f, 1.f }, { 0.9f, 0.9f, 0.1f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      return Output { lit(t[0][0], 0, kb) + 0.8f * t[1][0], lit(t[0][1], 1, kb) + 0.8f * t[1][1], lit(t[0][2], 2, kb) + 0.8f * t[1][2] };
    };
    const Result r = probe(draw);
    require(r.decision.groups.size() == 2, "sum: two groups");
    // Rule 1 only reports: the glow adds far more to the picture, and rule 1 would have picked the lit term.
    require(r.decision.rung == Rung::Single && r.decision.albedo == 1 && r.decision.rule == PickRule::Contribution && !r.decision.strong,
            "sum: by contribution, a normal vote");
    require(r.decision.ruleOneDiffers && r.decision.ruleOnePick == 0, "sum: rule 1 would pick the lit term");
  }

  void testLayers() {
    // Two layers of one colour direction mixed by a mask: one composite. The mask is data.
    Draw draw;
    draw.textures = { { 0.2f, 0.5f, 0.1f, 1.f }, { 0.3f, 0.6f, 0.15f, 1.f }, { 0.4f, 0.4f, 0.4f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      const float m = t[2][0];
      Output out;
      out.r = lit(t[0][0] * m + t[1][0] * (1.f - m), 0, kb);
      out.g = lit(t[0][1] * m + t[1][1] * (1.f - m), 1, kb);
      out.b = lit(t[0][2] * m + t[1][2] * (1.f - m), 2, kb);
      return out;
    };
    // Lit terms are not merged on one draw: the votes of several surfaces find layers that come and go.
    const Result r = probe(draw);
    require(r.stage1.reading[2].role == Role::Data, "layers: the mask is data");
    require(r.decision.ambiguous && r.decision.rung == Rung::Unknown, "layers: one draw cannot tell the layers apart, no vote");
    require(r.decision.groups.size() == 2 && !r.decision.groups[0].layers && !r.decision.groups[1].layers,
            "layers: lit terms stay apart");
  }

  void testTone() {
    // A brightness curve after lighting couples the channels.
    Draw draw;
    draw.textures = { { 0.5f, 0.4f, 0.3f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      const float r = lit(t[0][0], 0, kb);
      const float g = lit(t[0][1], 1, kb);
      const float b = lit(t[0][2], 2, kb);
      const float gain = 1.f / (1.f + (r + g + b));
      return Output { r * gain, g * gain, b * gain };
    };
    const Result r = probe(draw);
    require(r.stage1.reading[0].role == Role::Tone, "tone: tone role");
    require(r.decision.rung == Rung::Single && r.decision.albedo == 0, "tone: rung 1");
  }

  void testData() {
    // A normal map moves all channels together.
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f }, { 0.5f, 0.5f, 1.f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      const float nx = t[1][0] * 2.f - 1.f;
      const float ny = t[1][1] * 2.f - 1.f;
      const float nz = t[1][2] * 2.f - 1.f;
      const float d = std::max(0.f, 0.3f * nx + 0.2f * ny + 0.9f * nz) + 0.1f;
      return Output { lit(t[0][0], 0, kb) * d, lit(t[0][1], 1, kb) * d, lit(t[0][2], 2, kb) * d };
    };
    const Result r = probe(draw);
    require(r.stage1.reading[1].role == Role::Data, "data: the normal map is data");
    require(r.decision.rung == Rung::Single && r.decision.albedo == 0, "data: the colour texture");
  }

  void testNone() {
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f } };
    draw.shade = [](const std::vector<Rgba>&, bool kb) {
      return Output { lit(0.25f, 0, kb), lit(0.25f, 1, kb), lit(0.25f, 2, kb) };
    };
    Result r = probe(draw);
    require(r.stage1.reading[0].role == Role::None, "none: no response");
    require(r.decision.rung == Rung::Untextured, "none: untextured surface");
    draw.blend = BlendClass::Multiply;
    r = probe(draw);
    require(r.decision.rung == Rung::LightPass, "none: a multiply pass is a light pass");
  }

  // A wall deep in fog shows the fog's colour alone, though its shader reads a texture and a normal map.
  void testHiddenInFog() {
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f }, { 0.5f, 0.5f, 1.f, 1.f } };
    draw.shade = [](const std::vector<Rgba>&, bool) { return Output { 0.2f, 0.25f, 0.3f }; };
    const Stage1Reading fog = probe(draw).stage1;
    require(fog.status == Status::Valid && fog.colour.empty(), "fog: nothing responds");
    require(decideWithoutColour(fog, draw.blend, true).status == Status::NoSignal, "fog: a texture the shader can show is hidden");
    require(decideWithoutColour(fog, draw.blend, false).rung == Rung::Untextured, "fog: one it cannot show is no texture");
    // The normal map still changes the light of an untextured surface.
    draw.shade = [](const std::vector<Rgba>& t, bool) { return Output { t[1][0] * 0.5f, t[1][0] * 0.5f, t[1][0] * 0.5f }; };
    const Stage1Reading lit = probe(draw).stage1;
    require(decideWithoutColour(lit, draw.blend, true).rung == Rung::Untextured, "fog: a surface that shows another texture is not hidden");
  }

  void testTooDark() {
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool) {
      return Output { t[0][0] * 0.001f, t[0][1] * 0.001f, t[0][2] * 0.001f };
    };
    const Result r = probe(draw);
    require(r.decision.status == Status::TooDark, "too dark: retried, never stored as no colour texture");
  }

  void testLowCoverage() {
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      Output out { lit(t[0][0], 0, kb), lit(t[0][1], 1, kb), lit(t[0][2], 2, kb) };
      out.count = 20;
      return out;
    };
    const Result r = probe(draw);
    require(r.decision.status == Status::LowCoverage, "low coverage: zoom retry");
  }

  void testCoverageMismatch() {
    // Every candidate's passes change the count: no single candidate explains it.
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f }, { 0.6f, 0.6f, 0.6f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      Output out { lit(t[0][0] * t[1][0], 0, kb), lit(t[0][1] * t[1][1], 1, kb), lit(t[0][2] * t[1][2], 2, kb) };
      const bool real = std::abs(t[0][0] - 0.4f) < 1e-6f && std::abs(t[1][0] - 0.6f) < 1e-6f;
      out.count = real ? 1000 : 990;
      return out;
    };
    const Result r = probe(draw);
    require(r.decision.status == Status::Unexplained, "coverage mismatch: rung 6");
  }

  void testCoverageNoise() {
    // Single texels that come and go between passes are no cut: the colour texture stays the answer.
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      Output out { lit(t[0][0], 0, kb), lit(t[0][1], 1, kb), lit(t[0][2], 2, kb) };
      out.count = t[0][0] > 0.9f ? 1715 : 1716;
      return out;
    };
    const Result r = probe(draw);
    require(r.stage1.reading[0].role == Role::Colour, "coverage noise: one texel is no cut");
    require(r.decision.status == Status::Valid && r.decision.rung == Rung::Single, "coverage noise: still an answer");
    require(!coverageDiffers(1000, 998) && coverageDiffers(1000, 997) && coverageDiffers(997, 1000), "coverage noise: two texels");
  }

  void testSlotEvidence() {
    // Data stays out of the choice made without an answer, until a measurement reads the slot as colour.
    const auto measured = [](Role first, Role second) {
      Stage1Reading out;
      out.candidates = 2;
      out.reading[0].role = first;
      out.reading[1].role = second;
      return out;
    };
    std::array<uint32_t, kMaxCandidates> slots {};
    slots[0] = 1;
    slots[1] = 4;
    SlotEvidence evidence;
    require(evidence.notColour() == 0, "evidence: nothing measured");
    evidence.add(measured(Role::Data, Role::None), slots);
    require(evidence.notColour() == 1u << 1, "evidence: the data slot is left out");
    evidence.add(measured(Role::None, Role::Data), slots);
    require(evidence.notColour() == ((1u << 1) | (1u << 4)), "evidence: a surface where it is silent changes nothing");
    evidence.add(measured(Role::Data, Role::Colour), slots);
    require(evidence.notColour() == 1u << 1, "evidence: a slot once read as colour stays");
  }

  void testCutByCoverage() {
    // oC0.a = mask.r + 0.1 against GREATER 0.5: forcing the mask's red changes the covered texels.
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f }, { 0.6f, 0.2f, 0.2f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      Output out { lit(t[0][0], 0, kb), lit(t[0][1], 1, kb), lit(t[0][2], 2, kb) };
      out.count = t[1][0] > 0.9f ? 1000 : t[1][0] > 0.5f ? 700 : 300;
      return out;
    };
    const Result r = probe(draw);
    require(r.stage1.reading[1].role == Role::Cut, "cut: coverage change makes the mask cut");
    require(r.stage1.keptMask == (1u << 1), "cut: the mask stays real");
    require(r.decision.rung == Rung::Single && r.decision.albedo == 0, "cut: the colour texture is the albedo");
  }

  void testAlphaOpaqueIgnored() {
    // An opaque draw writes a bloom value into oC0.a: alpha moves with the colour but nothing reads it.
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      Output out { lit(t[0][0], 0, kb), lit(t[0][1], 1, kb), lit(t[0][2], 2, kb) };
      out.a = std::max(0.f, (out.r + out.g + out.b) / 3.f - 0.1f);
      return out;
    };
    const Result r = probe(draw);
    require(r.stage1.reading[0].role == Role::Colour, "opaque alpha: ignored, still colour");
    require(r.decision.rung == Rung::Single, "opaque alpha: rung 1");
  }

  void testAlphaBlend() {
    // A source-alpha blend whose opacity comes from a second texture's colour: that texture is blend and stays real.
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f }, { 0.5f, 0.5f, 0.5f, 1.f } };
    draw.sourceAlpha = true;
    draw.blend = BlendClass::Alpha;
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      Output out { lit(t[0][0], 0, kb), lit(t[0][1], 1, kb), lit(t[0][2], 2, kb) };
      out.a = t[1][1];
      return out;
    };
    const Result r = probe(draw);
    require(r.stage1.reading[1].role == Role::Blend, "blend: the opacity texture is blend");
    require(r.stage1.keptMask == (1u << 1), "blend: it stays real");
    require(r.decision.rung == Rung::Single && r.decision.albedo == 0, "blend: the colour texture is the albedo");
  }

  void testColourAlsoCuts() {
    // The colour texture's red also drives the alpha test: rung 6.
    Draw draw;
    draw.textures = { { 0.6f, 0.3f, 0.2f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      Output out { lit(t[0][0], 0, kb), lit(t[0][1], 1, kb), lit(t[0][2], 2, kb) };
      out.count = t[0][0] > 0.5f ? 1000 : 400;
      return out;
    };
    const Result r = probe(draw);
    require(r.decision.status == Status::ColourCut, "colour that also cuts: rung 6");
  }

  void testProvenUnlit() {
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f } };
    draw.keptTextures = 0;
    draw.shade = [](const std::vector<Rgba>& t, bool) {
      return Output { t[0][0], t[0][1], t[0][2] };
    };
    Result r = probe(draw);
    require(r.decision.provenUnlit, "proven unlit: white 1 and black 0 everywhere");
    // Fog adds a constant: no longer proven unlit.
    draw.shade = [](const std::vector<Rgba>& t, bool) {
      return Output { t[0][0] * 0.8f + 0.1f, t[0][1] * 0.8f + 0.1f, t[0][2] * 0.8f + 0.1f };
    };
    r = probe(draw);
    require(!r.decision.provenUnlit, "proven unlit: fogged draw is not");
  }

  CandidateReading reading(float white, float black, float plain) {
    CandidateReading r;
    r.role = Role::Colour;
    r.strength = white - black;
    r.response = { r.strength, r.strength, r.strength };
    r.contributionStrength = plain - black;
    r.contribution = { r.contributionStrength, r.contributionStrength, r.contributionStrength };
    return r;
  }

  CandidateReading reading(float response, float contribution) {
    return reading(response, 0.f, contribution);
  }

  void testPickRealLines() {
    bool next = false;
    // DiffuseMap white 0.142, black 0.003, plain 0.058 against SpecularMap white 0.187, black 0.056, plain 0.059: the
    // responses are close, the diffuse texture adds far more to the picture.
    const CandidateReading diffuse = reading(0.142f, 0.003f, 0.058f);
    const CandidateReading specular = reading(0.187f, 0.056f, 0.059f);
    require(diffuse.strength > specular.strength, "real lines: the diffuse texture responds slightly more");
    require(pickClear(diffuse, specular, next) == PickRule::Contribution && !next, "real lines: rule b picks the diffuse texture");
    // The shine mask would be the stronger one on another surface: rule b still picks the diffuse texture.
    require(pickClear(specular, diffuse, next) == PickRule::Contribution && next, "real lines: rule b picks the weaker response");
    // Responses 1.212 against 0.305: rule a.
    require(pickClear(reading(1.212f, 0.088f), reading(0.305f, 0.054f), next) == PickRule::Strength && !next,
            "real lines: rule a picks the diffuse texture");
    // Responses 0.346 against 0.190, contributions 0.128 against 0.064: no vote.
    require(pickClear(reading(0.346f, 0.128f), reading(0.190f, 0.064f), next) == PickRule::Ambiguous, "real lines: rule c, no vote");
  }

  void testProductEqualContributions() {
    // A colour times a detail texture with responses 0.200 and 0.076: both contribute the whole product, 0.041, so the
    // equal contributions confirm the product group, which is answered as its dominant member.
    Draw draw;
    const float k = 0.37f;
    const float detail = 0.2f / k;
    const float colour = 0.076f / k;
    draw.textures = { { detail, detail, detail, 1.f }, { colour, colour, colour, 1.f } };
    draw.shade = [k](const std::vector<Rgba>& t, bool) {
      return Output { k * t[0][0] * t[1][0], k * t[0][1] * t[1][1], k * t[0][2] * t[1][2] };
    };
    const Result r = probe(draw);
    const CandidateReading& a = r.stage1.reading[0];
    const CandidateReading& b = r.stage1.reading[1];
    require(std::abs(a.strength - 0.076f) < 1e-3f && std::abs(b.strength - 0.2f) < 1e-3f, "product line: the responses");
    require(std::abs(a.contributionStrength - b.contributionStrength) < 1e-4f && std::abs(a.contributionStrength - 0.041f) < 1e-3f,
            "product line: equal contributions");
    require(r.decision.groups.size() == 1, "product line: one group");
    require(r.decision.rung == Rung::Single && r.decision.albedo == 1 && r.decision.members == 1u << 1,
            "product line: a single answer, the stronger member");
  }

  void testFloor() {
    // out = diffuse * (lightMap + lightMap.a * c4) + specular * cube * tint. The cube is the only kept texture, and the
    // light map is flagged. The light map goes black with the cube when the diffuse texture is tested, so the diffuse
    // term goes dark and is lit, and the shine mask must not win by rule 1.
    Draw draw;
    draw.textures = { { 0.5f, 0.4f, 0.3f, 1.f }, { 0.6f, 0.6f, 0.6f, 0.5f }, { 0.1f, 0.1f, 0.1f, 1.f } };
    draw.flagged = 1u << 1;
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      const float cube = kb ? 0.f : 0.5f;
      const float tint[3] = { 0.2f, 0.4f, 1.f };
      Output out;
      float* channels[3] = { &out.r, &out.g, &out.b };
      for (uint32_t c = 0; c < 3; ++c) {
        *channels[c] = t[0][c] * (t[1][c] + t[1][3] * 0.2f) + t[2][c] * cube * 0.8f * tint[c];
      }
      return out;
    };
    const Result r = probe(draw);
    require(r.decision.status == Status::Valid, "floor: valid");
    require(r.decision.albedo == 0 && r.decision.rule == PickRule::Contribution, "floor: the diffuse texture by its contribution");
    require(!r.decision.ruleOneDiffers, "floor: rule 1 agrees once the light map goes black with the cube");
  }

  void testFourLayerUnlitSum() {
    // An unlit ground of four painted layers with constant weights: all four in the joint passes, one composite.
    Draw draw;
    draw.textures = { { 0.5f, 0.4f, 0.3f, 1.f }, { 0.2f, 0.5f, 0.1f, 1.f }, { 0.6f, 0.6f, 0.5f, 1.f }, { 0.3f, 0.2f, 0.2f, 1.f } };
    draw.keptTextures = 0;
    draw.shade = [](const std::vector<Rgba>& t, bool) {
      const float w[4] = { 0.4f, 0.3f, 0.2f, 0.1f };
      Output out { 0.f, 0.f, 0.f };
      for (uint32_t i = 0; i < 4; ++i) {
        out.r += w[i] * t[i][0];
        out.g += w[i] * t[i][1];
        out.b += w[i] * t[i][2];
      }
      return out;
    };
    const Result r = probe(draw);
    require(r.stage1.colourMask == 0xf && r.stage1.colour.size() == kMaxPairCandidates, "four layers: all colour, three paired");
    require(stage2Passes(r.stage1).size() == 23, "four layers: 23 tiles");
    require(r.decision.provenUnlit, "four layers: the joint passes cover all four, so the draw is proven unlit");
    require(r.decision.groups.size() == 1 && r.decision.groups[0].layers, "four layers: one group of layers");
    require(r.decision.rung == Rung::Composite && r.decision.albedo == 0, "four layers: composite, the strongest layer");
  }

  void testInverseMask() {
    // out = diffuse * light + 0.3 * (1 - mask): forcing the mask white darkens the output, so it is data.
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f }, { 0.5f, 0.5f, 0.5f, 1.f } };
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      return Output { lit(t[0][0], 0, kb) + 0.3f * (1.f - t[1][0]), lit(t[0][1], 1, kb) + 0.3f * (1.f - t[1][1]),
                      lit(t[0][2], 2, kb) + 0.3f * (1.f - t[1][2]) };
    };
    const Result r = probe(draw);
    require(r.stage1.reading[1].role == Role::Data, "inverse mask: data");
    require(r.decision.rung == Rung::Single && r.decision.albedo == 0, "inverse mask: the colour texture");
  }

  void testNoSignal() {
    // A ground layer blended by its weight in alpha, with zero weight on the probed patch.
    Draw draw;
    draw.textures = { { 0.4f, 0.3f, 0.2f, 1.f }, { 0.5f, 0.5f, 0.5f, 0.f } };
    draw.blend = BlendClass::Alpha;
    draw.sourceAlpha = true;
    draw.shade = [](const std::vector<Rgba>& t, bool kb) {
      Output out { lit(t[0][0], 0, kb) * t[1][3], lit(t[0][1], 1, kb) * t[1][3], lit(t[0][2], 2, kb) * t[1][3] };
      out.a = t[1][3];
      return out;
    };
    Result r = probe(draw);
    require(r.decision.status == Status::NoSignal, "no signal: zero opacity says nothing");
    // An additive draw that adds no colour there.
    draw.blend = BlendClass::Additive;
    draw.sourceAlpha = false;
    r = probe(draw);
    require(r.decision.status == Status::NoSignal, "no signal: additive without colour");
  }

  // Scheduler cases. A key starts a stage on the frame after it was chosen. A measurement finishes right away.
  Scheduler::Request request(uint64_t key, uint64_t surface, uint32_t frame) {
    Scheduler::Request out;
    out.key = key;
    out.surface = surface;
    out.variant = surface;
    out.frame = frame;
    out.candidates = 1;
    return out;
  }

  Answer single(uint32_t slot) {
    Answer answer;
    answer.rung = Rung::Single;
    answer.albedoSlot = slot;
    return answer;
  }

  Scheduler::Settings scheduleSettings(uint32_t perFrame, uint32_t interval) {
    Scheduler::Settings settings;
    settings.perFrame = perFrame;
    settings.revalidationInterval = interval;
    return settings;
  }

  void testScheduleConfirmsOnce() {
    // One shader on many objects: a new surface every draw. One confirmation, then nothing.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    uint32_t grants = 0;
    Scheduler::Outcome outcome;
    for (uint32_t frame = 0; frame < 300; ++frame) {
      for (uint64_t draw = 0; draw < 5; ++draw) {
        if (scheduler.request(request(1, 1000 + frame * 5 + draw, frame), settings).stage == 1) {
          ++grants;
          outcome = scheduler.finished(1, frame, 1000 + frame * 5 + draw, 0, single(0));
        }
      }
      scheduler.endFrame(frame, settings);
    }
    require(grants == 2, "confirm: the first measurement and one confirmation");
    require(!outcome.provisional && outcome.change == Scheduler::Change::Provisional, "confirm: confirmed, answer unchanged");
  }

  void testScheduleSettled() {
    // A key is settled once its answer is confirmed and no texture set waits.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    require(!scheduler.settled(1, 0, 0), "settled: not before the first request");
    uint32_t grants = 0;
    uint32_t frame = 0;
    for (; frame < 300 && grants < 2; ++frame) {
      if (scheduler.request(request(1, 1000 + frame, frame), settings).stage == 1) {
        scheduler.finished(1, frame, 1000 + frame, 0, single(0));
        ++grants;
        require(scheduler.settled(1, 0, frame) == (grants == 2), "settled: only once confirmed");
      }
      scheduler.endFrame(frame, settings);
    }
    require(grants == 2 && scheduler.settled(1, 0, frame), "settled: stays settled");
    Scheduler::Request other = request(1, 5000, frame);
    other.set = 5;
    scheduler.request(other, settings);
    require(!scheduler.settled(1, 5, frame), "settled: a new texture set has to be measured");
    require(!scheduler.settled(1, 0, frame + 1), "settled: a waiting texture set keeps the key's draws asking");
  }

  void testScheduleTextureSets() {
    // An answered key measures every texture set it draws, the heaviest first, and each set once.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    std::vector<uint64_t> order;
    const uint64_t sets[3] = { 7, 8, 9 };
    const uint64_t weights[3] = { 10, 50, 100 };
    for (uint32_t frame = 0; frame < 400; ++frame) {
      for (uint32_t i = 0; i < 3; ++i) {
        // Only the first set draws until the key has its answer.
        if (i != 0 && order.empty()) {
          continue;
        }
        Scheduler::Request r = request(1, 100 + i, frame);
        r.set = sets[i];
        r.weight = weights[i];
        if (scheduler.request(r, settings).stage == 1) {
          order.push_back(sets[i]);
          scheduler.finished(1, frame, 100 + i, sets[i], single(0));
        }
      }
      scheduler.endFrame(frame, settings);
    }
    require(order.size() >= 3 && order[0] == 7 && order[1] == 9 && order[2] == 8, "sets: first answer, then heaviest set first");
    require(std::count(order.begin(), order.end(), 9) == 1 && std::count(order.begin(), order.end(), 8) == 1,
            "sets: each set measured once");
    require(scheduler.unmeasuredSets(1) == 0, "sets: none left waiting");
  }

  void testScheduleTextureSetFailures() {
    // A set that keeps failing stops waiting after a few failures.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    Scheduler::Request r = request(1, 10, 0);
    r.set = 5;
    scheduler.request(r, settings);
    require(scheduler.unmeasuredSets(1) == 1, "set failures: waiting");
    for (uint32_t i = 0; i < Scheduler::kSetFailures; ++i) {
      scheduler.failed(1, i, 10 + i, 5, Failure::Empty);
    }
    require(scheduler.unmeasuredSets(1) == 0, "set failures: no longer waiting");
  }

  void testScheduleUnmeasuredFirst() {
    // Keys with an answer wait while a key without one is eligible, whatever the draw order.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(1, 0);
    uint32_t frame = 0;
    for (uint64_t key : { 1, 2 }) {
      while (scheduler.request(request(key, key * 100, frame), settings).stage != 1) {
        scheduler.endFrame(frame++, settings);
      }
      scheduler.finished(key, frame, key * 100, 0, single(0));
      scheduler.endFrame(frame++, settings);
    }
    frame += Scheduler::kCooldownFrames;
    // Keys 1 and 2 want a confirmation on a new surface, and key 3 is new. Key 3 is drawn last in every frame.
    uint32_t firstGrant = UINT32_MAX;
    uint64_t firstKey = 0;
    for (uint32_t f = frame; f < frame + 5 && firstGrant == UINT32_MAX; ++f) {
      for (uint64_t key : { 1, 2, 3 }) {
        if (scheduler.request(request(key, key * 100 + 1, f), settings).stage == 1 && firstGrant == UINT32_MAX) {
          firstGrant = f;
          firstKey = key;
        }
      }
      scheduler.endFrame(f, settings);
    }
    require(firstKey == 3, "unmeasured: the new key is measured first");
  }

  void testScheduleRevalidationRate() {
    // Five confirmed keys drawn every frame on their own surfaces: one revalidation per interval, nothing else.
    Scheduler scheduler;
    Scheduler::Settings settings = scheduleSettings(2, 0);
    uint32_t frame = 0;
    for (; frame < 400; ++frame) {
      for (uint64_t key = 1; key <= 5; ++key) {
        const uint64_t surface = key * 1000 + frame;
        if (scheduler.request(request(key, surface, frame), settings).stage == 1) {
          scheduler.finished(key, frame, surface, 0, single(0));
        }
      }
      scheduler.endFrame(frame, settings);
    }
    settings.revalidationInterval = 30;
    uint32_t grants = 0;
    for (frame = 1000; frame < 1300; ++frame) {
      for (uint64_t key = 1; key <= 5; ++key) {
        if (scheduler.request(request(key, key, frame), settings).stage != 0) {
          ++grants;
          scheduler.finished(key, frame, key, 0, single(0));
        }
      }
      scheduler.endFrame(frame, settings);
    }
    require(grants == 10, "rate: 300 frames at one per 30 frames");
  }

  void testScheduleStage2Bound() {
    // Stage 2 runs on the draw stage 1 measured, never on another draw of the key.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    scheduler.request(request(1, 10, 0), settings);
    scheduler.endFrame(0, settings);
    require(scheduler.request(request(1, 10, 1), settings).stage == 1, "bound: stage 1");
    scheduler.stage1Done(1, 1, 10, 10, 1, {});
    scheduler.endFrame(1, settings);
    require(scheduler.request(request(1, 20, 2), settings).stage == 0, "bound: another surface waits");
    scheduler.endFrame(2, settings);
    require(scheduler.request(request(1, 20, 3), settings).stage == 0, "bound: another surface never gets stage 2");
    scheduler.request(request(1, 10, 3), settings);
    scheduler.endFrame(3, settings);
    require(scheduler.request(request(1, 20, 4), settings).stage == 0, "bound: not even when chosen");
    require(scheduler.request(request(1, 10, 4), settings).stage == 2, "bound: the stage 1 draw gets stage 2");
    Scheduler::Outcome outcome = scheduler.finished(1, 3, 10, 0, single(0));
    require(outcome.change == Scheduler::Change::Answer, "bound: first answer");
    // The same answer again only confirms it, so the stored answer and its generation stay.
    outcome = scheduler.finished(1, 40, 10, 0, single(0));
    require(outcome.change == Scheduler::Change::Provisional && !outcome.provisional, "bound: the same answer confirms");
    outcome = scheduler.finished(1, 80, 10, 0, single(0));
    require(outcome.change == Scheduler::Change::None, "bound: then nothing changes");
    // A stage 2 whose draw never comes back is given up.
    scheduler.stage1Done(2, 100, 50, 50, 1, {});
    require(scheduler.request(request(2, 60, 100 + Scheduler::kFlightTimeout + 1), settings).stage == 0,
            "bound: timed out stage 2 starts over, chosen next frame");
  }

  // Runs frames until the key starts a stage on the surface, others drawn first in every frame. Returns the stage.
  uint32_t grantOn(Scheduler& scheduler, const Scheduler::Settings& settings, uint64_t key, uint64_t surface, uint32_t& frame,
                   uint32_t maxFrames, const std::vector<uint64_t>& others = {}) {
    for (uint32_t end = frame + maxFrames; frame < end; ++frame) {
      for (uint64_t other : others) {
        scheduler.request(request(other, other * 100, frame), settings);
      }
      const uint32_t stage = scheduler.request(request(key, surface, frame), settings).stage;
      if (stage != 0) {
        return stage;
      }
      scheduler.endFrame(frame, settings);
    }
    return 0;
  }

  void testScheduleNoSignalElsewhere() {
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    scheduler.request(request(1, 10, 0), settings);
    scheduler.endFrame(0, settings);
    require(scheduler.request(request(1, 10, 1), settings).stage == 1, "elsewhere: stage 1");
    scheduler.failed(1, 1, 10, 0, Failure::NoSignal);
    scheduler.endFrame(1, settings);
    uint32_t frame = 2;
    for (; frame < 40; ++frame) {
      require(scheduler.request(request(1, 10, frame), settings).stage == 0, "elsewhere: not the same surface again");
      if (scheduler.request(request(1, 30, frame), settings).stage == 1) {
        break;
      }
      scheduler.endFrame(frame, settings);
    }
    require(frame < 40, "elsewhere: another surface");
  }

  void testVotes() {
    // The albedo is the slot that wins on most surfaces, and a new one must win on a quarter more surfaces to replace
    // it. Two slots that both respond everywhere never make a composite.
    Votes votes;
    Answer current;
    for (uint64_t surface = 0; surface < 5; ++surface) {
      Answer a = single(2);
      a.respondingSlots = (1u << 2) | (1u << 5);
      votes.add(surface, a);
    }
    Answer five = single(5);
    five.respondingSlots = (1u << 2) | (1u << 5);
    votes.add(10, five);
    votes.add(11, five);
    current = votes.answer();
    require(current.rung == Rung::Single && current.albedoSlot == 2 && current.memberSlots == (1u << 2),
            "votes: a slot that responds everywhere is no member");
    // Alternating picks over surfaces: the first answer stays.
    Votes alternating;
    Answer first;
    for (uint64_t i = 0; i < 12; ++i) {
      Answer a = single(i % 2 == 0 ? 0 : 1);
      a.respondingSlots = 3;
      alternating.add(i, a);
      const Answer next = alternating.answer(first);
      require(i == 0 || next == first, "votes: the alternating answer is stable");
      first = next;
    }
    // The same surface measured again replaces its own vote.
    Votes again;
    again.add(1, single(0));
    again.add(1, single(1));
    require(again.total() == 1 && again.answer().albedoSlot == 1, "votes: a surface keeps its latest measurement");
    // A colour answer replaces untextured at once. Untextured comes back only on four in five surfaces.
    Votes untextured;
    Answer none;
    none.rung = Rung::Untextured;
    untextured.add(1, none);
    untextured.add(2, none);
    untextured.add(3, single(1));
    require(untextured.answer().colour() && untextured.total() == 1, "votes: colour replaces untextured at once");
    for (uint64_t s = 4; s < 7; ++s) {
      untextured.add(s, none);
    }
    require(untextured.answer().colour(), "votes: three in four untextured is not enough");
    untextured.add(7, none);
    require(untextured.answer().rung == Rung::Untextured, "votes: four in five untextured");
    // Votes stay bounded.
    for (uint64_t s = 100; s < 200; ++s) {
      votes.add(s, single(2));
    }
    require(votes.total() <= Votes::kSurfaces, "votes: bounded");
  }

  void testVotesMembers() {
    // A shine term responds on every surface and sometimes wins: it stays out. A layer whose weight comes and goes
    // wins on some surfaces and is silent on others: it is a member.
    const uint32_t diffuse = 1u << 0;
    const uint32_t shine = 1u << 3;
    Votes shiny;
    for (uint64_t s = 0; s < 10; ++s) {
      Answer a = single(s < 7 ? 0 : 3);
      a.respondingSlots = diffuse | shine;
      shiny.add(s, a);
    }
    const Answer withShine = shiny.answer();
    require(withShine.rung == Rung::Single && withShine.albedoSlot == 0 && withShine.memberSlots == diffuse,
            "members: shine stays out");
    const uint32_t layer = 1u << 4;
    Votes ground;
    for (uint64_t s = 0; s < 10; ++s) {
      Answer a = single(s < 7 ? 0 : 4);
      // The second layer is silent where its weight is zero.
      a.respondingSlots = diffuse | (s >= 5 ? layer : 0u);
      ground.add(s, a);
    }
    const Answer layered = ground.answer();
    require(layered.rung == Rung::Composite && layered.albedoSlot == 0 && layered.memberSlots == (diffuse | layer),
            "members: a coming and going layer gets in");
  }

  void testVotesOrder() {
    // Three layers that each win one surface, as on a ground painted with several layers: the albedo is the same
    // whatever order the measurements come in. The tie goes to the larger summed strength, then to the lower slot.
    const auto feed = [](const std::array<uint32_t, 3>& order, const std::array<float, 3>& strengths) {
      Votes votes;
      Answer current;
      for (const uint32_t i : order) {
        Answer a = single(2 + i);
        a.strength = strengths[i];
        a.respondingSlots = 1u << (2 + i);
        votes.add(100 + i, a);
        current = votes.answer(current);
      }
      return current;
    };
    std::array<uint32_t, 3> order = { 0, 1, 2 };
    do {
      const Answer byStrength = feed(order, { 0.3f, 0.5f, 0.4f });
      require(byStrength.albedoSlot == 3, "order: a tie goes to the larger summed strength in every order");
      const Answer bySlot = feed(order, { 0.4f, 0.4f, 0.401f });
      require(bySlot.albedoSlot == 2, "order: strengths within the tie band go to the lower slot in every order");
    } while (std::next_permutation(order.begin(), order.end()));

    // The band still keeps the current slot against one that wins on a few more surfaces, and the split reports it.
    // At 4 against 4 the stronger slot 1 wins the tie; at 4 against 5 the band keeps it.
    Votes band;
    Answer current;
    for (uint64_t s = 0; s < 4; ++s) {
      Answer a = single(1);
      a.strength = 0.9f;
      band.add(s, a);
      current = band.answer(current);
    }
    for (uint64_t s = 10; s < 15; ++s) {
      Answer a = single(6);
      a.strength = 0.2f;
      band.add(s, a);
      current = band.answer(current);
    }
    require(current.albedoSlot == 1, "order: the band keeps the current slot at 4 against 5 surfaces");
    const Votes::Split split = band.split();
    require(split.winningSlots == ((1u << 1) | (1u << 6)) && split.withinBand, "order: the split reports both slots within the band");
  }

  void testVotesMeasuredMembers() {
    // A measured product group carries both members into the answer.
    Votes votes;
    for (uint64_t s = 0; s < 3; ++s) {
      Answer a;
      a.rung = Rung::Composite;
      a.albedoSlot = 2;
      a.memberSlots = (1u << 1) | (1u << 2);
      a.respondingSlots = a.memberSlots;
      votes.add(s, a);
    }
    const Answer answer = votes.answer();
    require(answer.rung == Rung::Composite && answer.memberSlots == ((1u << 1) | (1u << 2)), "measured members: carried");
  }

  void testScheduleZoomKept() {
    // A zoomed retry keeps its turn while other keys compete, runs on its own surface, and its stage 2 follows there.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    const std::vector<uint64_t> others = { 2, 3, 4, 5, 6, 7, 8, 9 };
    uint32_t frame = 0;
    require(grantOn(scheduler, settings, 1, 10, frame, 50, others) == 1, "zoom: stage 1");
    scheduler.zoom(1, frame, 10);
    scheduler.endFrame(frame++, settings);
    ZoomBoxes boxes;
    boxes.store(1, 10, { 0.2f, 0.2f, 0.3f, 0.3f }, frame);
    // Another surface of the key never gets the zoomed retry.
    const uint32_t start = frame;
    require(grantOn(scheduler, settings, 1, 11, frame, 3, others) == 0, "zoom: not on another surface");
    frame = start;
    require(grantOn(scheduler, settings, 1, 10, frame, 3, others) == 1, "zoom: the retry goes before the other keys");
    ZoomBoxes::Box box {};
    require(boxes.use(1, 10, frame, box) && box[0] == 0.2f, "zoom: the box is used");
    scheduler.stage1Done(1, frame, 10, 10, 1, {});
    scheduler.endFrame(frame++, settings);
    require(grantOn(scheduler, settings, 1, 10, frame, 3, others) == 2, "zoom: stage 2 on the same surface");
    require(boxes.use(1, 10, frame, box), "zoom: stage 2 keeps the box");
    require(!boxes.use(1, 11, frame, box), "zoom: no box for another surface");
    boxes.erase(1);
    require(!boxes.use(1, 10, frame, box), "zoom: gone when the measurement ends");
    boxes.store(2, 20, { 0.f, 0.f, 1.f, 1.f }, 100);
    require(!boxes.use(2, 20, 100 + Scheduler::kFlightTimeout + 1, box), "zoom: lapses unused");
  }

  void testGlassDecision() {
    // A sheet whose blend weights the scene behind by the inverse source alpha is glass at any alpha below 0.95, also
    // at zero, where a premultiplied pane lets the whole scene through.
    require(glassDecision(-1.f, true).decision == GlassDecision::Waiting, "glass: unmeasured waits");
    const GlassAnswer clear = glassDecision(0.f, true);
    require(clear.decision == GlassDecision::Glass && clear.opacity == 0.f, "glass: alpha zero under an inverse source alpha blend is clear glass");
    const GlassAnswer tinted = glassDecision(0.3f, true);
    require(tinted.decision == GlassDecision::Glass && std::abs(tinted.opacity - 19.f / 64.f) < 1e-6f, "glass: opacity in steps of 1/64");
    require(glassDecision(0.96f, true).decision == GlassDecision::Opaque, "glass: alpha at or above 0.95 is opaque");
    // Where the alpha does not weight the scene behind, an alpha of about zero says nothing about coverage.
    require(glassDecision(0.01f, false).decision == GlassDecision::CoverageNotInAlpha, "glass: alpha zero outside an inverse source alpha blend stays opaque");
    require(glassDecision(0.5f, false).decision == GlassDecision::Glass, "glass: a real alpha is glass under any blend");
  }

  void testOpacityZoom() {
    // An opacity reading that covers too few texels is taken again zoomed in on the next draw of the same surface.
    OpacitySchedule schedule;
    const ZoomBoxes::Box box { 0.4f, 0.4f, 0.5f, 0.5f };
    uint32_t frame = 10;
    OpacitySchedule::Start start = schedule.request(1, 10, frame);
    require(start.start && !start.zoomed && start.box[0] == 0.f && start.box[2] == 1.f, "opacity zoom: first job whole view");
    require(!schedule.request(1, 10, frame).start, "opacity zoom: one job in flight per key");
    bool firstThin = true;
    require(schedule.lowCoverage(1, 10, true, false, box, frame, firstThin) && !firstThin, "opacity zoom: retry zoomed");
    require(!schedule.request(1, 10, frame).start, "opacity zoom: one job per frame");
    ++frame;
    require(!schedule.request(1, 11, frame).start, "opacity zoom: other surfaces wait for the zoomed retry");
    ++frame;
    start = schedule.request(1, 10, frame);
    require(start.start && start.zoomed && start.box[0] == 0.4f && start.box[3] == 0.5f, "opacity zoom: zoomed retry on the surface");
    schedule.measured(1, 0.25f, frame);
    schedule.release(1);
    require(schedule.value(1) == 0.25f, "opacity zoom: measured value kept");
    {
      // A zoomed retry whose surface is no longer drawn lapses, and the other surfaces get the job again.
      OpacitySchedule lapsing;
      bool unused = false;
      require(lapsing.request(2, 20, 0).start, "opacity zoom: lapse first job");
      require(lapsing.lowCoverage(2, 20, true, false, box, 0, unused), "opacity zoom: lapse retry due");
      require(!lapsing.request(2, 21, 1).start, "opacity zoom: lapse other surface waits");
      const OpacitySchedule::Start late = lapsing.request(2, 21, 1 + Scheduler::kFlightTimeout + 1);
      require(late.start && !late.zoomed, "opacity zoom: other surface measured after the box lapses");
    }
    ++frame;
    require(!schedule.request(1, 10, frame).start, "opacity zoom: not measured again before the remeasure interval");
    frame += OpacitySchedule::kRemeasureFrames;
    start = schedule.request(1, 10, frame);
    require(start.start && !start.zoomed, "opacity zoom: remeasured whole view, the box ends with the reading");

    // Still too few texels zoomed in: the surface is thin and passed over for a while, and only the first thin reading
    // is reported as such.
    firstThin = false;
    require(!schedule.lowCoverage(1, 10, true, true, box, frame, firstThin) && firstThin, "opacity zoom: thin zoomed in");
    require(schedule.value(1) == 0.25f, "opacity zoom: a thin reading keeps the last value");
    ++frame;
    require(!schedule.request(1, 10, frame).start, "opacity zoom: thin surface passed over");
    start = schedule.request(1, 11, frame + 1);
    require(start.start && !start.zoomed, "opacity zoom: another surface gets the job");
    require(!schedule.lowCoverage(1, 11, false, false, box, frame + 1, firstThin) && !firstThin,
            "opacity zoom: nothing covered is thin, not zoomed, and not the first thin reading");

    // A key that is never measured has no value.
    OpacitySchedule empty;
    require(empty.value(7) < 0.f, "opacity zoom: unmeasured key has no value");
    frame = 0;
    require(empty.request(7, 70, frame).start, "opacity zoom: unmeasured key starts");
    empty.release(7);
    require(empty.request(7, 70, frame + 1).start, "opacity zoom: a dropped job starts again");
  }

  void testScheduleAvoidRing() {
    // Failed surfaces are avoided until every surface drawn is avoided, then all are tried again.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    uint32_t frame = 0;
    const uint64_t surfaces[] = { 10, 11, 12 };
    std::vector<uint64_t> granted;
    for (; frame < 400 && granted.size() < 4; ++frame) {
      for (uint64_t surface : surfaces) {
        if (scheduler.request(request(1, surface, frame), settings).stage == 1) {
          granted.push_back(surface);
          scheduler.failed(1, frame, surface, 0, Failure::Empty);
        }
      }
      scheduler.endFrame(frame, settings);
    }
    require(granted.size() == 4, "avoid: measured four times");
    require(granted[0] != granted[1] && granted[1] != granted[2] && granted[0] != granted[2], "avoid: three different surfaces");
    require(granted[3] == 10 || granted[3] == 11 || granted[3] == 12, "avoid: all tried again once all failed");
  }

  void testScheduleBackoff() {
    // Failures in a row wait longer and longer.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    std::vector<uint32_t> grants;
    for (uint32_t frame = 0; frame < 4000; ++frame) {
      if (scheduler.request(request(1, 10, frame), settings).stage == 1) {
        grants.push_back(frame);
        scheduler.failed(1, frame, 10, 0, Failure::NoSignal);
      }
      scheduler.endFrame(frame, settings);
    }
    require(grants.size() >= 6, "backoff: retried");
    const uint32_t early = grants[2] - grants[1];
    const uint32_t late = grants[grants.size() - 1] - grants[grants.size() - 2];
    require(late >= 4 * early, "backoff: the wait grows");
    require(late <= Scheduler::kMaxBackoff + 4, "backoff: bounded");
    require(scheduler.backingOff() == 1, "backoff: counted");
  }

  void testScheduleWindowCountsAnswers() {
    // Failed stages do not use up the key's window. Answers do.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    uint32_t frame = 0;
    uint32_t failures = 0;
    // Eight failures on surfaces never seen before within one window: each is retried after its wait, never stopped by
    // the window.
    for (; frame < Scheduler::kWindowFrames && failures < Scheduler::kMeasurementsPerWindow * 2; ++frame) {
      if (scheduler.request(request(1, 1000 + frame, frame), settings).stage == 1) {
        scheduler.failed(1, frame, 1000 + frame, 0, Failure::ZoomedLow);
        ++failures;
      }
      scheduler.endFrame(frame, settings);
    }
    require(failures == Scheduler::kMeasurementsPerWindow * 2, "window: failures are not counted");
    // Answers on a revalidated key stop at the window.
    Scheduler answered;
    Scheduler::Settings every = scheduleSettings(2, 1);
    uint32_t answers = 0;
    for (frame = 0; frame < Scheduler::kWindowFrames - 1; ++frame) {
      if (answered.request(request(2, 2000 + frame, frame), every).stage == 1) {
        answered.finished(2, frame, 2000 + frame, 0, single(0));
        ++answers;
      }
      answered.endFrame(frame, every);
    }
    require(answers == Scheduler::kMeasurementsPerWindow, "window: answers are counted");
  }

  void testScheduleNoReprobeWhileUnanswered() {
    // An answered key due for revalidation every frame waits while a key without an answer can start, even with a
    // free turn left.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 1);
    uint32_t frame = 0;
    require(grantOn(scheduler, settings, 1, 10, frame, 10) == 1, "reprobe: first key");
    scheduler.finished(1, frame, 10, 0, single(0));
    scheduler.endFrame(frame++, settings);
    frame += Scheduler::kCooldownFrames;
    // Key 3 is new and its stages never run, so it can start again in every frame.
    uint32_t reprobes = 0;
    uint32_t fresh = 0;
    for (uint32_t end = frame + 200; frame < end; ++frame) {
      if (scheduler.request(request(1, 10, frame), settings).stage != 0) {
        ++reprobes;
        scheduler.finished(1, frame, 10, 0, single(0));
      }
      for (uint64_t surface : { 30, 31 }) {
        if (scheduler.request(request(3, surface, frame), settings).stage != 0) {
          ++fresh;
          scheduler.dropped(3, 1);
        }
      }
      scheduler.endFrame(frame, settings);
    }
    require(fresh > 0, "reprobe: the new key is measured");
    require(reprobes == 0, "reprobe: the answered key waits while the new one can start");
    // Once the new key is gone, the answered key is revalidated again.
    for (uint32_t end = frame + 10; frame < end; ++frame) {
      if (scheduler.request(request(1, 10, frame), settings).stage != 0) {
        ++reprobes;
        scheduler.finished(1, frame, 10, 0, single(0));
      }
      scheduler.endFrame(frame, settings);
    }
    require(reprobes != 0, "reprobe: then it is revalidated");
  }

  void testScheduleHidden() {
    // A key that never answered and covers nothing kHiddenAfter times in a row waits kHiddenWait frames.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    std::vector<uint32_t> grants;
    for (uint32_t frame = 0; frame < 2 * Scheduler::kHiddenWait && grants.size() < Scheduler::kHiddenAfter + 1; ++frame) {
      if (scheduler.request(request(1, 10, frame), settings).stage == 1) {
        grants.push_back(frame);
        scheduler.failed(1, frame, 10, 0, Failure::Empty);
      }
      scheduler.endFrame(frame, settings);
    }
    require(grants.size() == Scheduler::kHiddenAfter + 1, "hidden: tried again later");
    require(grants[Scheduler::kHiddenAfter] - grants[Scheduler::kHiddenAfter - 1] >= Scheduler::kHiddenWait, "hidden: long wait");
    require(scheduler.hidden() == 1, "hidden: counted");
    // Another reason in between resets the count.
    Scheduler mixed;
    for (uint32_t i = 0; i < Scheduler::kHiddenAfter; ++i) {
      mixed.failed(2, i, 10, 0, i == 1 ? Failure::TooDark : Failure::Empty);
    }
    require(mixed.hidden() == 0, "hidden: only covering nothing in a row");
  }

  void testGuessPaint() {
    // Slots: 0 glow, 1 normal map, 2 light map the game writes, 3 paint.
    require(guessPaint(0xdu, 0x8u, 0x8u, 0x4u, UINT32_MAX) == 3, "guess: the most lit texture");
    require(guessPaint(0xdu, 0xcu, 0xcu, 0x4u, UINT32_MAX) == 3, "guess: a texture written at run time loses a tie");
    require(guessPaint(0xdu, 0x4u, 0x4u, 0x4u, UINT32_MAX) == 2, "guess: but it is taken alone, as for a composed outfit");
    // Measured as data, the paint makes room for the next one; when all were, the most lit one still gives the colour.
    require(guessPaint(0xdu, 0x8u, 0x1u, 0u, UINT32_MAX) == 0, "guess: not a slot measured as data while another is left");
    require(guessPaint(0xdu, 0x8u, 0u, 0u, UINT32_MAX) == 3, "guess: the best rejected one before none");
    // The shader's last answer decides only when the instructions do not, and only for a bound paint.
    require(guessPaint(0xdu, 0x8u, 0x8u, 0u, 0) == 3, "guess: the instructions come first");
    require(guessPaint(0xdu, 0u, 0u, 0u, 3) == 3, "guess: the shader's last answer");
    require(guessPaint(0xdu, 0u, 0u, 0u, 1) == UINT32_MAX, "guess: not a slot that holds no paint");
    require(guessPaint(0xdu, 0u, 0u, 0u, UINT32_MAX) == UINT32_MAX, "guess: nothing tells");
  }

  void testLayerTrace() {
    // Terrain paint: a premultiplied layer that writes no depth, over an opaque pass from the same vertices, with an
    // outline made of two paints and a mask.
    LayerDraw paint;
    paint.alphaBlend = true;
    paint.madeLit = true;
    paint.opaqueBelow = true;
    require(layerTrace(paint) == LayerTrace::BelowOnly, "layer: an outline of several textures never becomes a decal");
    paint.baked = true;
    require(layerTrace(paint) == LayerTrace::BelowOnly, "layer: baked paint shows on the surface below");
    paint.ownOutline = true;
    require(layerTrace(paint) == LayerTrace::BelowOnly, "layer: a baked layer is opaque, so it is no decal either");
    paint.baked = false;
    require(layerTrace(paint) == LayerTrace::Decal, "layer: paint with its outline in its own texture lies on the surface below");

    LayerDraw alone = paint;
    alone.ownOutline = false;
    alone.opaqueBelow = false;
    require(layerTrace(alone) == LayerTrace::Surface, "layer: with nothing known below it stays visible");
    alone.baked = true;
    require(layerTrace(alone) == LayerTrace::Surface, "layer: also when it is baked");

    LayerDraw glass = paint;
    glass.madeLit = false;
    require(layerTrace(glass) == LayerTrace::Surface, "layer: other alpha blends, such as glass, stay as they are");
    LayerDraw depth = paint;
    depth.depthWrite = true;
    require(layerTrace(depth) == LayerTrace::Surface, "layer: a pass that writes depth is a surface of its own");
    LayerDraw opaque = paint;
    opaque.alphaBlend = false;
    require(layerTrace(opaque) == LayerTrace::Surface, "layer: opaque or additive passes are no paint over another");
    LayerDraw particle = paint;
    particle.particle = true;
    require(layerTrace(particle) == LayerTrace::Surface, "layer: a particle stays one");

    // Masked paint over a ground tile that is not baked, in a vertex buffer the game rewrites as it does a particle's:
    // the tile shows its own paint, neither a floating copy of the layer nor black.
    LayerDraw masked;
    masked.alphaBlend = true;
    masked.particle = true;
    masked.overGroundBase = true;
    require(layerTrace(masked) == LayerTrace::BelowOnly, "layer: masked paint over a ground base is no particle");
    masked.ownOutline = true;
    require(layerTrace(masked) == LayerTrace::Decal, "layer: paint with its own outline lies on the ground base");
    masked.overGroundBase = false;
    require(layerTrace(masked) == LayerTrace::Surface, "layer: without the base below, a particle stays one");
    masked.overGroundBase = true;
    masked.depthWrite = true;
    require(layerTrace(masked) == LayerTrace::Surface, "layer: a pass that writes depth over a ground base is a surface");
  }

  void testScheduleVisibleRetry() {
    // A key seen once, too dark to read, then covering nothing: its surface shows a guess, so no try waits longer than
    // kVisibleWait, and the key is answered soon after light reaches it. Without quickRetry the waits grow.
    const auto tries = [](bool quick, uint32_t& longest) {
      Scheduler scheduler;
      const Scheduler::Settings settings = scheduleSettings(2, 0);
      uint32_t last = 0;
      uint32_t count = 0;
      longest = 0;
      for (uint32_t frame = 0; frame < 4000; ++frame) {
        Scheduler::Request r = request(1, 10 + frame % 3, frame);
        r.quickRetry = quick;
        if (scheduler.request(r, settings).stage == 1) {
          longest = count == 0 ? 0 : std::max(longest, frame - last);
          scheduler.failed(1, frame, r.surface, 0, count == 0 ? Failure::TooDark : Failure::Empty);
          last = frame;
          ++count;
        }
        scheduler.endFrame(frame, settings);
      }
      return count;
    };
    uint32_t longest = 0;
    const uint32_t quick = tries(true, longest);
    require(longest <= Scheduler::kVisibleWait + 2 && quick >= 4000 / (Scheduler::kVisibleWait + 2), "visible: tried again soon, never given up");
    require(tries(false, longest) < 10, "visible: long waits without quickRetry");
  }

  // A layered ground's reading: several colour slots with their shares of the response.
  Answer layers(uint32_t slot, float share1, float share3) {
    Answer answer = single(slot);
    answer.rung = Rung::Composite;
    answer.strong = true;
    answer.memberSlots = 0xb;
    answer.colourSlots = answer.respondingSlots = answer.sharedSlots = 0xb;
    answer.colourShares[0] = 0.02f;
    answer.colourShares[1] = share1;
    answer.colourShares[3] = share3;
    return answer;
  }

  void testSteadyPaint() {
    // One measurement of an answered key's only surface that picks another paint changes nothing, the next one does.
    Scheduler scheduler;
    scheduler.finished(1, 0, 10, 0, single(1));
    scheduler.finished(1, 200, 10, 0, single(1));
    Scheduler::Outcome outcome = scheduler.finished(1, 400, 10, 0, single(3));
    require(outcome.doubted && outcome.change == Scheduler::Change::None && outcome.answer.albedoSlot == 1, "steady: one contradiction keeps the paint");
    outcome = scheduler.finished(1, 600, 10, 0, single(3));
    require(outcome.change == Scheduler::Change::Answer && outcome.answer.albedoSlot == 3, "steady: two in a row change it");
    // An agreeing measurement in between starts the count over.
    Scheduler between;
    for (const uint32_t slot : { 1u, 3u, 1u, 3u, 1u }) {
      outcome = between.finished(1, 0, 10, 0, single(slot));
    }
    require(outcome.answer.albedoSlot == 1, "steady: contradictions that are not in a row change nothing");
    // Two paints of one ground that respond almost alike (0.474 and 0.494) are a tie, however often it is measured.
    Scheduler tie;
    tie.finished(1, 0, 10, 0, layers(1, 0.52f, 0.46f));
    for (uint32_t i = 1; i < 6; ++i) {
      outcome = tie.finished(1, 200 * i, 10, 0, layers(3, 0.474f, 0.494f));
    }
    require(!outcome.doubted && outcome.answer.albedoSlot == 1, "steady: a near tie between layers keeps the paint");
    require(disagrees(layers(1, 0.5f, 0.4f), layers(3, 0.3f, 0.6f)), "steady: a clearly stronger layer contradicts");
    // A contradicted answer is measured again soon, not at its next revalidation turn.
    Scheduler soon;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    soon.finished(1, 0, 10, 10, single(1));
    soon.finished(1, 200, 10, 10, single(1));
    soon.finished(1, 400, 10, 10, single(3));
    uint32_t granted = 0;
    for (uint32_t frame = 401; frame < 1000 && granted == 0; ++frame) {
      granted = soon.request(request(1, 10, frame), settings).stage == 1 ? frame : 0;
      soon.endFrame(frame, settings);
    }
    require(granted != 0 && granted <= 400 + Scheduler::kConfirmAnyFrames + 2, "steady: measured again soon");
    // One texture set's own answer follows the same rule.
    SteadyAnswer set;
    set.add(single(1));
    set.add(single(3));
    require(set.answer().albedoSlot == 1, "steady: one contradiction keeps a set's paint");
    set.add(single(3));
    require(set.answer().albedoSlot == 3, "steady: two change it");
    // A layer painted by a weight map reads as no colour where its weight is zero. The textures showed their paint before,
    // so two such readings do not take it away. A set that hardly ever shows one loses it.
    SteadyAnswer layer;
    Answer flat;
    flat.rung = Rung::Untextured;
    layer.add(single(1));
    layer.add(single(1));
    for (uint32_t i = 0; i < 6; ++i) {
      layer.add(flat);
      require(layer.answer().rung == Rung::Single && layer.answer().albedoSlot == 1, "steady: a layer without weight keeps the paint");
    }
    for (uint32_t i = 0; i < 6; ++i) {
      layer.add(flat);
    }
    require(layer.answer().rung == Rung::Untextured, "steady: four in five without a colour change it");
  }

  void testFlatReading() {
    // A surface lost in fog reads as one flat colour. That is no answer, and the next surface's colour is.
    Answer flat;
    flat.rung = Rung::Untextured;
    Scheduler fog;
    Scheduler::Outcome outcome = fog.finished(1, 0, 10, 0, flat);
    require(outcome.held && outcome.change == Scheduler::Change::None && !fog.hasAnswer(1), "flat: one reading is no answer");
    outcome = fog.finished(1, 40, 11, 0, single(2));
    require(!outcome.held && outcome.answer.albedoSlot == 2, "flat: a colour elsewhere answers");
    // A surface that really has no texture: a second surface, or the same one later, confirms it.
    Scheduler two;
    two.finished(1, 0, 10, 0, flat);
    require(two.finished(1, 20, 11, 0, flat).answer.rung == Rung::Untextured && two.hasAnswer(1), "flat: a second surface agrees");
    Scheduler one;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    std::vector<uint32_t> measured;
    for (uint32_t frame = 0; frame < 1000 && !one.hasAnswer(1); ++frame) {
      if (one.request(request(1, 10, frame), settings).stage == 1) {
        measured.push_back(frame);
        one.finished(1, frame, 10, 10, flat);
      }
      one.endFrame(frame, settings);
    }
    require(one.hasAnswer(1) && measured.size() == 2 && measured[1] - measured[0] <= Scheduler::kConfirmAnyFrames + 2,
            "flat: a key's only surface is read twice, some time apart");
    // Nor does one flat reading take the texture from an answered key or texture set.
    Scheduler answered;
    answered.finished(1, 0, 10, 0, single(2));
    require(answered.finished(1, 200, 10, 0, flat).answer.albedoSlot == 2, "flat: an answered key keeps its texture");
    SteadyAnswer set;
    set.add(flat);
    require(set.answer().rung == Rung::Unknown, "flat: no answer for a texture set either");
    set.add(single(2));
    set.add(flat);
    require(set.answer().albedoSlot == 2, "flat: an answered texture set keeps its texture");
  }

  void testScheduleViewRetry() {
    // A key that covered nothing kHiddenAfter times waits for kHiddenWait frames, unless the view changes.
    for (const bool moved : { false, true }) {
      Scheduler scheduler;
      const Scheduler::Settings settings = scheduleSettings(2, 0);
      uint32_t frame = 0;
      uint32_t empties = 0;
      for (; frame < 2000 && empties < Scheduler::kHiddenAfter; ++frame) {
        if (scheduler.request(request(1, 10, frame), settings).stage == 1) {
          scheduler.failed(1, frame, 10, 0, Failure::Empty);
          ++empties;
        }
        scheduler.endFrame(frame, settings);
      }
      require(empties == Scheduler::kHiddenAfter && scheduler.hidden() == 1, "view: hidden");
      // The same surface, which the key avoids, in a new view or the old one.
      uint32_t granted = 0;
      for (const uint32_t end = frame + 40; frame < end && granted == 0; ++frame) {
        Scheduler::Request r = request(1, 10, frame);
        r.view = moved ? 1 : 0;
        granted = scheduler.request(r, settings).stage;
        scheduler.endFrame(frame, settings);
      }
      require(moved ? granted == 1 : granted == 0, moved ? "view: a new view tries again" : "view: the same view waits");
    }
    // Past the window's empty stages, each view change gives a few stages, and a key with one surface no more than two.
    for (const uint32_t surfaces : { 1u, 7u }) {
      Scheduler scheduler;
      const Scheduler::Settings settings = scheduleSettings(2, 0);
      uint32_t view = 0;
      uint32_t grants = 0;
      for (uint32_t frame = 0; frame < 500; ++frame) {
        for (uint32_t i = 0; i < surfaces; ++i) {
          Scheduler::Request r = request(1, 1000 + i, frame);
          r.view = view;
          if (scheduler.request(r, settings).stage == 1) {
            ++grants;
            scheduler.failed(1, frame, r.surface, 0, Failure::Empty);
          }
        }
        scheduler.endFrame(frame, settings);
        view += frame % 50 == 49 ? 1 : 0;
      }
      const uint32_t perView = surfaces == 1 ? 2 : Scheduler::kEmptyPerView;
      require(grants <= Scheduler::kEmptyPerWindow + 10 * perView, "view: few stages per view past the window's empty stages");
    }
  }

  // Frames until a key is answered whose surfaces are drawn in order, with only the last one in view and only after its
  // first tries found nothing, while the player looks around every viewFrames frames. 0 for never.
  uint32_t framesToVisibleSurface(uint32_t surfaces, uint32_t viewFrames, uint32_t lookFrames, uint32_t frames) {
    Scheduler scheduler;
    Scheduler::Settings settings = scheduleSettings(2, 0);
    const uint32_t comesIntoView = 300;
    for (uint32_t frame = 0; frame < frames; ++frame) {
      for (uint32_t i = 0; i < surfaces; ++i) {
        Scheduler::Request r = request(1, 100 + i, frame);
        r.quickRetry = true;
        r.view = std::min(frame, lookFrames) / viewFrames;
        if (scheduler.request(r, settings).stage == 1) {
          if (i + 1 == surfaces && frame >= comesIntoView) {
            return frame;
          }
          scheduler.failed(1, frame, r.surface, 0, Failure::Empty);
        }
      }
      scheduler.endFrame(frame, settings);
    }
    return 0;
  }

  void testScheduleEverySurfaceGetsATurn() {
    // A surface in view is measured however many surfaces of its key are drawn before it off screen.
    for (const uint32_t surfaces : { 2u, 3u, 6u, 20u, 40u }) {
      const uint32_t found = framesToVisibleSurface(surfaces, 20, 100000, 6000);
      std::printf("  %u surfaces, looking around: measured at frame %u\n", surfaces, found);
      require(found != 0, "turns: the surface in view is measured while the player looks around");
    }
    // Standing still after the last look, a view tries a few surfaces, not only one.
    require(framesToVisibleSurface(4, 20, 320, 900) != 0, "turns: the surface in view is measured after the last look");
  }

  void testScheduleStage2ZoomRestartsStage1() {
    // Stage 1 unzoomed and valid, then stage 2 covers too little: the next stage is stage 1, zoomed, on the same surface.
    Scheduler scheduler;
    const Scheduler::Settings settings = scheduleSettings(2, 0);
    uint32_t frame = 0;
    require(grantOn(scheduler, settings, 1, 10, frame, 10) == 1, "stage 2 zoom: stage 1");
    scheduler.stage1Done(1, frame, 10, 10, 1, {});
    scheduler.endFrame(frame++, settings);
    require(grantOn(scheduler, settings, 1, 10, frame, 10) == 2, "stage 2 zoom: stage 2");
    ZoomBoxes boxes;
    boxes.store(1, 10, { 0.4f, 0.4f, 0.5f, 0.5f }, frame);
    scheduler.zoom(1, frame, 10);
    scheduler.endFrame(frame++, settings);
    const uint32_t start = frame;
    require(grantOn(scheduler, settings, 1, 11, frame, 3) == 0, "stage 2 zoom: not on another surface");
    frame = start;
    require(grantOn(scheduler, settings, 1, 10, frame, 3) == 1, "stage 2 zoom: stage 1 again on the same surface");
    ZoomBoxes::Box box {};
    require(boxes.use(1, 10, frame, box) && box[0] == 0.4f, "stage 2 zoom: stage 1 is zoomed");
  }

  void testVotesStrong() {
    // Strong votes decide the albedo when there are any, even against more normal votes.
    Votes votes;
    for (uint64_t s = 0; s < 6; ++s) {
      votes.add(s, single(3));
    }
    Answer strong = single(1);
    strong.strong = true;
    votes.add(10, strong);
    votes.add(11, strong);
    require(votes.answer().albedoSlot == 1 && votes.strongSurfaces() == 2, "strong: strong votes decide");
    Votes normal;
    for (uint64_t s = 0; s < 3; ++s) {
      normal.add(s, single(3));
    }
    normal.add(10, single(1));
    require(normal.answer().albedoSlot == 3, "strong: otherwise the normal votes decide");
  }

  void testVotesCompositeUnion() {
    // A composite's members are every slot that won anywhere, not only those past the fifth.
    Votes votes;
    for (uint64_t s = 0; s < 10; ++s) {
      Answer a = single(s < 7 ? 0 : s < 9 ? 4 : 5);
      a.respondingSlots = (1u << 0) | (s >= 5 ? (1u << 4) | (1u << 5) : 0u);
      votes.add(s, a);
    }
    const Answer answer = votes.answer();
    require(answer.rung == Rung::Composite && answer.memberSlots == ((1u << 0) | (1u << 4) | (1u << 5)),
            "union: the layer that won once is a member");
  }

  void testScheduleAmbiguous() {
    // An ambiguous measurement counts but does not vote: the key stays without an answer and is listed.
    Scheduler scheduler;
    Answer ambiguous;
    ambiguous.ambiguous = true;
    const Scheduler::Outcome outcome = scheduler.finished(1, 0, 10, 0, ambiguous);
    require(outcome.change == Scheduler::Change::None && !scheduler.hasAnswer(1), "ambiguous: no answer");
    require(scheduler.ambiguousKeys() == std::vector<uint64_t> { 1 }, "ambiguous: listed");
    Answer clear = single(2);
    clear.strong = true;
    scheduler.finished(1, 40, 11, 0, clear);
    require(scheduler.hasAnswer(1) && scheduler.ambiguousKeys().empty(), "ambiguous: a clear measurement answers");
  }

  void testScheduleAmbiguousElsewhere() {
    // A key whose first surface reads ambiguous looks at its other surfaces, so every order of the draws reaches the one
    // that answers, and the answer is the same.
    const std::vector<std::vector<uint64_t>> orders = { { 10, 11, 12 }, { 12, 10, 11 }, { 11, 12, 10 } };
    for (const std::vector<uint64_t>& order : orders) {
      Scheduler scheduler;
      const Scheduler::Settings settings = scheduleSettings(2, 0);
      std::vector<uint64_t> measured;
      Answer answer;
      for (uint32_t frame = 0; frame < 400 && !scheduler.hasAnswer(1); ++frame) {
        for (uint64_t surface : order) {
          if (scheduler.request(request(1, surface, frame), settings).stage == 1) {
            Answer reading = single(2);
            reading.ambiguous = surface == 10;
            reading.rung = reading.ambiguous ? Rung::Unknown : Rung::Single;
            measured.push_back(surface);
            answer = scheduler.finished(1, frame, surface, surface, reading).answer;
          }
        }
        scheduler.endFrame(frame, settings);
      }
      require(scheduler.hasAnswer(1) && answer.albedoSlot == 2, "ambiguous elsewhere: answered");
      require(measured.size() <= 3 && measured.back() != 10, "ambiguous elsewhere: each surface once");
    }
  }

  void testScheduleAgreement() {
    Answer unclear;
    unclear.ambiguous = true;
    Answer weak = single(3);
    weak.strong = false;
    Answer strong = single(2);
    strong.strong = true;

    // A weak vote beside an unclear surface waits for a second surface, and the same surface again is not one.
    Scheduler weakly;
    weakly.finished(1, 0, 10, 0, unclear);
    Scheduler::Outcome outcome = weakly.finished(1, 40, 11, 0, weak);
    require(outcome.held && outcome.change == Scheduler::Change::None && !weakly.hasAnswer(1), "agreement: one weak vote is no answer");
    require(weakly.finished(1, 80, 11, 0, weak).held, "agreement: the same surface twice is one vote");
    outcome = weakly.finished(1, 120, 12, 0, weak);
    require(!outcome.held && outcome.change == Scheduler::Change::Answer && outcome.answer.albedoSlot == 3, "agreement: two weak votes answer");

    // A strong vote answers beside one unclear surface, and needs a second one once three surfaces were measured.
    Scheduler early;
    early.finished(1, 0, 10, 0, unclear);
    require(early.finished(1, 40, 11, 0, strong).answer.albedoSlot == 2 && early.hasAnswer(1), "agreement: a strong vote after one unclear surface");
    Scheduler late;
    late.finished(1, 0, 10, 0, unclear);
    late.finished(1, 40, 11, 0, weak);
    require(late.finished(1, 80, 12, 0, strong).held, "agreement: one strong vote of three surfaces is no answer");
    outcome = late.finished(1, 120, 13, 0, strong);
    require(!outcome.held && outcome.answer.albedoSlot == 2, "agreement: the strong votes decide over the weak one");

    // Without an unclear surface one weak vote is enough.
    Scheduler clear;
    require(clear.finished(1, 0, 10, 0, weak).change == Scheduler::Change::Answer, "agreement: a clear key answers at once");
  }

  void testSignedFormats() {
    for (uint32_t format : { 60u, 61u, 62u, 63u, 64u, 67u, 110u, 117u }) {
      require(isSignedFormat(format), "signed: excluded");
    }
    for (uint32_t format : { 21u, 50u, 51u, 0x31545844u /* DXT1 */, 0x35545844u /* DXT5 */ }) {
      require(!isSignedFormat(format), "signed: colour formats stay");
    }
  }

  void testAverageColour() {
    constexpr uint32_t kA8R8G8B8 = 21, kDxt1 = 0x31545844u, kDxt5 = 0x35545844u;
    const auto close = [](float a, float b) { return std::abs(a - b) < 0.005f; };
    // Two rows of two texels, stored blue first, with 4 bytes of padding per row: an even brown.
    const uint8_t brown[] = { 51, 102, 204, 255, 51, 102, 204, 0, 9, 9, 9, 9, 51, 102, 204, 255, 51, 102, 204, 0 };
    AverageColour average = averageColour(brown, sizeof(brown), 2, 2, 12, kA8R8G8B8);
    require(average.valid && close(average.colour[0], 0.8f) && close(average.colour[1], 0.4f) && close(average.colour[2], 0.2f) && close(average.spread, 0.f),
            "average: stored colours in red, green, blue order, without the padding");
    require(!averageColour(brown, sizeof(brown) - 1, 2, 2, 12, kA8R8G8B8).valid, "average: data that is too short is not read");
    require(!averageColour(brown, sizeof(brown), 2, 2, 4, kA8R8G8B8).valid, "average: a pitch shorter than a row is refused");
    require(!averageColour(brown, sizeof(brown), 2, 2, 12, 50u).valid, "average: other formats are refused");
    require(!averageColour(nullptr, 64, 2, 2, 12, kA8R8G8B8).valid, "average: no data, no average");

    // DXT1 from pure red to black in four colours: one row of each entry gives 1, 0, 2/3 and 1/3.
    const uint8_t red[] = { 0x00, 0xf8, 0x00, 0x00, 0x00, 0x55, 0xaa, 0xff };
    average = averageColour(red, sizeof(red), 4, 4, 8, kDxt1);
    require(average.valid && close(average.colour[0], 0.5f) && close(average.colour[1], 0.f), "average: a DXT1 block");
    average = averageColour(red, sizeof(red), 4, 1, 8, kDxt1);
    require(close(average.colour[0], 1.f), "average: texels outside the level are left out");
    // The ends swapped: three colours and black, so the rows give 0, 1, 1/2 and 0.
    const uint8_t swapped[] = { 0x00, 0x00, 0x00, 0xf8, 0x00, 0x55, 0xaa, 0xff };
    average = averageColour(swapped, sizeof(swapped), 4, 4, 8, kDxt1);
    require(close(average.colour[0], 0.375f), "average: a DXT1 block with a clear entry");
    // DXT5 keeps its colours behind 8 bytes of alpha and always has four of them.
    uint8_t dxt5[16] = { 7, 7, 7, 7, 7, 7, 7, 7 };
    std::copy(std::begin(swapped), std::end(swapped), dxt5 + 8);
    average = averageColour(dxt5, sizeof(dxt5), 4, 4, 16, kDxt5);
    require(close(average.colour[0], 0.5f), "average: a DXT5 block");

    // A mask: half white, half black.
    const uint8_t mask[] = { 255, 255, 255, 255, 0, 0, 0, 255 };
    average = averageColour(mask, sizeof(mask), 2, 1, 8, kA8R8G8B8);
    require(close(average.colour[0], 0.5f) && close(average.spread, 0.5f), "average: a mask spreads widely");
  }

  void testAlphaShares() {
    constexpr uint32_t kA8R8G8B8 = 21, kX8R8G8B8 = 22, kA1R5G5B5 = 25, kA4R4G4B4 = 26;
    constexpr uint32_t kDxt1 = 0x31545844u, kDxt3 = 0x33545844u, kDxt5 = 0x35545844u;
    const auto close = [](float a, float b) { return std::abs(a - b) < 0.005f; };
    const auto softAlphaShare = [](const uint8_t* pData, size_t size, uint32_t width, uint32_t height, uint32_t rowPitch, uint32_t format) {
      return alphaShares(pData, size, width, height, rowPitch, format).soft;
    };
    // Four texels: clear, half, solid, solid.
    const uint8_t leaf[] = { 0, 0, 0, 0, 0, 0, 0, 128, 0, 0, 0, 255, 0, 0, 0, 240 };
    require(close(softAlphaShare(leaf, sizeof(leaf), 4, 1, 16, kA8R8G8B8), 1.f / 3.f), "soft alpha: clear texels do not count");
    require(softAlphaShare(leaf, sizeof(leaf), 4, 1, 16, kX8R8G8B8) == 1.f, "soft alpha: a format without alpha is no cutout");
    require(softAlphaShare(leaf, sizeof(leaf) - 1, 4, 1, 16, kA8R8G8B8) == 1.f, "soft alpha: data that is too short is not read");
    require(softAlphaShare(leaf, sizeof(leaf), 1, 1, 16, kA8R8G8B8) == 1.f, "soft alpha: nothing visible is no cutout");
    require(close(alphaShares(leaf, sizeof(leaf), 4, 1, 16, kA8R8G8B8).clear, 0.25f), "clear alpha: one texel of four");
    require(alphaShares(leaf, sizeof(leaf), 4, 1, 16, kX8R8G8B8).clear == 0.f, "clear alpha: a format without alpha has none");
    // DXT1 with the smaller end first: index 3 is clear. Four texels have it.
    uint8_t dxt1[8] = { 0x00, 0x00, 0x00, 0xf8, 0xff, 0x00, 0x55, 0xaa };
    require(softAlphaShare(dxt1, sizeof(dxt1), 4, 4, 8, kDxt1) == 0.f, "soft alpha: one bit has nothing in between");
    require(close(alphaShares(dxt1, sizeof(dxt1), 4, 4, 8, kDxt1).clear, 0.25f), "clear alpha: a DXT1 block with a clear value");
    std::swap(dxt1[1], dxt1[3]);
    require(alphaShares(dxt1, sizeof(dxt1), 4, 4, 8, kDxt1).clear == 0.f, "clear alpha: a DXT1 block with four colours");
    const uint8_t oneBit[] = { 0, 0x80, 0, 0x7f, 0, 0x00, 0, 0xff };
    require(close(alphaShares(oneBit, sizeof(oneBit), 4, 1, 8, kA1R5G5B5).clear, 0.5f), "clear alpha: one bit per texel");
    const uint8_t fourBits[] = { 0, 0xf0, 0, 0x70, 0, 0x00, 0, 0xf0 };
    require(close(softAlphaShare(fourBits, sizeof(fourBits), 4, 1, 8, kA4R4G4B4), 1.f / 3.f), "soft alpha: four bits");
    // DXT3: eight texels solid, four half, four clear.
    const uint8_t dxt3[16] = { 0xff, 0xff, 0xff, 0xff, 0x77, 0x77, 0x00, 0x00 };
    require(close(softAlphaShare(dxt3, sizeof(dxt3), 4, 4, 16, kDxt3), 1.f / 3.f), "soft alpha: a DXT3 block");
    // DXT5 with the ends 0 and 200: indices 6 and 7 are the fixed values 0 and 255, index 3 is 80.
    const auto dxt5 = [](uint8_t a, uint8_t b, uint32_t index, uint32_t others) {
      std::array<uint8_t, 16> block {};
      block[0] = a;
      block[1] = b;
      uint64_t bits = 0;
      for (uint32_t i = 0; i < 16; ++i) {
        bits |= uint64_t(i < 4 ? index : others) << (3 * i);
      }
      for (uint32_t i = 0; i < 6; ++i) {
        block[2 + i] = uint8_t(bits >> (8 * i));
      }
      return block;
    };
    auto block = dxt5(0, 200, 3, 7);
    require(close(softAlphaShare(block.data(), block.size(), 4, 4, 16, kDxt5), 0.25f), "soft alpha: a DXT5 block with fixed ends");
    block = dxt5(0, 200, 7, 6);
    require(softAlphaShare(block.data(), block.size(), 4, 4, 16, kDxt5) == 0.f, "soft alpha: the fixed values are clear and solid");
    // With the larger end first there are six values in between: index 2 is 6/7 of the way to 255, which counts as half.
    block = dxt5(255, 0, 2, 0);
    require(close(softAlphaShare(block.data(), block.size(), 4, 4, 16, kDxt5), 0.25f), "soft alpha: a DXT5 block with eight values");
    // A blended cut-out keeps the area the blend covered. A hard outline is cut at one half, thin twigs lower.
    AlphaShares hard;
    hard.levels[0] = 100;
    hard.levels[16] = 10;
    hard.levels[31] = 100;
    require(solidAlpha(hard, 50) >= 128 && solidAlpha(hard, 50) < 140, "solid alpha: a hard outline is cut near one half");
    AlphaShares twig;
    twig.levels[0] = 1000;
    for (uint32_t level = 4; level < 20; ++level) {
      twig.levels[level] = 100;
    }
    const uint32_t cut = solidAlpha(twig, 50);
    require(cut > 85 && cut < 120, "solid alpha: thin twigs lost most of their area");
    require(solidAlpha(AlphaShares(), 50) == 128, "solid alpha: a texture that was not read is cut at one half");
    require(solidAlpha(twig, 250) == 128, "solid alpha: a test above every texel");
    require(solidAlpha(alphaShares(leaf, sizeof(leaf), 4, 1, 16, kA8R8G8B8), 0) >= 128, "solid alpha: the levels of a texture");

    // A large pane, of which 32 by 32 blocks are read.
    std::vector<uint8_t> pane(size_t(256) * 256, 0);
    for (size_t i = 0; i < pane.size(); i += 16) {
      pane[i] = pane[i + 1] = 100;
    }
    require(softAlphaShare(pane.data(), pane.size(), 256, 256, 1024, kDxt5) == 1.f, "soft alpha: a pane is soft everywhere");
  }

  struct Case {
    const char* name;
    void (*run)();
  };

  void testVotesLayered() {
    // A colour slot that responds on some surfaces and is silent on others shows layers, even when one slot wins
    // everywhere. A slot that responds everywhere does not.
    Votes steady;
    for (uint64_t s = 0; s < 6; ++s) {
      Answer a = single(1);
      a.respondingSlots = (1u << 1) | (1u << 3);
      a.colourSlots = 1u << 1;
      steady.add(s, a);
    }
    require(!steady.layered() && steady.colourSlots() == (1u << 1), "layered: a steady colour slot is no layer");
    Votes painted;
    for (uint64_t s = 0; s < 6; ++s) {
      Answer a = single(2);
      a.respondingSlots = (1u << 2) | (s < 3 ? (1u << 4) : 0u);
      a.colourSlots = (1u << 2) | (s < 3 ? (1u << 4) : 0u);
      painted.add(s, a);
    }
    require(painted.layered() && painted.colourSlots() == ((1u << 2) | (1u << 4)), "layered: a coming and going colour slot");
    // Tone and data slots never count: only colour slots are forced or judged.
    Votes toned;
    for (uint64_t s = 0; s < 6; ++s) {
      Answer a = single(0);
      a.respondingSlots = 1u | (s < 3 ? (1u << 5) : 0u);
      a.colourSlots = 1u;
      toned.add(s, a);
    }
    require(!toned.layered(), "layered: a coming and going tone slot is no layer");
    // A mix of layers that never falls silent shows in the colour slots' shares, also from measurements that do not
    // vote. Shares that stay within the spread do not.
    const auto mixed = [](float share) {
      Answer a = single(1);
      a.respondingSlots = 1u | (1u << 1);
      a.colourSlots = 1u | (1u << 1);
      a.colourShares[0] = share;
      a.colourShares[1] = 1.f - share;
      a.sharedSlots = 1u | (1u << 1);
      return a;
    };
    Votes road;
    const float roadShares[] = { 0.19f, 0.24f, 0.29f };
    for (uint64_t s = 0; s < 3; ++s) {
      road.add(s, mixed(roadShares[s]));
      road.addShares(mixed(roadShares[s]));
    }
    require(!road.layered(), "layered: shares within the spread are no layers");
    Answer ambiguous = mixed(0.62f);
    ambiguous.rung = Rung::Unknown;
    ambiguous.ambiguous = true;
    road.addShares(ambiguous);
    require(road.layered(), "layered: a share that moves by more than the spread shows layers");
    // A slot measured as data, tone, cut or blend on any surface stays real, also where it read as none.
    Votes masked;
    for (uint64_t s = 0; s < 4; ++s) {
      Answer a = single(2);
      a.realSlots = s == 1 ? (1u << 0) : 0u;
      masked.add(s, a);
    }
    require(masked.realSlots() == 1u, "real slots: the union over surfaces");
    // A slot measured as colour on one colour surface is forced, also where another surface read it as tone; a cut or
    // blend slot stays real even where it read as colour.
    Votes layers;
    for (uint64_t s = 0; s < 3; ++s) {
      Answer a = single(2);
      a.colourSlots = s == 0 ? (1u << 3) | (1u << 2) : (1u << 2);
      a.realSlots = s == 1 ? (1u << 3) | (1u << 5) : 0u;
      a.shapeSlots = s == 2 ? (1u << 2) : 0u;
      layers.add(s, a);
    }
    require(layers.realSlots() == ((1u << 5) | (1u << 2)), "real slots: colour elsewhere is forced, cut or blend stays real");
    require(painted.respondedSlots() == ((1u << 2) | (1u << 4)), "responded slots: the union over colour surfaces");
  }

  bool closeTo(float a, float b) {
    return std::abs(a - b) < 1e-6f;
  }

  void testGroundResolve() {
    using namespace dxvk::ground_ratio;
    // One colour texture and no light: the plain pass is the texture, white gives 1 and black 0, so the resolve writes
    // exactly the plain pass.
    const std::array<float, 3> white { 1.f, 1.f, 1.f };
    const std::array<float, 3> black { 0.f, 0.f, 0.f };
    const std::array<float, 4> dst { 0.2f, 0.4f, 0.6f, 1.f };
    Blend opaque;
    const std::array<float, 4> texel { 0.25f, 0.5f, 0.75f, 0.3f };
    const std::array<float, 4> o = resolveTexel(texel, white, black, opaque, dst);
    require(closeTo(o[0], 0.25f) && closeTo(o[1], 0.5f) && closeTo(o[2], 0.75f) && closeTo(o[3], 1.f), "resolve: opaque is the plain pass");
    // A premultiplied pass (ONE, INVSRCALPHA): the shader writes colour times alpha, and white answers with alpha.
    Blend premultiplied;
    premultiplied.enabled = true;
    premultiplied.srcColor = Factor::One;
    premultiplied.dstColor = Factor::InvSrcAlpha;
    premultiplied.srcAlpha = Factor::One;
    premultiplied.dstAlpha = Factor::InvSrcAlpha;
    const float alpha = 0.4f;
    const std::array<float, 4> plainPre { 0.25f * alpha, 0.5f * alpha, 0.75f * alpha, alpha };
    const std::array<float, 3> whitePre { alpha, alpha, alpha };
    const std::array<float, 4> p = resolveTexel(plainPre, whitePre, black, premultiplied, dst);
    for (uint32_t c = 0; c < 3; ++c) {
      require(closeTo(p[c], plainPre[c] + dst[c] * (1.f - alpha)), "resolve: premultiplied blends as the plain pass");
    }
    // A standard alpha pass (SRCALPHA, INVSRCALPHA) writes the ratio, which the blend multiplies by alpha.
    Blend standard = premultiplied;
    standard.srcColor = Factor::SrcAlpha;
    const std::array<float, 4> s = resolveTexel(texel, white, black, standard, dst);
    for (uint32_t c = 0; c < 3; ++c) {
      require(closeTo(s[c], texel[c] * texel[3] + dst[c] * (1.f - texel[3])), "resolve: standard alpha blends as the plain pass");
    }
    // Light times colour divides out: plain = light * colour + ambient, white = light + ambient, black = ambient.
    const std::array<float, 4> lit { 0.5f * 0.6f + 0.1f, 0.5f * 0.2f + 0.1f, 0.1f, 1.f };
    const std::array<float, 3> litWhite { 0.6f, 0.6f, 0.6f };
    const std::array<float, 3> litBlack { 0.1f, 0.1f, 0.1f };
    const std::array<float, 4> l = resolveTexel(lit, litWhite, litBlack, opaque, dst);
    require(closeTo(l[0], 0.6f) && closeTo(l[1], 0.2f) && closeTo(l[2], 0.f), "resolve: the lighting divides out");
    // Where the forced textures do not reach the colour, an opaque pass writes its plain colour and a blended one keeps
    // the cascade.
    const std::array<float, 4> z = resolveTexel(texel, black, black, opaque, dst);
    require(closeTo(z[0], texel[0]) && closeTo(z[1], texel[1]) && closeTo(z[2], texel[2]) && z[3] == 1.f,
            "resolve: an opaque pass without response writes its plain colour, never black");
    // Without light the plain colour is dark whatever the paint is: the last good paint stays, and only a texel that
    // never had any takes the dark colour. A texture that is black itself still answers to white and is written.
    const std::array<float, 4> unlit { 0.002f, 0.001f, 0.f, 1.f };
    require(resolveTexel(unlit, black, black, opaque, dst) == dst, "resolve: a draw without light keeps the last good paint");
    const std::array<float, 4> never = resolveTexel(unlit, black, black, opaque, { 0.f, 0.f, 0.f, 0.f });
    require(closeTo(never[0], 0.002f) && never[3] == 1.f, "resolve: without earlier paint the dark colour is all there is");
    // Fog that the pixel shader adds still colours a pass without light. Where the shader shows its paints, that colour is
    // no paint either; without such a proof it may be the draw's own colour.
    const std::array<float, 4> fogOnly { 0.18f, 0.07f, 0.02f, 1.f };
    const std::array<float, 3> fogOnlyForced { 0.18f, 0.07f, 0.02f };
    Blend shown = opaque;
    shown.paintsShown = true;
    require(resolveTexel(fogOnly, fogOnlyForced, fogOnlyForced, shown, dst) == dst, "resolve: fog alone does not replace the last good paint");
    require(closeTo(resolveTexel(fogOnly, fogOnlyForced, fogOnlyForced, opaque, dst)[0], 0.18f), "resolve: a colour of unknown origin is written");
    require(closeTo(resolveTexel(fogOnly, fogOnlyForced, fogOnlyForced, shown, { 0.f, 0.f, 0.f, 0.f })[0], 0.18f),
            "resolve: without earlier paint the fog colour is all there is");
    require(closeTo(resolveTexel(texel, white, black, shown, dst)[0], resolveTexel(texel, white, black, opaque, dst)[0]),
            "resolve: a pass that responds is written whether its paints are shown or not");
    const std::array<float, 4> blackPaint = resolveTexel({ 0.f, 0.f, 0.f, 1.f }, white, black, opaque, dst);
    require(blackPaint[0] == 0.f && blackPaint[1] == 0.f && blackPaint[3] == 1.f, "resolve: black paint in light is black paint");
    // Any light gives the same paint, so the hour does not matter.
    for (const float light : { 1.f, 0.1f, 0.01f }) {
      const std::array<float, 4> hour = resolveTexel({ 0.3f * light, 0.6f * light, 0.1f * light, 1.f }, { light, light, light }, black, opaque, dst);
      require(closeTo(hour[0], 0.3f) && closeTo(hour[1], 0.6f) && closeTo(hour[2], 0.1f), "resolve: the paint does not depend on the light");
    }
    const std::array<float, 4> kept = resolveTexel(plainPre, black, black, premultiplied, dst);
    require(kept == dst, "resolve: a blended pass without response keeps the cascade");
    // The write mask keeps the cascade's channels the draw does not write.
    Blend masked = standard;
    masked.writeMask = 0x7;
    const std::array<float, 4> m = resolveTexel(texel, white, black, masked, dst);
    require(m[3] == dst[3], "resolve: alpha kept outside the write mask");
    // A draw that samples with sRGB decode is linear: the cascade stores the ratio gamma-encoded, and a blended pass over
    // it blends the decoded colour, so decoding the result gives linear blending.
    Blend linearOpaque;
    linearOpaque.srgb = true;
    const std::array<float, 4> e = resolveTexel(texel, white, black, linearOpaque, dst);
    for (uint32_t c = 0; c < 3; ++c) {
      require(closeTo(e[c], std::pow(texel[c], 1.f / kCascadeGamma)), "resolve: a linear draw stores the encoded ratio");
    }
    require(e[3] == 1.f, "resolve: alpha is never encoded");
    Blend linearPremultiplied = premultiplied;
    linearPremultiplied.srgb = true;
    const std::array<float, 4> lb = resolveTexel(plainPre, whitePre, black, linearPremultiplied, e);
    for (uint32_t c = 0; c < 3; ++c) {
      const float linearBlend = plainPre[c] + texel[c] * (1.f - alpha);
      require(std::abs(std::pow(lb[c], kCascadeGamma) - linearBlend) < 1e-5f, "resolve: a linear blend over an encoded texel");
    }
  }

  void testGroundLevelShift() {
    // A level that moves by whole texels carries its paint along, so ground first seen in the dark after a step keeps it.
    using namespace dxvk::ground_ratio;
    const LevelPlace from { 100.0, 200.0, 64.0 };
    LevelShift shift;
    require(levelShift(from, from, 1024, 1024, shift) && shift.x == 0 && shift.y == 0, "level: same place");
    require(levelShift(from, { 116.0, 200.0, 64.0 }, 1024, 1024, shift) && shift.x == -128 && shift.y == 0, "level: moved right");
    require(levelShift(from, { 100.0, 216.0, 64.0 }, 1024, 1024, shift) && shift.x == 0 && shift.y == 128, "level: moved forward");
    // The same world point before and after, as footprint places it.
    const auto texel = [](const LevelPlace& level, double right, double forward) {
      return std::pair<double, double> { (right - level.right + level.halfWidth) / (2.0 * level.halfWidth) * 1024.0,
                                         (level.forward + level.halfWidth - forward) / (2.0 * level.halfWidth) * 1024.0 };
    };
    const LevelPlace to { 84.0, 232.0, 64.0 };
    require(levelShift(from, to, 1024, 1024, shift), "level: moved both ways");
    const auto before = texel(from, 90.0, 220.0);
    const auto after = texel(to, 90.0, 220.0);
    require(after.first - before.first == shift.x && after.second - before.second == shift.y, "level: a world point keeps its paint");
    require(!levelShift(from, { 100.03, 200.0, 64.0 }, 1024, 1024, shift), "level: not by part of a texel");
    require(!levelShift(from, { 100.0, 200.0, 80.0 }, 1024, 1024, shift), "level: not to another size");
    require(!levelShift(from, { 300.0, 200.0, 64.0 }, 1024, 1024, shift), "level: nothing in common");
    require(!levelShift(LevelPlace(), LevelPlace(), 1024, 1024, shift), "level: never baked");

    // A level of another size takes its paint along scaled, so a hill the frame does not draw into the bake keeps its colour.
    PaintMove move;
    require(paintResize(from, { 100.0, 200.0, 128.0 }, 1024, 1024, move), "resize: a wider level");
    require(move.from.x0 == 0 && move.from.y0 == 0 && move.from.x1 == 1024 && move.from.y1 == 1024, "resize: takes all of the old one");
    require(move.to.x0 == 256 && move.to.y0 == 256 && move.to.x1 == 768 && move.to.y1 == 768, "resize: into its middle half");
    require(paintResize(from, { 100.0, 200.0, 32.0 }, 1024, 1024, move), "resize: a narrower level");
    require(move.from.x0 == 256 && move.from.x1 == 768 && move.to.x0 == 0 && move.to.x1 == 1024, "resize: takes the middle half");
    const LevelPlace wider { 116.0, 232.0, 80.0 };
    require(paintResize(from, wider, 1024, 1024, move), "resize: moved as well");
    const auto oldPoint = texel(from, 100.0, 216.0);
    const auto newPoint = texel(wider, 100.0, 216.0);
    const double carriedX = move.to.x0 + (oldPoint.first - move.from.x0) * (move.to.x1 - move.to.x0) / (move.from.x1 - move.from.x0);
    const double carriedY = move.to.y0 + (oldPoint.second - move.from.y0) * (move.to.y1 - move.to.y0) / (move.from.y1 - move.from.y0);
    require(std::abs(carriedX - newPoint.first) <= 1.0 && std::abs(carriedY - newPoint.second) <= 1.0, "resize: a world point keeps its paint");
    require(!paintResize(LevelPlace(), wider, 1024, 1024, move), "resize: never baked");
    require(!paintResize(from, { 300.0, 200.0, 64.0 }, 1024, 1024, move), "resize: nothing in common");
  }

  void testGroundDepth() {
    // Top down, a smaller key is higher. Less-equal keeps the higher surface; equal takes passes over the same mesh within
    // the tolerance; a blended pass never lands on an empty texel; only depth-writing passes change the stored key.
    using dxvk::ground_ratio::Depth;
    using dxvk::ground_ratio::resolveDepth;
    using dxvk::ground_ratio::kEmptyHeight;
    using dxvk::ground_ratio::kMaxHeight;
    using dxvk::ground_ratio::kHeightTolerance;
    Depth opaque;
    opaque.test = true;
    opaque.write = true;
    opaque.op = 3;
    auto r = resolveDepth(opaque, false, 0.4f, kEmptyHeight);
    require(r.passes && r.stored == 0.4f, "depth: first opaque surface writes");
    r = resolveDepth(opaque, false, 0.5f, 0.4f);
    require(!r.passes && r.stored == 0.4f, "depth: a lower surface drawn later is hidden");
    r = resolveDepth(opaque, false, 0.3f, 0.4f);
    require(r.passes && r.stored == 0.3f, "depth: a higher surface drawn later wins");
    Depth overlay;
    overlay.test = true;
    overlay.op = 2;
    r = resolveDepth(overlay, true, 0.4f + 0.5f * kHeightTolerance, 0.4f);
    require(r.passes && r.stored == 0.4f, "depth: an equal overlay passes within the tolerance and writes nothing");
    r = resolveDepth(overlay, true, 0.45f, 0.4f);
    require(!r.passes, "depth: an equal overlay on another surface fails");
    Depth blended;
    r = resolveDepth(blended, true, 0.4f, kEmptyHeight);
    require(!r.passes, "depth: a blended pass over an empty texel is dropped");
    r = resolveDepth(opaque, false, 1.f, kEmptyHeight);
    require(r.passes && r.stored == kMaxHeight, "depth: a written key never reads as empty");
  }

  void testGroundTiles() {
    using namespace dxvk::ground_ratio;
    // An identity world-to-clip maps -1..1 to the whole cascade; a quarter of it lands in the top-left quadrant.
    const dxvk::Matrix4 identity;
    const Rect all = footprint(identity, dxvk::Vector3(-1.f, -1.f, 0.f), dxvk::Vector3(1.f, 1.f, 0.f), 4096);
    require(all.x0 == 0 && all.y0 == 0 && all.x1 == 4096 && all.y1 == 4096, "footprint: the whole cascade");
    const Rect corner = footprint(identity, dxvk::Vector3(-1.f, 0.5f, 0.f), dxvk::Vector3(-0.5f, 1.f, 0.f), 4096);
    require(corner.x0 == 0 && corner.y0 == 0 && corner.x1 == 1025 && corner.y1 == 1025, "footprint: clip y 1 is row 0, padded");
    require(tiles(all).size() == 16, "tiles: 4096 squared takes 16 tiles");
    const std::vector<dxvk::ground_ratio::Tile> split = tiles(corner);
    require(split.size() == 4 && split[3].originX == 1024 && split[3].covered.x1 == 1025, "tiles: a padded edge spills over");
    require(insideDepthRange(identity, dxvk::Vector3(-1.f, -1.f, 0.f), dxvk::Vector3(3.f, 1.f, 1.f)), "depth range: between the planes");
    require(!insideDepthRange(identity, dxvk::Vector3(-1.f, -1.f, 0.5f), dxvk::Vector3(1.f, 1.f, 1.5f)), "depth range: past the far plane");
    require(!insideDepthRange(identity, dxvk::Vector3(-1.f, -1.f, -0.5f), dxvk::Vector3(1.f, 1.f, 0.5f)), "depth range: past the near plane");
    const Rect outside = footprint(identity, dxvk::Vector3(2.f, 2.f, 0.f), dxvk::Vector3(3.f, 3.f, 0.f), 4096);
    require(outside.empty() && tiles(outside).empty(), "footprint: outside the cascade is empty");
  }

  void testGroundBands() {
    // A level that moved keeps the overlap of its old and new place and bakes the rest, split into disjoint rectangles.
    using namespace dxvk::ground_ratio;
    const auto area = [](const Rect& r) { return r.empty() ? int64_t(0) : int64_t(r.x1 - r.x0) * (r.y1 - r.y0); };
    const LevelShift shifts[] = { { 256, 0 }, { -256, 0 }, { 0, 256 }, { 0, -256 }, { 256, -128 }, { -100, 300 }, { 0, 0 } };
    for (const LevelShift& shift : shifts) {
      const Rect kept = keptTexels(shift, 2048, 2048);
      std::array<Rect, 2> band;
      const uint32_t count = uncoveredTexels(shift, 2048, 2048, band);
      int64_t total = area(kept);
      for (uint32_t i = 0; i < count; ++i) {
        total += area(band[i]);
        require(intersect(band[i], kept).empty(), "bands: the band misses the kept texels");
        for (uint32_t j = 0; j < i; ++j) {
          require(intersect(band[i], band[j]).empty(), "bands: the band's parts do not overlap");
        }
      }
      require(total == int64_t(2048) * 2048, "bands: kept texels and band cover the level");
    }
    const Rect kept = keptTexels({ 256, -128 }, 2048, 2048);
    require(kept.x0 == 256 && kept.x1 == 2048 && kept.y0 == 0 && kept.y1 == 1920, "bands: kept texels of a move right and up");
    std::array<Rect, 2> band;
    require(uncoveredTexels({ 0, 0 }, 2048, 2048, band) == 0, "bands: no move uncovers nothing");
    require(uncoveredTexels({ 4096, 0 }, 2048, 2048, band) == 1 && area(band[0]) == int64_t(2048) * 2048, "bands: a move past the level bakes it all");

    // Blocks are whole scratch tiles, at most four per side.
    const BlockGrid twoTiles = blockGrid(2048, 2048);
    require(twoTiles.size == kTileSize && twoTiles.count() == 4 && twoTiles.allBlocks() == 0xFu, "blocks: 2048 squared is 2 x 2 tiles");
    const BlockGrid eightK = blockGrid(8192, 8192);
    require(eightK.size == 2 * kTileSize && eightK.count() == 16, "blocks: 8192 squared is 4 x 4 blocks of 2 x 2 tiles");
    const BlockGrid odd = blockGrid(3000, 3000);
    require(odd.size == kTileSize && odd.count() == 9 && odd.block(8, 3000, 3000).x1 == 3000, "blocks: a partial last block");
    require(odd.blockOf(2048, 1024) == 5 && twoTiles.blockOf(1024, 0) == 1, "blocks: a tile's block");
    int64_t covered = 0;
    for (uint32_t b = 0; b < odd.count(); ++b) {
      covered += area(odd.block(b, 3000, 3000));
    }
    require(covered == int64_t(3000) * 3000, "blocks: the blocks cover the level");
  }

  void testGroundMoveMatchesFullBake() {
    // A level moved by one grid cell (1/8 of its width) in any direction: its paint carried along by paintMove, plus a
    // bake of only the band uncoveredTexels names, must equal a whole bake at the new place in every texel.
    using namespace dxvk::ground_ratio;
    constexpr int32_t kSize = 64;
    constexpr double kHalfWidth = 32.0;  // One texel per world unit.
    constexpr uint32_t kEmpty = 0xFFFFFFFFu;
    // The paint at a world texel; texel rows grow against the forward axis, as footprint places them.
    const auto paint = [](int64_t right, int64_t forward) { return uint32_t((right * 73856093) ^ (forward * 19349663)) & 0x7FFFFFFFu; };
    const auto bake = [&](const LevelPlace& place, int32_t x, int32_t y) {
      return paint(int64_t(place.right - kHalfWidth) + x, int64_t(place.forward + kHalfWidth) - 1 - y);
    };
    const LevelPlace from { 1000.0, -200.0, kHalfWidth };
    const double cell = kHalfWidth / 4.0;
    const double moves[][2] = { { cell, 0.0 }, { -cell, 0.0 }, { 0.0, cell }, { 0.0, -cell }, { cell, cell }, { -cell, cell },
                                { cell, -cell }, { -cell, -cell } };
    for (const auto& m : moves) {
      const LevelPlace to { from.right + m[0], from.forward + m[1], kHalfWidth };
      LevelShift shift;
      require(levelShift(from, to, kSize, kSize, shift), "move: a cell is whole texels");
      std::vector<uint32_t> level(size_t(kSize) * kSize, kEmpty);
      const PaintMove move = paintMove(shift, kSize, kSize);
      for (int32_t y = move.to.y0; y < move.to.y1; ++y) {
        for (int32_t x = move.to.x0; x < move.to.x1; ++x) {
          level[size_t(y) * kSize + x] = bake(from, x - move.to.x0 + move.from.x0, y - move.to.y0 + move.from.y0);
        }
      }
      std::array<Rect, 2> band;
      const uint32_t count = uncoveredTexels(shift, kSize, kSize, band);
      for (uint32_t r = 0; r < count; ++r) {
        for (int32_t y = band[r].y0; y < band[r].y1; ++y) {
          for (int32_t x = band[r].x0; x < band[r].x1; ++x) {
            require(level[size_t(y) * kSize + x] == kEmpty, "move: the band holds no carried paint");
            level[size_t(y) * kSize + x] = bake(to, x, y);
          }
        }
      }
      for (int32_t y = 0; y < kSize; ++y) {
        for (int32_t x = 0; x < kSize; ++x) {
          require(level[size_t(y) * kSize + x] == bake(to, x, y), "move: carried paint and band match a whole bake");
        }
      }
    }
  }
}

  void testHighlightMap() {
    // A wall: paint times light plus a highlight map times the highlight. Without light on its paint only the highlight
    // is left, and the highlight map would be the colour.
    const auto wall = [](float light) {
      Draw draw;
      draw.textures = { { 0.6f, 0.4f, 0.3f, 1.f }, { 0.5f, 0.5f, 0.5f, 1.f } };
      draw.shade = [light](const std::vector<Rgba>& t, bool) {
        return Output { light * t[0][0] + 0.2f * t[1][0], light * t[0][1] + 0.2f * t[1][1], light * t[0][2] + 0.2f * t[1][2] };
      };
      return draw;
    };
    const Result unlit = probe(wall(0.f));
    require(unlit.decision.rung == Rung::Single && unlit.decision.albedo == 1, "highlight: without the rule the map is the colour");
    Stage1Reading dark = unlit.stage1;
    demoteHighlights(dark, 2u);
    require(dark.status == Status::TooDark && dark.reading[1].role == Role::Data, "highlight: an unlit wall answers nothing");
    Stage1Reading lightWall = probe(wall(0.7f)).stage1;
    require(lightWall.colour.size() == 2, "highlight: both textures respond on a lit wall");
    demoteHighlights(lightWall, 2u);
    require(lightWall.status == Status::Valid && lightWall.colour.size() == 1 && lightWall.colour[0] == 0,
            "highlight: the paint is the colour of a lit wall");
    Stage1Reading untouched = probe(wall(0.f)).stage1;
    demoteHighlights(untouched, 1u);
    require(untouched.status == Status::Valid && untouched.colour.size() == 1, "highlight: a texture that did not respond changes nothing");
  }

namespace {
  // The second tries of rtx.materialProbe.measureSmallEmission.
  void testEmissionRetries() {
    using Turn = EmissionRetries::Turn;
    const ZoomBoxes::Box covered { 0.25f, 0.5f, 0.375f, 0.625f };
    ZoomBoxes::Box box { 0.f, 0.f, 1.f, 1.f };
    EmissionRetries retries;
    require(retries.turn(1, 10, box) == Turn::Normal, "emission retry: a new surface does not wait its normal turn");
    // Covered a little: zoomed in on the same surface, and not on another one.
    require(retries.lowCoverage(1, true, false, covered, 11), "emission retry: a small surface is not tried again");
    require(retries.turn(2, 12, box) == Turn::Normal && box[2] == 1.f, "emission retry: another surface takes the box");
    require(retries.turn(1, 12, box) == Turn::Zoomed && box == covered, "emission retry: the second try is not zoomed in");
    // A job that never ran leaves the box for the next draw.
    require(retries.turn(1, 13, box) == Turn::Zoomed, "emission retry: the box is lost without a reading");
    retries.measured(1);
    require(retries.turn(1, 14, box) == Turn::Normal, "emission retry: a measured surface stays zoomed in");
    // Too small also zoomed in, or hidden: passed over, so that the others get their turn, and then tried again.
    require(!retries.lowCoverage(1, true, true, covered, 20), "emission retry: a zoomed in surface is zoomed again");
    require(!retries.lowCoverage(3, false, false, covered, 20), "emission retry: a hidden surface is zoomed in on");
    for (const uint64_t surface : { uint64_t(1), uint64_t(3) }) {
      require(retries.turn(surface, 21, box) == Turn::Wait, "emission retry: a surface without a reading is not passed over");
      require(retries.turn(surface, 20 + EmissionRetries::kThinSurfaceFrames, box) == Turn::Normal,
              "emission retry: a surface is passed over for good");
    }
    require(retries.turn(2, 21, box) == Turn::Normal, "emission retry: another surface is passed over");
  }

  // The emission measurement of a named emission map (rtx.materialProbe.measureEmission).
  void testEmission() {
    using namespace dxvk::material_probe;
    const std::vector<Pass> passes = emissionPasses(3, 1);
    require(passes.size() == 3, "emission: three passes");
    for (const Pass& pass : passes) {
      require(pass.ops[0] == Op::White && pass.ops[2] == Op::White, "emission: the colour candidates are white");
    }
    require(passes[0].ops[1] == Op::Real && passes[1].ops[1] == Op::Black && passes[2].ops[1] == Op::Black,
            "emission: the emission map as it is, then black twice");
    require(!passes[0].addedWhite && !passes[1].addedWhite && passes[2].addedWhite, "emission: only the third pass sets the added constants to one");
    require(emissionPasses(3, 3).empty(), "emission: a candidate out of range gives no passes");

    const auto tile = [](float r, float g, float b, uint32_t count) {
      Tile t;
      t.count = count;
      t.sum = { r * count, g * count, b * count, float(count) };
      return t;
    };
    const auto equal = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
    // Amount: the emission map as it is minus black. Without added constants the fog pass is not read.
    Tile tiles[3] = { tile(0.6f, 0.5f, 0.4f, 100), tile(0.2f, 0.2f, 0.2f, 100), tile(0.9f, 0.9f, 0.9f, 100) };
    EmissionReading plain = readEmission(tiles, false);
    require(plain.valid && equal(plain.fogFactor, 1.f) && equal(plain.amount[0], 0.4f) && equal(plain.amount[1], 0.3f) &&
            equal(plain.amount[2], 0.2f), "emission: the amount is real minus black");
    // Fog: the third pass rises by 0.5, so the fog factor is 0.5 and the amount doubles.
    tiles[2] = tile(0.7f, 0.7f, 0.7f, 100);
    EmissionReading fogged = readEmission(tiles, true);
    require(fogged.valid && equal(fogged.fogFactor, 0.5f) && equal(fogged.amount[0], 0.8f) && equal(fogged.amount[2], 0.4f),
            "emission: the fog factor is divided out");
    // Thick fog: the factor stops at 0.05.
    tiles[2] = tile(1.2f, 1.2f, 1.2f, 100);
    EmissionReading thick = readEmission(tiles, true);
    require(equal(thick.fogFactor, kLowestFogFactor) && equal(thick.amount[0], 0.4f / kLowestFogFactor), "emission: the fog factor is clamped at 0.05");
    // A third pass covering too little leaves the fog factor at 1.
    tiles[2] = tile(0.7f, 0.7f, 0.7f, 10);
    require(equal(readEmission(tiles, true).fogFactor, 1.f), "emission: a fog pass with too few texels is not read");
    // Too few texels in the first two passes: no reading, the last amount stays.
    tiles[0] = tile(0.6f, 0.5f, 0.4f, kMinCoverage - 1);
    require(!readEmission(tiles, true).valid, "emission: too few texels give no reading");
    // A darker real pass (noise) never gives a negative amount.
    tiles[0] = tile(0.1f, 0.2f, 0.3f, 100);
    tiles[2] = tile(0.2f, 0.2f, 0.2f, 100);
    EmissionReading dark = readEmission(tiles, true);
    require(dark.valid && dark.amount[0] == 0.f && dark.amount[1] == 0.f && equal(dark.amount[2], 0.1f), "emission: the amount is never negative");

    // rtx.materialProbe.emissionPattern: the map is white in the first pass, and only what it adds evenly is a light.
    const std::vector<Pass> whitePasses = emissionPasses(3, 1, true);
    require(whitePasses.size() == 3 && whitePasses[0].ops[1] == Op::White && whitePasses[1].ops[1] == Op::Black &&
            whitePasses[2].ops[1] == Op::Black, "emission pattern: the emission map white, then black twice");
    const auto range = [&](float least, float mean) {
      Tile t = tile(mean, mean, mean, 100);
      t.minimum = { least, least, least, 1.f };
      return t;
    };
    require(emissionIsEven(range(0.5f, 0.8f), range(0.1f, 0.4f)), "emission pattern: a lamp on a lit wall is not a light");
    require(!emissionIsEven(range(0.1f, 0.5f), range(0.1f, 0.4f)), "emission pattern: the glow of skin is taken for a light");
    require(emissionIsEven(range(0.25f, 0.6f), range(0.1f, 0.4f)), "emission pattern: a lamp in uneven fog is not a light");

    // Off: a mean below 1/512 emits nothing.
    require(emissionColour({ 0.001f, 0.001f, 0.001f }).level == 0.f, "emission: a lamp switched off emits nothing");
    require(emissionColour({ kEmissionOff, kEmissionOff, kEmissionOff }).level > 0.f, "emission: the threshold itself emits");
    // A coloured glow keeps its colour, and a white one that moved by rounding stays white.
    const EmissionColour red = emissionColour({ 0.8f, 0.2f, 0.f });
    require(equal(red.level, 0.8f) && red.tint[0] == 1.f && red.tint[1] == 0.25f && red.tint[2] == 0.f, "emission: the tint of a red glow");
    const EmissionColour white = emissionColour({ 0.5f, 0.49f, 0.495f });
    require(equal(white.level, 0.5f) && white.tint[0] == 1.f && white.tint[1] == 1.f && white.tint[2] == 1.f, "emission: a white glow has no tint");

    // Re-measurement: a new surface at once, one job per frame, none while one is in flight, then every 120 frames.
    require(emissionDue(false, false, 0, UINT32_MAX, 5, false), "emission: a new surface is measured");
    require(!emissionDue(false, true, 0, UINT32_MAX, 5, false), "emission: not while a measurement is in flight");
    require(!emissionDue(false, false, 0, 5, 5, false), "emission: one job per frame");
    require(!emissionDue(true, false, 100, 150, 100 + kEmissionRemeasureFrames - 1, false),
            "emission: not again before 120 frames");
    require(emissionDue(true, false, 100, 150, 100 + kEmissionRemeasureFrames, false), "emission: again after 120 frames");

    // Changed inputs (a lamp switched on): again after kEmissionInputFrames, in an even frame, and never in flight.
    require(emissionDue(true, false, 100, 150, 100 + kEmissionInputFrames, true), "emission: changed inputs measure again");
    require(!emissionDue(true, false, 100, 150, 100 + kEmissionInputFrames - 2, true),
            "emission: changed inputs wait kEmissionInputFrames");
    require(!emissionDue(true, false, 100, 150, 100 + kEmissionInputFrames + 1, true),
            "emission: changed inputs leave odd frames to new surfaces");
    require(!emissionDue(true, true, 100, 150, 100 + kEmissionInputFrames, true), "emission: changed inputs wait for the job in flight");
    require(emissionDue(false, false, 0, 150, 101, false), "emission: a new surface takes an odd frame");

    // The route of a named emission sampler, in the order the checks run.
    require(emissionRoute(false, true, true, 0) == EmissionRoute::Unbound, "emission route: an unbound sampler emits");
    require(emissionRoute(true, false, true, 0) == EmissionRoute::FixedIntensity, "emission route: measureEmission off is not fixed");
    require(emissionRoute(true, true, false, -1) == EmissionRoute::ProbeOff, "emission route: a draw without the probe is measured");
    require(emissionRoute(true, true, true, -1) == EmissionRoute::NotCandidate, "emission route: a non-candidate is measured");
    require(emissionRoute(true, true, true, 2) == EmissionRoute::Measured, "emission route: a candidate is not measured");
    require(std::string(emissionRouteText(EmissionRoute::NotCandidate)).find("nothing emits") != std::string::npos,
            "emission route: the text hides that nothing emits");
  }
}

int main() {
  const Case cases[] = {
    { "single", testSingle },
    { "product", testProduct },
    { "flagged partner", testFlaggedPartner },
    { "sum", testSum },
    { "layers", testLayers },
    { "tone", testTone },
    { "data", testData },
    { "none", testNone },
    { "hidden in fog", testHiddenInFog },
    { "too dark", testTooDark },
    { "low coverage", testLowCoverage },
    { "coverage mismatch", testCoverageMismatch },
    { "cut by coverage", testCutByCoverage },
    { "alpha with an opaque blend", testAlphaOpaqueIgnored },
    { "alpha with a source-alpha blend", testAlphaBlend },
    { "colour that also cuts", testColourAlsoCuts },
    { "proven unlit", testProvenUnlit },
    { "pick: real lines", testPickRealLines },
    { "pick: a product group has equal contributions", testProductEqualContributions },
    { "floor with a shine mask", testFloor },
    { "four-layer unlit sum", testFourLayerUnlitSum },
    { "inverse mask", testInverseMask },
    { "schedule: one confirmation", testScheduleConfirmsOnce },
    { "schedule: settled keys", testScheduleSettled },
    { "schedule: unmeasured keys first", testScheduleUnmeasuredFirst },
    { "schedule: revalidation rate", testScheduleRevalidationRate },
    { "no signal", testNoSignal },
    { "schedule: stage 2 bound to stage 1", testScheduleStage2Bound },
    { "schedule: no signal is measured elsewhere", testScheduleNoSignalElsewhere },
    { "votes: majority and composite", testVotes },
    { "schedule: zoom kept across turns and into stage 2", testScheduleZoomKept },
    { "opacity: too few texels measured again zoomed in", testOpacityZoom },
    { "glass: the decision from the measured alpha and the blend", testGlassDecision },
    { "schedule: failures avoid their surface", testScheduleAvoidRing },
    { "schedule: failures back off", testScheduleBackoff },
    { "schedule: the window counts only answers", testScheduleWindowCountsAnswers },
    { "schedule: every texture set measured, heaviest first", testScheduleTextureSets },
    { "schedule: a failing texture set stops waiting", testScheduleTextureSetFailures },
    { "schedule: answered keys wait for unanswered ones", testScheduleNoReprobeWhileUnanswered },
    { "votes: shine stays out, a coming and going layer gets in", testVotesMembers },
    { "votes: a tie between slots does not depend on the order of the measurements", testVotesOrder },
    { "votes: measured members carried", testVotesMeasuredMembers },
    { "signed formats are never candidates", testSignedFormats },
    { "schedule: keys that always cover nothing are hidden", testScheduleHidden },
    { "schedule: a new view tries hidden keys again", testScheduleViewRetry },
    { "schedule: every surface gets a turn", testScheduleEverySurfaceGetsATurn },
    { "schedule: a stage 2 that needs a zoom restarts at stage 1", testScheduleStage2ZoomRestartsStage1 },
    { "votes: strong votes decide", testVotesStrong },
    { "votes: composite members are the union", testVotesCompositeUnion },
    { "schedule: ambiguous measurements do not vote", testScheduleAmbiguous },
    { "schedule: an ambiguous surface sends the key to the next", testScheduleAmbiguousElsewhere },
    { "schedule: surfaces agree before an unclear key answers", testScheduleAgreement },
    { "coverage noise", testCoverageNoise },
    { "slot evidence", testSlotEvidence },
    { "votes: layers from a coming and going colour slot", testVotesLayered },
    { "ground: the resolve reproduces the plain pass and divides out light", testGroundResolve },
    { "ground: footprint and scratch tiles", testGroundTiles },
    { "ground: moved level bands and blocks", testGroundBands },
    { "ground: a moved level matches a whole bake", testGroundMoveMatchesFullBake },
    { "a highlight map is not the surface colour", testHighlightMap },
    { "a guess takes the paint, not the glow or the light map", testGuessPaint },
    { "a painted layer is traced on the surface below", testLayerTrace },
    { "schedule: a visible key without an answer is tried again soon", testScheduleVisibleRetry },
    { "schedule: one measurement does not change an accepted paint", testSteadyPaint },
    { "schedule: one flat reading is no answer", testFlatReading },
    { "ground: the draw's depth test, top down", testGroundDepth },
    { "ground: a level that moves keeps its paint", testGroundLevelShift },
    { "emission: amount, fog factor, off and re-measurement", testEmission },
    { "emission: second tries zoomed in, and surfaces passed over", testEmissionRetries },
    { "average colour of a small level", testAverageColour },
{ "alpha shares of a small level", testAlphaShares },
  };
  int failed = 0;
  for (const Case& c : cases) {
    try {
      c.run();
      std::cout << "PASS " << c.name << std::endl;
    } catch (const std::exception& e) {
      std::cout << "FAIL " << c.name << ": " << e.what() << std::endl;
      ++failed;
    }
  }
  std::cout << (failed == 0 ? "All material probe tests passed" : "Material probe tests failed") << std::endl;
  return failed == 0 ? 0 : 1;
}
