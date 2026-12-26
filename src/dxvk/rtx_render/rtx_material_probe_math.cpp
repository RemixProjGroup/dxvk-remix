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
#include "rtx_material_probe_math.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dxvk {
  namespace material_probe {

    namespace {
      using Rgb = std::array<float, 3>;

      // Thresholds of documentation/ShaderMaterialProbe.md, "Reading the answers". Starting values to tune.
      constexpr float kNoResponse = 0.02f;      // of the stage's scale
      constexpr float kOwnChannel = 0.9f;       // share of a channel pass's response in its own output channel
      constexpr float kSumTolerance = 0.05f;    // of |white - black|
      constexpr float kAlphaChange = 0.02f;     // output alpha, absolute
      constexpr float kProductResidue = 0.1f;   // a partner's response left while the other is black
      constexpr float kKeepsResponse = 0.5f;    // an unlit term keeps this share with the kept textures black
      constexpr float kUnlitTolerance = 0.01f;
      constexpr float kDark = 1.f / 255.f;

      Rgb rgb(const Tile& tile) {
        const auto m = tile.mean();
        return { m[0], m[1], m[2] };
      }

      Rgb sub(const Rgb& a, const Rgb& b) {
        return { a[0] - b[0], a[1] - b[1], a[2] - b[2] };
      }

      float l1(const Rgb& v) {
        return std::abs(v[0]) + std::abs(v[1]) + std::abs(v[2]);
      }

      float strengthOf(const Rgb& v) {
        return std::max({ std::abs(v[0]), std::abs(v[1]), std::abs(v[2]) });
      }

      float brightest(const Tile* tiles, uint32_t count) {
        float s = 0.f;
        for (uint32_t i = 0; i < count; ++i) {
          if (tiles[i].count != 0) {
            const Rgb m = rgb(tiles[i]);
            s = std::max({ s, m[0], m[1], m[2] });
          }
        }
        return s;
      }

      // Stage 2 pass indices, as stage2Passes lays them out.
      constexpr uint32_t kJointWhite = 0;
      constexpr uint32_t kJointBlack = 1;
      uint32_t ownPass(uint32_t index, uint32_t which) {
        return 2 + index * 4 + which;  // 0 white, 1 black, 2 white with kept black, 3 black with kept black
      }
      uint32_t pairPass(uint32_t colourCount, uint32_t pair, uint32_t which) {
        return 2 + colourCount * 4 + pair * 3 + which;  // 0 i black j white, 1 i white j black, 2 both black
      }
    }

    std::array<float, 4> Tile::mean() const {
      if (count == 0) {
        return { 0.f, 0.f, 0.f, 0.f };
      }
      const float n = float(count);
      return { sum[0] / n, sum[1] / n, sum[2] / n, sum[3] / n };
    }

    Tile Tile::read(const uint32_t* words) {
      Tile tile;
      std::memcpy(tile.sum.data(), words, 16);
      std::memcpy(tile.minimum.data(), words + 4, 16);
      std::memcpy(tile.maximum.data(), words + 8, 16);
      tile.count = words[12];
      std::memcpy(tile.box.data(), words + 13, 16);
      return tile;
    }

    std::vector<Pass> stage1Passes(uint32_t candidates) {
      std::vector<Pass> passes(1);
      for (uint32_t i = 0; i < candidates && i < kMaxCandidates; ++i) {
        for (const Op op : { Op::White, Op::Black, Op::Red, Op::Green, Op::Blue }) {
          Pass pass;
          pass.ops[i] = op;
          passes.push_back(pass);
        }
      }
      return passes;
    }

    uint32_t stage1Pass(uint32_t candidate, Op op) {
      return 1 + candidate * 5 + (uint32_t(op) - uint32_t(Op::White));
    }

    std::vector<Pass> stage2Passes(const Stage1Reading& stage1) {
      const uint32_t candidates = stage1.candidates;
      const std::vector<uint32_t>& colour = stage1.colour;
      uint32_t joint = stage1.colourMask;
      if (joint == 0) {
        joint = ((1u << candidates) - 1u) & ~stage1.keptMask;
      }
      // Run-time written candidates, such as light maps, go black with the kept textures, so a term lit only by them
      // goes dark as a lit term should.
      uint32_t flagged = 0;
      for (uint32_t i = 0; i < candidates; ++i) {
        flagged |= stage1.reading[i].flagged ? 1u << i : 0u;
      }
      flagged &= ~stage1.keptMask;
      std::vector<Pass> passes;
      for (const Op op : { Op::White, Op::Black }) {
        Pass pass;
        for (uint32_t i = 0; i < candidates; ++i) {
          if (joint & (1u << i)) {
            pass.ops[i] = op;
          }
        }
        passes.push_back(pass);
      }
      for (const uint32_t c : colour) {
        for (uint32_t which = 0; which < 4; ++which) {
          Pass pass;
          pass.keptBlack = which >= 2;
          if (pass.keptBlack) {
            for (uint32_t i = 0; i < candidates; ++i) {
              if (i != c && (flagged >> i) & 1) {
                pass.ops[i] = Op::Black;
              }
            }
          }
          pass.ops[c] = (which & 1) ? Op::Black : Op::White;
          passes.push_back(pass);
        }
      }
      for (size_t a = 0; a < colour.size(); ++a) {
        for (size_t b = a + 1; b < colour.size(); ++b) {
          const Op ops[3][2] = { { Op::Black, Op::White }, { Op::White, Op::Black }, { Op::Black, Op::Black } };
          for (const auto& pair : ops) {
            Pass pass;
            pass.ops[colour[a]] = pair[0];
            pass.ops[colour[b]] = pair[1];
            passes.push_back(pass);
          }
        }
      }
      return passes;
    }

    namespace {
      // Fills the kept, colour and tone lists from the candidates' roles.
      void listRoles(Stage1Reading& out) {
        out.keptMask = 0;
        out.colour.clear();
        out.colourMask = 0;
        for (uint32_t i = 0; i < out.candidates; ++i) {
          const Role role = out.reading[i].role;
          if (role == Role::Cut || role == Role::Blend) {
            out.keptMask |= 1u << i;
          } else if (role == Role::Colour || role == Role::Tone) {
            out.colour.push_back(i);
            out.colourMask |= 1u << i;
          }
        }
        std::stable_sort(out.colour.begin(), out.colour.end(), [&](uint32_t a, uint32_t b) {
          return out.reading[a].strength > out.reading[b].strength;
        });
        if (out.colour.size() > kMaxPairCandidates) {
          out.colour.resize(kMaxPairCandidates);
        }
      }
    }

    Stage1Reading readStage1(const Tile* tiles, uint32_t candidates, BlendClass blend, bool sourceAlpha, uint32_t flaggedMask) {
      Stage1Reading out;
      out.candidates = std::min(candidates, kMaxCandidates);
      const Tile& plain = tiles[0];
      out.coverage = plain.count;
      out.box = plain.box;
      if (plain.count < kMinCoverage) {
        out.status = Status::LowCoverage;
        return out;
      }
      // A blended draw adds nothing where its plain pass has no opacity, or an additive one no colour, such as a ground
      // layer with zero weight on this patch. Its answers there say nothing about the texture roles.
      const bool blended = blend == BlendClass::Alpha || blend == BlendClass::Additive;
      if ((blended && sourceAlpha && plain.mean()[3] < kDark) || (blend == BlendClass::Additive && brightest(tiles, 1) < kDark)) {
        out.status = Status::NoSignal;
        return out;
      }
      const uint32_t passCount = 1 + out.candidates * 5;
      const float bright = brightest(tiles, passCount);
      if (bright < kDark) {
        out.status = Status::TooDark;
        return out;
      }
      const float s = std::max(bright, kDark);
      out.scale = s;

      uint32_t coverageChanged = 0;
      bool colourCut = false;
      for (uint32_t i = 0; i < out.candidates; ++i) {
        CandidateReading& r = out.reading[i];
        r.flagged = (flaggedMask >> i) & 1;
        const Tile& white = tiles[stage1Pass(i, Op::White)];
        const Tile& black = tiles[stage1Pass(i, Op::Black)];
        const Tile* channel[3] = { &tiles[stage1Pass(i, Op::Red)], &tiles[stage1Pass(i, Op::Green)], &tiles[stage1Pass(i, Op::Blue)] };

        // Coverage is measured with the draw's own alpha test, so a changed count means the colour drives a cut.
        float alphaLow = plain.mean()[3];
        float alphaHigh = alphaLow;
        for (const Tile* pass : { &white, &black, channel[0], channel[1], channel[2] }) {
          r.coverage |= coverageDiffers(pass->count, plain.count);
          alphaLow = std::min(alphaLow, pass->mean()[3]);
          alphaHigh = std::max(alphaHigh, pass->mean()[3]);
        }
        // An output alpha only drives opacity when the blend reads it.
        r.alpha = sourceAlpha && alphaHigh - alphaLow > kAlphaChange;
        coverageChanged += r.coverage ? 1 : 0;

        const Rgb b = rgb(black);
        r.response = sub(rgb(white), b);
        r.strength = strengthOf(r.response);
        r.contribution = sub(rgb(plain), b);
        r.contributionStrength = strengthOf(r.contribution);
        Role role = Role::None;
        // A texture that darkens the output when forced white, such as an inverse mask, is data.
        const float lowest = std::min({ r.response[0], r.response[1], r.response[2] });
        const bool positive = lowest >= -kNoResponse * s;
        if (r.strength >= kNoResponse * s && !positive) {
          role = Role::Data;
        } else if (r.strength >= kNoResponse * s) {
          bool ownChannels = true;
          Rgb total { 0.f, 0.f, 0.f };
          for (uint32_t c = 0; c < 3; ++c) {
            const Rgb d = sub(rgb(*channel[c]), b);
            for (uint32_t k = 0; k < 3; ++k) {
              total[k] += d[k];
            }
            const float energy = l1(d);
            if (energy >= kNoResponse * s && d[c] < kOwnChannel * energy) {
              ownChannels = false;
            }
          }
          if (!ownChannels) {
            role = Role::Data;
          } else if (l1(sub(total, r.response)) <= kSumTolerance * l1(r.response) + 0.5f * kNoResponse * s) {
            role = Role::Colour;
          } else {
            role = Role::Tone;
          }
        }
        if (r.coverage || r.alpha) {
          // A colour texture that also cuts or blends through its colour channels cannot be swapped or kept whole.
          colourCut |= role == Role::Colour || role == Role::Tone;
          role = r.coverage ? Role::Cut : Role::Blend;
        }
        r.role = role;
      }
      // A count change in the passes of every candidate is not one candidate's cut.
      if (out.candidates >= 2 && coverageChanged == out.candidates) {
        out.status = Status::Unexplained;
        return out;
      }
      if (colourCut) {
        out.status = Status::ColourCut;
        return out;
      }

      listRoles(out);
      return out;
    }

    bool coverageDiffers(uint32_t a, uint32_t b) {
      return (a > b ? a - b : b - a) > kCoverageNoise;
    }

    void SlotEvidence::add(const Stage1Reading& stage1, const std::array<uint32_t, kMaxCandidates>& slots) {
      for (uint32_t i = 0; i < stage1.candidates; ++i) {
        const uint32_t bit = slots[i] < 32 ? 1u << slots[i] : 0u;
        const Role role = stage1.reading[i].role;
        data |= role == Role::Data ? bit : 0u;
        colour |= role == Role::Colour || role == Role::Tone ? bit : 0u;
      }
    }

    uint32_t SlotEvidence::notColour() const {
      return data & ~colour;
    }

    void demoteHighlights(Stage1Reading& stage1, uint32_t candidates) {
      bool demoted = false;
      for (uint32_t i = 0; i < stage1.candidates; ++i) {
        Role& role = stage1.reading[i].role;
        if ((candidates >> i) & 1 && (role == Role::Colour || role == Role::Tone)) {
          role = Role::Data;
          demoted = true;
        }
      }
      if (!demoted) {
        return;
      }
      listRoles(stage1);
      if (stage1.colour.empty()) {
        stage1.status = Status::TooDark;
      }
    }

    LayerTrace layerTrace(const LayerDraw& draw) {
      if (!draw.alphaBlend || draw.depthWrite) {
        return LayerTrace::Surface;
      }
      // Particles are collected apart already.
      if (!draw.overGroundBase && (draw.particle || !(draw.madeLit || draw.baked))) {
        return LayerTrace::Surface;
      }
      // A baked layer and an outline made of several textures have no opacity of their own to blend with.
      if (draw.baked || !draw.ownOutline) {
        return draw.opaqueBelow || draw.overGroundBase ? LayerTrace::BelowOnly : LayerTrace::Surface;
      }
      return LayerTrace::Decal;
    }

    uint32_t guessPaint(uint32_t paints, uint32_t mostLit, uint32_t mostLitNotData, uint32_t runtimeWritten, uint32_t lastAnswer) {
      uint32_t best = (mostLitNotData != 0 ? mostLitNotData : mostLit) & paints;
      best = (best & ~runtimeWritten) != 0 ? best & ~runtimeWritten : best;
      for (uint32_t slot = 0; slot < 32; ++slot) {
        if ((best >> slot) & 1) {
          return slot;
        }
      }
      return lastAnswer < 32 && ((paints >> lastAnswer) & 1) != 0 ? lastAnswer : UINT32_MAX;
    }

    PickRule pickClear(const CandidateReading& strongest, const CandidateReading& next, bool& pickNext) {
      pickNext = false;
      if (strongest.strength >= kClearRatio * next.strength) {
        return PickRule::Strength;
      }
      if (strongest.contributionStrength >= kClearRatio * next.contributionStrength) {
        return PickRule::Contribution;
      }
      if (next.contributionStrength >= kClearRatio * strongest.contributionStrength) {
        pickNext = true;
        return PickRule::Contribution;
      }
      return PickRule::Ambiguous;
    }

    Decision decideWithoutColour(const Stage1Reading& stage1, BlendClass blend, bool texturesCanShow) {
      Decision out;
      out.status = stage1.status;
      if (stage1.status != Status::Valid) {
        return out;
      }
      const bool anyResponse = std::any_of(stage1.reading.begin(), stage1.reading.begin() + stage1.candidates,
                                           [](const CandidateReading& reading) { return reading.role != Role::None; });
      if (texturesCanShow && !anyResponse) {
        out.status = Status::NoSignal;
        return out;
      }
      out.rung = blend == BlendClass::Multiply ? Rung::LightPass : Rung::Untextured;
      return out;
    }

    Decision readStage2(const Stage1Reading& stage1, const Tile* tiles, uint32_t keptTextures, BlendClass blend) {
      Decision out;
      const std::vector<uint32_t>& colour = stage1.colour;
      if (colour.empty()) {
        return decideWithoutColour(stage1, blend);
      }
      const uint32_t colourCount = uint32_t(colour.size());
      const uint32_t pairs = colourCount * (colourCount - 1) / 2;
      const uint32_t passCount = 2 + colourCount * 4 + pairs * 3;
      const Tile& jointWhite = tiles[kJointWhite];
      const Tile& jointBlack = tiles[kJointBlack];
      if (jointWhite.count < kMinCoverage) {
        out.status = Status::LowCoverage;
        return out;
      }
      // The kept textures are real here, so nothing may change coverage.
      for (uint32_t i = 0; i < passCount; ++i) {
        if (coverageDiffers(tiles[i].count, jointWhite.count)) {
          out.status = Status::Unexplained;
          return out;
        }
      }
      if (strengthOf(sub(rgb(jointWhite), rgb(jointBlack))) < kDark) {
        out.status = Status::TooDark;
        return out;
      }
      out.provenUnlit = true;
      for (uint32_t c = 0; c < 3; ++c) {
        out.provenUnlit &= std::abs(jointWhite.minimum[c] - 1.f) <= kUnlitTolerance && std::abs(jointWhite.maximum[c] - 1.f) <= kUnlitTolerance &&
                           std::abs(jointBlack.minimum[c]) <= kUnlitTolerance && std::abs(jointBlack.maximum[c]) <= kUnlitTolerance;
      }

      // Responses on this draw: white minus black with the others real, and the same with the kept textures black.
      std::vector<Rgb> own(colourCount);
      std::vector<bool> unlit(colourCount, false);
      for (uint32_t j = 0; j < colourCount; ++j) {
        own[j] = sub(rgb(tiles[ownPass(j, 0)]), rgb(tiles[ownPass(j, 1)]));
        const Rgb kept = sub(rgb(tiles[ownPass(j, 2)]), rgb(tiles[ownPass(j, 3)]));
        unlit[j] = keptTextures != 0 && strengthOf(kept) >= kKeepsResponse * strengthOf(own[j]);
        out.own[colour[j]] = own[j];
      }

      // Product groups: j no longer responds while i is black, or i while j is black.
      std::vector<uint32_t> parent(colourCount);
      for (uint32_t j = 0; j < colourCount; ++j) {
        parent[j] = j;
      }
      const auto root = [&](uint32_t j) {
        while (parent[j] != j) {
          j = parent[j];
        }
        return j;
      };
      uint32_t pair = 0;
      for (uint32_t a = 0; a < colourCount; ++a) {
        for (uint32_t b = a + 1; b < colourCount; ++b, ++pair) {
          const Rgb bothBlack = rgb(tiles[pairPass(colourCount, pair, 2)]);
          const Rgb bAlone = sub(rgb(tiles[pairPass(colourCount, pair, 0)]), bothBlack);
          const Rgb aAlone = sub(rgb(tiles[pairPass(colourCount, pair, 1)]), bothBlack);
          const bool bVanishes = strengthOf(own[b]) >= kDark && strengthOf(bAlone) < kProductResidue * strengthOf(own[b]);
          const bool aVanishes = strengthOf(own[a]) >= kDark && strengthOf(aAlone) < kProductResidue * strengthOf(own[a]);
          if (aVanishes || bVanishes) {
            parent[root(b)] = root(a);
          }
        }
      }

      struct Term {
        uint32_t members = 0;
        Rgb colour { 0.f, 0.f, 0.f };
        bool unlit = true;
      };
      std::vector<Term> terms;
      std::vector<int> termOf(colourCount, -1);
      for (uint32_t j = 0; j < colourCount; ++j) {
        const uint32_t r = root(j);
        if (termOf[r] < 0) {
          termOf[r] = int(terms.size());
          terms.push_back({});
        }
        Term& term = terms[termOf[r]];
        term.members |= 1u << colour[j];
        for (uint32_t k = 0; k < 3; ++k) {
          term.colour[k] += own[j][k];
        }
        term.unlit &= unlit[j];
      }

      // A proven unlit draw has no lighting to tell its terms apart, so its terms are layers of one composite, such as
      // a painted ground of several layers. Lit terms are never merged on one draw: a surface colour times a light map
      // plus a grey shine term looks the same. Layers that come and go over the surface are found by the votes of
      // several surfaces (rtx_material_probe_schedule.h).
      std::vector<bool> merged(terms.size(), false);
      std::vector<Group> groups;
      for (size_t t = 0; t < terms.size(); ++t) {
        if (merged[t]) {
          continue;
        }
        Group group;
        group.members = terms[t].members;
        group.unlit = terms[t].unlit && keptTextures != 0;
        if (out.provenUnlit) {
          for (size_t u = t + 1; u < terms.size(); ++u) {
            merged[u] = true;
            group.members |= terms[u].members;
            group.unlit = group.unlit && terms[u].unlit;
            group.layers = true;
          }
        }
        groups.push_back(group);
      }

      // Flagged textures leave a group when an unflagged one remains. The dominant member is the strongest.
      for (Group& group : groups) {
        for (uint32_t m = group.members; m != 0; m &= m - 1) {
          ++group.size;
        }
        uint32_t unflagged = 0;
        for (uint32_t j = 0; j < colourCount; ++j) {
          if ((group.members >> colour[j]) & 1 && !stage1.reading[colour[j]].flagged) {
            unflagged |= 1u << colour[j];
          }
        }
        group.flagged = unflagged == 0;
        if (unflagged != 0) {
          group.members = unflagged;
        }
        group.strength = -1.f;
        for (uint32_t j = 0; j < colourCount; ++j) {
          if ((group.members >> colour[j]) & 1 && strengthOf(own[j]) > group.strength) {
            group.strength = strengthOf(own[j]);
            group.dominant = colour[j];
          }
        }
      }

      // The pick between groups, from the stage 1 passes of each group's dominant member: a clearly stronger response
      // is a strong vote, a clearly larger contribution to the plain picture a normal vote, and neither no vote. Both
      // numbers come from one job, so they share one footprint on the surface.
      const auto stage1Of = [&](size_t g) -> const CandidateReading& { return stage1.reading[groups[g].dominant]; };
      const auto strongest = [&](const std::vector<size_t>& pool) {
        size_t pick = pool[0];
        for (const size_t g : pool) {
          if (stage1Of(g).strength > stage1Of(pick).strength) {
            pick = g;
          }
        }
        return pick;
      };
      std::vector<size_t> all(groups.size());
      for (size_t g = 0; g < groups.size(); ++g) {
        all[g] = g;
      }
      size_t pick = 0;
      if (groups.size() == 1) {
        out.rule = PickRule::Only;
        out.strong = true;
      } else {
        size_t first = strongest(all);
        size_t second = first == 0 ? 1 : 0;
        for (const size_t g : all) {
          if (g != first && stage1Of(g).strength > stage1Of(second).strength) {
            second = g;
          }
        }
        bool pickNext = false;
        out.rule = pickClear(stage1Of(first), stage1Of(second), pickNext);
        pick = pickNext ? second : first;
        out.strong = out.rule == PickRule::Strength;
        out.ambiguous = out.rule == PickRule::Ambiguous;
      }

      // Rule 1, lit groups before unlit ones, does not pick: a term lit by constants, vertex colours or a compressed
      // light map does not go dark with the kept textures, so it chose shine masks over surface colour. Its pick is
      // reported for the census. It never sets aside a group of two or more textures.
      bool anyLit = false;
      for (const Group& group : groups) {
        anyLit |= !group.unlit;
      }
      std::vector<size_t> litPool;
      for (size_t g = 0; g < groups.size(); ++g) {
        if (!anyLit || !groups[g].unlit || groups[g].size >= 2) {
          litPool.push_back(g);
        }
      }
      const size_t litPick = strongest(litPool);
      out.ruleOnePick = groups[litPick].dominant;
      out.ruleOneDiffers = !out.ambiguous && litPick != pick;

      const Group& chosen = groups[pick];
      out.albedo = chosen.dominant;
      // A product group is its dominant member. The layers of a proven unlit draw are a composite.
      out.members = chosen.layers ? chosen.members : 1u << chosen.dominant;
      out.rung = out.ambiguous ? Rung::Unknown : (out.members & (out.members - 1)) != 0 ? Rung::Composite : Rung::Single;
      out.groups = std::move(groups);
      return out;
    }

    AverageColour averageColour(const uint8_t* pData, size_t size, uint32_t width, uint32_t height, uint32_t rowPitch, uint32_t d3dFormat) {
      constexpr uint32_t kA8R8G8B8 = 21;
      constexpr uint32_t kX8R8G8B8 = 22;
      const auto fourCc = [](char last) {
        return uint32_t('D') | (uint32_t('X') << 8) | (uint32_t('T') << 16) | (uint32_t(uint8_t(last)) << 24);
      };
      const bool dxt1 = d3dFormat == fourCc('1');
      const bool compressed = dxt1 || d3dFormat == fourCc('3') || d3dFormat == fourCc('5');
      if (pData == nullptr || width == 0 || height == 0 || (!compressed && d3dFormat != kA8R8G8B8 && d3dFormat != kX8R8G8B8)) {
        return AverageColour();
      }
      const uint32_t texelsPerUnit = compressed ? 4 : 1;
      const uint32_t bytesPerUnit = !compressed ? 4 : dxt1 ? 8 : 16;
      const size_t columns = (width + texelsPerUnit - 1) / texelsPerUnit;
      const size_t rows = (height + texelsPerUnit - 1) / texelsPerUnit;
      if (rowPitch < columns * bytesPerUnit || size < (rows - 1) * rowPitch + columns * bytesPerUnit) {
        return AverageColour();
      }

      std::array<double, 3> sum {};
      double brightness = 0.0;
      double squares = 0.0;
      const auto add = [&](const std::array<double, 3>& texel) {
        for (uint32_t i = 0; i < 3; ++i) {
          sum[i] += texel[i];
        }
        const double grey = (texel[0] + texel[1] + texel[2]) / 3.0;
        brightness += grey;
        squares += grey * grey;
      };
      for (uint32_t y = 0; y < rows; ++y) {
        for (uint32_t x = 0; x < columns; ++x) {
          const uint8_t* pUnit = pData + size_t(y) * rowPitch + size_t(x) * bytesPerUnit;
          if (!compressed) {
            add({ pUnit[2] / 255.0, pUnit[1] / 255.0, pUnit[0] / 255.0 });
            continue;
          }
          // The colour block is the last 8 bytes: two 5:6:5 end colours and 2 bits per texel.
          const uint8_t* pBlock = pUnit + bytesPerUnit - 8;
          const uint32_t ends[2] = { pBlock[0] | uint32_t(pBlock[1]) << 8, pBlock[2] | uint32_t(pBlock[3]) << 8 };
          std::array<std::array<double, 3>, 4> palette {};
          for (uint32_t end = 0; end < 2; ++end) {
            palette[end] = { (ends[end] >> 11) / 31.0, ((ends[end] >> 5) & 63u) / 63.0, (ends[end] & 31u) / 31.0 };
          }
          const bool fourColours = !dxt1 || ends[0] > ends[1];
          for (uint32_t i = 0; i < 3; ++i) {
            palette[2][i] = fourColours ? (2.0 * palette[0][i] + palette[1][i]) / 3.0 : (palette[0][i] + palette[1][i]) / 2.0;
            palette[3][i] = fourColours ? (palette[0][i] + 2.0 * palette[1][i]) / 3.0 : 0.0;
          }
          for (uint32_t row = 0; row < 4 && y * 4 + row < height; ++row) {
            for (uint32_t column = 0; column < 4 && x * 4 + column < width; ++column) {
              add(palette[(pBlock[4 + row] >> (2 * column)) & 3u]);
            }
          }
        }
      }
      const double count = double(width) * double(height);
      AverageColour average;
      average.valid = true;
      for (uint32_t i = 0; i < 3; ++i) {
        average.colour[i] = float(sum[i] / count);
      }
      const double mean = brightness / count;
      average.spread = float(std::sqrt(std::max(0.0, squares / count - mean * mean)));
      return average;
    }

    AlphaShares alphaShares(const uint8_t* pData, size_t size, uint32_t width, uint32_t height, uint32_t rowPitch, uint32_t d3dFormat) {
      constexpr uint32_t kA8R8G8B8 = 21;
      constexpr uint32_t kA1R5G5B5 = 25;
      constexpr uint32_t kA4R4G4B4 = 26;
      constexpr uint32_t kDxt1 = 0x31545844u;
      constexpr uint32_t kDxt3 = 0x33545844u;
      constexpr uint32_t kDxt5 = 0x35545844u;
      const bool compressed = d3dFormat == kDxt1 || d3dFormat == kDxt3 || d3dFormat == kDxt5;
      const bool packed = d3dFormat == kA4R4G4B4 || d3dFormat == kA1R5G5B5;
      if (pData == nullptr || width == 0 || height == 0 || (!compressed && !packed && d3dFormat != kA8R8G8B8)) {
        return AlphaShares();
      }
      const uint32_t texelsPerUnit = compressed ? 4 : 1;
      const uint32_t bytesPerUnit = d3dFormat == kDxt1 ? 8 : compressed ? 16 : packed ? 2 : 4;
      const uint32_t columns = (width + texelsPerUnit - 1) / texelsPerUnit;
      const uint32_t rows = (height + texelsPerUnit - 1) / texelsPerUnit;
      if (rowPitch < size_t(columns) * bytesPerUnit || size < size_t(rows - 1) * rowPitch + size_t(columns) * bytesPerUnit) {
        return AlphaShares();
      }

      AlphaShares shares;
      uint32_t texels = 0;
      uint32_t visible = 0;
      uint32_t soft = 0;
      const auto add = [&](uint32_t alpha) {
        ++shares.levels[alpha / 8];
        ++texels;
        visible += alpha >= 32 ? 1 : 0;
        soft += alpha >= 32 && alpha < 224 ? 1 : 0;
      };
      constexpr uint32_t kPlaces = 32;
      const uint32_t across = std::min(columns, kPlaces);
      const uint32_t down = std::min(rows, kPlaces);
      for (uint32_t j = 0; j < down; ++j) {
        for (uint32_t i = 0; i < across; ++i) {
          const uint32_t x = uint32_t(uint64_t(columns) * (2 * i + 1) / (2 * across));
          const uint32_t y = uint32_t(uint64_t(rows) * (2 * j + 1) / (2 * down));
          const uint8_t* pUnit = pData + size_t(y) * rowPitch + size_t(x) * bytesPerUnit;
          if (d3dFormat == kA8R8G8B8) {
            add(pUnit[3]);
          } else if (d3dFormat == kA4R4G4B4) {
            add(uint32_t(pUnit[1] >> 4) * 17);
          } else if (d3dFormat == kA1R5G5B5) {
            add((pUnit[1] >> 7) * 255u);
          } else if (d3dFormat == kDxt1) {
            // A block whose first end is not the larger one has a clear fourth value.
            const bool hasClear = (pUnit[0] | uint32_t(pUnit[1]) << 8) <= (pUnit[2] | uint32_t(pUnit[3]) << 8);
            for (uint32_t texel = 0; texel < 16; ++texel) {
              add(hasClear && ((pUnit[4 + texel / 4] >> (2 * (texel % 4))) & 3u) == 3u ? 0u : 255u);
            }
          } else if (d3dFormat == kDxt3) {
            for (uint32_t texel = 0; texel < 16; ++texel) {
              add(((pUnit[texel / 2] >> (4 * (texel % 2))) & 15u) * 17);
            }
          } else {
            // Two end values and 3 bits per texel.
            const uint32_t a = pUnit[0];
            const uint32_t b = pUnit[1];
            std::array<uint32_t, 8> palette = { a, b, 0, 0, 0, 0, 0, 255 };
            const uint32_t steps = a > b ? 7 : 5;
            for (uint32_t step = 1; step < steps; ++step) {
              palette[1 + step] = ((steps - step) * a + step * b) / steps;
            }
            uint64_t bits = 0;
            for (uint32_t byte = 0; byte < 6; ++byte) {
              bits |= uint64_t(pUnit[2 + byte]) << (8 * byte);
            }
            for (uint32_t texel = 0; texel < 16; ++texel) {
              add(palette[(bits >> (3 * texel)) & 7u]);
            }
          }
        }
      }
      if (visible == 0) {
        return AlphaShares();
      }
      shares.soft = float(soft) / float(visible);
      shares.clear = float(texels - visible) / float(texels);
      return shares;
    }

    uint8_t solidAlpha(const AlphaShares& shares, uint8_t test) {
      constexpr uint32_t kStep = 256 / uint32_t(std::tuple_size<decltype(shares.levels)>::value);
      float covered = 0.f;
      for (uint32_t level = test / kStep; level < shares.levels.size(); ++level) {
        covered += float(shares.levels[level]) * float(level * kStep + kStep / 2) / 256.f;
      }
      if (covered == 0.f) {
        return 128;
      }
      float solid = 0.f;
      for (uint32_t level = uint32_t(shares.levels.size()); level-- > 0;) {
        const float next = solid + float(shares.levels[level]);
        if (next >= covered) {
          // The cut lies within this level, as far down as the texels it still needs.
          return uint8_t(level * kStep + uint32_t(float(kStep - 1) * (next - covered) / (next - solid)));
        }
        solid = next;
      }
      return test;
    }

    bool isSignedFormat(uint32_t d3dFormat) {
      switch (d3dFormat) {
      case 60:   // V8U8
      case 61:   // L6V5U5
      case 62:   // X8L8V8U8
      case 63:   // Q8W8V8U8
      case 64:   // V16U16
      case 67:   // A2W10V10U10
      case 110:  // Q16W16V16U16
      case 117:  // CxV8U8
        return true;
      default:
        return false;
      }
    }

    const char* roleName(Role role) {
      switch (role) {
      case Role::None: return "none";
      case Role::Colour: return "colour";
      case Role::Tone: return "tone";
      case Role::Data: return "data";
      case Role::Cut: return "cut";
      case Role::Blend: return "blend";
      }
      return "?";
    }

    const char* rungName(Rung rung) {
      switch (rung) {
      case Rung::Unknown: return "unknown";
      case Rung::Single: return "single";
      case Rung::LightPass: return "light pass";
      case Rung::Untextured: return "untextured";
      case Rung::Composite: return "composite";
      }
      return "?";
    }

    const char* ruleName(PickRule rule) {
      switch (rule) {
      case PickRule::Only: return "only";
      case PickRule::Lit: return "lit";
      case PickRule::Strength: return "strength";
      case PickRule::Contribution: return "contribution";
      case PickRule::Ambiguous: return "ambiguous";
      }
      return "?";
    }

    const char* statusName(Status status) {
      switch (status) {
      case Status::Valid: return "valid";
      case Status::LowCoverage: return "low coverage";
      case Status::TooDark: return "too dark";
      case Status::Unexplained: return "coverage change no candidate explains";
      case Status::ColourCut: return "colour texture also cuts or blends";
      case Status::NoSignal: return "nothing shows on this surface";
      }
      return "?";
    }

    std::vector<Pass> emissionPasses(uint32_t candidates, uint32_t emissionCandidate, bool whiteMap) {
      Pass pass;
      for (uint32_t i = 0; i < candidates && i < kMaxCandidates; ++i) {
        pass.ops[i] = Op::White;
      }
      std::vector<Pass> passes;
      if (emissionCandidate >= candidates || emissionCandidate >= kMaxCandidates) {
        return passes;
      }
      pass.ops[emissionCandidate] = whiteMap ? Op::White : Op::Real;
      passes.push_back(pass);
      pass.ops[emissionCandidate] = Op::Black;
      passes.push_back(pass);
      pass.addedWhite = true;
      passes.push_back(pass);
      return passes;
    }

    EmissionReading readEmission(const Tile* tiles, bool addedConstants) {
      EmissionReading reading;
      const Tile& real = tiles[0];
      const Tile& black = tiles[1];
      const Tile& fogged = tiles[2];
      if (real.count < kMinCoverage || black.count < kMinCoverage) {
        return reading;
      }
      const std::array<float, 4> realMean = real.mean();
      const std::array<float, 4> blackMean = black.mean();
      // With the added constants at one, the output rises by the share fog blends toward them: 1 minus the fog factor.
      if (addedConstants && fogged.count >= kMinCoverage) {
        const std::array<float, 4> foggedMean = fogged.mean();
        const float rise = (foggedMean[0] - blackMean[0] + foggedMean[1] - blackMean[1] + foggedMean[2] - blackMean[2]) / 3.f;
        reading.fogFactor = std::clamp(1.f - rise, kLowestFogFactor, 1.f);
      }
      for (uint32_t c = 0; c < 3; ++c) {
        reading.amount[c] = std::max(realMean[c] - blackMean[c], 0.f) / reading.fogFactor;
      }
      reading.valid = true;
      return reading;
    }

    bool emissionIsEven(const Tile& white, const Tile& black) {
      const std::array<float, 4> whiteMean = white.mean();
      const std::array<float, 4> blackMean = black.mean();
      uint32_t channel = 0;
      for (uint32_t c = 1; c < 3; ++c) {
        if (whiteMean[c] - blackMean[c] > whiteMean[channel] - blackMean[channel]) {
          channel = c;
        }
      }
      return white.minimum[channel] - black.minimum[channel] >= 0.5f * (whiteMean[channel] - blackMean[channel]);
    }

    bool emissionDue(bool measured, bool pending, uint32_t measuredFrame, uint32_t lastJobFrame, uint32_t frame,
                     bool inputsChanged) {
      if (pending || lastJobFrame == frame) {
        return false;
      }
      if (!measured) {
        return true;
      }
      const uint32_t age = frame - measuredFrame;
      return age >= kEmissionRemeasureFrames || (inputsChanged && age >= kEmissionInputFrames && (frame & 1u) == 0);
    }

    EmissionRoute emissionRoute(bool bound, bool measureOn, bool probeActive, int32_t emissionCandidate) {
      if (!bound) {
        return EmissionRoute::Unbound;
      }
      if (!measureOn) {
        return EmissionRoute::FixedIntensity;
      }
      if (!probeActive) {
        return EmissionRoute::ProbeOff;
      }
      return emissionCandidate >= 0 ? EmissionRoute::Measured : EmissionRoute::NotCandidate;
    }

    const char* emissionRouteText(EmissionRoute route) {
      switch (route) {
      case EmissionRoute::Measured: return "measured by the probe";
      case EmissionRoute::Unbound: return "no texture bound to it, nothing emits";
      case EmissionRoute::FixedIntensity: return "measureEmission off, emits at the fixed intensity";
      case EmissionRoute::ProbeOff: return "the probe does not run on this draw, emits at the fixed intensity";
      case EmissionRoute::NotCandidate: return "not among the probe's candidates, nothing emits";
      }
      return "";
    }

    EmissionColour emissionColour(const std::array<float, 3>& amount) {
      constexpr float kTintSteps = 16.f;
      EmissionColour colour;
      const float mean = (amount[0] + amount[1] + amount[2]) / 3.f;
      if (!std::isfinite(mean) || mean < kEmissionOff) {
        return colour;
      }
      colour.level = std::max({ amount[0], amount[1], amount[2] });
      for (size_t i = 0; i < amount.size(); ++i) {
        colour.tint[i] = std::round(std::max(amount[i], 0.f) / colour.level * kTintSteps) / kTintSteps;
      }
      return colour;
    }

    GlassAnswer glassDecision(float measured, bool alphaWeightsScene) {
      GlassAnswer answer;
      if (!(measured >= 0.f)) {
        return answer;
      }
      const float opacity = std::round(measured * 64.f) / 64.f;
      if (opacity >= kOpaqueSheet) {
        answer.decision = GlassDecision::Opaque;
      } else if (!alphaWeightsScene && opacity < kClearSheet) {
        answer.decision = GlassDecision::CoverageNotInAlpha;
      } else {
        answer.decision = GlassDecision::Glass;
        answer.opacity = opacity;
      }
      return answer;
    }

  } // namespace material_probe
} // namespace dxvk
