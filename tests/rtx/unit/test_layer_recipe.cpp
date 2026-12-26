#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "../../../src/dxso/dxso_decoder.h"
#include "../../../src/dxso/dxso_layer_recipe.h"
#include "../../../src/dxvk/shaders/rtx/concept/surface_material/shader_layers_record.h"
#include "test_layer_recipe_shaders.h"

namespace dxvk {
  Logger Logger::s_instance("test_layer_recipe.log");
}

namespace {
  using namespace dxvk;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  bool closeTo(float a, float b, float tolerance = 2e-3f) {
    return std::fabs(a - b) <= tolerance * std::max(1.f, std::fabs(b));
  }

  std::string hex(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%x", v);
    return b;
  }

  std::string describe(const DxsoLayerRecipe& r) {
    std::ostringstream o;
    if (!r.valid) {
      o << "no step " << r.step << " " << r.reason;
      return o.str();
    }
    o << "ok mix " << (r.mix == DxsoLayerMix::Over ? "over" : "sum") << " layers " << r.layerCount << " paints";
    for (uint32_t i = 0; i < r.layerCount; ++i) {
      o << (i ? "," : " ") << "s" << r.paints[i];
    }
    o << " shares";
    for (uint32_t i = 0; i < r.layerCount; ++i) {
      const DxsoLayerShare& s = r.shares[i];
      char b[160];
      std::snprintf(b, sizeof(b), "%s[m %.4g %.4g %.4g %.4g a %.4g b %.4g]", i ? "," : " ", s.mask[0], s.mask[1], s.mask[2], s.mask[3], s.alpha, s.bias);
      o << b;
    }
    o << " mask " << (r.mask >= 0 ? "s" + std::to_string(r.mask) : "-");
    o << " detail " << (r.detail >= 0 ? "s" + std::to_string(r.detail) : "-");
    if (r.detail >= 0) {
      const DxsoLayerDetail& f = r.detailForm;
      char b[200];
      std::snprintf(b, sizeof(b), " form %.4g,%.4g", f.scale, f.offset);
      o << " ch " << "xyzw"[r.detailChannel[0]] << "xyzw"[r.detailChannel[1]] << "xyzw"[r.detailChannel[2]] << b;
      if (f.gainInput >= 0) {
        std::snprintf(b, sizeof(b), " byInput v%d.%c %.4g,%.4g", f.gainInput / 4, "xyzw"[f.gainInput % 4], f.scaleByInput, f.offsetByInput);
        o << b;
      }
      o << (f.fromGraph ? " graph" : "");
    }
    o << " cutout " << (r.cutout >= 0 ? "s" + std::to_string(r.cutout) : "-");
    o << " lights 0x" << hex(r.lights) << " unused 0x" << hex(r.unused) << " unlit " << r.unlit << " covInAlpha " << r.coverageInAlpha
      << " scale " << r.scale << " (" << r.scaleFrom << ")";
    if (r.detailByOrder) {
      o << " note: the detail of two multiplied textures is taken by sampler order";
    }
    return o.str();
  }

  std::vector<uint32_t> words(const std::vector<uint8_t>& bytes) {
    std::vector<uint32_t> code(bytes.size() / 4 + 1, 0x0000ffffu);
    std::memcpy(code.data(), bytes.data(), bytes.size() & ~size_t(3));
    return code;
  }

  std::vector<uint8_t> readFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  }

  using ConstantTable = std::map<uint32_t, std::array<float, 4>>;

  DxsoLayerDraw makeDraw(const ConstantTable& table, uint32_t bools = 0, uint32_t targets = 0) {
    DxsoLayerDraw draw;
    draw.constants = [table](uint32_t reg) {
      auto it = table.find(reg);
      return it == table.end() ? std::array<float, 4> { 0, 0, 0, 0 } : it->second;
    };
    draw.bools = [bools](uint32_t reg) { return reg < 32 && ((bools >> reg) & 1); };
    draw.targets = targets;
    return draw;
  }

  // ---------------------------------------------------------------------------------------------------------------------
  // Unit tests on the shaders of test_layer_recipe_shaders.h, against the formulas they are written from.

  DxsoLayerShader analyze(const uint32_t* code, size_t count) {
    return dxsoAnalyzeLayerShader(code, count);
  }

  void requireShare(const DxsoLayerShare& s, std::array<float, 4> mask, float alpha, float bias, const std::string& what) {
    for (uint32_t i = 0; i < 4; ++i) {
      require(closeTo(s.mask[i], mask[i]), what + ": mask factor " + std::to_string(i) + " is " + std::to_string(s.mask[i]));
    }
    require(closeTo(s.alpha, alpha), what + ": alpha factor is " + std::to_string(s.alpha));
    require(closeTo(s.bias, bias), what + ": bias is " + std::to_string(s.bias));
  }

  // Lit world terrain, 4 paints: paint0 (s2) as the base, then s3, s4, s6 laid over by sat(4 x (blend.yzw + alpha)) with the
  // blend map s7, times 2 x detail.x (s9). The cube map, the normal map, the shadow map and the light map are light.
  void testLitTerrain() {
    const DxsoLayerShader shader = analyze(layer_shaders::kLitTerrain4.data(), layer_shaders::kLitTerrain4.size());
    require(shader.valid, "Lit terrain: not followed: " + shader.reason);
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, makeDraw(layer_shaders::litTerrain4Constants()));
    require(r.valid, "Lit terrain: " + describe(r));
    require(r.mix == DxsoLayerMix::Over && r.layerCount == 4, "Lit terrain: not 4 layers laid over each other: " + describe(r));
    require(r.paints[0] == 2 && r.paints[1] == 3 && r.paints[2] == 4 && r.paints[3] == 6, "Lit terrain: paint order: " + describe(r));
    requireShare(r.shares[0], { 0, 0, 0, 0 }, 0, 1, "Lit terrain base");
    requireShare(r.shares[1], { 0, 4, 0, 0 }, 4, 0, "Lit terrain layer 1");
    requireShare(r.shares[2], { 0, 0, 4, 0 }, 4, 0, "Lit terrain layer 2");
    requireShare(r.shares[3], { 0, 0, 0, 4 }, 4, 0, "Lit terrain layer 3");
    require(r.mask == 7 && r.detail == 9 && r.detailChannel[0] == 0 && r.detailChannel[2] == 0 && closeTo(r.detailForm.scale, 2.f) &&
            closeTo(r.detailForm.offset, 0.f) && r.detailForm.gainInput < 0,
            "Lit terrain: mask or detail: " + describe(r));
    require(!r.unlit, "Lit terrain: taken as unlit.");
  }

  // Unlit world terrain, 2 paints: lerp(paint0 x w0, paint1, w1) with w = sat(4 x (dot(blend, c0 or c1) + alpha)), alpha the
  // coverage, times 2 x detail.x. The mask channel is chosen by pixel shader constants.
  void testUnlitTerrain() {
    const DxsoLayerShader shader = analyze(layer_shaders::kUnlitTerrain2.data(), layer_shaders::kUnlitTerrain2.size());
    require(shader.valid, "Unlit terrain: not followed: " + shader.reason);
    ConstantTable constants;
    constants[0] = { 0, 1, 0, 0 };
    constants[1] = { 0, 0, 1, 0 };
    const DxsoLayerDraw draw = makeDraw(constants);
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, draw);
    require(r.valid, "Unlit terrain: " + describe(r));
    require(r.mix == DxsoLayerMix::Over && r.layerCount == 2 && r.paints[0] == 0 && r.paints[1] == 1, "Unlit terrain: layers: " + describe(r));
    requireShare(r.shares[0], { 0, 4, 0, 0 }, 4, 0, "Unlit terrain layer 0");
    requireShare(r.shares[1], { 0, 0, 4, 0 }, 4, 0, "Unlit terrain layer 1");
    require(r.mask == 2 && r.detail == 3 && closeTo(r.detailForm.scale, 2.f) && closeTo(r.detailForm.offset, 0.f) && r.unlit, "Unlit terrain: detail: " + describe(r));
    require(r.coverageInAlpha || std::string(r.scaleFrom) == "coverage in alpha", "Unlit terrain: the coverage is not in alpha: " + describe(r));

    // The proof rejects a recipe with the gain 2 in place of 4, and one that reads the wrong mask channel.
    DxsoLayerRecipe wrongGain = r;
    wrongGain.shares[1].mask[2] = 2.f;
    wrongGain.shares[1].alpha = 2.f;
    require(!dxsoProveLayerRecipe(shader, draw, wrongGain).empty(), "Unlit terrain: the proof takes a share gain of 2 for 4.");
    DxsoLayerRecipe wrongChannel = r;
    std::swap(wrongChannel.shares[1].mask[2], wrongChannel.shares[1].mask[3]);
    require(!dxsoProveLayerRecipe(shader, draw, wrongChannel).empty(), "Unlit terrain: the proof takes the wrong mask channel.");

    // The same bytes drawn with other constants pick other channels.
    ConstantTable other;
    other[0] = { 1, 0, 0, 0 };
    other[1] = { 0, 0, 0, 1 };
    const DxsoLayerRecipe r2 = dxsoLayerRecipe(shader, makeDraw(other));
    require(r2.valid, "Unlit terrain, other channels: " + describe(r2));
    requireShare(r2.shares[0], { 4, 0, 0, 0 }, 4, 0, "Unlit terrain, other channels, layer 0");
    requireShare(r2.shares[1], { 0, 0, 0, 4 }, 4, 0, "Unlit terrain, other channels, layer 1");
  }

  // Lot paint: colour = sum of paint_i x weight.channel_i, alpha = sum of the weights. No detail.
  void testLotPaint() {
    const DxsoLayerShader shader = analyze(layer_shaders::kLotPaint.data(), layer_shaders::kLotPaint.size());
    require(shader.valid, "Lot paint: not followed: " + shader.reason);
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, makeDraw({}));
    require(r.valid, "Lot paint: " + describe(r));
    require(r.mix == DxsoLayerMix::Sum && r.layerCount == 4 && r.mask == 0 && r.detail < 0, "Lot paint: form: " + describe(r));
    // Weight channel x: s3, y: s2, z: s1, w: s4.
    for (uint32_t i = 0; i < 4; ++i) {
      const uint32_t channel = r.paints[i] == 3 ? 0 : r.paints[i] == 2 ? 1 : r.paints[i] == 1 ? 2 : 3;
      std::array<float, 4> mask = { 0, 0, 0, 0 };
      mask[channel] = 1.f;
      requireShare(r.shares[i], mask, 0, 0, "Lot paint layer " + std::to_string(i));
    }
    require(r.coverageInAlpha || std::string(r.scaleFrom) == "coverage in alpha", "Lot paint: the coverage is not in alpha: " + describe(r));
  }

  // Lot base: three colour maps laid over by sat(4 x (alpha + dot(blend, c0..c2))), times 2 x terrain detail. A discard
  // on an interpolant clips the lot.
  void testLotBase() {
    const DxsoLayerShader shader = analyze(layer_shaders::kLotBase.data(), layer_shaders::kLotBase.size());
    require(shader.valid, "Lot base: not followed: " + shader.reason);
    ConstantTable constants;
    constants[0] = { 1, 0, 0, 0 };
    constants[1] = { 0, 1, 0, 0 };
    constants[2] = { 0, 0, 1, 0 };
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, makeDraw(constants));
    require(r.valid, "Lot base: " + describe(r));
    require(r.mix == DxsoLayerMix::Over && r.layerCount == 3 && r.paints[0] == 0 && r.paints[1] == 1 && r.paints[2] == 2, "Lot base: layers: " + describe(r));
    requireShare(r.shares[0], { 4, 0, 0, 0 }, 4, 0, "Lot base layer 0");
    requireShare(r.shares[2], { 0, 0, 4, 0 }, 4, 0, "Lot base layer 2");
    require(r.mask == 3 && r.detail == 4 && closeTo(r.detailForm.scale, 2.f) && closeTo(r.detailForm.offset, 0.f), "Lot base: mask or detail: " + describe(r));
  }

  // Road: the marking strip (s4) laid over the road texture (s3) by the strip's alpha. Lit, no detail.
  void testRoad() {
    const DxsoLayerShader shader = analyze(layer_shaders::kRoad.data(), layer_shaders::kRoad.size());
    require(shader.valid, "Road: not followed: " + shader.reason);
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, makeDraw(layer_shaders::roadConstants()));
    require(r.valid, "Road: " + describe(r));
    require(r.mix == DxsoLayerMix::Over && r.layerCount == 2 && r.paints[0] == 3 && r.paints[1] == 4, "Road: layers: " + describe(r));
    requireShare(r.shares[0], { 0, 0, 0, 0 }, 0, 1, "Road base");
    requireShare(r.shares[1], { 0, 0, 0, 0 }, 1, 0, "Road marking");
    require(r.detail < 0, "Road: a detail texture is found: " + describe(r));
  }

  // Road with a normal map: the marking strip (s6) laid over the road texture (s4) by the strip's alpha. The texture at v1
  // (s2) is added light.
  void testRoadNormal() {
    const DxsoLayerShader shader = analyze(layer_shaders::kRoadNormal.data(), layer_shaders::kRoadNormal.size());
    require(shader.valid, "Road with a normal map: not followed: " + shader.reason);
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, makeDraw(layer_shaders::roadNormalConstants()));
    require(r.valid, "Road with a normal map: " + describe(r));
    require(r.mix == DxsoLayerMix::Over && r.layerCount == 2 && r.paints[0] == 4 && r.paints[1] == 6, "Road with a normal map: layers: " + describe(r));
    requireShare(r.shares[0], { 0, 0, 0, 0 }, 0, 1, "Road with a normal map, base");
    requireShare(r.shares[1], { 0, 0, 0, 0 }, 1, 0, "Road with a normal map, marking");
    require(r.detail < 0, "Road with a normal map: a detail texture is found: " + describe(r));
  }

  // Lot imposter: the atlas colour (s2, whose alpha also cuts pixels) times 1 + v1.y x (detail.x - 0.5), with v1 the world
  // normal. The ambient occlusion texture (s3) and the shadow map (s5) are light.
  void testImposter() {
    const DxsoLayerShader shader = analyze(layer_shaders::kImposter.data(), layer_shaders::kImposter.size());
    require(shader.valid, "Imposter: not followed: " + shader.reason);
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, makeDraw(layer_shaders::imposterConstants()));
    require(r.valid, "Imposter: " + describe(r));
    require(r.layerCount == 1 && r.paints[0] == 2 && r.cutout == 2, "Imposter: paint: " + describe(r));
    const DxsoLayerDetail& f = r.detailForm;
    require(r.detail == 4 && r.detailChannel[0] == 0 && r.detailChannel[1] == 0 && r.detailChannel[2] == 0 && f.gainInput == 5 &&
            closeTo(f.scale, 0.f) && closeTo(f.offset, 1.f) && closeTo(f.scaleByInput, 1.f) && closeTo(f.offsetByInput, -0.5f) && f.fromGraph,
            "Imposter: detail: " + describe(r));
    require(((r.lights >> 3) & 1) && ((r.lights >> 5) & 1), "Imposter: the occlusion or shadow texture is not light: " + describe(r));
  }

  // Shaders that must not give a recipe of two or more paints.
  void testNegatives() {
    struct Case { const uint32_t* code; size_t count; ConstantTable (*constants)(); const char* what; };
    const Case cases[] = {
      { layer_shaders::kWallHighlight.data(), layer_shaders::kWallHighlight.size(), layer_shaders::wallHighlightConstants, "a wall with a highlight map" },
      { layer_shaders::kLightmapped.data(), layer_shaders::kLightmapped.size(), layer_shaders::lightmappedConstants, "a light-mapped object" },
      { layer_shaders::kWater.data(), layer_shaders::kWater.size(), layer_shaders::waterConstants, "water" },
    };
    for (const Case& c : cases) {
      const DxsoLayerShader shader = analyze(c.code, c.count);
      const DxsoLayerRecipe r = dxsoLayerRecipe(shader, makeDraw(c.constants()));
      require(!r.valid || r.layerCount < 2, std::string("Negative: ") + c.what + " gives " + describe(r));
    }
    // A multiplier whose coordinate moves with a constant is never taken as the detail texture.
    const DxsoLayerShader scrolling = analyze(layer_shaders::kScrolling.data(), layer_shaders::kScrolling.size());
    require(scrolling.valid, "Negative: the scrolling shader is not followed: " + scrolling.reason);
    const DxsoLayerRecipe r = dxsoLayerRecipe(scrolling, makeDraw(layer_shaders::scrollingConstants()));
    require(!r.valid && r.step == 6, "Negative: a scrolling multiplier gives " + describe(r));
  }

  // A lit ps_3_0 ground shader with three paints (s0 to s2) and their normal maps (s3 to s5), assembled here. The weights are
  // texcoord1.x, texcoord1.y and color1.w. The normals are summed by the same weights and lit by one light.
  std::vector<uint32_t> weightedGround(bool ownCoordinate, bool constantWeight) {
    enum : uint32_t { Temp = 0, Input = 1, Const = 2, ColorOut = 8, Sampler = 10 };
    enum : uint32_t { Xyzw = 0xE4, X = 0x00, Y = 0x55, W = 0xFF };
    const auto type = [](uint32_t t) { return ((t << 28) & 0x70000000u) | ((t << 8) & 0x1800u); };
    const auto dst = [&](uint32_t t, uint32_t reg, uint32_t mask) { return 0x80000000u | type(t) | (mask << 16) | reg; };
    const auto src = [&](uint32_t t, uint32_t reg, uint32_t swizzle = Xyzw) { return 0x80000000u | type(t) | (swizzle << 16) | reg; };
    constexpr uint32_t kTexcoord = 5;
    constexpr uint32_t kColor = 10;
    std::vector<uint32_t> code = { 0xFFFF0300u };
    const auto add = [&](std::initializer_list<uint32_t> tokens) { code.insert(code.end(), tokens); };
    const auto declare = [&](uint32_t usage, uint32_t index, uint32_t reg) { add({ 0x0200001Fu, 0x80000000u | usage | (index << 16), dst(Input, reg, 15) }); };
    const float constants[4] = { -0.5f, 2.f, 0.4f, 1.f };
    uint32_t bits[4];
    std::memcpy(bits, constants, sizeof(bits));
    add({ 0x05000051u, dst(Const, 1, 15), bits[0], bits[1], bits[2], bits[3] });
    declare(kTexcoord, 0, 0);
    declare(kTexcoord, 1, 1);
    declare(kColor, 1, 2);
    declare(kTexcoord, 4, 3);
    for (uint32_t i = 0; i < 6; ++i) {
      add({ 0x0200001Fu, 0x90000000u, dst(Sampler, i, 15) });
    }
    const uint32_t weights[3] = { src(Input, 1, X), src(Input, 1, Y), constantWeight ? src(Const, 1, 0xAA) : src(Input, 2, W) };
    for (uint32_t i = 0; i < 3; ++i) {
      const uint32_t coordinate = src(Input, ownCoordinate && i == 1 ? 3 : 0);
      add({ 0x03000042u, dst(Temp, 0, 15), coordinate, src(Sampler, i) });
      add({ 0x03000042u, dst(Temp, 1, 15), src(Input, 0), src(Sampler, 3 + i) });
      // r1 = (r1 - 0.5) x 2
      add({ 0x03000002u, dst(Temp, 1, 7), src(Temp, 1), src(Const, 1, X) });
      add({ 0x03000005u, dst(Temp, 1, 7), src(Temp, 1), src(Const, 1, Y) });
      if (i == 0) {
        add({ 0x03000005u, dst(Temp, 2, 7), src(Temp, 0), weights[i] });
        add({ 0x03000005u, dst(Temp, 3, 7), src(Temp, 1), weights[i] });
      } else {
        add({ 0x04000004u, dst(Temp, 2, 7), src(Temp, 0), weights[i], src(Temp, 2) });
        add({ 0x04000004u, dst(Temp, 3, 7), src(Temp, 1), weights[i], src(Temp, 3) });
      }
    }
    add({ 0x02000024u, dst(Temp, 4, 7), src(Temp, 3) });
    // dp3_sat with the light's direction, plus an ambient term.
    add({ 0x03000008u, dst(Temp, 5, 8) | (1u << 20), src(Temp, 4), src(Const, 0) });
    add({ 0x04000004u, dst(Temp, 2, 7), src(Temp, 2), src(Temp, 5, W), src(Temp, 2) });
    add({ 0x02000001u, dst(Temp, 2, 8), src(Const, 1, W) });
    add({ 0x02000001u, dst(ColorOut, 0, 15), src(Temp, 2) });
    add({ 0x0000FFFFu });
    return code;
  }

  void testWeightedPaints() {
    const auto recipe = [](const std::vector<uint32_t>& code) {
      const DxsoLayerShader shader = analyze(code.data(), code.size());
      require(shader.valid, "Weighted ground: not followed: " + shader.reason);
      return dxsoWeightedPaintsRecipe(shader);
    };
    const DxsoWeightedPaints r = recipe(weightedGround(false, false));
    require(r.valid && r.count == 3 && r.sourceCount == 2, "Weighted ground: no recipe: " + r.reason);
    const int sources[3] = { (5 << 4) | 1, (5 << 4) | 1, (10 << 4) | 1 };
    const uint32_t components[3] = { 0, 1, 3 };
    for (uint32_t i = 0; i < 3; ++i) {
      const DxsoWeightedPaints::Paint& paint = r.paints[i];
      require(paint.sampler == i && r.sources[paint.source] == sources[i] && paint.component == components[i],
              "Weighted ground: the weight of paint " + std::to_string(i));
      require(paint.companions == 8u << i, "Weighted ground: the normal map of paint " + std::to_string(i));
    }
    require(!recipe(weightedGround(true, false)).valid, "Weighted ground: a paint with a coordinate of its own is taken.");
    require(!recipe(weightedGround(false, true)).valid, "Weighted ground: a constant is taken as a weight.");
  }

  void testWeightedRecord() {
    ShaderLayersWeightedRecord r;
    r.paintCount = 7;
    r.tint = true;
    r.endToLinear = true;
    r.followed = true;
    r.mapBasis = SHADER_LAYERS_BASIS_POSITION;
    for (uint32_t i = 0; i < 7; ++i) {
      ShaderLayersWeightedRecord::Paint& paint = r.paints[i];
      paint.colour = 100 + i;
      paint.sampler = 20 + i;
      paint.normal = i == 2 ? 0xFFFFu : 200 + i;
      paint.roughness = i == 3 ? 0xFFFFu : 300 + i;
      paint.feedbackStamp = 400 + i;
      paint.roughnessConstant = i == 4 ? -1.f : 0.125f * float(i);
      paint.weight = (i * 3 + 1) % 8;
      paint.encode = i % 2 == 0;
      paint.normalXY = i % 3 == 0;
    }
    for (uint32_t i = 0; i < 8; ++i) {
      r.map[i / 4][i % 4] = 0.37f * float(i) - 1.f;
    }
    const std::vector<ShaderLayersEntry> entries = packShaderLayers(r);
    require(entries.size() == SHADER_LAYERS_ENTRY_COUNT(1), "weighted record: entry count");
    const uint32_t flags = shader_layers::word(entries, 0);
    require((flags & SHADER_LAYERS_FLAG_WEIGHTED) && !(flags & SHADER_LAYERS_FLAG_REPLACED) &&
            ((flags >> SHADER_LAYERS_MAP_COUNT_SHIFT) & 3u) == 0 && ((flags >> SHADER_LAYERS_MODE_SHIFT) & 7u) == SHADER_LAYERS_MODE_BASE,
            "weighted record: the flags the groups are walked by");
    const ShaderLayersWeightedRecord u = unpackWeightedShaderLayers(entries);
    require(u.paintCount == 7 && u.tint && u.endToLinear && u.followed && u.mapBasis == r.mapBasis && u.map == r.map, "weighted record: flags and map");
    for (uint32_t i = 0; i < 7; ++i) {
      const ShaderLayersWeightedRecord::Paint& a = r.paints[i];
      const ShaderLayersWeightedRecord::Paint& b = u.paints[i];
      require(a.colour == b.colour && a.sampler == b.sampler && a.normal == b.normal && a.roughness == b.roughness &&
              a.feedbackStamp == b.feedbackStamp && a.roughnessConstant == b.roughnessConstant && a.weight == b.weight &&
              a.encode == b.encode && a.normalXY == b.normalXY, "weighted record: paint " + std::to_string(i));
    }
    require(packShaderLayers(ShaderLayersWeightedRecord()).empty(), "weighted record: no paints pack to nothing");
  }

  ConstantTable halfConstants() {
    ConstantTable half;
    for (uint32_t r = 0; r < 224; ++r) {
      half[r] = { 0.5f, 0.5f, 0.5f, 0.5f };
    }
    return half;
  }

  // Shaders outside the ground that once gave wrong recipes, and their neighbours that must keep theirs.
  void testFalsePositives() {
    // A third layer blended in by a vertex value under the same light as the other two must not be dropped.
    const DxsoLayerShader vertexBlend = analyze(layer_shaders::kVertexBlendLayer.data(), layer_shaders::kVertexBlendLayer.size());
    const DxsoLayerRecipe r1 = dxsoLayerRecipe(vertexBlend, makeDraw(halfConstants()));
    require(!r1.valid, "False positive: a layer blended in by a vertex value gives " + describe(r1));
    // Textures weighed by constants are a selector, not a mix.
    const DxsoLayerShader selector = analyze(layer_shaders::kChannelSelector.data(), layer_shaders::kChannelSelector.size());
    const DxsoLayerRecipe r2 = dxsoLayerRecipe(selector, makeDraw(halfConstants()));
    require(!r2.valid, "False positive: a constant-weighted selector gives " + describe(r2));
    // A specular map and a cube reflection under their own light stay outside the mix, and the recipe stays.
    const DxsoLayerShader glossy = analyze(layer_shaders::kGlossy.data(), layer_shaders::kGlossy.size());
    const DxsoLayerRecipe r3 = dxsoLayerRecipe(glossy, makeDraw(halfConstants()));
    require(r3.valid && r3.layerCount == 2 && r3.paints[0] == 1 && r3.paints[1] == 3, "Glossy object: " + describe(r3));
    // Declared samplers that do not reach the colour do not reject the recipe.
    const DxsoLayerShader unused = analyze(layer_shaders::kUnusedSamplers.data(), layer_shaders::kUnusedSamplers.size());
    const DxsoLayerRecipe r4 = dxsoLayerRecipe(unused, makeDraw(halfConstants()));
    require(r4.valid && r4.layerCount == 2, "Unused samplers: " + describe(r4));
    // Ground with one paint and a specular map added under the light keeps its one-paint recipe.
    const DxsoLayerShader specular = analyze(layer_shaders::kOnePaintSpecular.data(), layer_shaders::kOnePaintSpecular.size());
    const DxsoLayerRecipe r5 = dxsoLayerRecipe(specular, makeDraw(layer_shaders::onePaintSpecularConstants()));
    require(r5.valid && r5.layerCount == 1 && r5.paints[0] == 3, "One paint with a specular map: " + describe(r5));
  }

  // ---------------------------------------------------------------------------------------------------------------------
  // Census over scans of recorded frames, one folder of text files per recording: every draw of the sampled frames, its
  // shader pair, its stages and constants.

  struct ScanDraw {
    uint64_t call = 0;
    std::string vs, ps;
    uint32_t targets = 0;
    uint32_t bound = 0;
    ConstantTable psConstants, vsConstants;
    uint32_t psBools = 0, vsBools = 0;
    bool vertexData = false;
  };

  const char* sourceName(DxsoLayerCoordinate::Source s) {
    switch (s) {
    case DxsoLayerCoordinate::Source::Texcoord: return "texcoord";
    case DxsoLayerCoordinate::Source::Position: return "position";
    case DxsoLayerCoordinate::Source::Normal: return "normal";
    default: return "none";
    }
  }

  std::string constantKey(const ConstantTable& t, uint32_t bools) {
    std::string key = hex(bools);
    for (const auto& [reg, v] : t) {
      char b[96];
      std::snprintf(b, sizeof(b), ";%u:%.6g,%.6g,%.6g,%.6g", reg, v[0], v[1], v[2], v[3]);
      key += b;
    }
    return key;
  }

  uint64_t textKey(const std::string& text) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (const char c : text) {
      h = (h ^ uint8_t(c)) * 0x100000001b3ull;
    }
    return h;
  }

  // A vertex shader of a recording: its graph, the constants each output can depend on, and the registers of the
  // constants the runtime's replay patches, which its keys leave out (the placement stands in for them).
  struct CensusVertexShader {
    DxsoShaderMath math;
    DxsoOutputConstants outputs;
    DxsoConstantMask patched = {};
  };

  // A recording's constant names for shaders whose constant table was stripped: per vertex shader hash, each name with
  // its first register and register count.
  using NameTable = std::unordered_map<std::string, std::vector<std::tuple<std::string, uint32_t, uint32_t>>>;

  // Reads lines of "shader name register count".
  NameTable readNames(const char* pPath) {
    NameTable table;
    std::ifstream in(pPath);
    std::string shader;
    std::string name;
    uint32_t reg = 0;
    uint32_t count = 0;
    while (in >> shader >> name >> reg >> count) {
      table[shader].emplace_back(name, reg, count);
    }
    return table;
  }

  // The registers of the float constants named in a comma separated list, from the shader's constant table, or from the
  // name table when the shader has none.
  DxsoConstantMask namedRegisters(const std::vector<uint32_t>& code, const std::string& names, const NameTable& table,
                                  const std::string& shader) {
    DxsoConstantMask mask = {};
    if (names.empty() || code.empty()) {
      return mask;
    }
    const auto add = [&](const std::string& name, uint32_t first, uint32_t count) {
      if (("," + names + ",").find("," + name + ",") == std::string::npos) {
        return;
      }
      for (uint32_t reg = first; reg < first + count && reg < 256; ++reg) {
        mask[reg / 64] |= 1ull << (reg % 64);
      }
    };
    const auto found = table.find(shader);
    if (found != table.end()) {
      for (const auto& [name, first, count] : found->second) {
        add(name, first, count);
      }
      return mask;
    }
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, code[0] & 0xFFu, (code[0] >> 8) & 0xFFu };
    DxsoDecodeContext decoder(info);
    DxsoCodeIter iter(code.data() + 1);
    while (decoder.decodeInstruction(iter)) {
    }
    for (const DxsoCtab::Constant& c : decoder.getCtabInfo().m_constantData) {
      if (c.registerSet == 2) {
        add(c.name, c.registerIndex, c.registerCount);
      }
    }
    return mask;
  }

  // The runtime's map key (D3D9Rtx::layerMaps): the recipe's textures, the shaders, the vertex bools, and the vertex
  // constants that reach the position and the outputs the maps read. The replay's patched registers are left out, as
  // the capture's constant hash leaves them out and takes the placement instead.
  uint64_t mapKeyOf(const std::string& shaders, const DxsoLayerShader& pixel, const DxsoLayerRecipe& recipe, const DxsoOutputConstants& outputs,
                    const DxsoConstantMask& patched, const ConstantTable& vertexConstants, uint32_t vertexBools, int capturedTexcoord,
                    std::string* pKept = nullptr) {
    const uint32_t mapInputs = dxsoLayerMapInputs(pixel, recipe);
    DxsoKeptConstants kept;
    const bool analysed = dxsoLayerMapConstants(outputs, pixel.math, mapInputs, capturedTexcoord, -1, kept);
    std::vector<float> registers(256 * 4, 0.f);
    for (const auto& [reg, v] : vertexConstants) {
      const bool isPatched = reg < 256 && ((patched[reg / 64] >> (reg % 64)) & 1);
      for (uint32_t c = 0; c < 4 && reg < 256 && !isPatched; ++c) {
        registers[reg * 4 + c] = v[c];
      }
    }
    std::string text = shaders + "|" + hex(vertexBools) + "|" + hex(mapInputs) + "|" + std::to_string(recipe.mask) + "|" +
                       std::to_string(recipe.detail) + "|" + std::to_string(recipe.detail >= 0 ? recipe.detailForm.gainInput : -1);
    for (uint32_t i = 0; i < recipe.layerCount; ++i) {
      text += "|s" + std::to_string(recipe.paints[i]);
    }
    if (analysed) {
      const DxsoOutputConstants::FoldedValues folds = outputs.keepConstants(kept, patched, registers.data(), 256);
      if (pKept != nullptr) {
        for (uint32_t c = 0; c < 1024; ++c) {
          if (registers[c] != 0.f) {
            *pKept += " c" + std::to_string(c / 4) + "." + "xyzw"[c % 4] + "=" + std::to_string(registers[c]);
          }
        }
        for (size_t f = 0; f < outputs.folds.size() && f < folds.size(); ++f) {
          *pKept += " f" + std::to_string(f) + "=" + std::to_string(folds[f]);
        }
      }
      registers.insert(registers.end(), folds.begin(), folds.begin() + std::min(folds.size(), outputs.folds.size()));
    }
    text.append(reinterpret_cast<const char*>(registers.data()), registers.size() * sizeof(float));
    return textKey(text);
  }

  // The runtime's keys, replayed over the draws (documentation/ShaderLayers.md, "Cache keys"). A key's recipe and maps
  // are those of its first draw, and each later draw's own must equal them.
  struct CensusKeys {
    // A stored recipe: its index in the results, and the runtime's tries of a failed one.
    struct Stored {
      uint32_t index = 0;
      uint32_t tries = 0;
      uint32_t triedKey = 0;
    };
    struct Family {
      bool started = false;
      uint64_t seed = 0;
      DxsoLayerKeyFamily keys;
      std::unordered_map<uint64_t, Stored> recipes;
    };
    std::unordered_map<std::string, Family> families;
    std::unordered_map<uint64_t, std::string> maps;
    std::unordered_map<std::string, uint32_t> oldMaps;
    // Per pixel shader: the old and new recipe keys and the distinct recipes.
    std::map<std::string, std::array<uint32_t, 2>> keysOf;
    std::map<std::string, std::unordered_map<std::string, bool>> recipesOf;
    uint64_t draws = 0;
    uint64_t recipeDifferences = 0;
    uint64_t retried = 0;
    // Retries in the current frame for families without and with a valid recipe.
    std::array<uint32_t, 2> retriesThisFrame = {};
    // Of the differing draws, those whose key has no tries left.
    uint64_t outOfTries = 0;
    // Draws whose own derivation failed while their key holds a valid recipe, by the reason.
    std::map<std::string, uint64_t> standIns;
    uint64_t mapDraws = 0;
    uint64_t mapDifferences = 0;
    // The time the coordinates of the stored recipes took, in all and at most for one draw.
    double mapMs = 0.0;
    double maxMapMs = 0.0;
    uint64_t rekeyed = 0;
    // Keys first met in the current frame: old recipe keys, new recipe keys, old map keys, new map keys.
    std::array<uint32_t, 6> frame = {};
  };

  int census(int argc, char** argv) {
    std::unordered_map<std::string, DxsoLayerShader> pixelShaders;
    std::unordered_map<std::string, CensusVertexShader> vertexShaders;
    std::unordered_map<std::string, uint32_t> keys;
    std::vector<DxsoLayerRecipe> results;
    CensusKeys census;
    const char* pPatched = std::getenv("LAYER_CENSUS_PATCHED");
    const std::string patchedNames = pPatched != nullptr ? pPatched : "";
    const char* pNames = std::getenv("LAYER_CENSUS_NAMES");
    const bool debugMaps = std::getenv("LAYER_CENSUS_DEBUG_MAPS") != nullptr;
    const NameTable nameTable = pNames != nullptr ? readNames(pNames) : NameTable();
    for (int a = 2; a < argc; ++a) {
      const std::filesystem::path dir(argv[a]);
      const std::string scan = dir.filename().string();
      std::vector<std::filesystem::path> files;
      for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        files.push_back(entry.path());
      }
      std::sort(files.begin(), files.end());
      for (const std::filesystem::path& path : files) {
        const std::string name = path.filename().string();
        if (name.size() < 6 || name[0] != 'f' || path.extension() != ".txt") {
          continue;
        }
        const std::string frame = name.substr(1, name.size() - 5);
        census.frame = {};
        census.retriesThisFrame = {};
        std::ifstream in(path);
        std::string line;
        ScanDraw d;
        bool open = false;
        while (std::getline(in, line)) {
          std::istringstream ls(line);
          std::string tag;
          ls >> tag;
          if (tag == "D") {
            std::string kind, word;
            d = ScanDraw();
            ls >> d.call >> kind >> word >> d.vs >> word >> d.ps;
            open = kind != "U";
          } else if (tag == "T") {
            uint32_t stage;
            std::string ptr, word;
            int k = -1, use = 0;
            ls >> stage >> ptr >> word >> k;
            if (k >= 0) {
              std::string size, lv, levels, u;
              ls >> size >> lv >> levels >> u >> use;
            }
            if (stage < 16) {
              d.bound |= 1u << stage;
              d.targets |= (use & 3) ? 1u << stage : 0u;
            }
          } else if (tag == "PC" || tag == "VC") {
            uint32_t reg;
            std::array<float, 4> v;
            ls >> reg >> v[0] >> v[1] >> v[2] >> v[3];
            (tag == "PC" ? d.psConstants : d.vsConstants)[reg] = v;
          } else if (tag == "PB" || tag == "VB") {
            std::string h;
            ls >> h;
            (tag == "PB" ? d.psBools : d.vsBools) = uint32_t(std::stoul(h, nullptr, 16));
          } else if (tag == "DECL") {
            d.vertexData = true;
          } else if (tag == "E" && open) {
            open = false;
            if (d.ps == "0000000000000000") {
              continue;
            }
            auto shaderIt = pixelShaders.find(d.ps);
            if (shaderIt == pixelShaders.end()) {
              const std::vector<uint32_t> code = words(readFile(dir / "shaders" / (d.ps + ".ps")));
              shaderIt = pixelShaders.emplace(d.ps, dxsoAnalyzeLayerShader(code.data(), code.size())).first;
            }
            // Only the constants the shader reads are part of the key.
            ConstantTable readConstants;
            for (const DxsoMathNode& n : shaderIt->second.math.nodes) {
              if (n.op == DxsoMathOp::Relative) {
                readConstants = d.psConstants;
                break;
              }
              if (n.op == DxsoMathOp::Constant && d.psConstants.count(n.reg)) {
                readConstants[n.reg] = d.psConstants[n.reg];
              }
            }
            const std::string key = d.ps + "|" + hex(d.targets) + "|" + constantKey(readConstants, d.psBools);
            auto keyIt = keys.find(key);
            if (keyIt == keys.end()) {
              const DxsoLayerRecipe r = dxsoLayerRecipe(shaderIt->second, makeDraw(d.psConstants, d.psBools, d.targets));
              keyIt = keys.emplace(key, uint32_t(results.size())).first;
              results.push_back(r);
              ++census.frame[0];
              ++census.keysOf[d.ps][0];
              std::cout << "K " << keyIt->second << " ps " << d.ps << " targets 0x" << hex(d.targets) << " | " << describe(r) << "\n";
            }
            std::cout << "U " << scan << " " << frame << " " << d.call << " " << keyIt->second << " vs " << d.vs << "\n";
            const DxsoLayerRecipe& r = results[keyIt->second];

            // The runtime's recipe key. The first draw of a key derives its recipe, which is this draw's own under the
            // old key of every read constant. A failed one from step 3 on is tried again as the runtime does: for a draw
            // under other constants, at most 8 times per key, and per frame 4 times for families with a valid recipe and
            // once for those without.
            const std::string familyName = d.ps + "|" + hex(d.targets) + "|" + hex(d.psBools);
            CensusKeys::Family& family = census.families[familyName];
            if (!family.started) {
              family.started = true;
              family.seed = textKey(familyName);
              family.keys.start(shaderIt->second, d.targets, 0);
            }
            const DxsoLayerDraw pixelDraw = makeDraw(d.psConstants, d.psBools, d.targets);
            uint64_t newKey = family.keys.key(family.seed, pixelDraw.constants, 224);
            const auto keep = [&](uint32_t tries) {
              const bool learnt = family.keys.learn(shaderIt->second, r);
              const bool settled = family.keys.settle(r, pixelDraw.constants, [&](const DxsoShaderMath::Constants& constants) {
                ++census.frame[4];
                DxsoLayerDraw other = pixelDraw;
                other.constants = constants;
                return dxsoLayerRecipe(shaderIt->second, other);
              });
              if (learnt || settled) {
                family.recipes.clear();
                newKey = family.keys.key(family.seed, pixelDraw.constants, 224);
                ++census.rekeyed;
                ++census.frame[5];
              }
              return family.recipes.insert_or_assign(newKey, CensusKeys::Stored { keyIt->second, tries, keyIt->second }).first;
            };
            auto newIt = family.recipes.find(newKey);
            if (newIt == family.recipes.end()) {
              newIt = keep(0);
              ++census.frame[1];
              ++census.keysOf[d.ps][1];
            } else if (!results[newIt->second.index].valid && results[newIt->second.index].step >= 3 && newIt->second.tries < 8 &&
                       census.retriesThisFrame[family.keys.learned] < (family.keys.learned ? 4u : 1u) &&
                       newIt->second.triedKey != keyIt->second) {
              ++census.retried;
              ++census.retriesThisFrame[family.keys.learned];
              CensusKeys::Stored& tried = newIt->second;
              ++tried.tries;
              tried.triedKey = keyIt->second;
              std::cout << "T " << scan << " " << frame << " " << d.call << " ps " << d.ps << " try " << tried.tries << " | "
                        << (r.valid ? "ok" : r.reason) << "\n";
              if (r.valid) {
                newIt = keep(tried.tries);
              }
            }
            ++census.draws;
            const DxsoLayerRecipe& stored = results[newIt->second.index];
            census.recipesOf[d.ps][describe(r)] = true;
            if (!dxsoSameLayerRecipe(stored, r)) {
              if (stored.valid && !r.valid) {
                ++census.standIns["step " + std::to_string(r.step) + ": " + r.reason.substr(0, r.reason.find(" ("))];
                std::cout << "W " << scan << " " << frame << " " << d.call << " ps " << d.ps << " | own " << describe(r) << "\n";
              } else {
                ++census.recipeDifferences;
                census.outOfTries += newIt->second.tries >= 8 ? 1 : 0;
                std::cout << "X " << scan << " " << frame << " " << d.call << " ps " << d.ps << " | stored " << describe(stored)
                          << " | own " << describe(r) << "\n";
              }
            }
            if ((r.valid || stored.valid) && d.vertexData) {
              auto vsIt = vertexShaders.find(d.vs);
              if (vsIt == vertexShaders.end()) {
                const std::vector<uint32_t> code = words(readFile(dir / "shaders" / (d.vs + ".vs")));
                const DxsoProgramInfo info { DxsoProgramType::VertexShader, code[0] & 0xFFu, (code[0] >> 8) & 0xFFu };
                CensusVertexShader v;
                v.math = analyzeShaderMath(info, DxsoCodeIter(code.data() + 1), true);
                v.outputs = analyzeOutputConstants(info, DxsoCodeIter(code.data() + 1));
                v.patched = namedRegisters(code, patchedNames, nameTable, d.vs);
                vsIt = vertexShaders.emplace(d.vs, std::move(v)).first;
              }
              const DxsoShaderMath& vertexMath = vsIt->second.math;
              const DxsoLayerDraw vdraw = makeDraw(d.vsConstants, d.vsBools);
              // The coordinates of a recipe's textures and of its gain, one line each when printed (C and G lines).
              const auto coordinatesOf = [&](const DxsoLayerRecipe& recipe, bool print) {
                std::string coordinates;
                std::vector<uint32_t> samplers;
                for (uint32_t i = 0; i < recipe.layerCount; ++i) {
                  samplers.push_back(recipe.paints[i]);
                }
                if (recipe.mask >= 0) {
                  samplers.push_back(uint32_t(recipe.mask));
                }
                if (recipe.detail >= 0) {
                  samplers.push_back(uint32_t(recipe.detail));
                }
                for (uint32_t s : samplers) {
                  const DxsoLayerCoordinate c = dxsoLayerCoordinate(vertexMath, vdraw.constants, vdraw.bools, shaderIt->second.math, s);
                  std::ostringstream o;
                  o << " s" << s << " ";
                  if (c.source == DxsoLayerCoordinate::Source::None) {
                    o << "none " << c.reason;
                  } else {
                    o << sourceName(c.source) << " " << c.set;
                    for (const auto& row : c.rows) {
                      for (float v : row) {
                        o << " " << v;
                      }
                    }
                  }
                  if (print) {
                    std::cout << "C " << scan << " " << frame << " " << d.call << o.str() << "\n";
                  }
                  coordinates += o.str() + ";";
                }
                if (recipe.detail >= 0 && recipe.detailForm.gainInput >= 0) {
                  const DxsoLayerCoordinate g = dxsoLayerInputSource(vertexMath, vdraw.constants, vdraw.bools, shaderIt->second.math,
                                                                     uint32_t(recipe.detailForm.gainInput));
                  std::ostringstream o;
                  o << " " << sourceName(g.source);
                  if (g.source == DxsoLayerCoordinate::Source::None) {
                    o << " " << g.reason;
                  } else {
                    for (float v : g.rows[0]) {
                      o << " " << v;
                    }
                  }
                  if (print) {
                    std::cout << "G " << scan << " " << frame << " " << d.call << o.str() << "\n";
                  }
                  coordinates += o.str();
                }
                return coordinates;
              };
              if (r.valid) {
                coordinatesOf(r, true);
              }

              // The runtime's map key: the stored recipe's textures, the vertex shader, and the vertex constants that
              // reach the position and the outputs the maps read, without the patched registers. The recording holds
              // no captured texture coordinate, so the coordinates come from the vertex's own sets as above.
              if (stored.valid) {
                const auto begin = std::chrono::steady_clock::now();
                const std::string coordinates = coordinatesOf(stored, false);
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
                census.mapMs += ms;
                census.maxMapMs = std::max(census.maxMapMs, ms);
                std::string kept;
                const uint64_t mapKey = mapKeyOf(d.ps + "|" + d.vs, shaderIt->second, stored, vsIt->second.outputs, vsIt->second.patched,
                                                 d.vsConstants, d.vsBools, -1, debugMaps ? &kept : nullptr);
                if (debugMaps) {
                  std::cout << "N " << scan << " " << frame << " " << d.call << " vs " << d.vs << " ps " << d.ps << " |" << kept << "\n";
                }
                ++census.mapDraws;
                const std::string oldMap = std::to_string(keyIt->second) + "|" + d.vs + "|" + constantKey(d.vsConstants, d.vsBools);
                if (census.oldMaps.emplace(oldMap, 0).second) {
                  ++census.frame[2];
                }
                const auto [mapIt, newMap] = census.maps.emplace(mapKey, coordinates);
                census.frame[3] += newMap ? 1 : 0;
                if (mapIt->second != coordinates) {
                  ++census.mapDifferences;
                  std::cout << "Y " << scan << " " << frame << " " << d.call << " vs " << d.vs << " ps " << d.ps << " | stored" << mapIt->second
                            << " | own" << coordinates << "\n";
                }
              }
            }
          }
        }
        std::cout << "F " << scan << " " << frame << " new keys: recipes old " << census.frame[0] << " new " << census.frame[1]
                  << ", maps old " << census.frame[2] << " new " << census.frame[3] << ", tried under other constants "
                  << census.frame[4] << ", keyed again " << census.frame[5] << "\n";
      }
    }
    for (const auto& [ps, counts] : census.keysOf) {
      std::cout << "R ps " << ps << " old keys " << counts[0] << " new keys " << counts[1] << " recipes " << census.recipesOf[ps].size() << "\n";
    }
    for (const auto& [reason, count] : census.standIns) {
      std::cout << "V " << count << " draws failed by themselves under a valid stored recipe: " << reason << "\n";
    }
    std::cout << "draws " << census.draws << ", recipes that differ from the stored one " << census.recipeDifferences
              << " (keys out of tries " << census.outOfTries << "), failed recipes tried again " << census.retried << ", families keyed again " << census.rekeyed
              << "; draws with coordinates " << census.mapDraws
              << ", old map keys " << census.oldMaps.size() << ", new map keys " << census.maps.size()
              << ", coordinates that differ from the stored ones " << census.mapDifferences << "; coordinates worked out in "
              << census.mapMs << " ms, " << census.maxMapMs << " ms at most for one draw\n";
    std::cout << "keys " << results.size() << "\n";
    return 0;
  }

  // Pixel shaders without draws, dumped (FS_*.dxso) or extracted from a recording (*.ps): constants of 0.5.
  int shaderCensus(const char* pDirectory) {
    ConstantTable half;
    for (uint32_t r = 0; r < 224; ++r) {
      half[r] = { 0.5f, 0.5f, 0.5f, 0.5f };
    }
    const DxsoLayerDraw draw = makeDraw(half);
    for (const auto& entry : std::filesystem::directory_iterator(pDirectory)) {
      const std::string name = entry.path().filename().string();
      const bool dumped = entry.path().extension() == ".dxso" && name.rfind("FS_", 0) == 0;
      if (!dumped && entry.path().extension() != ".ps") {
        continue;
      }
      const std::vector<uint32_t> code = words(readFile(entry.path()));
      const DxsoLayerShader shader = dxsoAnalyzeLayerShader(code.data(), code.size());
      std::cout << "S " << name << " | " << describe(dxsoLayerRecipe(shader, draw)) << "\n";
    }
    return 0;
  }
}

namespace {
  // Evaluates a pixel shader's colour with values read from standard input, for checking the graph against another
  // evaluator: lines "C reg x y z w", "I reg x y z w", "T sampler x y z w", "B mask"; "E" evaluates and prints oC0.
  int evaluateShader(const char* pPath) {
    const std::vector<uint32_t> code = words(readFile(pPath));
    const DxsoLayerShader shader = dxsoAnalyzeLayerShader(code.data(), code.size());
    std::cout << "valid " << shader.valid << " " << shader.reason << " paints 0x" << hex(shader.paintCandidates) << " lights 0x"
              << hex(shader.structuralLights) << " cut 0x" << hex(shader.cut) << " leaf 0x" << hex(shader.leaf) << " read 0x" << hex(shader.read) << "\n";
    ConstantTable constants;
    std::map<uint32_t, std::array<float, 4>> inputs, texels;
    uint32_t bools = 0;
    std::string line;
    while (std::getline(std::cin, line)) {
      std::istringstream ls(line);
      std::string tag;
      ls >> tag;
      uint32_t reg = 0;
      std::array<float, 4> v = {};
      if (tag == "C" || tag == "I" || tag == "T") {
        ls >> reg >> v[0] >> v[1] >> v[2] >> v[3];
        (tag == "C" ? constants : tag == "I" ? inputs : texels)[reg] = v;
      } else if (tag == "B") {
        ls >> std::hex >> bools;
      } else if (tag == "E") {
        const DxsoLayerDraw draw = makeDraw(constants, bools);
        const auto in = [&](uint32_t r, std::array<float, 4>& t) { t = inputs.count(r) ? inputs[r] : std::array<float, 4> { 0.5f, 0.5f, 0.5f, 0.5f }; return true; };
        const auto tex = [&](uint32_t r, std::array<float, 4>& t) { t = texels.count(r) ? texels[r] : std::array<float, 4> { 0.5f, 0.5f, 0.5f, 0.5f }; return true; };
        float out[4] = {};
        const uint32_t roots[4] = { shader.math.color[0], shader.math.color[1], shader.math.color[2], shader.math.color[3] };
        const bool ok = shader.math.evaluateMany(roots, roots[3] ? 4 : 3, draw.constants, out, in, tex, draw.bools);
        char b[160];
        std::snprintf(b, sizeof(b), "out %d %.7g %.7g %.7g %.7g\n", ok, out[0], out[1], out[2], out[3]);
        std::cout << b;
        // The first node that cannot be evaluated while its arguments can.
        for (uint32_t id = 1; !ok && id < shader.math.nodes.size(); ++id) {
          float v = 0;
          if (shader.math.evaluate(id, draw.constants, v, in, tex, draw.bools)) {
            continue;
          }
          const DxsoMathNode& n = shader.math.nodes[id];
          std::cout << "  node " << id << " op " << int(n.op) << " reg " << n.reg << "." << n.component;
          for (uint32_t a : n.args) {
            float av = 0;
            const bool aok = a && shader.math.evaluate(a, draw.constants, av, in, tex, draw.bools);
            std::cout << " arg " << a << (aok ? "=" + std::to_string(av) : std::string(a ? "=fail" : ""));
          }
          std::cout << "\n";
          break;
        }
      }
    }
    return 0;
  }
}

namespace {
  // A hand-assembled vertex and pixel shader pair for the hit maps. The vertex shader places the mesh with c0 and c1 (the
  // replay's world placement), writes the captured texture coordinate (texcoord0), a coordinate from the position
  // (texcoord1), a warped one (texcoord2) and the mesh's normal (texcoord3).
  const uint32_t kHitVertexShader[] = {
    0xFFFE0300,
    0x0200001F, 0x80000000, 0x900F0000, // dcl_position v0
    0x0200001F, 0x80000005, 0x900F0001, // dcl_texcoord0 v1
    0x0200001F, 0x80000003, 0x900F0002, // dcl_normal v2
    0x0200001F, 0x80000000, 0xE00F0000, // dcl_position o0
    0x0200001F, 0x80000005, 0xE00F0001, // dcl_texcoord0 o1
    0x0200001F, 0x80010005, 0xE00F0002, // dcl_texcoord1 o2
    0x0200001F, 0x80020005, 0xE00F0003, // dcl_texcoord2 o3
    0x0200001F, 0x80030005, 0xE00F0004, // dcl_texcoord3 o4
    0x04000004, 0xE00F0000, 0x90E40000, 0xA0E40000, 0xA0E40001, // mad o0, v0, c0, c1
    0x04000004, 0xE00F0001, 0x90E40001, 0xA0E40004, 0xA0E40005, // mad o1, v1, c4, c5
    0x03000005, 0xE00F0002, 0x90A80000, 0xA0000002,             // mul o2, v0.xzzz, c2.x
    0x03000005, 0xE00F0003, 0x90E40000, 0x90E40000,             // mul o3, v0, v0
    0x02000001, 0xE00F0004, 0x90E40002,                         // mov o4, v2
    0x0000FFFF,
  };

  const uint32_t kHitPixelShader[] = {
    0xFFFF0300,
    0x0200001F, 0x80000005, 0x900F0000, // dcl_texcoord0 v0
    0x0200001F, 0x80010005, 0x900F0001, // dcl_texcoord1 v1
    0x0200001F, 0x80020005, 0x900F0002, // dcl_texcoord2 v2
    0x0200001F, 0x80030005, 0x900F0003, // dcl_texcoord3 v3
    0x0200001F, 0x90000000, 0xA00F0800, // dcl_2d s0
    0x0200001F, 0x90000000, 0xA00F0801, // dcl_2d s1
    0x0200001F, 0x90000000, 0xA00F0802, // dcl_2d s2
    0x03000042, 0x800F0000, 0x90E40000, 0xA0E40800, // texld r0, v0, s0
    0x03000042, 0x800F0001, 0x90E40001, 0xA0E40801, // texld r1, v1, s1
    0x03000042, 0x800F0002, 0x90E40002, 0xA0E40802, // texld r2, v2, s2
    0x03000002, 0x800F0000, 0x80E40000, 0x80E40001, // add r0, r0, r1
    0x03000002, 0x800F0000, 0x80E40000, 0x80E40002, // add r0, r0, r2
    0x03000005, 0x800F0000, 0x80E40000, 0x90550003, // mul r0, r0, v3.y
    0x02000001, 0x800F0800, 0x80E40000,             // mov oC0, r0
    0x0000FFFF,
  };

  // Asphalt as a road shader reads it: a paint with texcoord0.xy and a strip with markings with texcoord0.zw.
  const uint32_t kTwoCoordinatePixelShader[] = {
    0xFFFF0300,
    0x0200001F, 0x80000005, 0x900F0000, // dcl_texcoord0 v0
    0x0200001F, 0x90000000, 0xA00F0800, // dcl_2d s0
    0x0200001F, 0x90000000, 0xA00F0801, // dcl_2d s1
    0x03000042, 0x800F0000, 0x90E40000, 0xA0E40800, // texld r0, v0, s0
    0x03000042, 0x800F0001, 0x90EE0000, 0xA0E40801, // texld r1, v0.zwzw, s1
    0x03000002, 0x800F0000, 0x80E40000, 0x80E40001, // add r0, r0, r1
    0x02000001, 0x800F0800, 0x80E40000,             // mov oC0, r0
    0x0000FFFF,
  };

  void requireRow(const std::array<float, 4>& row, std::array<float, 4> want, const std::string& what) {
    for (uint32_t i = 0; i < 4; ++i) {
      require(closeTo(row[i], want[i]), what + ": column " + std::to_string(i) + " is " + std::to_string(row[i]) + ", not " +
              std::to_string(want[i]));
    }
  }

  void testHitMaps() {
    const DxsoLayerShader pixel = analyze(kHitPixelShader, std::size(kHitPixelShader));
    require(pixel.valid, "hit maps: the pixel shader is analysed: " + pixel.reason);
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 0, 3 };
    const DxsoShaderMath vertexMath = analyzeShaderMath(info, DxsoCodeIter(kHitVertexShader + 1), true);
    require(vertexMath.clipPosition[3] != 0, "hit maps: the vertex shader's position is analysed");
    // The game's constants put the camera in c0 and c1; the replay's make them the world placement.
    const ConstantTable game = { { 0, { 0.3f, 0.7f, 0.2f, 2.f } }, { 1, { 1.f, 1.f, 1.f, 1.f } }, { 2, { 0.1f, 0.f, 0.f, 0.f } },
                                 { 4, { 4.f, 8.f, 1.f, 1.f } }, { 5, { 0.5f, 0.25f, 0.f, 0.f } } };
    ConstantTable replay = game;
    replay[0] = { 2.f, 2.f, 2.f, 1.f };
    replay[1] = { 10.f, 20.f, 30.f, 0.f };
    DxsoLayerVertex vertex;
    vertex.pMath = &vertexMath;
    vertex.constants = makeDraw(game).constants;
    vertex.replayConstants = makeDraw(replay).constants;
    vertex.bools = [](uint32_t) { return false; };
    vertex.capturedSemantic = int(uint32_t(DxsoUsage::Texcoord) << 4);

    // The captured coordinate itself.
    const DxsoLayerHitMap captured = dxsoLayerHitCoordinate(vertex, pixel.math, 0);
    require(captured.basis == DxsoLayerHitMap::Basis::Texcoord, "hit maps: s0 reads the captured coordinate: " + captured.reason);
    requireRow(captured.rows[0], { 1.f, 0.f, 0.f, 0.f }, "hit maps: s0 u");
    requireRow(captured.rows[1], { 0.f, 1.f, 0.f, 0.f }, "hit maps: s0 v");

    // The position's x and z times 0.1, with the world at 2 x position + (10, 20, 30).
    const DxsoLayerHitMap position = dxsoLayerHitCoordinate(vertex, pixel.math, 1);
    require(position.basis == DxsoLayerHitMap::Basis::Position, "hit maps: s1 reads the position: " + position.reason);
    requireRow(position.rows[0], { 0.05f, 0.f, 0.f, -0.5f }, "hit maps: s1 u");
    requireRow(position.rows[1], { 0.f, 0.f, 0.05f, -1.5f }, "hit maps: s1 v");

    // A warped coordinate has no affine map and is rejected.
    const DxsoLayerHitMap warped = dxsoLayerHitCoordinate(vertex, pixel.math, 2);
    require(warped.basis == DxsoLayerHitMap::Basis::None, "hit maps: s2 is warped and has no map");

    // The mesh normal's y, through a placement of scale 2, is the world normal's y.
    const DxsoLayerHitMap gain = dxsoLayerHitGain(vertex, pixel.math, 3 * 4 + 1);
    require(gain.basis == DxsoLayerHitMap::Basis::Normal, "hit maps: v3.y follows the normal: " + gain.reason);
    requireRow(gain.rows[0], { 0.f, 1.f, 0.f, 0.f }, "hit maps: gain");

    // The same shader as a game writes it for a mesh with byte normals: o4 = v2 x c6.x + c6.y, with 2 and -1.
    std::vector<uint32_t> bytes(std::begin(kHitVertexShader), std::end(kHitVertexShader) - 4);
    bytes.insert(bytes.end(), { 0x04000004, 0xE00F0004, 0x90E40002, 0xA0000006, 0xA0550006, 0x0000FFFF }); // mad o4, v2, c6.x, c6.y
    const DxsoShaderMath decodingMath = analyzeShaderMath(info, DxsoCodeIter(bytes.data() + 1), true);
    ConstantTable decodingGame = game;
    decodingGame[6] = { 2.f, -1.f, 0.f, 0.f };
    ConstantTable decodingReplay = replay;
    decodingReplay[6] = decodingGame[6];
    const auto gainOf = [&](uint32_t declType, bool decodes) {
      DxsoLayerVertex mesh = vertex;
      if (decodes) {
        mesh.pMath = &decodingMath;
        mesh.constants = makeDraw(decodingGame).constants;
        mesh.replayConstants = makeDraw(decodingReplay).constants;
      }
      mesh.normalStorage = [declType](uint32_t usageIndex) {
        require(usageIndex == 0, "hit maps: the gain follows another normal");
        return dxsoNormalStorage(declType);
      };
      const DxsoLayerHitMap map = dxsoLayerHitGain(mesh, pixel.math, 3 * 4 + 1);
      require(map.basis == DxsoLayerHitMap::Basis::Normal, "hit maps: a stored normal gives the gain: " + map.reason);
      return map.rows[0];
    };
    // D3DDECLTYPE_D3DCOLOR 4, UBYTE4N 8, USHORT4N 12: the shader's decoding gives the normal back. A wall has 0, not -1.
    for (const uint32_t type : { 4u, 8u, 12u }) {
      requireRow(gainOf(type, true), { 0.f, 1.f, 0.f, 0.f }, "hit maps: gain of a decoded normal, type " + std::to_string(type));
      requireRow(gainOf(type, false), { 0.f, 0.5f, 0.f, 0.5f }, "hit maps: gain of a stored normal, type " + std::to_string(type));
    }
    // FLOAT3 2, FLOAT4 3, SHORT4N 10, DEC3N 14 and FLOAT16_4 16 hold the normal itself, and the maps say what the shader does.
    for (const uint32_t type : { 2u, 3u, 10u, 14u, 16u }) {
      requireRow(gainOf(type, false), { 0.f, 1.f, 0.f, 0.f }, "hit maps: gain of a signed normal, type " + std::to_string(type));
      requireRow(gainOf(type, true), { 0.f, 2.f, 0.f, -1.f }, "hit maps: decoded gain of a signed normal, type " + std::to_string(type));
    }
    // UBYTE4 5 and SHORT4 7 reach the shader as whole numbers.
    requireRow(gainOf(5, false), { 0.f, 127.5f, 0.f, 127.5f }, "hit maps: gain of an UBYTE4 normal");
    requireRow(gainOf(7, false), { 0.f, 32767.f, 0.f, 0.f }, "hit maps: gain of a SHORT4 normal");

    // Without a captured coordinate, s0 is not a map of the position either.
    DxsoLayerVertex uncaptured = vertex;
    uncaptured.capturedSemantic = -1;
    require(dxsoLayerHitCoordinate(uncaptured, pixel.math, 0).basis == DxsoLayerHitMap::Basis::None,
            "hit maps: s0 without a captured coordinate has no map");

    // The warped coordinate captured as the second one gives s2, and the other two keep their bases.
    DxsoLayerVertex two = vertex;
    require(dxsoLayerSecondCoordinate(two, pixel.math, 2) && two.secondSemantic == int((uint32_t(DxsoUsage::Texcoord) << 4) | 2u) &&
            two.secondU == 0 && two.secondV == 1, "hit maps: s2's coordinate is not named");
    const DxsoLayerHitMap second = dxsoLayerHitCoordinate(two, pixel.math, 2);
    require(second.basis == DxsoLayerHitMap::Basis::SecondTexcoord, "hit maps: s2 reads the second coordinate: " + second.reason);
    requireRow(second.rows[0], { 1.f, 0.f, 0.f, 0.f }, "hit maps: s2 u");
    requireRow(second.rows[1], { 0.f, 1.f, 0.f, 0.f }, "hit maps: s2 v");
    require(dxsoLayerHitCoordinate(two, pixel.math, 0).basis == DxsoLayerHitMap::Basis::Texcoord &&
            dxsoLayerHitCoordinate(two, pixel.math, 1).basis == DxsoLayerHitMap::Basis::Position,
            "hit maps: a second coordinate changes the maps of s0 and s1");

    // Two coordinates in one interpolant: without the second capture the strip has no map, with it both have one.
    const DxsoLayerShader road = analyze(kTwoCoordinatePixelShader, std::size(kTwoCoordinatePixelShader));
    DxsoLayerVertex asphalt = vertex;
    require(dxsoLayerHitCoordinate(asphalt, road.math, 0).basis == DxsoLayerHitMap::Basis::Texcoord, "hit maps: the asphalt has no map");
    require(dxsoLayerHitCoordinate(asphalt, road.math, 1).basis == DxsoLayerHitMap::Basis::None,
            "hit maps: the strip has a map without its coordinate");
    require(dxsoLayerSecondCoordinate(asphalt, road.math, 1) && asphalt.secondSemantic == vertex.capturedSemantic &&
            asphalt.secondU == 2 && asphalt.secondV == 3, "hit maps: the strip's coordinate is not texcoord0.zw");
    const DxsoLayerHitMap strip = dxsoLayerHitCoordinate(asphalt, road.math, 1);
    require(strip.basis == DxsoLayerHitMap::Basis::SecondTexcoord, "hit maps: the strip reads the second coordinate: " + strip.reason);
    requireRow(strip.rows[0], { 1.f, 0.f, 0.f, 0.f }, "hit maps: strip u");
    requireRow(strip.rows[1], { 0.f, 1.f, 0.f, 0.f }, "hit maps: strip v");
    require(dxsoLayerHitCoordinate(asphalt, road.math, 0).basis == DxsoLayerHitMap::Basis::Texcoord,
            "hit maps: the asphalt leaves the first coordinate");
    DxsoLayerVertex none;
    require(!dxsoLayerSecondCoordinate(none, road.math, 1) && !dxsoLayerSecondCoordinate(asphalt, road.math, 5),
            "hit maps: a coordinate is named without a vertex shader or without a read");
  }

  // The recipe key holds the constants that reach the mix and leaves out the light, the camera and the fog. The map key
  // holds the vertex constants that reach the maps' coordinates and leaves out the camera the replay patches.
  void testKeys() {
    const auto keyOf = [](const DxsoLayerKeyFamily& family, const ConstantTable& constants) {
      return family.key(7, makeDraw(constants).constants, 224);
    };
    const DxsoLayerShader lit = analyze(layer_shaders::kLitTerrain4.data(), layer_shaders::kLitTerrain4.size());
    const ConstantTable base = layer_shaders::litTerrain4Constants();
    const DxsoLayerRecipe recipe = dxsoLayerRecipe(lit, makeDraw(base));
    require(recipe.valid, "keys: lit terrain: " + describe(recipe));
    DxsoLayerKeyFamily family;
    family.start(lit, 0, 0);

    // The camera position (c6) and the fog (c2, c3, c4, c9, c10) reach the colour only with interpolants.
    ConstantTable moved = base;
    moved[6] = { 900.f, 30.f, 1000.f, 1.f };
    moved[2] = { 0.3f, 0.4f, 0.6f, 1.f };
    moved[9] = { 0.05f, 0.08f, 0.2f, 0.f };
    moved[4] = { -0.0003f, 1.005f, 4.f, 1.f };
    moved[10] = { 0.05f, 0.f, 0.f, 0.f };
    require(keyOf(family, base) == keyOf(family, moved), "keys: before a recipe, the camera or the fog changes the lit terrain's key");
    // Before a recipe, the normal map and the light map may be paints, so the sun that meets them counts.
    ConstantTable sun = moved;
    sun[0] = { 0.8f, 0.7f, 0.5f, 1.f };
    sun[1] = { 0.2f, 0.95f, 0.24f, 0.f };
    sun[7] = { 0.1f, 0.2f, 0.f, 0.f };
    require(keyOf(family, base) != keyOf(family, sun), "keys: before a recipe, the sun is left out of the lit terrain's key");
    // The recipe shows that they are light. The key then holds no constant at all.
    require(family.learn(lit, recipe), "keys: the lit terrain's recipe does not change its key constants");
    require(!family.constants.all && family.constants.components.empty(), "keys: the lit terrain's mix reads no constant, but the key holds " +
            std::to_string(family.constants.components.size()) + " components");
    require(keyOf(family, base) == keyOf(family, sun), "keys: the sun changes the lit terrain's key");
    require(describe(dxsoLayerRecipe(lit, makeDraw(sun))) == describe(recipe), "keys: the sun changes the lit terrain's recipe: " +
            describe(dxsoLayerRecipe(lit, makeDraw(sun))));
    require(!family.learn(lit, recipe), "keys: the same recipe changes the key constants again");

    // Unlit terrain: c0 and c1 choose the mask channel of each share, so they are part of the key.
    const DxsoLayerShader unlit = analyze(layer_shaders::kUnlitTerrain2.data(), layer_shaders::kUnlitTerrain2.size());
    ConstantTable channels;
    channels[0] = { 0, 1, 0, 0 };
    channels[1] = { 0, 0, 1, 0 };
    const DxsoLayerRecipe unlitRecipe = dxsoLayerRecipe(unlit, makeDraw(channels));
    require(unlitRecipe.valid, "keys: unlit terrain: " + describe(unlitRecipe));
    DxsoLayerKeyFamily unlitFamily;
    unlitFamily.start(unlit, 0, 0);
    unlitFamily.learn(unlit, unlitRecipe);
    ConstantTable otherChannel = channels;
    otherChannel[0] = { 1, 0, 0, 0 };
    require(keyOf(unlitFamily, channels) != keyOf(unlitFamily, otherChannel), "keys: a share's mask channel does not change the key");
    require(describe(dxsoLayerRecipe(unlit, makeDraw(otherChannel))) != describe(unlitRecipe),
            "keys: the unlit terrain's recipe does not follow its mask channel");

    // A sun that moves a little every frame. Before the terrain's recipe shows its light, the sun counts in the key.
    const auto settle = [&](DxsoLayerKeyFamily& keys, const DxsoLayerShader& shader, const ConstantTable& constants) {
      return keys.settle(dxsoLayerRecipe(shader, makeDraw(constants)), makeDraw(constants).constants, [&](const DxsoShaderMath::Constants& other) {
        DxsoLayerDraw draw = makeDraw(constants);
        draw.constants = other;
        return dxsoLayerRecipe(shader, draw);
      });
    };
    const auto sunAt = [&](float x) {
      ConstantTable constants = base;
      constants[1] = { x, 0.8f, 0.5f, 0.f };
      return constants;
    };
    DxsoLayerKeyFamily daylight;
    daylight.start(lit, 0, 0);
    require(keyOf(daylight, sunAt(0.3f)) != keyOf(daylight, sunAt(0.3001f)), "keys: before a recipe, a step of the sun keeps the key");
    require(!settle(daylight, lit, sunAt(0.3f)), "keys: one draw settles a constant");
    require(settle(daylight, lit, sunAt(0.3001f)), "keys: a sun that does not change the recipe is not settled");
    require(keyOf(daylight, sunAt(0.3001f)) == keyOf(daylight, sunAt(0.3002f)), "keys: a small step of a settled sun changes the key");
    require(keyOf(daylight, sunAt(0.3f)) != keyOf(daylight, sunAt(-0.6f)), "keys: a sun on the other side keeps the key");
    // A constant that weighs a share stays exact, also when it moves so little that the recipe looks the same.
    DxsoLayerKeyFamily shares;
    shares.start(unlit, 0, 0);
    shares.learn(unlit, unlitRecipe);
    ConstantTable weighed = channels;
    weighed[0] = { 0, 1.0001f, 0, 0 };
    settle(shares, unlit, channels);
    require(!settle(shares, unlit, weighed), "keys: a share's weight is settled");
    require(keyOf(shares, channels) != keyOf(shares, weighed), "keys: a share's weight counts in coarse steps");

    // Maps: s0 reads the captured coordinate (o1, from c4 and c5), s1 a coordinate from the position (o2, from c2.x), and
    // the position (o0) reads the camera c0 and c1, which the replay patches.
    const DxsoLayerShader pixel = analyze(kHitPixelShader, std::size(kHitPixelShader));
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 0, 3 };
    const DxsoOutputConstants outputs = analyzeOutputConstants(info, DxsoCodeIter(kHitVertexShader + 1));
    require(outputs.valid, "keys: the hit vertex shader's outputs are not analysed");
    DxsoLayerRecipe two;
    two.valid = true;
    two.layerCount = 2;
    two.paints = { 0, 1, 0, 0 };
    require(dxsoLayerMapInputs(pixel, two) == 0x3u, "keys: the map inputs of s0 and s1 are not v0 and v1");
    DxsoKeptConstants kept;
    require(dxsoLayerMapConstants(outputs, pixel.math, dxsoLayerMapInputs(pixel, two), 0, -1, kept), "keys: no map constants");
    const auto keeps = [&](uint32_t reg, uint32_t component) { return ((kept.components[reg / 16] >> ((reg % 16) * 4 + component)) & 1) != 0; };
    require(keeps(2, 0) && !keeps(2, 1) && keeps(4, 0) && keeps(5, 1) && keeps(0, 0) && keeps(1, 3) && !keeps(3, 0) && !keeps(6, 0),
            "keys: the map constants are not c0, c1, c2.x, c4 and c5");
    // Nothing asks for the captured coordinate's constants here but the second selector.
    DxsoKeptConstants first;
    DxsoKeptConstants both;
    require(dxsoLayerMapConstants(outputs, pixel.math, 0, 1, -1, first) && dxsoLayerMapConstants(outputs, pixel.math, 0, 1, 0, both) &&
            ((first.components[0] >> (4 * 4)) & 1) == 0 && ((both.components[0] >> (4 * 4)) & 1) != 0,
            "keys: the second captured coordinate's constants are not kept");
    DxsoConstantMask patched = {};
    patched[0] = 0x3u;
    const ConstantTable game = { { 0, { 0.3f, 0.7f, 0.2f, 2.f } }, { 1, { 1.f, 1.f, 1.f, 1.f } }, { 2, { 0.1f, 0.f, 0.f, 0.f } },
                                 { 3, { 9.f, 9.f, 9.f, 9.f } }, { 4, { 4.f, 8.f, 1.f, 1.f } }, { 5, { 0.5f, 0.25f, 0.f, 0.f } } };
    const auto mapKey = [&](const ConstantTable& constants) { return mapKeyOf("hit", pixel, two, outputs, patched, constants, 0, 0); };
    ConstantTable camera = game;
    camera[0] = { 0.5f, 0.1f, 0.9f, 3.f };
    camera[1] = { 2.f, 3.f, 4.f, 1.f };
    camera[3] = { 1.f, 2.f, 3.f, 4.f };
    require(mapKey(game) == mapKey(camera), "keys: the patched camera or an unused constant changes the map key");
    ConstantTable scaled = game;
    scaled[2] = { 0.2f, 0.f, 0.f, 0.f };
    require(mapKey(game) != mapKey(scaled), "keys: the position coordinate's scale does not change the map key");
    ConstantTable captured = game;
    captured[4] = { 2.f, 8.f, 1.f, 1.f };
    require(mapKey(game) != mapKey(captured), "keys: the captured coordinate's scale does not change the map key");
  }

  // The state key tells every per-stage sRGB decode, the targets, the light stages and the sRGB write apart.
  void testStateKey() {
    const uint64_t base = dxsoLayerStateKey(0x4, 0x100, 0x18, false);
    require(base != dxsoLayerStateKey(0x4, 0x100, 0x10, false), "state key: a stage's sRGB decode changes it");
    require(base != dxsoLayerStateKey(0x4, 0x100, 0x18, true), "state key: the sRGB write changes it");
    require(base != dxsoLayerStateKey(0x0, 0x100, 0x18, false), "state key: a render target changes it");
    require(base != dxsoLayerStateKey(0x4, 0x000, 0x18, false), "state key: a light stage changes it");
    require(base == dxsoLayerStateKey(0x4, 0x100, 0x18, false), "state key: the same state gives the same key");
  }

  // The layer entries keep every field, for each map count, and a record the layout cannot hold packs to nothing.
  void testShaderLayersRecord() {
    for (uint32_t mapCount = 1; mapCount <= 4; ++mapCount) {
      ShaderLayersRecord r;
      r.layerCount = 3;
      r.sum = mapCount == 2;
      r.hasMask = true;
      r.hasDetail = true;
      r.endToLinear = mapCount != 3;
      const uint32_t modes[4] = { SHADER_LAYERS_MODE_BASE, SHADER_LAYERS_MODE_PREMULTIPLIED, SHADER_LAYERS_MODE_OVER, SHADER_LAYERS_MODE_ERASE };
      r.mode = modes[mapCount - 1];
      r.followed = mapCount % 2 == 1;
      r.gainMap = int(mapCount - 1);
      r.mapCount = mapCount;
      for (uint32_t i = 0; i < mapCount; ++i) {
        r.mapBasis[i] = i;
        for (uint32_t row = 0; row < 2; ++row) {
          for (uint32_t column = 0; column < 4; ++column) {
            r.maps[i][row][column] = 0.001953125f * float(1 + i * 8 + row * 4 + column) - 3.5f;
          }
        }
      }
      for (uint32_t slot = 0; slot < SHADER_LAYERS_SLOTS; ++slot) {
        r.textureMap[slot] = slot % mapCount;
        r.textures[slot] = 100 + slot;
        r.samplers[slot] = 7 + slot;
      }
      for (uint32_t layer = 0; layer < 3; ++layer) {
        r.shares[layer] = { 0.25f * float(layer), -1.f, 0.5f, 0.f, 2.f, 1.f - float(layer) };
      }
      r.detailChannels = { 3, 1, 0 };
      r.detail = { 2.f, -0.5f, 0.25f, 1.f };
      require(packShaderLayers(r).size() == SHADER_LAYERS_ENTRY_COUNT(mapCount), "record: entry count");
      r.replaced.any = true;
      r.replaced.normals = { 300, 0xFFFF, 302, 0xFFFF };
      r.replaced.roughness = { 0xFFFF, 401, 402, 0xFFFF };
      r.replaced.feedbackStamps = { 11, 12, 13, 0xFFFF };
      r.replaced.roughnessConstants = { 0.5f, 0.25f, 1.f, -1.f };
      r.replaced.encode = { true, false, true, false };
      r.replaced.normalXY = { false, true, true, false };
      const std::vector<ShaderLayersEntry> entries = packShaderLayers(r);
      require(entries.size() == SHADER_LAYERS_ENTRY_COUNT(mapCount) + 1, "record: entry count with replaced paints");
      const ShaderLayersRecord u = unpackShaderLayers(entries);
      require(u.layerCount == r.layerCount && u.sum == r.sum && u.hasMask && u.hasDetail && u.endToLinear == r.endToLinear,
              "record: flags");
      require(u.mode == r.mode && u.followed == r.followed, "record: how the group joins the others");
      require(u.gainMap == r.gainMap && u.mapCount == mapCount, "record: gain map and map count");
      require(u.textureMap == r.textureMap && u.textures == r.textures && u.samplers == r.samplers, "record: slots");
      require(u.detailChannels == r.detailChannels && u.detail == r.detail, "record: detail");
      require(u.replaced.any && u.replaced.normals == r.replaced.normals && u.replaced.roughness == r.replaced.roughness &&
              u.replaced.feedbackStamps == r.replaced.feedbackStamps && u.replaced.roughnessConstants == r.replaced.roughnessConstants &&
              u.replaced.encode == r.replaced.encode && u.replaced.normalXY == r.replaced.normalXY, "record: replaced paints");
      for (uint32_t layer = 0; layer < 3; ++layer) {
        require(u.shares[layer] == r.shares[layer], "record: shares");
      }
      for (uint32_t i = 0; i < mapCount; ++i) {
        require(u.mapBasis[i] == r.mapBasis[i] && u.maps[i] == r.maps[i], "record: maps");
      }
    }
    ShaderLayersRecord empty;
    require(packShaderLayers(empty).empty(), "record: no layers packs to nothing");
    require(std::fabs(shader_layers::fromHalf(shader_layers::toHalf(0.3f)) - 0.3f) < 1e-3f, "record: half");
  }


  // ---------------------------------------------------------------------------------------------------------------------
  // The hit side against the game's shader: the recipe becomes a record the way describeShaderLayers and
  // trackShaderLayers fill it, is packed, and is read back word by word with the arithmetic of
  // opaqueSurfaceMaterialApplyShaderLayers. The shader's own colour, evaluated by DxsoShaderMath at the same texels,
  // must equal light x albedo + added, with one light per lane for the whole environment (documentation/ShaderLayers.md).

  struct MirrorRandom {
    uint32_t state = 0x9e3779b9u;
    float next() {
      state ^= state << 13;
      state ^= state >> 17;
      state ^= state << 5;
      return float(state & 0xffffffu) / float(0x1000000u);
    }
    float range(float a, float b) {
      return a + (b - a) * next();
    }
  };

  using Texels = std::array<std::array<float, 4>, 16>;

  // The record as the frontend and the scene manager build it, with every texture on one map. A gain over the normal
  // reads the interpolant the recipe names: its lane of the hit normal, which the test sets to that interpolant.
  ShaderLayersRecord mirrorRecord(const DxsoLayerRecipe& r, bool endToLinear) {
    ShaderLayersRecord record;
    record.layerCount = r.layerCount;
    record.sum = r.mix == DxsoLayerMix::Sum;
    record.hasMask = r.mask >= 0;
    record.hasDetail = r.detail >= 0;
    record.endToLinear = endToLinear;
    record.mapCount = 1;
    record.mapBasis[0] = SHADER_LAYERS_BASIS_TEXCOORD;
    record.maps[0] = { { { 1.f, 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f, 0.f } } };
    record.textures.fill(0xFFFFu);
    record.samplers.fill(0xFFFFu);
    const auto slot = [&](uint32_t s, uint32_t sampler) {
      record.textures[s] = sampler;
      record.samplers[s] = 0;
      record.textureMap[s] = 0;
    };
    for (uint32_t i = 0; i < r.layerCount; ++i) {
      slot(i, r.paints[i]);
      const DxsoLayerShare& share = r.shares[i];
      record.shares[i] = { share.mask[0], share.mask[1], share.mask[2], share.mask[3], share.alpha, share.bias };
    }
    if (r.mask >= 0) {
      slot(SHADER_LAYERS_SLOT_MASK, uint32_t(r.mask));
    }
    if (r.detail >= 0) {
      slot(SHADER_LAYERS_SLOT_DETAIL, uint32_t(r.detail));
      for (uint32_t lane = 0; lane < 3; ++lane) {
        record.detailChannels[lane] = uint32_t(r.detailChannel[lane]);
      }
      record.detail = { r.detailForm.scale, r.detailForm.offset, 0.f, 0.f };
      if (r.detailForm.gainInput >= 0 && r.detailForm.gainInput % 4 < 3) {
        record.mapCount = 2;
        record.mapBasis[1] = SHADER_LAYERS_BASIS_NORMAL;
        record.maps[1] = {};
        record.maps[1][0][r.detailForm.gainInput % 4] = 1.f;
        record.gainMap = 1;
        record.detail[2] = r.detailForm.scaleByInput;
        record.detail[3] = r.detailForm.offsetByInput;
      }
    }
    return record;
  }

  float mirrorSaturate(float x) {
    return std::min(1.f, std::max(0.f, x));
  }

  struct MirrorGroup {
    std::array<float, 3> colour;
    float coverage;
  };

  // shaderLayersGroupEvaluate on the CPU, for the group at the start of the entries. The texture index of a slot is the
  // game's sampler here, plus 16 for each pass before the group's, so a read returns that pass's texel of the sampler.
  MirrorGroup mirrorGroup(const std::vector<ShaderLayersEntry>& entries, const Texels* pTexels, const std::array<float, 3>& normal,
                          std::array<float, 4>* pPreShares = nullptr) {
    using namespace shader_layers;
    const uint32_t flags = word(entries, 0);
    const uint32_t mapsOfSlots = word(entries, 1);
    const uint32_t channelsAndBases = word(entries, 2);
    const uint32_t bases = channelsAndBases >> 6;
    const uint32_t layerCount = flags & 7u;
    const auto read = [&](uint32_t s) {
      const uint32_t texture = word(entries, SHADER_LAYERS_WORD_TEXTURES + s);
      return pTexels[texture >> 4][texture & 15u];
    };
    const auto mapValue = [&](uint32_t map) {
      const uint32_t w = SHADER_LAYERS_MAP_WORD(map);
      float row[4];
      for (uint32_t c = 0; c < 4; ++c) {
        row[c] = getFloat(entries, w + 2 * c);
      }
      // Only the normal basis is read here: the texel callback does not look at coordinates.
      require(((bases >> (2 * map)) & 3u) == SHADER_LAYERS_BASIS_NORMAL, "mirror: the gain map is not over the normal");
      return row[0] * normal[0] + row[1] * normal[1] + row[2] * normal[2] + row[3];
    };
    std::array<float, 4> mask = { 0, 0, 0, 0 };
    if (flags & SHADER_LAYERS_FLAG_MASK) {
      mask = read(SHADER_LAYERS_SLOT_MASK);
    }
    std::array<float, 3> colour = { 0, 0, 0 };
    float shareSum = 0.f;
    float uncovered = 1.f;
    for (uint32_t layer = 0; layer < layerCount; ++layer) {
      const uint32_t sw = SHADER_LAYERS_SHARE_WORD(layer);
      const float alphaFactor = fromHalf(word(entries, sw + 4));
      float pre = fromHalf(word(entries, sw + 5));
      for (uint32_t c = 0; c < 4; ++c) {
        pre += fromHalf(word(entries, sw + c)) * mask[c];
      }
      if (pPreShares != nullptr) {
        (*pPreShares)[layer] = pre;
      }
      if (alphaFactor == 0.f && pre <= 0.f) {
        continue;
      }
      const bool unbound = word(entries, SHADER_LAYERS_WORD_TEXTURES + layer) == 0xFFFFu;
      const std::array<float, 4> paint = unbound ? std::array<float, 4> { 0.f, 0.f, 0.f, 1.f } : read(layer);
      pre += alphaFactor * paint[3];
      if (pPreShares != nullptr) {
        (*pPreShares)[layer] = pre;
      }
      const float share = mirrorSaturate(pre);
      shareSum += share;
      uncovered *= 1.f - share;
      for (uint32_t lane = 0; lane < 3; ++lane) {
        colour[lane] = (flags & SHADER_LAYERS_FLAG_SUM) ? colour[lane] + paint[lane] * share
                                                        : colour[lane] + (paint[lane] - colour[lane]) * share;
      }
    }
    if (flags & SHADER_LAYERS_FLAG_DETAIL) {
      const std::array<float, 4> detail = read(SHADER_LAYERS_SLOT_DETAIL);
      const float gain = (flags & SHADER_LAYERS_FLAG_GAIN) ? mapValue((mapsOfSlots >> 12) & 3u) : 0.f;
      const float scale = fromHalf(word(entries, SHADER_LAYERS_WORD_DETAIL + 0)) + fromHalf(word(entries, SHADER_LAYERS_WORD_DETAIL + 2)) * gain;
      const float offset = fromHalf(word(entries, SHADER_LAYERS_WORD_DETAIL + 1)) + fromHalf(word(entries, SHADER_LAYERS_WORD_DETAIL + 3)) * gain;
      for (uint32_t lane = 0; lane < 3; ++lane) {
        colour[lane] *= scale * detail[(channelsAndBases >> (2 * lane)) & 3u] + offset;
      }
    }
    for (float& v : colour) {
      v = mirrorSaturate(v);
    }
    return { colour, (flags & SHADER_LAYERS_FLAG_SUM) ? mirrorSaturate(shareSum) : 1.f - uncovered };
  }

  // opaqueSurfaceMaterialApplyShaderLayers on the CPU. pTexels: 16 texels for each pass. Returns the albedo after the end
  // conversion, and before it in pDisplay. The shares are those of the first group. pOpacity is written for a decal alone.
  std::array<float, 3> mirrorHit(const std::vector<ShaderLayersEntry>& entries, const Texels* pTexels, const std::array<float, 3>& normal,
                                 std::array<float, 3>* pDisplay = nullptr, std::array<float, 4>* pPreShares = nullptr,
                                 float* pOpacity = nullptr) {
    using namespace shader_layers;
    const bool endToLinear = (word(entries, 0) & SHADER_LAYERS_FLAG_END_TO_LINEAR) != 0;
    std::array<float, 3> colour = { 0, 0, 0 };
    size_t first = 0;
    for (uint32_t group = 0; group < SHADER_LAYERS_MAX_GROUPS; ++group) {
      require(first < entries.size(), "mirror: a group follows that is not there");
      const std::vector<ShaderLayersEntry> own(entries.begin() + first, entries.end());
      const uint32_t flags = word(own, 0);
      const uint32_t mode = (flags >> SHADER_LAYERS_MODE_SHIFT) & 7u;
      const MirrorGroup mix = mirrorGroup(own, pTexels, normal, group == 0 ? pPreShares : nullptr);
      const float kept = (mode & SHADER_LAYERS_MODE_COVERS) ? 1.f - mix.coverage : 1.f;
      const float added = !(mode & SHADER_LAYERS_MODE_ADDS) ? 0.f : (mode & SHADER_LAYERS_MODE_SCALES) ? mix.coverage : 1.f;
      for (uint32_t lane = 0; lane < 3; ++lane) {
        colour[lane] = mode == SHADER_LAYERS_MODE_BASE ? mix.colour[lane] : mirrorSaturate(colour[lane] * kept + mix.colour[lane] * added);
        if (group == 0 && mode != SHADER_LAYERS_MODE_BASE) {
          colour[lane] = mix.coverage > 0.f ? mirrorSaturate(colour[lane] / mix.coverage) : 0.f;
        }
      }
      if (group == 0 && mode != SHADER_LAYERS_MODE_BASE && pOpacity != nullptr) {
        *pOpacity = mix.coverage;
      }
      if (!(flags & SHADER_LAYERS_FLAG_FOLLOWED)) {
        break;
      }
      first += SHADER_LAYERS_ENTRY_COUNT(((flags >> SHADER_LAYERS_MAP_COUNT_SHIFT) & 3u) + 1) + ((flags & SHADER_LAYERS_FLAG_REPLACED) ? 1 : 0);
    }
    if (pDisplay != nullptr) {
      *pDisplay = colour;
    }
    if (endToLinear) {
      for (float& v : colour) {
        v = std::pow(v, 2.2f);
      }
    }
    return colour;
  }

  struct MirrorCase {
    const char* what;
    const uint32_t* code;
    size_t count;
    ConstantTable constants;
  };

  // allowNonAffine: the game's colour may leave light x albedo + added where the albedo is dark, as the imposter's
  // reflection does, which fades in where ten times the albedo's sum falls under 1. Such points are counted, not compared.
  // The other cases must be linear in the paint at every point.
  void checkHitMirror(const MirrorCase& c, bool expectUnlit, bool allowNonAffine = false) {
    const DxsoLayerShader shader = analyze(c.code, c.count);
    require(shader.valid, std::string("Mirror, ") + c.what + ": not followed: " + shader.reason);
    const DxsoLayerDraw draw = makeDraw(c.constants);
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, draw);
    require(r.valid, std::string("Mirror, ") + c.what + ": " + describe(r));
    const std::vector<ShaderLayersEntry> entries = packShaderLayers(mirrorRecord(r, true));
    require(!entries.empty(), std::string("Mirror, ") + c.what + ": the record does not pack");
    uint32_t paints = 0;
    for (uint32_t i = 0; i < r.layerCount; ++i) {
      paints |= 1u << r.paints[i];
    }
    const uint32_t others = (r.mask >= 0 ? 1u << r.mask : 0u) | (r.detail >= 0 ? 1u << r.detail : 0u);
    const uint32_t roots[4] = { shader.math.color[0], shader.math.color[1], shader.math.color[2], shader.math.color[3] };
    MirrorRandom random;
    random.state ^= uint32_t(c.count * 2654435761u);
    struct Environment { Texels inputs, texels; };
    const auto game = [&](const Environment& e, const Texels& t, std::array<float, 3>& out) {
      const auto in = [&](uint32_t reg, std::array<float, 4>& v) { if (reg >= 16) { return false; } v = e.inputs[reg]; return true; };
      const auto tex = [&](uint32_t reg, std::array<float, 4>& v) {
        if (reg >= 16) {
          return false;
        }
        v = ((paints | others) >> reg) & 1 ? t[reg] : e.texels[reg];
        return true;
      };
      float values[4] = {};
      if (!shader.math.evaluateMany(roots, 3, draw.constants, values, in, tex, draw.bools)) {
        return false;
      }
      out = { values[0], values[1], values[2] };
      return std::isfinite(values[0]) && std::isfinite(values[1]) && std::isfinite(values[2]);
    };
    const auto randomTexels = [&](bool extremes) {
      Texels t = {};
      for (uint32_t s = 0; s < 16; ++s) {
        for (uint32_t ch = 0; ch < 4; ++ch) {
          t[s][ch] = random.range(0.05f, 0.6f);
        }
        if (extremes && ((others >> s) & 1) && s != uint32_t(r.detail)) {
          for (uint32_t ch = 0; ch < 4; ++ch) {
            const float x = random.next();
            t[s][ch] = x < 0.25f ? 0.f : x < 0.5f ? 1.f : random.next();
          }
        }
        if (extremes && ((paints >> s) & 1)) {
          const float x = random.next();
          t[s][3] = x < 0.25f ? 0.f : x < 0.5f ? 1.f : random.next();
        }
      }
      return t;
    };
    const auto scalePaint = [&](Texels t, float k) {
      for (uint32_t s = 0; s < 16; ++s) {
        if ((paints >> s) & 1) {
          t[s][0] *= k;
          t[s][1] *= k;
          t[s][2] *= k;
        }
      }
      return t;
    };

    // The albedo is linear in the paints' colours, so the game's colour must be too between half the paint and all of
    // it: its value at three quarters lies halfway. The added colour is the line's value at no paint.
    // Returns false when the colour is not linear there, or the shader fails.
    const auto evaluate = [&](const Environment& e, const Texels& t, std::array<float, 3>& lit, std::array<float, 3>& added) {
      std::array<float, 3> half;
      std::array<float, 3> threeQuarters;
      if (!game(e, t, lit) || !game(e, scalePaint(t, 0.5f), half) || !game(e, scalePaint(t, 0.75f), threeQuarters)) {
        return false;
      }
      for (uint32_t lane = 0; lane < 3; ++lane) {
        added[lane] = 2.f * half[lane] - lit[lane];
        if (std::fabs(lit[lane] + half[lane] - 2.f * threeQuarters[lane]) > 1e-4f) {
          return false;
        }
      }
      return true;
    };

    uint32_t compared = 0;
    uint32_t nonAffine = 0;
    uint32_t environments = 0;
    std::array<int, 12> shareRanges = {};
    float worstError = 0.f;
    float lightMin = 1e30f;
    float lightMax = -1e30f;
    for (uint32_t ei = 0; ei < 64 && environments < 8; ++ei) {
      Environment e;
      for (uint32_t reg = 0; reg < 16; ++reg) {
        for (uint32_t ch = 0; ch < 4; ++ch) {
          e.inputs[reg][ch] = random.range(0.2f, 0.8f);
          e.texels[reg][ch] = random.range(0.2f, 0.6f);
        }
      }
      // The gain reads the hit normal's lane, which the game reads from the interpolant.
      std::array<float, 3> normal = { 0, 0, 0 };
      if (r.detailForm.gainInput >= 0) {
        for (uint32_t lane = 0; lane < 3; ++lane) {
          normal[lane] = e.inputs[r.detailForm.gainInput / 4][lane];
        }
      }
      // The light per lane, from a reference point whose albedo is well inside 0 to 1.
      Texels reference;
      std::array<float, 3> light = {};
      bool found = false;
      for (uint32_t t = 0; t < 64 && !found; ++t) {
        reference = randomTexels(false);
        std::array<float, 3> display;
        mirrorHit(entries, &reference, normal, &display);
        std::array<float, 3> lit, added;
        if (!evaluate(e, reference, lit, added)) {
          continue;
        }
        found = true;
        for (uint32_t lane = 0; lane < 3; ++lane) {
          found = found && display[lane] > 0.05f && display[lane] < 0.95f && lit[lane] < 0.95f && std::fabs(lit[lane] - added[lane]) > 1e-3f;
          light[lane] = found ? (lit[lane] - added[lane]) / display[lane] : 0.f;
        }
      }
      if (!found) {
        continue;
      }
      ++environments;
      for (uint32_t lane = 0; lane < 3; ++lane) {
        lightMin = std::min(lightMin, light[lane]);
        lightMax = std::max(lightMax, light[lane]);
        if (expectUnlit || r.unlit) {
          require(closeTo(light[lane], 1.f, 2e-3f), std::string("Mirror, ") + c.what + ": unlit, but the light is " + std::to_string(light[lane]));
        }
      }
      for (uint32_t p = 0; p < 400; ++p) {
        const Texels t = randomTexels((p & 1) != 0);
        std::array<float, 3> display;
        std::array<float, 4> pre = {};
        mirrorHit(entries, &t, normal, &display, &pre);
        std::array<float, 3> lit, added;
        if (!evaluate(e, t, lit, added)) {
          std::array<float, 3> any;
          nonAffine += game(e, t, any) ? 1 : 0;
          continue;
        }
        // The game's output is saturated when written. Points whose lit colour leaves 0 to 1 are not compared.
        bool inside = true;
        for (uint32_t lane = 0; lane < 3; ++lane) {
          inside = inside && lit[lane] < 0.98f && lit[lane] > 0.f && display[lane] < 0.999f;
        }
        if (!inside) {
          continue;
        }
        for (uint32_t layer = 0; layer < r.layerCount; ++layer) {
          ++shareRanges[layer * 3 + (pre[layer] < 0.f ? 0 : pre[layer] > 1.f ? 2 : 1)];
        }
        for (uint32_t lane = 0; lane < 3; ++lane) {
          const float expected = light[lane] * display[lane] + added[lane];
          const float error = std::fabs(lit[lane] - expected);
          worstError = std::max(worstError, error);
          require(error <= 2e-3f, std::string("Mirror, ") + c.what + ": lane " + std::to_string(lane) + " game " + std::to_string(lit[lane]) +
                  " hit " + std::to_string(expected) + " (light " + std::to_string(light[lane]) + ", albedo " + std::to_string(display[lane]) + ")");
        }
        ++compared;
      }
    }
    require(allowNonAffine || nonAffine == 0, std::string("Mirror, ") + c.what + ": the game's colour is not linear in the paint at " +
            std::to_string(nonAffine) + " points");
    require(environments >= 4 && compared >= 400, std::string("Mirror, ") + c.what + ": too few points compared (" +
            std::to_string(environments) + " environments, " + std::to_string(compared) + " points)");
    // Every share that varies is seen below 0, inside and above 1 where the recipe can reach those, so the clamps count.
    for (uint32_t layer = 0; layer < r.layerCount; ++layer) {
      const DxsoLayerShare& s = r.shares[layer];
      const bool varies = s.alpha != 0.f || s.mask[0] != 0.f || s.mask[1] != 0.f || s.mask[2] != 0.f || s.mask[3] != 0.f;
      float lowest = s.bias + std::min(0.f, s.alpha);
      float highest = s.bias + std::max(0.f, s.alpha);
      for (float m : s.mask) {
        lowest += std::min(0.f, m);
        highest += std::max(0.f, m);
      }
      const std::string layerName = std::string("Mirror, ") + c.what + ": layer " + std::to_string(layer);
      require(!varies || shareRanges[layer * 3 + 1] > 0, layerName + " share never inside 0 to 1");
      require(!varies || highest < 1.05f || shareRanges[layer * 3 + 2] > 0, layerName + " share never above 1");
      require(!varies || lowest > -0.05f || shareRanges[layer * 3 + 0] > 0, layerName + " share never below 0");
    }
    std::cout << "Mirror, " << c.what << ": " << compared << " points in " << environments << " environments, worst error "
              << worstError << ", light " << lightMin << " to " << lightMax << ", " << nonAffine << " points not linear in the paint\n";
  }

  // The end conversion: a mix of gamma encoded paints is turned linear once, a mix of linear paints stays as it is.
  void checkEndConversion() {
    const DxsoLayerShader shader = analyze(layer_shaders::kUnlitTerrain2.data(), layer_shaders::kUnlitTerrain2.size());
    ConstantTable constants;
    constants[0] = { 0, 1, 0, 0 };
    constants[1] = { 0, 0, 1, 0 };
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, makeDraw(constants));
    require(r.valid, "End conversion: " + describe(r));
    Texels t = {};
    for (uint32_t s = 0; s < 16; ++s) {
      t[s] = { 0.3f, 0.45f, 0.2f, 0.5f };
    }
    const std::array<float, 3> n = { 0, 1, 0 };
    std::array<float, 3> encodedMix, linearMix;
    const std::array<float, 3> encoded = mirrorHit(packShaderLayers(mirrorRecord(r, true)), &t, n, &encodedMix);
    const std::array<float, 3> linear = mirrorHit(packShaderLayers(mirrorRecord(r, false)), &t, n, &linearMix);
    for (uint32_t lane = 0; lane < 3; ++lane) {
      require(encodedMix[lane] == linearMix[lane], "End conversion: the mix depends on its colour space");
      require(closeTo(encoded[lane], std::pow(encodedMix[lane], 2.2f), 1e-5f), "End conversion: an encoded mix is not made linear");
      require(linear[lane] == linearMix[lane], "End conversion: a linear mix is converted");
    }
  }

  // A paint without a texture is opaque black, as a D3D9 sampler without one reads: the hit gives what it gives with a
  // black texture bound, whatever share the mask or the paint's alpha gives it.
  void checkUnboundPaints(const char* what, const uint32_t* pCode, size_t words, const ConstantTable& constants) {
    const DxsoLayerShader shader = analyze(pCode, words);
    const DxsoLayerRecipe r = dxsoLayerRecipe(shader, makeDraw(constants));
    require(r.valid && r.layerCount >= 2, std::string("Unbound paints, ") + what + ": " + describe(r));
    MirrorRandom random;
    const std::array<float, 3> n = { 0, 1, 0 };
    uint32_t shown = 0;
    for (uint32_t unbound = 0; unbound < (1u << r.layerCount); ++unbound) {
      ShaderLayersRecord record = mirrorRecord(r, true);
      record.mode = SHADER_LAYERS_MODE_PREMULTIPLIED;
      const std::vector<ShaderLayersEntry> bound = packShaderLayers(record);
      for (uint32_t i = 0; i < r.layerCount; ++i) {
        record.textures[i] = ((unbound >> i) & 1u) != 0 ? 0xFFFFu : record.textures[i];
      }
      const std::vector<ShaderLayersEntry> entries = packShaderLayers(record);
      require(unpackShaderLayers(entries).textures == record.textures, std::string("Unbound paints, ") + what + ": the record does not keep them");
      for (uint32_t point = 0; point < 50; ++point) {
        Texels rubbish;
        for (auto& texel : rubbish) {
          texel = { random.next(), random.next(), random.next(), random.next() };
        }
        Texels black = rubbish;
        for (uint32_t i = 0; i < r.layerCount; ++i) {
          if ((unbound >> i) & 1u) {
            black[r.paints[i]] = { 0.f, 0.f, 0.f, 1.f };
          }
        }
        float opacity = 0.f;
        float expected = 0.f;
        const std::array<float, 3> colour = mirrorHit(entries, &rubbish, n, nullptr, nullptr, &opacity);
        require(colour == mirrorHit(bound, &black, n, nullptr, nullptr, &expected) && opacity == expected,
                std::string("Unbound paints, ") + what + ": a paint without a texture is not black");
        shown += unbound != 0 && opacity > 0.f ? 1 : 0;
      }
    }
    require(shown > 100, std::string("Unbound paints, ") + what + ": too few points have a share");
  }

  void testHitMirror() {
    ConstantTable unlitTerrain;
    unlitTerrain[0] = { 0, 1, 0, 0 };
    unlitTerrain[1] = { 0, 0, 1, 0 };
    ConstantTable lotBase;
    lotBase[0] = { 1, 0, 0, 0 };
    lotBase[1] = { 0, 1, 0, 0 };
    lotBase[2] = { 0, 0, 1, 0 };
    checkHitMirror({ "lit terrain", layer_shaders::kLitTerrain4.data(), layer_shaders::kLitTerrain4.size(), layer_shaders::litTerrain4Constants() }, false);
    checkHitMirror({ "unlit terrain", layer_shaders::kUnlitTerrain2.data(), layer_shaders::kUnlitTerrain2.size(), unlitTerrain }, true);
    checkHitMirror({ "lot base", layer_shaders::kLotBase.data(), layer_shaders::kLotBase.size(), lotBase }, false);
    checkHitMirror({ "lot paint", layer_shaders::kLotPaint.data(), layer_shaders::kLotPaint.size(), {} }, false);
    checkHitMirror({ "road", layer_shaders::kRoad.data(), layer_shaders::kRoad.size(), layer_shaders::roadConstants() }, false);
    checkHitMirror({ "road with a normal map", layer_shaders::kRoadNormal.data(), layer_shaders::kRoadNormal.size(), layer_shaders::roadNormalConstants() }, false);
    checkHitMirror({ "lot imposter", layer_shaders::kImposter.data(), layer_shaders::kImposter.size(), layer_shaders::imposterConstants() }, false, true);
    checkHitMirror({ "one paint with a specular map", layer_shaders::kOnePaintSpecular.data(), layer_shaders::kOnePaintSpecular.size(),
                     layer_shaders::onePaintSpecularConstants() }, false);
    checkUnboundPaints("lot paint", layer_shaders::kLotPaint.data(), layer_shaders::kLotPaint.size(), {});
    checkUnboundPaints("road", layer_shaders::kRoad.data(), layer_shaders::kRoad.size(), layer_shaders::roadConstants());
    checkEndConversion();
  }

  // ---------------------------------------------------------------------------------------------------------------------
  // Groups: passes blended over each other. The game's own shaders give each pass's colour and alpha, which are clamped as
  // a render target clamps them and blended by the factors of the D3D9 blend. The hit must give the same.

  struct MirrorBlend {
    const char* what;
    uint32_t mode;
    float (*source)(float alpha);
    float (*destination)(float alpha);
  };

  const MirrorBlend kMirrorBlends[] = {
    { "source alpha over", SHADER_LAYERS_MODE_OVER, [](float a) { return a; }, [](float a) { return 1.f - a; } },
    { "premultiplied over", SHADER_LAYERS_MODE_PREMULTIPLIED, [](float) { return 1.f; }, [](float a) { return 1.f - a; } },
    { "erase", SHADER_LAYERS_MODE_ERASE, [](float) { return 0.f; }, [](float a) { return 1.f - a; } },
    { "add", SHADER_LAYERS_MODE_ADD, [](float) { return 1.f; }, [](float) { return 1.f; } },
    { "add by source alpha", SHADER_LAYERS_MODE_ADD_SCALED, [](float a) { return a; }, [](float) { return 1.f; } },
  };

  std::array<float, 3> blendPass(const MirrorBlend& blend, const std::array<float, 4>& source, const std::array<float, 3>& below) {
    std::array<float, 3> result;
    for (uint32_t lane = 0; lane < 3; ++lane) {
      result[lane] = mirrorSaturate(source[lane] * blend.source(source[3]) + below[lane] * blend.destination(source[3]));
    }
    return result;
  }

  // A pass of the game: its shader, and the record of its recipe.
  struct GamePass {
    DxsoLayerShader shader;
    DxsoLayerDraw draw;
    DxsoLayerRecipe recipe;

    GamePass(const char* what, const uint32_t* pCode, size_t count, const ConstantTable& constants)
      : shader(analyze(pCode, count)), draw(makeDraw(constants)), recipe(dxsoLayerRecipe(shader, draw)) {
      require(recipe.valid && recipe.unlit && recipe.coverageInAlpha, std::string("Groups, ") + what + ": " + describe(recipe));
    }

    // Colour and alpha as the render target takes them.
    std::array<float, 4> output(const Texels& texels) const {
      const uint32_t roots[4] = { shader.math.color[0], shader.math.color[1], shader.math.color[2], shader.math.color[3] };
      std::array<float, 4> values = {};
      const auto in = [](uint32_t, std::array<float, 4>& v) { v = { 0.5f, 0.5f, 0.5f, 0.5f }; return true; };
      const auto tex = [&](uint32_t reg, std::array<float, 4>& v) { v = texels[reg & 15u]; return true; };
      require(shader.math.evaluateMany(roots, 4, draw.constants, values.data(), in, tex, draw.bools), "Groups: a pass cannot be evaluated");
      for (float& v : values) {
        v = mirrorSaturate(v);
      }
      return values;
    }

    // The entries of this pass as the given one of a surface. extraMaps: unused maps, so groups differ in length.
    std::vector<ShaderLayersEntry> entries(uint32_t pass, uint32_t mode, bool followed, uint32_t extraMaps = 0) const {
      ShaderLayersRecord record = mirrorRecord(recipe, false);
      record.mode = mode;
      record.followed = followed;
      record.mapCount += extraMaps;
      for (uint32_t& texture : record.textures) {
        texture += texture != 0xFFFFu ? 16u * pass : 0u;
      }
      return packShaderLayers(record);
    }
  };

  // Texels with shares at 0, at 1 and between. Some passes paint nothing.
  Texels passTexels(MirrorRandom& random, bool extremes) {
    Texels t = {};
    if (extremes && random.next() < 0.15f) {
      return t;
    }
    for (std::array<float, 4>& texel : t) {
      for (float& v : texel) {
        const float x = random.next();
        v = extremes && x < 0.3f ? 0.f : extremes && x < 0.4f ? 1.f : 0.5f * random.next();
      }
    }
    return t;
  }

  void requireSame(const std::array<float, 3>& hit, const std::array<float, 3>& game, float tolerance, const std::string& what) {
    for (uint32_t lane = 0; lane < 3; ++lane) {
      require(std::fabs(hit[lane] - game[lane]) <= tolerance, "Groups, " + what + ": lane " + std::to_string(lane) + " game " +
              std::to_string(game[lane]) + " hit " + std::to_string(hit[lane]));
    }
  }

  void testGroups() {
    ConstantTable channels;
    channels[0] = { 0, 1, 0, 0 };
    channels[1] = { 0, 0, 1, 0 };
    const GamePass terrain("unlit terrain", layer_shaders::kUnlitTerrain2.data(), layer_shaders::kUnlitTerrain2.size(), channels);
    const GamePass paint("lot paint", layer_shaders::kLotPaint.data(), layer_shaders::kLotPaint.size(), {});
    const std::array<float, 3> normal = { 0, 1, 0 };
    MirrorRandom random;

    // Every blend of both passes: over the opaque terrain on the same mesh, and as a decal over another surface.
    uint32_t bare = 0;
    uint32_t partly = 0;
    uint32_t covered = 0;
    for (const MirrorBlend& blend : kMirrorBlends) {
      for (const GamePass* pPass : { &terrain, &paint }) {
        const std::string what = std::string(blend.what) + (pPass == &terrain ? " of terrain" : " of lot paint");
        std::vector<ShaderLayersEntry> stack = terrain.entries(0, SHADER_LAYERS_MODE_BASE, true, 2);
        const std::vector<ShaderLayersEntry> over = pPass->entries(1, blend.mode, false);
        stack.insert(stack.end(), over.begin(), over.end());
        const std::vector<ShaderLayersEntry> decal = pPass->entries(0, blend.mode, false);
        for (uint32_t p = 0; p < 500; ++p) {
          const Texels texels[2] = { passTexels(random, (p & 1) != 0), passTexels(random, (p & 2) != 0) };
          const std::array<float, 4> opaque = terrain.output(texels[0]);
          const std::array<float, 4> source = pPass->output(texels[1]);
          const std::array<float, 3> below = { opaque[0], opaque[1], opaque[2] };
          const std::array<float, 3> game = blendPass(blend, source, below);
          requireSame(mirrorHit(stack, texels, normal), game, 1e-4f, what);

          const float coverage = mirrorGroup(decal, &texels[1], normal).coverage;
          require(std::fabs(coverage - source[3]) <= 1e-4f, "Groups, " + what + ": coverage " + std::to_string(coverage) +
                  ", the shader's alpha " + std::to_string(source[3]));
          (coverage <= 0.f ? bare : coverage < 1.f ? partly : covered) += 1;
          if (!(blend.mode & SHADER_LAYERS_MODE_COVERS)) {
            continue;
          }
          // The hit multiplies a decal's colour with its opacity and keeps the rest of the surface below.
          float opacity = -1.f;
          const std::array<float, 3> straight = mirrorHit(decal, &texels[1], normal, nullptr, nullptr, &opacity);
          require(opacity == coverage, "Groups, " + what + ": a decal's opacity is not its coverage");
          std::array<float, 3> shown;
          for (uint32_t lane = 0; lane < 3; ++lane) {
            shown[lane] = below[lane] * (1.f - opacity) + straight[lane] * opacity;
          }
          // Where the terrain's detail makes the colour brighter than its coverage, the decal's colour ends at 1.
          bool clipped = false;
          for (uint32_t lane = 0; lane < 3; ++lane) {
            clipped = clipped || source[lane] > source[3];
          }
          if (!clipped || !(blend.mode & SHADER_LAYERS_MODE_ADDS) || (blend.mode & SHADER_LAYERS_MODE_SCALES)) {
            requireSame(shown, game, 1e-4f, what + " as a decal");
          }
        }
      }
    }
    require(bare > 100 && partly > 100 && covered > 100, "Groups: coverage 0 at " + std::to_string(bare) + " points, between at " +
            std::to_string(partly) + " and 1 at " + std::to_string(covered) + ", too few of one kind");

    // An opaque pass with three passes over it, in every combination of blends, against the passes blended in order.
    for (uint32_t combination = 0; combination < 125; ++combination) {
      const MirrorBlend* blends[3] = { &kMirrorBlends[combination % 5], &kMirrorBlends[combination / 5 % 5], &kMirrorBlends[combination / 25] };
      const GamePass* passes[4] = { &terrain, &paint, &terrain, &paint };
      std::vector<ShaderLayersEntry> stack;
      for (uint32_t i = 0; i < 4; ++i) {
        const std::vector<ShaderLayersEntry> group = passes[i]->entries(i, i ? blends[i - 1]->mode : SHADER_LAYERS_MODE_BASE, i < 3, (combination + i) % 4);
        stack.insert(stack.end(), group.begin(), group.end());
      }
      for (uint32_t p = 0; p < 40; ++p) {
        Texels texels[4];
        for (Texels& t : texels) {
          t = passTexels(random, (random.next() < 0.5f));
        }
        const std::array<float, 4> opaque = terrain.output(texels[0]);
        std::array<float, 3> frame = { opaque[0], opaque[1], opaque[2] };
        for (uint32_t i = 1; i < 4; ++i) {
          frame = blendPass(*blends[i - 1], passes[i]->output(texels[i]), frame);
        }
        requireSame(mirrorHit(stack, texels, normal), frame, 2e-4f, std::string("a stack of ") + blends[0]->what + ", " + blends[1]->what +
                    ", " + blends[2]->what);
      }
    }
  }

}

int main(int argc, char** argv) {
  if (argc > 2 && std::strcmp(argv[1], "--evaluate") == 0) {
    return evaluateShader(argv[2]);
  }
  if (argc > 2 && std::strcmp(argv[1], "--census") == 0) {
    return census(argc, argv);
  }
  if (argc > 2 && std::strcmp(argv[1], "--shaders") == 0) {
    return shaderCensus(argv[2]);
  }
  int failures = 0;
  for (void (*test)() : { testLitTerrain, testUnlitTerrain, testLotPaint, testLotBase, testRoad, testRoadNormal, testImposter, testNegatives, testFalsePositives, testHitMaps, testStateKey, testKeys, testShaderLayersRecord, testWeightedPaints, testWeightedRecord, testHitMirror, testGroups }) {
    try {
      test();
    } catch (const std::exception& e) {
      std::cerr << "FAIL: " << e.what() << std::endl;
      ++failures;
    }
  }
  if (failures) {
    return -1;
  }
  std::cout << "Layer recipe tests passed." << std::endl;
  return 0;
}
