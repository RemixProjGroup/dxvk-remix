// The colour texture read from a pixel shader's instructions (dxso_texture_roles.h): one hand-written shader for every rule
// that answers and for every reason to give no answer. See documentation/ShaderTextureRoles.md.

#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "../../../src/dxso/dxso_texture_roles.h"

namespace dxvk {
  Logger Logger::s_instance("test_texture_roles.log");
}

namespace {
  using namespace dxvk;
  using Answer = DxsoTextureRoles::Answer;
  using Rule = DxsoTextureRule;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  // ---- A small assembler for shader model 3 pixel shaders ----

  enum Type : uint32_t { kTemp = 0, kInput = 1, kConst = 2, kColorOut = 8, kSampler = 10 };
  enum Op : uint32_t {
    kMov = 1, kAdd = 2, kMad = 4, kMul = 5, kDp3 = 8, kLrp = 18, kDcl = 31, kPow = 32, kNrm = 36, kTex = 66, kDef = 81, kDsx = 91, kTexldl = 95
  };
  enum Usage : uint32_t { kTexcoord = 5, kColor = 10 };
  enum Sampler : uint32_t { k2d = 2, kCube = 3 };

  constexpr uint32_t kXyzw = 0xE4;
  constexpr uint32_t kXxxx = 0x00;
  constexpr uint32_t kWwww = 0xFF;
  constexpr uint32_t kRgb = 0x7;
  constexpr uint32_t kSaturate = 1u << 20;

  uint32_t reg(uint32_t type, uint32_t num) {
    return 0x80000000u | ((type & 7u) << 28) | ((type & 0x18u) << 8) | num;
  }
  uint32_t dst(uint32_t type, uint32_t num, uint32_t mask = 0xF) {
    return reg(type, num) | (mask << 16);
  }
  uint32_t src(uint32_t type, uint32_t num, uint32_t swizzle = kXyzw, bool negate = false) {
    return reg(type, num) | (swizzle << 16) | (negate ? 1u << 24 : 0u);
  }
  uint32_t temp(uint32_t num, uint32_t swizzle = kXyzw, bool negate = false) {
    return src(kTemp, num, swizzle, negate);
  }
  uint32_t constant(uint32_t num, uint32_t swizzle = kXyzw) {
    return src(kConst, num, swizzle);
  }
  uint32_t input(uint32_t num, uint32_t swizzle = kXyzw) {
    return src(kInput, num, swizzle);
  }

  // Inputs: v0 the texture coordinate (texcoord0), v1 the normal (texcoord1), v2 the view direction (texcoord2) and v3 a
  // colour. Constants: c0 the light's direction, c1 its colour, c2 a tint, c3 an added colour, c4.x a power. c10 holds the
  // numbers 2, 16 and 1.5, c11 the weights of brightness.
  class Shader {
  public:
    Shader() : m_code { 0xffff0300u } {
      def(10, 2.f, 16.f, 1.5f, 0.f);
      def(11, 0.299f, 0.587f, 0.114f, 0.f);
      declare(kTexcoord, 0, dst(kInput, 0));
      declare(kTexcoord, 1, dst(kInput, 1));
      declare(kTexcoord, 2, dst(kInput, 2));
      declare(kColor, 0, dst(kInput, 3));
    }
    Shader& op(uint32_t code, std::initializer_list<uint32_t> words) {
      m_code.push_back(code | (uint32_t(words.size()) << 24));
      m_code.insert(m_code.end(), words);
      return *this;
    }
    Shader& sampler(uint32_t num, uint32_t type) {
      m_code.push_back(kDcl | (2u << 24));
      m_code.push_back(0x80000000u | (type << 27));
      m_code.push_back(dst(kSampler, num));
      return *this;
    }
    // Reads sampler num into the register of the same number, at v0 unless a coordinate is given.
    Shader& read(uint32_t num, uint32_t coordinate = input(0)) {
      return sampler(num, k2d).op(kTex, { dst(kTemp, num), coordinate, src(kSampler, num) });
    }
    // r8 = sat(n . l) c1, the diffuse light, with the normalised n in r7.
    Shader& light() {
      return op(kNrm, { dst(kTemp, 7, kRgb), input(1) })
            .op(kDp3, { dst(kTemp, 8) | kSaturate, temp(7), constant(0) })
            .op(kMul, { dst(kTemp, 8, kRgb), temp(8), constant(1) });
    }
    // r9 = the view direction mirrored at r7, v - 2 n (n . v).
    Shader& mirror() {
      return op(kDp3, { dst(kTemp, 9, 0x8), temp(7), input(2) })
            .op(kAdd, { dst(kTemp, 9, 0x8), temp(9, kWwww), temp(9, kWwww) })
            .op(kMad, { dst(kTemp, 9, kRgb), temp(7), temp(9, kWwww, true), input(2) });
    }
    // oC0 = register num, and the result.
    DxsoLayerShader result(uint32_t num) {
      op(kMov, { dst(kColorOut, 0), temp(num) });
      m_code.push_back(0x0000ffffu);
      return dxsoAnalyzeLayerShader(m_code.data(), m_code.size());
    }

  private:
    std::vector<uint32_t> m_code;

    void def(uint32_t num, float x, float y, float z, float w) {
      const float values[4] = { x, y, z, w };
      uint32_t bits[4];
      std::memcpy(bits, values, sizeof(bits));
      op(kDef, { dst(kConst, num), bits[0], bits[1], bits[2], bits[3] });
    }
    void declare(uint32_t usage, uint32_t index, uint32_t destination) {
      op(kDcl, { 0x80000000u | usage | (index << 16), destination });
    }
  };

  // ---- Checks ----

  DxsoTextureRoles expect(const DxsoLayerShader& shader, const DxsoTextureState& state, Answer answer, Rule rule, const std::string& what,
                          uint32_t sampler = 0) {
    const DxsoTextureRoles roles = dxsoTextureRoles(shader, state);
    require(roles.answer == answer && roles.rule == rule && (answer != Answer::Texture || roles.sampler == sampler),
            what + ": " + (roles.answer == Answer::Texture ? "s" + std::to_string(roles.sampler) : roles.answer == Answer::None ? "no texture" : "cannot tell") +
            ", " + dxsoTextureRuleText(roles.rule) + (shader.reason.empty() ? "" : " (" + shader.reason + ")"));
    return roles;
  }

  // The draw's constants: every register 1 but those given.
  bool holds(const DxsoLayerShader& shader, const DxsoTextureRoles& roles, std::vector<std::pair<uint32_t, std::array<float, 4>>> constants) {
    return dxsoTextureRolesHold(shader, roles, [&](uint32_t num) {
      for (const auto& entry : constants) {
        if (entry.first == num) {
          return entry.second;
        }
      }
      return std::array<float, 4> { 1.f, 1.f, 1.f, 1.f };
    }, [](uint32_t) { return false; });
  }

  void testLitPaint() {
    // s0 (light + light map s1), and a highlight times its own map s2 added: pow(sat(mirrored . l), c4.x) s2.
    Shader source;
    source.read(0).read(1).read(2).light().mirror()
      .op(kAdd, { dst(kTemp, 8, kRgb), temp(8), temp(1) })
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(8) })
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), constant(2) })
      .op(kDp3, { dst(kTemp, 6) | kSaturate, temp(9), constant(0) })
      .op(kPow, { dst(kTemp, 6), temp(6, kXxxx), constant(4, kXxxx) })
      .op(kMad, { dst(kTemp, 0, kRgb), temp(6), temp(2), temp(0) });
    const DxsoLayerShader shader = source.result(0);
    const DxsoTextureRoles roles = expect(shader, {}, Answer::Texture, Rule::MultipliesLights, "Lit paint with a light map and a highlight map", 0);
    require(holds(shader, roles, { { 4, { 32.f, 0.f, 0.f, 0.f } } }), "Lit paint: the answer does not hold with a tint of 1 and a power of 32");
    require(holds(shader, roles, { { 4, { 32.f, 0.f, 0.f, 0.f } }, { 2, { 0.f, 1.f, 0.f, 1.f } } }), "Lit paint: a green tint takes the answer out");
    require(!holds(shader, roles, { { 4, { 32.f, 0.f, 0.f, 0.f } }, { 2, { 0.f, 0.f, 0.f, 1.f } } }), "Lit paint: the answer holds with a tint of 0");
    // The colour of the sun is no factor of the light map's part.
    require(holds(shader, roles, { { 4, { 32.f, 0.f, 0.f, 0.f } }, { 1, { 0.f, 0.f, 0.f, 0.f } } }), "Lit paint: a dark sun takes the answer out");
    // The constant to check depends on the light being a highlight at all: s2 would be a paint of its own otherwise.
    DxsoTextureState noHighlightMap;
    noHighlightMap.empty = 1u << 2;
    require(holds(shader, expect(shader, noHighlightMap, Answer::Texture, Rule::MultipliesLights, "Lit paint without a highlight map", 0),
                  { { 4, { 1.f, 0.f, 0.f, 0.f } } }), "Lit paint: a power without a map in it takes the answer out");

    // The state decides as well.
    DxsoTextureState state;
    state.screen = 1u << 0;
    expect(shader, state, Answer::Unknown, Rule::NotSurfaceTexture, "Lit paint on a target of this frame");
    state = {};
    state.data = 1u << 0;
    expect(shader, state, Answer::Unknown, Rule::NotSurfaceTexture, "Lit paint in a signed format");
    state = {};
    state.multiply = true;
    expect(shader, state, Answer::Unknown, Rule::MultipliedDraw, "Lit paint multiplied over the scene");
  }

  void testLowPower() {
    // pow(sat(n . l), 1.5) s1 + s0 light: the power only shapes the light, so s1 is a second paint.
    Shader source;
    source.read(0).read(1).light()
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(8) })
      .op(kDp3, { dst(kTemp, 6) | kSaturate, temp(7), constant(0) })
      .op(kPow, { dst(kTemp, 6), temp(6, kXxxx), constant(10, 0xAA) })
      .op(kMad, { dst(kTemp, 0, kRgb), temp(6), temp(1), temp(0) });
    expect(source.result(0), {}, Answer::Unknown, Rule::OtherTexture, "Two paints, one lit by a low power of the light");
    // With a power from a constant the answer holds only while that is high.
    Shader keyed;
    keyed.read(0).read(1).light()
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(8) })
      .op(kDp3, { dst(kTemp, 6) | kSaturate, temp(7), constant(0) })
      .op(kPow, { dst(kTemp, 6), temp(6, kXxxx), constant(4, kXxxx) })
      .op(kMad, { dst(kTemp, 0, kRgb), temp(6), temp(1), temp(0) });
    const DxsoLayerShader shader = keyed.result(0);
    const DxsoTextureRoles roles = expect(shader, {}, Answer::Texture, Rule::MultipliesLights, "Paint beside a power from a constant", 0);
    require(holds(shader, roles, { { 4, { 16.f, 0.f, 0.f, 0.f } } }), "Power from a constant: the answer does not hold at 16");
    require(!holds(shader, roles, { { 4, { 1.f, 0.f, 0.f, 0.f } } }), "Power from a constant: the answer holds at 1");
  }

  void testLitUnknown() {
    Shader detail;
    detail.read(0).read(1).light()
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(1) })
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(8) });
    expect(detail.result(0), {}, Answer::Unknown, Rule::SeveralMultiplyLights, "Paint times detail");

    // s0 light + s1: a glow, or the paint of a second layer.
    Shader glow;
    glow.read(0).read(1).light().op(kMad, { dst(kTemp, 0, kRgb), temp(0), temp(8), temp(1) });
    const DxsoLayerShader glowing = glow.result(0);
    expect(glowing, {}, Answer::Unknown, Rule::OtherTexture, "Lit paint with a glow");
    DxsoTextureState state;
    state.empty = 1u << 1;
    expect(glowing, state, Answer::Texture, Rule::MultipliesLights, "Lit paint without its glow map", 0);
    // An empty sampler reads as black, so nothing is left of the paint.
    state.empty = 1u << 0;
    expect(glowing, state, Answer::Texture, Rule::MultipliesColour, "A glow map alone", 1);

    // light mix(s0, s1, s1.a): two layers.
    Shader layers;
    layers.read(0).read(1).light()
      .op(kLrp, { dst(kTemp, 0, kRgb), temp(1, kWwww), temp(1), temp(0) })
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(8) });
    expect(layers.result(0), {}, Answer::Unknown, Rule::NoCommonTexture, "Two layers");
  }

  void testNoTexture() {
    // The cut map only gives the alpha.
    Shader flat;
    flat.read(0).op(kMul, { dst(kTemp, 0, kRgb), input(3), constant(2) });
    expect(flat.result(0), {}, Answer::None, Rule::NoTexture, "A vertex colour cut by a texture");
    Shader lit;
    lit.read(0).light().op(kMov, { dst(kTemp, 0, kRgb), temp(8) });
    expect(lit.result(0), {}, Answer::None, Rule::OnlyLight, "Light alone");

    // s0 (s1 + light): without s0 the draw is black, which says nothing of its paint. Without s1 the paint is still s0.
    Shader black;
    black.read(0).read(1).light()
      .op(kAdd, { dst(kTemp, 8, kRgb), temp(8), temp(1) })
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(8) });
    const DxsoLayerShader product = black.result(0);
    DxsoTextureState missing;
    missing.empty = 1u << 0;
    expect(product, missing, Answer::Unknown, Rule::MissingTexture, "A paint that is not bound");
    missing.empty = 1u << 1;
    expect(product, missing, Answer::Texture, Rule::MultipliesLights, "A light map that is not bound", 0);

    // s0 light + s1: with both it cannot be told, without the glow s1 the paint is s0.
    Shader glow;
    glow.read(0).read(1).light()
      .op(kMad, { dst(kTemp, 0, kRgb), temp(0), temp(8), temp(1) });
    const DxsoLayerShader glowing = glow.result(0);
    expect(glowing, {}, Answer::Unknown, Rule::OtherTexture, "A glow beside the paint");
    expect(glowing, missing, Answer::Texture, Rule::MultipliesLights, "A glow that is not bound", 0);
    // Light + s1: without s1 the colour is light, but s1 may be the paint.
    Shader beside;
    beside.read(1).light().op(kAdd, { dst(kTemp, 0, kRgb), temp(1), temp(8) });
    expect(beside.result(0), missing, Answer::Unknown, Rule::MissingTexture, "Light beside a texture that is not bound");

    // light + light map: a light pass only where the draw multiplies the scene.
    Shader pass;
    pass.read(0).light().op(kAdd, { dst(kTemp, 0, kRgb), temp(0), temp(8) });
    const DxsoLayerShader shader = pass.result(0);
    expect(shader, {}, Answer::Unknown, Rule::NoCommonTexture, "Light and a texture beside it");
    DxsoTextureState state;
    state.multiply = true;
    expect(shader, state, Answer::None, Rule::OnlyLightMultiplied, "A light pass");
  }

  void testUnlit() {
    // mix(fog, s0 tint, v3.a) and the same with the fog written out as w (c - x) + x.
    Shader fog;
    fog.read(0)
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), constant(2) })
      .op(kLrp, { dst(kTemp, 0, kRgb), input(3, kWwww), temp(0), constant(3) });
    const DxsoLayerShader shader = fog.result(0);
    const DxsoTextureRoles roles = expect(shader, {}, Answer::Texture, Rule::MultipliesColour, "Unlit paint in fog", 0);
    require(holds(shader, roles, {}), "Unlit paint: the answer does not hold with a tint of 1");
    require(!holds(shader, roles, { { 2, { 0.f, 0.f, 0.f, 0.f } } }), "Unlit paint: the answer holds with a tint of 0");
    Shader written;
    written.read(0)
      .op(kAdd, { dst(kTemp, 1, kRgb), temp(0), src(kConst, 3, kXyzw, true) })
      .op(kMad, { dst(kTemp, 0, kRgb), input(3, kWwww), temp(1), constant(3) });
    expect(written.result(0), {}, Answer::Texture, Rule::MultipliesColour, "Unlit paint in fog, written out", 0);

    Shader added;
    added.read(0).op(kAdd, { dst(kTemp, 0, kRgb), temp(0), constant(3) });
    expect(added.result(0), {}, Answer::Unknown, Rule::AddedColour, "A colour added to the texture");
    Shader product;
    product.read(0).read(1).op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(1) });
    expect(product.result(0), {}, Answer::Unknown, Rule::SeveralTextures, "Paint times a light map without a light");
    Shader channel;
    channel.read(0).op(kMul, { dst(kTemp, 0, kRgb), temp(0, kXxxx), constant(2) });
    expect(channel.result(0), {}, Answer::Unknown, Rule::OnlyChannels, "One channel as a grey");
    // s0 times the brightness of s1. The brightness is no light.
    Shader grey;
    grey.read(0).read(1)
      .op(kDp3, { dst(kTemp, 1), temp(1), constant(11) })
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(1) });
    expect(grey.result(0), {}, Answer::Unknown, Rule::GreyTexture, "A colour times the brightness of another texture");
  }

  void testCoordinates() {
    // A ramp read at the light, and a paint read at a moved and scaled coordinate.
    Shader ramp;
    ramp.light()
      .op(kDp3, { dst(kTemp, 6) | kSaturate, temp(7), constant(0) })
      .read(0, temp(6));
    expect(ramp.result(0), {}, Answer::Unknown, Rule::MadeCoordinate, "A ramp read at the light");
    Shader moved;
    moved.op(kMad, { dst(kTemp, 6), input(0), constant(2), constant(3) }).read(0, temp(6));
    expect(moved.result(0), {}, Answer::Texture, Rule::MultipliesColour, "A paint at a scaled coordinate", 0);
  }

  void testCubes() {
    // s0 (cube at v1 + light map s1): the cube is light only when v1 is known to be the normal.
    Shader probe;
    probe.read(0).read(1).sampler(4, kCube)
      .op(kTex, { dst(kTemp, 4), input(1), src(kSampler, 4) })
      .op(kAdd, { dst(kTemp, 4, kRgb), temp(4), temp(1) })
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(4) });
    const DxsoLayerShader shader = probe.result(0);
    expect(shader, {}, Answer::Unknown, Rule::SeveralTextures, "A cube map at an unknown direction");
    DxsoTextureState state;
    state.normalSemantic = int(kTexcoord * 16 + 1);
    expect(shader, state, Answer::Texture, Rule::MultipliesLights, "A light probe at the normal", 0);
    state.normalSemantic = int(kTexcoord * 16 + 2);
    expect(shader, state, Answer::Unknown, Rule::SeveralTextures, "A light probe with the normal elsewhere");

    // A reflection times a highlight map beside a lit paint, and two highlight maps alone.
    Shader reflection;
    reflection.read(0).read(2).light().mirror().sampler(4, kCube)
      .op(kTex, { dst(kTemp, 4), temp(9), src(kSampler, 4) })
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(8) })
      .op(kMad, { dst(kTemp, 0, kRgb), temp(4), temp(2), temp(0) });
    expect(reflection.result(0), {}, Answer::Texture, Rule::MultipliesLights, "A reflection beside the paint", 0);
    Shader shine;
    shine.read(0).read(2).light().mirror().sampler(4, kCube)
      .op(kTex, { dst(kTemp, 4), temp(9), src(kSampler, 4) })
      .op(kAdd, { dst(kTemp, 0, kRgb), temp(0), temp(2) })
      .op(kMul, { dst(kTemp, 0, kRgb), temp(0), temp(4) });
    expect(shine.result(0), {}, Answer::Unknown, Rule::OnlyHighlights, "Two textures in a reflection");
  }

  void testNotFollowed() {
    Shader source;
    source.sampler(0, k2d).op(kDsx, { dst(kTemp, 0), input(0) });
    expect(source.result(0), {}, Answer::Unknown, Rule::NotFollowed, "An instruction that is not followed");
  }
}

namespace {
  void testCanShow() {
    // The paint on s0 lit by the normal, faded into the colour c3 by the vertex shader's value v3.w.
    const auto fogged = [](uint32_t weight) {
      return Shader().read(0).light()
        .op(kMul, { dst(kTemp, 1, kRgb), temp(0), temp(8) })
        .op(kLrp, { dst(kTemp, 2, kRgb), weight, constant(3), temp(1) })
        .op(kMov, { dst(kTemp, 2, 0x8), constant(10, kXxxx) })
        .result(2);
    };
    const auto shows = [](const DxsoLayerShader& shader, uint32_t samplers, float tint) {
      const auto constants = [tint](uint32_t reg) {
        return reg == 2 ? std::array<float, 4> { tint, tint, tint, tint } : std::array<float, 4> { 0.4f, 0.5f, 0.6f, 1.f };
      };
      return canShowTexture(shader.math, samplers, constants, [](uint32_t) { return false; });
    };
    require(shows(fogged(input(3, kWwww)), 1u, 1.f), "Paint that the vertex shader fades into fog can show.");
    require(!shows(fogged(input(3, kWwww)), 0u, 1.f), "Without a sampler to look at nothing can show.");
    require(shows(fogged(constant(2, kWwww)), 1u, 0.5f), "Paint half hidden by a constant shows.");
    require(!shows(fogged(constant(2, kWwww)), 1u, 1.f), "Paint that the constants hide never shows.");
    // A normal map moves all channels together, so it is no colour.
    const DxsoLayerShader bumps = Shader().read(1)
      .op(kDp3, { dst(kTemp, 2) | kSaturate, temp(1), constant(0) })
      .op(kMul, { dst(kTemp, 2), temp(2), input(3) })
      .result(2);
    require(!shows(bumps, 2u, 1.f), "A normal map alone shows no colour.");
  }
}

int main() {
  try {
    testLitPaint();
    testLowPower();
    testLitUnknown();
    testNoTexture();
    testUnlit();
    testCoordinates();
    testCubes();
    testNotFollowed();
    testCanShow();
    std::cout << "Texture role tests passed." << std::endl;
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  return 0;
}
