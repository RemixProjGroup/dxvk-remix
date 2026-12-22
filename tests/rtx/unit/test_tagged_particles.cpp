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
// Which of a game's own draws the raster particle pass takes (rtx_tagged_particles.h): the mode, the two texture lists,
// the fallbacks to the path tracer, the blend, texture stage and geometry rules, and the drawing order.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_tagged_particles.h"

namespace {
  using namespace dxvk::tagged_particles;

  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  Blend blendOf(uint32_t src, uint32_t dst, bool emissiveTranslation = true) {
    return classifyBlend(true, src, dst, kBlendOpAdd, 0xf, emissiveTranslation);
  }

  Facts particle(uint32_t src = kBlendSrcAlpha, uint32_t dst = kBlendOneMinusSrcAlpha) {
    Facts f;
    f.particle = true;
    f.blend = blendOf(src, dst);
    return f;
  }

  void testMode() {
    const Facts smoke = particle();
    const Facts fire = particle(kBlendSrcAlpha, kBlendOne);
    expect(modeFromOption(0) == Mode::PathTraced && modeFromOption(1) == Mode::Automatic && modeFromOption(2) == Mode::All,
           "the option's values are the modes");
    expect(modeFromOption(-1) == Mode::PathTraced && modeFromOption(7) == Mode::PathTraced, "an unknown mode is off");
    expect(!active(Mode::PathTraced, true), "off with an empty list looks at no draw");
    expect(active(Mode::PathTraced, false) && active(Mode::Automatic, true) && active(Mode::All, true),
           "a mode or a tagged texture turns it on");
    expect(decide(Mode::PathTraced, smoke) == Reason::NotSelected, "off path traces smoke");
    expect(decide(Mode::Automatic, smoke) == Reason::None, "automatic draws smoke");
    expect(decide(Mode::Automatic, fire) == Reason::AddsLight, "automatic path traces fire");
    expect(decide(Mode::All, smoke) == Reason::None && decide(Mode::All, fire) == Reason::None, "all draws both");
    Facts wall = smoke;
    wall.particle = false;
    expect(decide(Mode::All, wall) == Reason::NotSelected, "all takes tagged particles only");
  }

  void testLists() {
    Facts f = particle(kBlendSrcAlpha, kBlendOne);
    f.alwaysRaster = true;
    expect(decide(Mode::PathTraced, f) == Reason::None, "the raster list wins over off, for fire too");
    expect(decide(Mode::Automatic, f) == Reason::None, "the raster list wins over automatic");
    f.particle = false;
    expect(decide(Mode::PathTraced, f) == Reason::None, "the raster list needs no particle tag");
    f.alwaysPathTraced = true;
    expect(decide(Mode::All, f) == Reason::KeepPathTraced, "the path traced list wins over the raster list");
    f = particle();
    f.alwaysPathTraced = true;
    expect(decide(Mode::All, f) == Reason::KeepPathTraced, "the path traced list wins over the mode");
    f = particle();
    f.alwaysRaster = true;
    f.sky = true;
    expect(decide(Mode::All, f) == Reason::Sky, "the raster list does not force a draw the pass cannot take");
  }

  void testFallbacks() {
    const struct {
      bool Facts::* fact;
      bool value;
      Reason reason;
    } cases[] = {
      { &Facts::emissiveTexture, true, Reason::EmissiveTexture }, { &Facts::plainTexture, false, Reason::Texture },
      { &Facts::renderTarget, true, Reason::RenderTarget }, { &Facts::stagesReproducible, false, Reason::TextureStages },
      { &Facts::texcoordsReproducible, false, Reason::TextureCoordinates }, { &Facts::skinned, true, Reason::Skinned },
      { &Facts::instanced, true, Reason::Instanced }, { &Facts::otherCategory, true, Reason::OtherCategory },
      { &Facts::playerModel, true, Reason::PlayerModel }, { &Facts::sky, true, Reason::Sky },
      { &Facts::rayPortal, true, Reason::RayPortal }, { &Facts::particleEmitter, true, Reason::ParticleEmitter },
      { &Facts::lightSource, true, Reason::LightSource }, { &Facts::geometryReadable, false, Reason::Geometry },
    };
    for (const auto& c : cases) {
      Facts f = particle();
      f.*c.fact = c.value;
      expect(decide(Mode::All, f) == c.reason, reasonText(c.reason));
      f.particle = false;
      expect(decide(Mode::All, f) == Reason::NotSelected, "a draw that is not selected reports no other reason");
    }
    Facts f = particle(kBlendSrcAlpha, kBlendOne);
    f.emissionOverride = false;
    expect(decide(Mode::All, f) == Reason::EmissionOff, "fire without the emissive override stays path traced");
    f.blend = blendOf(kBlendSrcAlpha, kBlendOneMinusSrcAlpha);
    expect(decide(Mode::All, f) == Reason::None, "smoke does not need the emissive override");
    for (uint32_t r = 1; r < uint32_t(Reason::Count); ++r) {
      expect(std::strcmp(reasonText(Reason(r)), "of an unknown reason") != 0, "every reason has a text");
    }
  }

  void testBlend() {
    Blend b = blendOf(kBlendSrcAlpha, kBlendOneMinusSrcAlpha);
    expect(b.supported && !b.additive && !b.invertAlpha && !b.ignoreAlpha, "alpha blending");
    b = blendOf(kBlendOneMinusSrcAlpha, kBlendSrcAlpha);
    expect(b.supported && !b.additive && b.invertAlpha, "inverted alpha blending");
    b = blendOf(kBlendSrcAlpha, kBlendOne);
    expect(b.supported && b.additive && !b.invertAlpha && !b.ignoreAlpha, "additive by alpha");
    b = blendOf(kBlendOneMinusSrcAlpha, kBlendOne);
    expect(b.supported && b.additive && b.invertAlpha, "additive by inverted alpha");
    b = blendOf(kBlendOne, kBlendOne);
    expect(b.supported && b.additive && b.ignoreAlpha, "additive without alpha");
    b = blendOf(kBlendSrcAlpha, kBlendOne, false);
    expect(b.supported && !b.additive, "without the emissive translation an additive blend is an alpha blend");
    expect(!blendOf(kBlendOne, kBlendOne, false).supported, "a color blend is not supported");
    expect(!blendOf(kBlendOne, kBlendOneMinusSrcAlpha).supported, "a premultiplied blend is not supported");
    expect(!blendOf(kBlendOne, kBlendZero).supported, "an opaque alias is not supported");
    expect(!classifyBlend(false, kBlendSrcAlpha, kBlendOneMinusSrcAlpha, kBlendOpAdd, 0xf, true).supported, "no blending");
    expect(!classifyBlend(true, kBlendSrcAlpha, kBlendOneMinusSrcAlpha, 1, 0xf, true).supported, "a subtracting blend");
    expect(!classifyBlend(true, kBlendSrcAlpha, kBlendOneMinusSrcAlpha, kBlendOpAdd, 0x8, true).supported, "no color writes");
  }

  void testStages() {
    Stage modulate;
    modulate.colorOp = kOpModulate;
    modulate.colorArg2 = kArgDiffuse;
    modulate.alphaOp = kOpModulate;
    modulate.alphaArg2 = kArgDiffuse;
    Stage off;
    Stage stages[3] = { modulate, off, off };
    expect(stagesReproducible(stages, 3, false), "texture times vertex color");
    stages[0].colorArg2 = kArgTFactor;
    expect(stagesReproducible(stages, 3, false), "texture times texture factor");
    stages[0].colorArg2 = kArgDiffuse | 0x10;
    expect(!stagesReproducible(stages, 3, false), "a complemented argument");
    stages[0].colorOp = kOpSelectArg1;
    expect(stagesReproducible(stages, 3, false), "an argument the op does not read does not matter");
    stages[0] = modulate;
    stages[0].colorArg2 = 4;
    expect(!stagesReproducible(stages, 3, false), "the specular color");
    stages[0] = modulate;
    stages[0].colorOp = 13;
    expect(!stagesReproducible(stages, 3, false), "a blending op");
    stages[0] = modulate;
    stages[0].alphaOp = kOpDisable;
    expect(!stagesReproducible(stages, 3, false), "no alpha op");

    stages[0] = modulate;
    stages[1].colorOp = kOpSelectArg1;
    stages[1].colorArg1 = kArgCurrent;
    expect(stagesReproducible(stages, 3, false), "a later stage that passes the color on");
    stages[1].colorArg1 = kArgTexture;
    expect(!stagesReproducible(stages, 3, false), "a later stage that replaces the color");
    stages[1].colorOp = kOpModulate;
    stages[1].colorArg1 = kArgCurrent;
    stages[1].colorArg2 = kArgTexture;
    expect(!stagesReproducible(stages, 3, false), "a second texture");
    stages[1].colorArg2 = kArgTFactor;
    expect(stagesReproducible(stages, 3, true), "a later texture factor the material holds");
    expect(!stagesReproducible(stages, 3, false), "a later texture factor the material does not hold");
    stages[1].alphaOp = kOpModulate;
    stages[1].alphaArg1 = kArgCurrent;
    stages[1].alphaArg2 = kArgTFactor;
    expect(!stagesReproducible(stages, 3, true), "a later alpha factor, which the material drops");
    expect(!stagesReproducible(stages, 0, false), "no stages");

    Stage uv;
    expect(texcoordsReproducible(uv), "plain texture coordinates");
    uv.transformFlags = 2;
    uv.texcoordIndex = 1;
    expect(texcoordsReproducible(uv), "a two-component transform of the second set");
    uv.transformFlags = 3;
    expect(!texcoordsReproducible(uv), "a three-component transform");
    uv.transformFlags = 2 | 256;
    expect(!texcoordsReproducible(uv), "a projected transform");
    uv.transformFlags = 0;
    uv.texcoordIndex = 0x20000;
    expect(!texcoordsReproducible(uv), "generated coordinates");
  }

  void testGeometry() {
    const Attribute position { kFormatFloat3, 0, 24 };
    const Attribute texcoord { kFormatFloat2, 16, 24 };
    const Attribute color { kFormatBgra8, 12, 24 };
    expect(geometryReadable(kTopologyList, position, texcoord, color), "an ordinary particle vertex");
    expect(geometryReadable(kTopologyStrip, position, texcoord, {}), "a strip without vertex colors");
    expect(geometryReadable(kTopologyFan, { kFormatFloat4, 0, 16 }, { kFormatHalf2, 0, 4 }, {}), "a fan of captured vertices");
    expect(!geometryReadable(1, position, texcoord, color), "lines");
    expect(!geometryReadable(kTopologyList, position, {}, color), "no texture coordinates");
    expect(!geometryReadable(kTopologyList, { 97, 0, 24 }, texcoord, color), "half positions");
    expect(!geometryReadable(kTopologyList, position, texcoord, { 37, 12, 24 }), "another color format");
    expect(!geometryReadable(kTopologyList, { kFormatFloat3, 2, 24 }, texcoord, color), "an unaligned offset");
    expect(!geometryReadable(kTopologyList, position, { kFormatFloat2, 0, 10 }, color), "an unaligned stride");

    expect(triangleCount(kTopologyList, 12) == 4 && triangleCount(kTopologyList, 11) == 3, "list triangles");
    expect(triangleCount(kTopologyStrip, 4) == 2 && triangleCount(kTopologyFan, 5) == 3, "strip and fan triangles");
    expect(triangleCount(kTopologyStrip, 2) == 0 && triangleCount(kTopologyFan, 0) == 0, "too few vertices");
  }

  // The order as a string: game draws as letters, host batches as digits.
  bool orderIs(const std::vector<Depth>& tagged, const std::vector<float>& host, const char* expected) {
    std::vector<char> text;
    for (const Draw& d : mergeDraws(tagged, host)) {
      text.push_back(char((d.tagged ? 'a' : '0') + d.index));
    }
    text.push_back('\0');
    return std::strcmp(text.data(), expected) == 0;
  }

  void testOrder() {
    expect(orderIs({}, {}, ""), "nothing");
    expect(orderIs({}, { 9, 5 }, "01"), "host batches alone keep their order");
    expect(orderIs({ { true, 3 }, { true, 8 }, { false, 0 } }, {}, "abc"), "game draws keep the game's order");
    expect(orderIs({ { true, 7 }, { true, 2 } }, { 9, 5, 1 }, "0a1b2"), "host batches go between the game draws by depth");
    expect(orderIs({ { true, 5 } }, { 5 }, "0a"), "at the same depth the game draw is on top");
    expect(orderIs({ { false, 0 }, { true, 6 } }, { 9, 1 }, "a0b1"), "a draw of unknown depth places no host batch");
    expect(orderIs({ { false, 0 } }, { 9, 1 }, "a01"), "host batches come last when no depth is known");
    expect(orderIs({ { true, 2 }, { true, 8 } }, { 9, 5 }, "01ab"), "a nearer draw the game lays down first");
  }
}

int main() {
  testMode();
  testLists();
  testFallbacks();
  testBlend();
  testStages();
  testGeometry();
  testOrder();
  if (g_failures != 0) {
    std::printf("test_tagged_particles: %d failures\n", g_failures);
    return 1;
  }
  std::printf("test_tagged_particles: all passed\n");
  return 0;
}
