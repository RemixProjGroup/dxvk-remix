#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "../../../src/dxso/dxso_cutout.h"
#include "../../../src/dxso/dxso_input_reach.h"
#include "../../../src/dxso/dxso_surface_colour.h"

namespace dxvk {
  Logger Logger::s_instance("test_cutout.log");
}

namespace {
  using namespace dxvk;

  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  enum Type : uint32_t { kTemp = 0, kInput = 1, kConst = 2, kTexture = 3, kOutput = 6, kColorOut = 8, kSampler = 10 };
  enum Op : uint32_t { kMov = 1, kAdd = 2, kMad = 4, kMul = 5, kRcp = 6, kRsq = 7, kDp3 = 8, kDp4 = 9, kLrp = 18, kCmp = 88, kMax = 11, kExp = 14, kLog = 15, kDcl = 31, kPow = 32, kIf = 40, kEndIf = 43, kTexKill = 65, kTex = 66, kDef = 81 };

  constexpr uint32_t kXyzw = 0xE4;
  constexpr uint32_t kXxxx = 0x00;
  constexpr uint32_t kZzzz = 0xAA;
  constexpr uint32_t kWwww = 0xFF;
  constexpr uint32_t kZwzw = 0xEE;

  uint32_t reg(uint32_t type, uint32_t num) {
    return 0x80000000u | ((type & 7u) << 28) | ((type & 0x18u) << 8) | num;
  }
  uint32_t dst(uint32_t type, uint32_t num, uint32_t mask = 0xF) { return reg(type, num) | (mask << 16); }
  uint32_t src(uint32_t type, uint32_t num, uint32_t swizzle = kXyzw, bool negate = false) {
    return reg(type, num) | (swizzle << 16) | (negate ? (1u << 24) : 0u);
  }
  uint32_t ins(uint32_t op, uint32_t length) { return op | (length << 24); }

  void def(std::vector<uint32_t>& code, uint32_t num, float x, float y, float z, float w) {
    const float values[4] = { x, y, z, w };
    code.push_back(ins(kDef, 5));
    code.push_back(dst(kConst, num));
    for (const float value : values) {
      uint32_t bits;
      std::memcpy(&bits, &value, sizeof(bits));
      code.push_back(bits);
    }
  }

  void dclTexcoord(std::vector<uint32_t>& code, uint32_t input, uint32_t usageIndex) {
    code.insert(code.end(), { ins(kDcl, 2), 0x80000005u | (usageIndex << 16), dst(kInput, input) });
  }

  DxsoCutout analyze(std::vector<uint32_t> code, uint32_t major, uint32_t sampler, const std::vector<float>& constants = {}) {
    code.push_back(0x0000ffff);
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, major };
    return analyzeCutout(info, DxsoCodeIter(code.data()), sampler, constants.empty() ? nullptr : constants.data(),
                         uint32_t(constants.size() / 4));
  }

  // ps_3_0, the wall form: cut where mask.x + uv3.z - 0.5 < 0 and 0.5 - uv2.w < 0.
  std::vector<uint32_t> wallShader() {
    std::vector<uint32_t> code;
    dclTexcoord(code, 2, 2);
    dclTexcoord(code, 3, 3);
    def(code, 10, 0.5f, 1.f, 2.f, 90.f);
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 0), src(kInput, 3), src(kSampler, 4) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 0, 0x8), src(kTemp, 0, kXxxx), src(kInput, 3, kZzzz) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 1, 0x8), src(kTemp, 0, kWwww), src(kConst, 10, kXxxx, true) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 1, 0x4), src(kInput, 2, kWwww, true), src(kConst, 10, kXxxx) });
    code.insert(code.end(), { ins(kMax, 3), dst(kTemp, 0), src(kTemp, 1, kWwww), src(kTemp, 1, kZzzz) });
    code.insert(code.end(), { ins(kTexKill, 1), dst(kTemp, 0) });
    return code;
  }

  void testWall() {
    const DxsoCutout cutout = analyze(wallShader(), 3, 4);
    require(cutout.valid, "The wall form is not recognised.");
    require(cutout.texcoord == 3 && cutout.uComponent == 0 && cutout.vComponent == 1, "Wall: wrong mask coordinates.");
    require(cutout.channel == 0 && !cutout.negate, "Wall: wrong mask channel or sense.");
    require(cutout.biasTexcoord == 3 && cutout.biasComponent == 2 && cutout.biasScale == 1.f && cutout.biasConstant == -0.5f,
            "Wall: wrong bias term.");
    require(cutout.hasGate && cutout.gateTexcoord == 2 && cutout.gateComponent == 3 && cutout.gateScale == -1.f &&
            cutout.gateConstant == 0.5f, "Wall: wrong gate term.");
    require(!analyze(wallShader(), 3, 3).valid, "A cut test on another sampler is recognised.");
  }

  // ps_2_0, the wall form with a color gate: cut where mask.x + uv6.z - 0.5 < 0 and 0.5 - v0.x < 0.
  std::vector<uint32_t> colorGateShader(bool maskFromColor) {
    std::vector<uint32_t> code;
    def(code, 5, -0.5f, 0.5f, 0.f, 0.f);
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 0), maskFromColor ? src(kInput, 0) : src(kTexture, 6), src(kSampler, 2) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 0, 0x8), src(kTemp, 0, kXxxx), src(kTexture, 6, kZzzz) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 1, 0x8), src(kTemp, 0, kWwww), src(kConst, 5, kXxxx) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 2, 0x8), src(kInput, 0, kXxxx, true), src(kConst, 5, 0x55) });
    code.insert(code.end(), { ins(kMax, 3), dst(kTemp, 0), src(kTemp, 1, kWwww), src(kTemp, 2, kWwww) });
    code.insert(code.end(), { ins(kTexKill, 1), dst(kTemp, 0) });
    return code;
  }

  void testColorGate() {
    const DxsoCutout cutout = analyze(colorGateShader(false), 2, 2);
    require(cutout.valid, "The color-gated wall form is not recognised.");
    require(cutout.texcoord == 6 && cutout.channel == 0 && !cutout.negate, "Color gate: wrong mask.");
    require(cutout.biasTexcoord == 6 && cutout.biasComponent == 2 && cutout.biasScale == 1.f && cutout.biasConstant == -0.5f,
            "Color gate: wrong bias term.");
    require(cutout.hasGate && cutout.gateTexcoord == kDxsoCutoutColor && cutout.gateComponent == 0 &&
            cutout.gateScale == -1.f && cutout.gateConstant == 0.5f, "Color gate: wrong gate term.");
    require(!analyze(colorGateShader(true), 2, 2).valid, "A mask sampled at a vertex color is recognised.");
  }

  // ps_2_0, the mask form: cut where mask.a - 0.5 < 0, with the coordinates in t7, or in the zw of t3.
  std::vector<uint32_t> maskShader(uint32_t texcoord, uint32_t swizzle, bool literal) {
    std::vector<uint32_t> code;
    if (literal) {
      def(code, 0, 0.f, 0.f, 0.f, -0.5f);
    }
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, texcoord, swizzle), src(kSampler, 2) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 0), src(kTemp, 0, kWwww), src(kConst, 0, kWwww) });
    code.insert(code.end(), { ins(kTexKill, 1), dst(kTemp, 0) });
    return code;
  }

  void testMask() {
    const DxsoCutout cutout = analyze(maskShader(7, kXyzw, true), 2, 2);
    require(cutout.valid, "The mask form is not recognised.");
    require(cutout.texcoord == 7 && cutout.uComponent == 0 && cutout.vComponent == 1, "Mask: wrong coordinates.");
    require(cutout.channel == 3 && !cutout.negate, "Mask: wrong channel.");
    require(cutout.biasTexcoord < 0 && cutout.biasConstant == -0.5f && !cutout.hasGate, "Mask: wrong terms.");

    const DxsoCutout zw = analyze(maskShader(3, kZwzw, true), 2, 2);
    require(zw.valid && zw.texcoord == 3 && zw.uComponent == 2 && zw.vComponent == 3, "Mask: zw coordinates are not read.");

    require(!analyze(maskShader(7, kXyzw, false), 2, 2).valid, "A game-set constant is recognised as a literal.");

    // A clip test on a texcoord before the cut is left out, and the cut is still read.
    std::vector<uint32_t> clipped = maskShader(7, kXyzw, true);
    clipped.insert(clipped.begin() + 6, { ins(kTexKill, 1), dst(kTexture, 1) });
    require(analyze(clipped, 2, 2).valid, "An unrelated kill hides the cut.");
  }

  // ps_2_0, a foliage card that cuts by its own texture: cut where diffuse.a * c10.w * 255 - c14.x < 0.
  void testScaledMask() {
    std::vector<uint32_t> card;
    def(card, 15, 255.f, 0.f, 0.f, 0.f);
    card.insert(card.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 2), src(kSampler, 1) });
    card.insert(card.end(), { ins(kMul, 3), dst(kTemp, 0), src(kTemp, 0), src(kConst, 10) });
    card.insert(card.end(), { ins(kMov, 2), dst(kTemp, 1, 0x8), src(kConst, 15, kXxxx) });
    card.insert(card.end(), { ins(kMad, 4), dst(kTemp, 1), src(kTemp, 0, kWwww), src(kTemp, 1, kWwww), src(kConst, 14, kXxxx, true) });
    card.insert(card.end(), { ins(kTexKill, 1), dst(kTemp, 1) });

    const DxsoCutout unread = analyze(card, 2, 1);
    require(!unread.valid && unread.drawConstants.count() == 2 && unread.drawConstants[10 * 4 + 3] && unread.drawConstants[14 * 4],
            "Card: the draw constants of the cut are not listed.");
    std::vector<float> constants(16 * 4, 0.f);
    constants[10 * 4 + 3] = 0.5f;
    constants[14 * 4] = 51.f;
    const DxsoCutout cutout = analyze(card, 2, 1, constants);
    require(cutout.valid && cutout.texcoord == 2 && cutout.channel == 3 && !cutout.negate && !cutout.hasGate &&
            cutout.biasTexcoord < 0 && std::abs(cutout.biasConstant + 0.4f) < 1e-6f, "Card: wrong cut test.");
    // An opacity of 0 leaves no mask to test.
    constants[10 * 4 + 3] = 0.f;
    require(!analyze(card, 2, 1, constants).valid, "Card: a mask times 0 is tested.");
    constants[10 * 4 + 3] = -1.f;
    const DxsoCutout negated = analyze(card, 2, 1, constants);
    require(negated.valid && negated.negate && std::abs(negated.biasConstant + 0.2f) < 1e-6f, "Card: a negative scale keeps the sense.");
  }

  DxsoAlphaOutput analyzeAlpha(std::vector<uint32_t> code, const std::vector<float>& constants = {}, uint32_t major = 2) {
    code.push_back(0x0000ffff);
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, major };
    return analyzeAlphaOutput(info, DxsoCodeIter(code.data()), constants.empty() ? nullptr : constants.data(),
                              uint32_t(constants.size() / 4));
  }

  // Draw constants c0-c7, with x of each register set from the list.
  std::vector<float> drawConstants(std::initializer_list<std::pair<uint32_t, float>> values) {
    std::vector<float> constants(8 * 4, 0.f);
    for (const auto& [num, x] : values) {
      constants[num * 4] = x;
    }
    return constants;
  }

  // ps_2_0, a tree's alpha: the diffuse mask on s0, or with c4.x above 0.5 a lrp by c1.x from it to the twig mask on s1,
  // inverted against t1.w.
  std::vector<uint32_t> treeAlphaShader() {
    std::vector<uint32_t> code;
    def(code, 5, 0.5f, 0.f, 1.f, 0.f);
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 3), src(kTexture, 1), src(kSampler, 1) });
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 1), src(kSampler, 0) });
    code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 2, 0x8), src(kConst, 5, kXxxx) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 4, 0x8), src(kTemp, 2, kWwww), src(kConst, 4, kXxxx, true) });
    code.insert(code.end(), { ins(kLrp, 4), dst(kTemp, 2), src(kConst, 1, kXxxx), src(kTemp, 3), src(kTemp, 0) });
    code.insert(code.end(), { ins(kCmp, 4), dst(kTemp, 0), src(kTemp, 4, kWwww), src(kTemp, 0), src(kTemp, 2) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww, true), src(kTexture, 1, kWwww) });
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    return code;
  }

  void testConstantAlpha() {
    std::vector<uint32_t> literal;
    def(literal, 1, 0.1f, 0.125f, 1.f, 0.f);
    literal.insert(literal.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kConst, 1, kZzzz) });
    const DxsoAlphaOutput one = analyzeAlpha(literal);
    require(one.kind == DxsoAlphaOutput::Kind::Constant && one.value == 1.f && one.drawConstants.none(), "Alpha: a literal is not constant.");

    std::vector<uint32_t> fromDraw;
    fromDraw.insert(fromDraw.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kConst, 3, kXxxx) });
    const DxsoAlphaOutput unread = analyzeAlpha(fromDraw);
    require(unread.kind == DxsoAlphaOutput::Kind::Unknown && unread.drawConstants.count() == 1 && unread.drawConstants[3 * 4],
            "Alpha: a draw constant is not listed.");
    const DxsoAlphaOutput read = analyzeAlpha(fromDraw, drawConstants({ { 3, 0.25f } }));
    require(read.kind == DxsoAlphaOutput::Kind::Constant && read.value == 0.25f, "Alpha: a draw constant is not folded.");

    std::vector<uint32_t> scaled;
    def(scaled, 0, 0.5f, 0.f, 0.f, 0.f);
    scaled.insert(scaled.end(), { ins(kMad, 4), dst(kColorOut, 0), src(kConst, 2, kXxxx), src(kConst, 0, kXxxx), src(kConst, 0, kXxxx) });
    const DxsoAlphaOutput sum = analyzeAlpha(scaled, drawConstants({ { 2, 0.5f } }));
    require(sum.kind == DxsoAlphaOutput::Kind::Constant && sum.value == 0.75f, "Alpha: a mad of constants is not folded.");
  }

  void testFoldedAlpha() {
    const std::vector<uint32_t> tree = treeAlphaShader();
    const DxsoAlphaOutput unread = analyzeAlpha(tree);
    require(unread.kind == DxsoAlphaOutput::Kind::Unknown && unread.drawConstants.count() == 2 && unread.drawConstants[1 * 4] &&
            unread.drawConstants[4 * 4], "Tree: the draw constants of the alpha are not listed.");

    const auto checkMask = [](const DxsoAlphaOutput& alpha, uint32_t sampler, bool approximate, const char* message) {
      require(alpha.kind == DxsoAlphaOutput::Kind::Mask && alpha.sampler == sampler && alpha.approximate == approximate, message);
      require(alpha.cutout.channel == 3 && alpha.cutout.negate && alpha.cutout.biasTexcoord == 1 && alpha.cutout.biasComponent == 3,
              "Tree: wrong cut term.");
    };
    checkMask(analyzeAlpha(tree, drawConstants({ { 4, 0.f }, { 1, 0.7f } })), 0, false, "Tree: without twigs the diffuse mask is not picked.");
    checkMask(analyzeAlpha(tree, drawConstants({ { 4, 1.f }, { 1, 0.f } })), 0, false, "Tree: a lrp weight of 0 does not pick the diffuse mask.");
    checkMask(analyzeAlpha(tree, drawConstants({ { 4, 1.f }, { 1, 1.f } })), 1, false, "Tree: a lrp weight of 1 does not pick the twig mask.");
    checkMask(analyzeAlpha(tree, drawConstants({ { 4, 1.f }, { 1, 0.7f } })), 1, true, "Tree: a lrp weight of 0.7 is not an approximate twig mask.");
  }

  // ps_2_0, the inverted cutout an alpha test of LESS 1/255 keeps: oC0.a = t1.w - mask.a, with the mask on s1.
  std::vector<uint32_t> invertedAlphaShader(bool saturate, bool product) {
    std::vector<uint32_t> code;
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    if (product) {
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww), src(kInput, 0, kWwww) });
    } else {
      code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww, true), src(kTexture, 1, kWwww) });
    }
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0) | (saturate ? (1u << 20) : 0u), src(kTemp, 0) });
    return code;
  }

  void testAlphaOutput() {
    for (const bool saturate : { false, true }) {
      const DxsoAlphaOutput alpha = analyzeAlpha(invertedAlphaShader(saturate, false));
      require(alpha.kind == DxsoAlphaOutput::Kind::Mask && alpha.sampler == 1, "Alpha: the inverted cutout is not recognised.");
      require(alpha.cutout.texcoord == 1 && alpha.cutout.channel == 3 && alpha.cutout.negate, "Alpha: wrong mask.");
      require(alpha.cutout.biasTexcoord == 1 && alpha.cutout.biasComponent == 3 && alpha.cutout.biasScale == 1.f &&
              alpha.cutout.biasConstant == 0.f, "Alpha: wrong bias term.");
    }
    require(analyzeAlpha(invertedAlphaShader(false, true)).kind == DxsoAlphaOutput::Kind::Unknown,
            "Alpha: a mask times a vertex color is read as a cut.");

    std::vector<uint32_t> textureFree;
    textureFree.insert(textureFree.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTexture, 1) });
    require(analyzeAlpha(textureFree).kind == DxsoAlphaOutput::Kind::TextureFree, "Alpha: an interpolated alpha is not texture-free.");
  }

  // ps_2_0, a wall cap's alpha: oC0.a = mask.x + t0.z - 0.5 with the mask on s1, where r0.w first holds a draw constant
  // for the colour and is then written again.
  std::vector<uint32_t> capAlphaShader() {
    constexpr uint32_t kYyyy = 0x55;
    std::vector<uint32_t> code;
    def(code, 5, 0.f, 1.f, 0.f, -0.5f);
    code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 0, 0x7), src(kConst, 5) });
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 1), src(kTemp, 0), src(kSampler, 0) });
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 1) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 1, 0x7), src(kTemp, 1), src(kConst, 2, kXxxx) });
    code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 0, 0x8), src(kConst, 1, kYyyy) });
    code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 1, 0x7), src(kTemp, 0, kWwww), src(kConst, 0), src(kTemp, 1) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 1, 0x7), src(kTemp, 1), src(kConst, 4) });
    code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 2, 0x7), src(kTemp, 1), src(kTexture, 1, kXxxx, true), src(kConst, 3) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2, 0x7), src(kTemp, 2), src(kInput, 1, kXxxx) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 0, 0x8), src(kTemp, 0, kXxxx), src(kTexture, 0, kZzzz) });
    code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 0, 0x7), src(kTemp, 1), src(kTexture, 1, kXxxx), src(kTemp, 2) });
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww), src(kConst, 5, kWwww) });
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    return code;
  }

  void testCapAlpha() {
    const DxsoAlphaOutput alpha = analyzeAlpha(capAlphaShader());
    require(alpha.kind == DxsoAlphaOutput::Kind::Mask && alpha.sampler == 1, "Cap: the mask alpha is not recognised.");
    require(alpha.cutout.texcoord == 0 && alpha.cutout.channel == 0 && !alpha.cutout.negate, "Cap: wrong mask.");
    require(alpha.cutout.biasTexcoord == 0 && alpha.cutout.biasComponent == 2 && alpha.cutout.biasScale == 1.f &&
            alpha.cutout.biasConstant == -0.5f, "Cap: wrong bias term.");
  }

  DxsoSurfaceColour analyzeColour(std::vector<uint32_t> code) {
    code.push_back(0x0000ffff);
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
    return analyzeSurfaceColour(info, DxsoCodeIter(code.data()));
  }

  // The wall cap's colour is (cube * c2.x + c1.y * c0) * c4, times t1.x and blended toward c3 by v1.x: c4 multiplies
  // every lit term and c3 is fog. A product of two colour constants names neither.
  void testSurfaceColour() {
    const DxsoSurfaceColour cap = analyzeColour(capAlphaShader());
    require(cap.valid && cap.constant == 4 && cap.blendedToward == 3, "Colour: the cap's colour constant is not c4.");

    std::vector<uint32_t> plain;
    plain.insert(plain.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kConst, 0) });
    const DxsoSurfaceColour flat = analyzeColour(plain);
    require(flat.valid && flat.constant == 0 && flat.blendedToward < 0, "Colour: a plain constant is not the colour.");
    require(flat.unlit && !cap.unlit, "Colour: only the plain constant has no light on it.");

    // c0 with fog v0.y toward c2, toward black or toward a brighter colour, picked by c1. Without fog only c0 is left.
    constexpr uint32_t kYyyy = 0x55;
    std::vector<uint32_t> fogged;
    fogged.insert(fogged.end(), { ins(kAdd, 3), dst(kTemp, 1, 0x7), src(kConst, 0, kXyzw, true), src(kConst, 2) });
    fogged.insert(fogged.end(), { ins(kMad, 4), dst(kTemp, 1, 0x7), src(kInput, 0, kYyyy), src(kTemp, 1), src(kConst, 0) });
    fogged.insert(fogged.end(), { ins(kMad, 4), dst(kTemp, 2, 0x7), src(kInput, 0, kYyyy), src(kConst, 0, kXyzw, true), src(kConst, 0) });
    fogged.insert(fogged.end(), { ins(kLrp, 4), dst(kTemp, 3, 0x7), src(kConst, 1, kXxxx), src(kTemp, 2), src(kTemp, 1) });
    fogged.insert(fogged.end(), { ins(kAdd, 3), dst(kTemp, 0, 0x7), src(kConst, 0, kXyzw, true), src(kConst, 3, kYyyy) });
    fogged.insert(fogged.end(), { ins(kMad, 4), dst(kTemp, 0, 0x7), src(kInput, 0, kYyyy), src(kTemp, 0), src(kConst, 0) });
    fogged.insert(fogged.end(), { ins(kLrp, 4), dst(kTemp, 1, 0x7), src(kConst, 1, kYyyy), src(kTemp, 0), src(kTemp, 3) });
    fogged.insert(fogged.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 1) });
    const DxsoSurfaceColour backdrop = analyzeColour(fogged);
    require(backdrop.valid && backdrop.unlit && backdrop.constant == 0, "Colour: a plain colour with a choice of fogs is not c0 without light.");

    require(backdrop.paint.constant == 0 && backdrop.paint.sampler < 0 && backdrop.paint.input < 0, "Colour: the backdrop's paint is not c0 alone.");

    // s0 times v0 times c0, with fog t0.w toward c2: a glowing panel. Fog that only adds takes nothing away, as a light does.
    constexpr uint32_t kWwww = 0xFF;
    std::vector<uint32_t> panel;
    panel.insert(panel.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 1), src(kSampler, 0) });
    panel.insert(panel.end(), { ins(kMul, 3), dst(kTemp, 0), src(kTemp, 0), src(kInput, 0) });
    panel.insert(panel.end(), { ins(kMul, 3), dst(kTemp, 0), src(kTemp, 0), src(kConst, 0) });
    std::vector<uint32_t> glare = panel;
    panel.insert(panel.end(), { ins(kLrp, 4), dst(kColorOut, 0, 0x7), src(kTexture, 0, kWwww), src(kConst, 2), src(kTemp, 0) });
    const DxsoSurfaceColour shown = analyzeColour(panel);
    require(shown.paint.constant == 0 && shown.paint.sampler == 0 && shown.paint.input == 8, "Colour: a panel's paint is not s0 times COLOR0 times c0.");
    require(!shown.unlit, "Colour: a textured panel counts as a plain colour without light.");
    glare.insert(glare.end(), { ins(kMad, 4), dst(kColorOut, 0, 0x7), src(kTexture, 0, kWwww), src(kConst, 2), src(kTemp, 0) });
    require(analyzeColour(glare).paint.constant < 0, "Colour: a light added to the paint is not seen.");

    // s0 times v0 plus c0, as rain in the light of the weather. The panel only multiplies, and the glare adds a constant that varies.
    std::vector<uint32_t> rain;
    rain.insert(rain.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    std::vector<uint32_t> grey = rain;
    rain.insert(rain.end(), { ins(kMad, 4), dst(kTemp, 1, 0x7), src(kInput, 0), src(kTemp, 0), src(kConst, 0) });
    rain.insert(rain.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 1) });
    const DxsoSurfaceColour drop = analyzeColour(rain);
    require(drop.brightened.constant == 0 && drop.brightened.sampler == 0 && drop.brightened.input == 8, "Colour: rain is not s0 times COLOR0 plus c0.");
    require(drop.paint.constant < 0, "Colour: the constant that brightens rain counts as its paint.");
    require(analyzeColour(panel).brightened.constant < 0 && analyzeColour(glare).brightened.constant < 0 && cap.brightened.constant < 0,
            "Colour: a shader that does more than add a constant to a texture counts as brightened.");
    // The same with one channel of the constant for all three is not that colour.
    grey.insert(grey.end(), { ins(kMad, 4), dst(kColorOut, 0, 0x7), src(kInput, 0), src(kTemp, 0), src(kConst, 0, kXxxx) });
    require(analyzeColour(grey).brightened.constant < 0, "Colour: a constant read in another channel counts as the one that is added.");

    // c0 as ambient light plus v0.y times c1 has a light on it.
    std::vector<uint32_t> lit;
    lit.insert(lit.end(), { ins(kMad, 4), dst(kColorOut, 0), src(kInput, 0, kYyyy), src(kConst, 1), src(kConst, 0) });
    require(!analyzeColour(lit).unlit, "Colour: a colour the input only adds to counts as one without light.");

    std::vector<uint32_t> product;
    product.insert(product.end(), { ins(kMul, 3), dst(kTemp, 0), src(kConst, 1), src(kConst, 2) });
    product.insert(product.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    require(!analyzeColour(product).valid, "Colour: a product of two colour constants names one.");

    std::vector<uint32_t> textured;
    textured.insert(textured.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    textured.insert(textured.end(), { ins(kAdd, 3), dst(kTemp, 0), src(kTemp, 0), src(kConst, 1) });
    textured.insert(textured.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    require(!analyzeColour(textured).valid, "Colour: a texture plus a constant names the constant.");
  }

  // A declaration of a register with a usage and usage index, such as dcl_position or dcl_texcoord1.
  void dclUsage(std::vector<uint32_t>& code, uint32_t type, uint32_t num, uint32_t usage, uint32_t usageIndex) {
    code.insert(code.end(), { ins(kDcl, 2), 0x80000000u | usage | (usageIndex << 16), dst(type, num) });
  }

  DxsoInputReach analyzeReach(std::vector<uint32_t> code, DxsoProgramType type) {
    code.push_back(0x0000ffff);
    const DxsoProgramInfo info { type, 0, 3 };
    return analyzeInputReach(info, DxsoCodeIter(code.data()));
  }

  // vs_3_0, the fog form: the world position goes out in texcoord0 and a height factor from it in texcoord1.x. With
  // withNormal, texcoord0 carries the normal instead.
  DxsoInputReach fogVertexShader(bool withNormal) {
    std::vector<uint32_t> code;
    dclUsage(code, kInput, 0, 0, 0);
    dclUsage(code, kInput, 1, 3, 0);
    dclUsage(code, kOutput, 0, 0, 0);
    dclUsage(code, kOutput, 1, 5, 0);
    dclUsage(code, kOutput, 2, 5, 1);
    code.insert(code.end(), { ins(kDp4, 3), dst(kOutput, 0), src(kInput, 0), src(kConst, 0) });
    code.insert(code.end(), { ins(kDp4, 3), dst(kOutput, 1, 0x1), src(kInput, withNormal ? 1 : 0), src(kConst, 4) });
    code.insert(code.end(), { ins(kMad, 4), dst(kOutput, 2, 0x1), src(kInput, 0, 0x55), src(kConst, 8, kXxxx), src(kConst, 8, 0x55) });
    return analyzeReach(code, DxsoProgramType::VertexShader);
  }

  // ps_3_0, the fog form: colour c0, alpha from the distance between texcoord0 and c3, times texcoord1.x. With
  // sampled, the alpha also takes a texture's alpha. With constantAlpha, the alpha is c1.x alone.
  DxsoInputReach fogPixelShader(bool sampled, bool constantAlpha) {
    std::vector<uint32_t> code;
    dclUsage(code, kInput, 0, 5, 0);
    dclUsage(code, kInput, 1, 5, 1);
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 0, 0x7), src(kInput, 0), src(kConst, 3, kXyzw, true) });
    code.insert(code.end(), { ins(kDp3, 3), dst(kTemp, 0, 0x1), src(kTemp, 0), src(kTemp, 0) });
    code.insert(code.end(), { ins(kRsq, 2), dst(kTemp, 0, 0x1), src(kTemp, 0, kXxxx) });
    code.insert(code.end(), { ins(kRcp, 2), dst(kTemp, 0, 0x1), src(kTemp, 0, kXxxx) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 0, 0x1), src(kTemp, 0, kXxxx), src(kInput, 1, kXxxx) });
    if (sampled) {
      code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 1), src(kInput, 0), src(kSampler, 0) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 0, 0x1), src(kTemp, 0, kXxxx), src(kTemp, 1, kWwww) });
    }
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0, 0x7), src(kConst, 0) });
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0, 0x8), constantAlpha ? src(kConst, 1, kXxxx) : src(kTemp, 0, kXxxx) });
    return analyzeReach(code, DxsoProgramType::PixelShader);
  }

  void testDistanceFog() {
    const DxsoInputReach vs = fogVertexShader(false);
    require(vs.valid, "Fog: the vertex shader is not followed.");
    const DxsoInputReach::Reach* pHeight = vs.output(dxsoSemanticKey(DxsoUsage::Texcoord, 1));
    require(pHeight != nullptr && pHeight->inputs.count() == 1 && pHeight->inputs.test(dxsoSemanticKey(DxsoUsage::Position, 0)),
            "Fog: the height factor does not come from the position alone.");

    const DxsoInputReach ps = fogPixelShader(false, false);
    require(ps.valid && ps.colour.inputs.none() && ps.colour.samplers == 0, "Fog: the colour is not constants only.");
    require(ps.alpha.inputs.test(dxsoSemanticKey(DxsoUsage::Texcoord, 0)) && ps.alpha.inputs.test(dxsoSemanticKey(DxsoUsage::Texcoord, 1)),
            "Fog: the alpha does not read both texcoords.");
    require(dxsoDistanceFogBreak(vs, ps).empty(), "Fog: the fog pair is not fog.");

    require(!dxsoDistanceFogBreak(fogVertexShader(true), ps).empty(), "Fog: a normal reaching the output is fog.");
    require(!dxsoDistanceFogBreak(vs, fogPixelShader(true, false)).empty(), "Fog: a sampled alpha is fog.");
    require(!dxsoDistanceFogBreak(vs, fogPixelShader(false, true)).empty(), "Fog: a constant alpha is fog.");
  }

  // A wall: paint s0 times light v1, plus highlight map s1 times the highlight. The highlight is a power of a dot product
  // (mirror 0), the same through a logarithm (1), or a cube s2 read in the view direction mirrored at the normal (2).
  // Mirror 3 reads the cube along the normal, as soft light from all around is, and 4 has no power on the dot product.
  std::vector<uint32_t> wallShader(uint32_t mirror, bool paint = true) {
    std::vector<uint32_t> code;
    code.insert(code.end(), { ins(kDcl, 2), 0x98000000u, dst(kSampler, 2) });
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 1), src(kTexture, 0), src(kSampler, 1) });
    if (mirror == 2 || mirror == 3) {
      // r2 = 2 * n * dot(n, v) - v, or n.
      code.insert(code.end(), { ins(kDp3, 3), dst(kTemp, 3, 0x8), src(kTexture, 2), src(kTexture, 3) });
      code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 3, 0x8), src(kTemp, 3, kWwww), src(kTemp, 3, kWwww) });
      if (mirror == 2) {
        code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 2, 0x7), src(kTexture, 2), src(kTemp, 3, kWwww), src(kTexture, 3, kXyzw, true) });
      } else {
        code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 2, 0x7), src(kTexture, 2) });
      }
      code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 2), src(kTemp, 2), src(kSampler, 2) });
    } else {
      code.insert(code.end(), { ins(kDp3, 3), dst(kTemp, 2, 0x8), src(kTexture, 2), src(kTexture, 3) });
      if (mirror == 0) {
        code.insert(code.end(), { ins(kPow, 3), dst(kTemp, 2), src(kTemp, 2, kWwww), src(kConst, 0, kXxxx) });
      } else if (mirror == 1) {
        code.insert(code.end(), { ins(kLog, 2), dst(kTemp, 2, 0x8), src(kTemp, 2, kWwww) });
        code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2, 0x8), src(kTemp, 2, kWwww), src(kConst, 0, kXxxx) });
        code.insert(code.end(), { ins(kExp, 2), dst(kTemp, 2), src(kTemp, 2, kWwww) });
      } else {
        code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 2), src(kTemp, 2, kWwww) });
      }
    }
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2), src(kTemp, 2), src(kConst, 1) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 1), src(kTemp, 1), src(kTemp, 2) });
    if (paint) {
      code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 1), src(kTemp, 0), src(kInput, 1), src(kTemp, 1) });
    }
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 1) });
    return code;
  }

  void testHighlightSamplers() {
    const auto highlights = [](std::vector<uint32_t> code, uint32_t paints = 0x3u) {
      code.push_back(0x0000ffff);
      const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
      return dxsoHighlightSamplers(analyzeInputReach(info, DxsoCodeIter(code.data())), paints);
    };
    require(highlights(wallShader(0)) == 0x2u, "Highlight map: not found behind a power.");
    require(highlights(wallShader(1)) == 0x2u, "Highlight map: not found behind a power written as a logarithm.");
    require(highlights(wallShader(2)) == 0x6u, "Highlight map: not found behind a reflection.");
    require(highlights(wallShader(3)) == 0u, "Highlight map: a texture lit by soft light is taken for one.");
    require(highlights(wallShader(4)) == 0u, "Highlight map: a texture lit by a light is taken for one.");
    require(highlights(wallShader(0, false)) == 0u, "Highlight map: the only colour of a shiny pass is ruled out.");
    require(highlights(wallShader(0), 0x2u) == 0u, "Highlight map: ruled out without another paint.");
    // The paint also tints the highlight: it stays the colour.
    std::vector<uint32_t> metal = wallShader(0);
    metal.resize(metal.size() - 3);
    metal.insert(metal.end(), { ins(kMad, 4), dst(kTemp, 1), src(kTemp, 0), src(kTemp, 2), src(kTemp, 1) });
    metal.insert(metal.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 1) });
    require(highlights(metal) == 0x2u, "Highlight map: a paint that also tints the highlight is ruled out.");
  }

  // Which texture is lit the most, and which no light reaches: what a draw without a measured answer takes as its paint.
  void testLitSamplers() {
    const auto reach = [](std::vector<uint32_t> code) {
      code.push_back(0x0000ffff);
      const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
      return analyzeInputReach(info, DxsoCodeIter(code.data()));
    };
    const auto sample = [](std::vector<uint32_t>& code, std::initializer_list<uint32_t> samplers) {
      for (const uint32_t s : samplers) {
        code.insert(code.end(), { ins(kTex, 3), dst(kTemp, s), src(kTexture, 0), src(kSampler, s) });
      }
    };
    // Glow s0 + paint s3 * (light map s2 + shadow map s1 * max(n.l)).
    std::vector<uint32_t> house;
    sample(house, { 0, 1, 2, 3 });
    house.insert(house.end(), { ins(kDp3, 3), dst(kTemp, 4), src(kTexture, 2), src(kConst, 0) });
    house.insert(house.end(), { ins(kMad, 4), dst(kTemp, 4), src(kTemp, 1), src(kTemp, 4), src(kTemp, 2) });
    house.insert(house.end(), { ins(kMad, 4), dst(kTemp, 4), src(kTemp, 3), src(kTemp, 4), src(kTemp, 0) });
    house.insert(house.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 4) });
    const DxsoInputReach lit = reach(house);
    require(dxsoMostLitSamplers(lit, 0xdu) == 0x8u, "Lit samplers: the paint behind a light map and a glow is not found.");
    require(dxsoUnlitSamplers(lit, 0x9u, 0x2u) == 0x1u, "Lit samplers: the glow is not told from the paint.");
    require(dxsoUnlitSamplers(lit, 0x1u, 0x2u) == 0u, "Lit samplers: a glow without a lit texture beside it is ruled out.");
    require(dxsoMostLitSamplers(lit, 0x1u) == 0u, "Lit samplers: a texture nothing multiplies is lit.");

    // Two paints blended with a weight, then lit: both are the paint, level.
    std::vector<uint32_t> blend;
    sample(blend, { 0, 1, 2 });
    blend.insert(blend.end(), { ins(kLrp, 4), dst(kTemp, 3), src(kInput, 1, kWwww), src(kTemp, 0), src(kTemp, 1) });
    blend.insert(blend.end(), { ins(kMul, 3), dst(kTemp, 3), src(kTemp, 3), src(kTemp, 2) });
    blend.insert(blend.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 3) });
    require(dxsoMostLitSamplers(reach(blend), 0x3u) == 0x3u, "Lit samplers: blended layers are not level.");
    require(dxsoUnlitSamplers(reach(blend), 0x3u, 0x4u) == 0u, "Lit samplers: a blended layer is taken for a glow.");

    // A grey factor, one channel of s1 on all three of the colour, is no colour: s0 is the one lit texture.
    std::vector<uint32_t> grey;
    sample(grey, { 0, 1, 2 });
    grey.insert(grey.end(), { ins(kMul, 3), dst(kTemp, 3), src(kTemp, 0), src(kTemp, 1, kXxxx) });
    grey.insert(grey.end(), { ins(kMul, 3), dst(kTemp, 3), src(kTemp, 3), src(kTemp, 2) });
    grey.insert(grey.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 3) });
    require(dxsoMostLitSamplers(reach(grey), 0x3u) == 0x1u, "Lit samplers: a grey factor is taken for a paint.");
  }

  // Skin: the texture all people share, corrected by one that holds each person's difference, then scaled by a third.
  void testCorrectionSamplers() {
    const auto reach = [](std::vector<uint32_t> code) {
      code.push_back(0x0000ffff);
      const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
      return analyzeInputReach(info, DxsoCodeIter(code.data()));
    };
    const auto number = [](float value) {
      uint32_t bits;
      std::memcpy(&bits, &value, sizeof(bits));
      return bits;
    };
    const auto skin = [&](float offset, float scale) {
      std::vector<uint32_t> code;
      code.insert(code.end(), { ins(kDef, 5), dst(kConst, 0), number(offset), number(scale), number(1.f), number(0.f) });
      for (const uint32_t s : { 0u, 1u, 2u, 3u }) {
        code.insert(code.end(), { ins(kTex, 3), dst(kTemp, s), src(kTexture, 0), src(kSampler, s) });
      }
      code.insert(code.end(), { ins(kDp3, 3), dst(kTemp, 1), src(kTemp, 1), src(kTexture, 2) });
      code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 2), src(kTemp, 2), src(kConst, 0, kXxxx) });
      code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 2), src(kTemp, 2), src(kConst, 0, 0x55), src(kTemp, 0) });
      code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 3), src(kTemp, 3), src(kTemp, 3) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2), src(kTemp, 2), src(kTemp, 3) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2), src(kTemp, 2), src(kTemp, 1) });
      code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 2) });
      return reach(code);
    };
    const DxsoInputReach centred = skin(-0.5f, 2.f);
    require(centred.valid && dxsoCorrectionSamplers(centred, 0xdu) == 0x4u, "Correction samplers: a texture centred on a half is taken for a colour.");
    require(dxsoCorrectionSamplers(centred, 0x4u) == 0u, "Correction samplers: the only texture is ruled out.");
    require((dxsoMostLitSamplers(centred, 0x9u) & 0x1u) != 0, "Correction samplers: the corrected texture is not lit like its scale.");
    require(dxsoCorrectionSamplers(skin(0.f, 2.f), 0xdu) == 0u, "Correction samplers: a texture added to another is taken for a correction.");
    require(dxsoCorrectionSamplers(skin(0.25f, 2.f), 0xdu) == 0u, "Correction samplers: a brightened texture is taken for a correction.");
    require(dxsoCorrectionSamplers(skin(-0.5f, -2.f), 0xdu) == 0u, "Correction samplers: an inverted texture is taken for a correction.");
  }

  // A painted ground lit by the sky, the sun behind its shadow map and a light map that the game turns on at night:
  //   lerp(s2, s3, weight) * detail s7.z * (sky cube s0 * c8 + min(shadow s5, s6.w) * max(n.l) * sun c0 + light map s6 * c7)
  // The weight is a dot product of the layer mask s4, and the light map's alpha also darkens the sun when alphaShadow holds.
  std::vector<uint32_t> groundShader(bool alphaShadow, bool sky = true) {
    std::vector<uint32_t> code;
    const uint32_t samplers[] = { 0, 2, 3, 4, 5, 6, 7 };
    code.insert(code.end(), { ins(kDcl, 2), 0x98000000u, dst(kSampler, 0) });
    for (const uint32_t s : samplers) {
      code.insert(code.end(), { ins(kTex, 3), dst(kTemp, s), src(kTexture, s == 0 ? 2 : 0), src(kSampler, s) });
    }
    // r1 is the paint, r8 the light.
    code.insert(code.end(), { ins(kDp4, 3), dst(kTemp, 4, 0x8), src(kTemp, 4), src(kConst, 11) });
    code.insert(code.end(), { ins(kLrp, 4), dst(kTemp, 1, 0x7), src(kTemp, 4, kWwww), src(kTemp, 3), src(kTemp, 2) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 1, 0x7), src(kTemp, 1), src(kTemp, 7, kZzzz) });
    code.insert(code.end(), { ins(kDp3, 3), dst(kTemp, 8, 0x8), src(kTexture, 2), src(kConst, 1) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 8, 0x8), src(kTemp, 8, kWwww), src(kTemp, 5, kXxxx) });
    if (alphaShadow) {
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 8, 0x8), src(kTemp, 8, kWwww), src(kTemp, 6, kWwww) });
    }
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 9, 0x7), src(kTemp, 6), src(kConst, 7, kXxxx) });
    code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 8, 0x7), src(kTemp, 8, kWwww), src(kConst, 0), src(kTemp, 9) });
    if (sky) {
      code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 8, 0x7), src(kTemp, 0), src(kConst, 8, kXxxx), src(kTemp, 8) });
    }
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 1, 0x7), src(kTemp, 1), src(kTemp, 8) });
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 1) });
    return code;
  }

  void testLightMapSamplers() {
    const auto lightMaps = [](std::vector<uint32_t> code, uint32_t candidates, uint32_t lights) {
      code.push_back(0x0000ffff);
      const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
      return dxsoLightMapSamplers(analyzeInputReach(info, DxsoCodeIter(code.data())), candidates, lights);
    };
    // Candidates are the paints s2 and s3, the layer mask s4, the light map s6 and the detail s7. The lights are s0 and s5.
    require(lightMaps(groundShader(false), 0xdcu, 0x21u) == 0x40u, "Light map: not told from the paints it lights.");
    require(lightMaps(groundShader(true), 0xdcu, 0x21u) == 0x40u, "Light map: not found when its alpha shades the sun.");
    require(lightMaps(groundShader(true, false), 0xdcu, 0x20u) == 0x40u, "Light map: not found beside a shadow map alone.");
    require(lightMaps(groundShader(false), 0xdcu, 0u) == 0u, "Light map: guessed without a light to compare with.");
    require(lightMaps(groundShader(false), 0x40u, 0x21u) == 0u, "Light map: ruled out without a paint beside it.");

    // A glow is added beside the lit paint, and a tint multiplies it with the light: neither is a light map.
    // s0 + s3 * s2 * light s1.
    std::vector<uint32_t> glow;
    for (const uint32_t s : { 0u, 1u, 2u, 3u }) {
      glow.insert(glow.end(), { ins(kTex, 3), dst(kTemp, s), src(kTexture, 0), src(kSampler, s) });
    }
    glow.insert(glow.end(), { ins(kMul, 3), dst(kTemp, 4), src(kTemp, 3), src(kTemp, 2) });
    glow.insert(glow.end(), { ins(kMad, 4), dst(kTemp, 4), src(kTemp, 4), src(kTemp, 1), src(kTemp, 0) });
    glow.insert(glow.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 4) });
    require(lightMaps(glow, 0xdu, 0x2u) == 0u, "Light map: a glow or a tint is taken for one.");

    // The bake's ratio (plain - black) / (white - black) of the ground above, with the light of a day and of a night away
    // from lamps: the same paint from both, and near black at night when the light map is forced white with the paints.
    const auto ratio = [](float sky, float sun, float lightMapScale, float lightMap, bool lightMapForced) {
      const float paint = 0.4f;
      const auto shade = [&](float colour, float map) { return colour * (sky + sun + map * lightMapScale); };
      const float white = shade(1.f, lightMapForced ? 1.f : lightMap);
      const float black = shade(0.f, lightMapForced ? 0.f : lightMap);
      return (shade(paint, lightMap) - black) / (white - black);
    };
    const float day = ratio(0.5f, 0.7f, 0.f, 0.02f, false);
    const float night = ratio(0.04f, 0.05f, 1.f, 0.02f, false);
    require(std::abs(day - 0.4f) < 1e-4f && std::abs(night - day) < 1e-4f, "Light map: the paint differs between day and night.");
    require(std::abs(ratio(0.5f, 0.7f, 0.f, 0.02f, true) - 0.4f) < 1e-4f && ratio(0.04f, 0.05f, 1.f, 0.02f, true) < 0.05f,
            "Light map: forced white it no longer darkens the paint at night, so this test shows nothing.");
  }

  void testColourVanishes() {
    // A beam: texture s0 times the colour c0, times a power of a dot product. With fog, c1 times an input is added.
    const auto beam = [](bool fog) {
      std::vector<uint32_t> code = { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 2), src(kSampler, 0) };
      code.insert(code.end(), { ins(kDp3, 3), dst(kTemp, 2), src(kTexture, 0), src(kTexture, 1) });
      code.insert(code.end(), { ins(kPow, 3), dst(kTemp, 1), src(kTemp, 2, kXxxx), src(kConst, 2, kXxxx) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 0), src(kTemp, 0), src(kConst, 0) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 0), src(kTemp, 1), src(kTemp, 0) });
      if (fog) {
        code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 0), src(kConst, 1), src(kTexture, 1), src(kTemp, 0) });
      }
      code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
      return analyzeColour(code);
    };
    const float off[12] = { 0.f, 0.f, 0.f, 1.f, 0.5f, 0.5f, 0.5f, 1.f, 1.f, 0.f, 0.f, 0.f };
    const float dim[12] = { 0.f, 0.f, 0.01f, 1.f, 0.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.f };
    const float dark[12] = { 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.f };
    require(dxsoColourVanishes(beam(false), off, 3), "Vanishing colour: a beam with a black colour adds something.");
    require(!dxsoColourVanishes(beam(false), dim, 3), "Vanishing colour: a faint blue beam is taken for black.");
    require(!dxsoColourVanishes(beam(true), off, 3), "Vanishing colour: the added fog is lost.");
    require(dxsoColourVanishes(beam(true), dark, 3), "Vanishing colour: black fog over a black beam adds something.");
    require(!dxsoColourVanishes(analyzeColour({ ins(kMov, 2), dst(kColorOut, 0), src(kTexture, 0) }), off, 3),
            "Vanishing colour: a colour without a constant is taken for black.");
    require(!dxsoColourVanishes(DxsoSurfaceColour(), off, 3), "Vanishing colour: guessed for a shader that was not followed.");
  }

  void testTints() {
    const DxsoSurfaceColour::Tint* pTint = nullptr;
    DxsoSurfaceColour colour;
    const auto tintOf = [&](const std::vector<uint32_t>& code, uint32_t base) {
      colour = analyzeColour(code);
      pTint = dxsoTintOf(colour, base);
      return pTint != nullptr ? pTint->tints : 0u;
    };
    // The paint s1, the second texture s2, a shadow map s3 and a sky cube s0. The sun t2 . c1 lights through the shadow,
    // the sky does not: paint * second * ((t2 . c1) * shadow * c0 + sky).
    enum class Second { Colour, Doubled, OneChannel, AfterLight, None };
    const auto lit = [](Second second, uint32_t shadowMask) {
      std::vector<uint32_t> code;
      for (const uint32_t s : { 0u, 1u, 2u, 3u }) {
        code.insert(code.end(), { ins(kTex, 3), dst(kTemp, s), src(kTexture, 0), src(kSampler, s) });
      }
      if (second == Second::Colour || second == Second::Doubled || second == Second::OneChannel) {
        code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 1, 0x7), src(kTemp, 1), second == Second::OneChannel ? src(kTemp, 2, kXxxx) : src(kTemp, 2) });
      }
      if (second == Second::Doubled) {
        code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 1, 0x7), src(kTemp, 1), src(kTemp, 1) });
      }
      code.insert(code.end(), { ins(kDp3, 3), dst(kTemp, 4, 0x8), src(kTexture, 2), src(kConst, 1) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 5, 0x7), src(kTemp, 4, kWwww), src(kConst, 0) });
      code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 5, 0x7), src(kTemp, 5), src(kTemp, 3, shadowMask), src(kTemp, 0) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 1, 0x7), src(kTemp, 1), src(kTemp, 5) });
      if (second == Second::AfterLight) {
        code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 1, 0x7), src(kTemp, 1), src(kTemp, 2) });
      }
      // Fog: t1 is blended in by c2.x.
      code.insert(code.end(), { ins(kLrp, 4), dst(kTemp, 1, 0x7), src(kConst, 2, kXxxx), src(kTexture, 1), src(kTemp, 1) });
      code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 1) });
      return code;
    };
    constexpr uint32_t kOwn = 0xe4u;
    require(tintOf(lit(Second::Colour, kOwn), 1) == 0x4u && pTint->scale == 1.f, "Tint: the second texture is not found.");
    require(tintOf(lit(Second::Doubled, kOwn), 1) == 0x4u && pTint->scale == 2.f, "Tint: the product's scale is lost.");
    require(tintOf(lit(Second::OneChannel, kOwn), 1) == 0u, "Tint: a shade read from one channel is taken for a colour.");
    require(tintOf(lit(Second::AfterLight, kOwn), 1) == 0u, "Tint: a texture over the lit colour is taken for paint.");
    // A plant: the shadow map multiplies the sun alone, whether it is grey or coloured.
    require(tintOf(lit(Second::None, kOwn), 1) == 0u, "Tint: a coloured shadow map is taken for paint.");
    require(tintOf(lit(Second::None, 0u), 1) == 0u, "Tint: a grey shadow map is taken for paint.");
    require(tintOf(lit(Second::Colour, kOwn), 3) == 0u, "Tint: a shadow map is tinted.");

    // The sun times paint times shadow first, the sky's share added later: the product is made, but a term lacks the shadow.
    std::vector<uint32_t> early;
    for (const uint32_t s : { 0u, 1u, 3u }) {
      early.insert(early.end(), { ins(kTex, 3), dst(kTemp, s), src(kTexture, 0), src(kSampler, s) });
    }
    early.insert(early.end(), { ins(kMul, 3), dst(kTemp, 4), src(kTemp, 1), src(kTemp, 3) });
    early.insert(early.end(), { ins(kMul, 3), dst(kTemp, 4), src(kTemp, 4), src(kConst, 0) });
    early.insert(early.end(), { ins(kMad, 4), dst(kTemp, 4), src(kTemp, 1), src(kTemp, 0), src(kTemp, 4) });
    early.insert(early.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 4) });
    require(tintOf(early, 1) == 0u, "Tint: a shadow map of the sun's term alone is taken for paint.");

    // Skin: (s0 + 2 * (s1 - 0.5)) * s2 * 4 in the sun t2 . c1, or the paint alone when c3.x is above 0. The person's own
    // tone s1 is stored around middle, which c5.x holds.
    const auto skin = [](float middle, bool toneInDetail) {
      constexpr uint32_t kYyyy = 0x55;
      std::vector<uint32_t> code;
      def(code, 5, -middle, 2.f, 0.f, 0.f);
      for (const uint32_t s : { 0u, 1u, 2u }) {
        code.insert(code.end(), { ins(kTex, 3), dst(kTemp, s), src(kTexture, 0), src(kSampler, s) });
      }
      code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 1, 0x7), src(kTemp, 1), src(kConst, 5, kXxxx) });
      if (toneInDetail) {
        code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 0, 0x7), src(kTemp, 1), src(kConst, 5, kYyyy), src(kTemp, 0) });
      }
      code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 2, 0x7), src(kTemp, 2), src(kTemp, 2) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 0, 0x7), src(kTemp, 0), src(kTemp, 2) });
      code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 0, 0x7), src(kTemp, 0), src(kTemp, 0) });
      if (!toneInDetail) {
        code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 0, 0x7), src(kTemp, 1), src(kConst, 5, kYyyy), src(kTemp, 0) });
      }
      code.insert(code.end(), { ins(kDp3, 3), dst(kTemp, 4, 0x8), src(kTexture, 2), src(kConst, 1) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 3, 0x7), src(kTemp, 0), src(kTemp, 4, kWwww) });
      code.insert(code.end(), { ins(kCmp, 4), dst(kTemp, 0, 0x7), src(kConst, 3, kXxxx, true), src(kTemp, 3), src(kTemp, 0) });
      code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
      return code;
    };
    require(tintOf(skin(0.5f, true), 0) == 0x4u && pTint->scale == 4.f && pTint->correction == 1 && pTint->shift == 2.f && pTint->offset == -1.f,
            "Tint: a person's own skin tone is not found.");
    require(tintOf(skin(0.5f, true), 1) == 0u && tintOf(skin(0.5f, true), 2) == 0u, "Tint: the tone or the detail is taken for the paint.");
    require(tintOf(skin(1.5f, true), 0) == 0u, "Tint: a texture that always darkens is taken for a correction.");
    require(tintOf(skin(0.5f, false), 0) == 0x4u && pTint->correction < 0, "Tint: a glow added after the detail is taken for a correction.");

    // Layers of ground blended by a mask tint nothing.
    require(tintOf(groundShader(false), 2) == 0u && tintOf(groundShader(false), 3) == 0u, "Tint: a layer is taken for a tint.");
    require(dxsoTintOf(DxsoSurfaceColour(), 0) == nullptr, "Tint: guessed for a shader that was not followed.");
  }

  // Which vertex shader output the capture takes the mesh's normal from.
  void testNormalOutputs() {
    enum VsOp : uint32_t { kNrm = 36, kMova = 46 };
    enum Usage : uint32_t { kPosition = 0, kBlendIndices = 2, kNormal = 3, kTexcoord = 5, kTangent = 6 };
    constexpr uint32_t kAddress = 3;
    constexpr uint32_t kYzxw = 0xC9;
    constexpr uint32_t kZxyw = 0xD2;
    using Code = std::vector<uint32_t>;
    const auto add = [](Code& code, const Code& more) { code.insert(code.end(), more.begin(), more.end()); };
    const auto declare = [&](Code& code, uint32_t type, uint32_t num, uint32_t usage, uint32_t index = 0) {
      add(code, { ins(kDcl, 2), 0x80000000u | usage | (index << 16), dst(type, num) });
    };
    // v0 position, v1 normal, v2 tangent, v3 texcoord. Shader model 3 also declares o0 as position and o1 to o3 as
    // texcoord 0 to 2.
    const auto start = [&](uint32_t major) {
      Code code;
      declare(code, kInput, 0, kPosition);
      declare(code, kInput, 1, kNormal);
      declare(code, kInput, 2, kTangent);
      declare(code, kInput, 3, kTexcoord);
      if (major == 3) {
        declare(code, kOutput, 0, kPosition);
        for (uint32_t i = 0; i < 3; ++i) {
          declare(code, kOutput, i + 1, kTexcoord, i);
        }
      }
      return code;
    };
    // Turns source by the matrix in c0 to c2, one component at a time.
    const auto turn = [&](Code& code, uint32_t target, uint32_t source) {
      for (uint32_t c = 0; c < 3; ++c) {
        add(code, { ins(kDp3, 3), dst(kTemp, target, 1u << c), source, src(kConst, c) });
      }
    };
    // a = cross(b, c).
    const auto cross = [&](Code& code, uint32_t a, uint32_t b, uint32_t c) {
      add(code, { ins(kMul, 3), dst(kTemp, a, 0x7), src(kTemp, b, kZxyw), src(kTemp, c, kYzxw) });
      add(code, { ins(kMad, 4), dst(kTemp, a, 0x7), src(kTemp, b, kYzxw), src(kTemp, c, kZxyw), src(kTemp, a, kXyzw, true) });
    };
    const auto info = [](uint32_t major) { return DxsoProgramInfo(DxsoProgramType::VertexShader, 0, major); };
    // The texcoord that holds the normal, or -1.
    const auto find = [&](Code code, uint32_t major, bool plainOnly) {
      code.push_back(0x0000ffff);
      DxsoUsage usage = DxsoUsage::Color;
      uint32_t index = 0;
      if (!dxsoNormalOutput(info(major), DxsoCodeIter(code.data()), plainOnly, usage, index)) {
        return -1;
      }
      return usage == DxsoUsage::Texcoord ? int(index) : -2;
    };
    const auto table = [&](Code code, uint32_t major) {
      code.push_back(0x0000ffff);
      return dxsoPlacesCopiesFromTable(info(major), DxsoCodeIter(code.data()));
    };

    // The normal unpacked, turned and normalized by its own length, in output register 1: texcoord 0 in shader model 3,
    // where o0 is the position, and texcoord 1 in shader model 2.
    for (const uint32_t major : { 2u, 3u }) {
      Code code = start(major);
      add(code, { ins(kMad, 4), dst(kTemp, 0, 0x7), src(kConst, 8), src(kInput, 1), src(kConst, 9) });
      turn(code, 1, src(kTemp, 0));
      add(code, { ins(kDp3, 3), dst(kTemp, 1, 0x8), src(kTemp, 1), src(kTemp, 1) });
      add(code, { ins(kRsq, 2), dst(kTemp, 1, 0x8), src(kTemp, 1, kWwww) });
      add(code, { ins(kMov, 2), dst(kOutput, 2), src(kInput, 3) });
      add(code, { ins(kMul, 3), dst(kOutput, 1, 0x7), src(kTemp, 1), src(kTemp, 1, kWwww) });
      require(find(code, major, true) == (major == 3 ? 0 : 1), "Normal: a turned normal is not taken.");
      require(find(code, major, false) == (major == 3 ? 0 : -1), "Normal: the rule without the option changed.");
    }

    // A tangent frame: o1 holds the tangent made square to the normal, o3 the normal.
    const auto frame = [&](bool writesNormal) {
      Code code = start(3);
      turn(code, 0, src(kInput, 1));
      turn(code, 1, src(kInput, 2));
      cross(code, 2, 0, 1);
      cross(code, 3, 2, 0);
      add(code, { ins(kMov, 2), dst(kOutput, 1, 0x7), src(kTemp, 3) });
      add(code, { ins(kMov, 2), dst(kOutput, 2, 0x7), src(kTemp, 2) });
      if (writesNormal) {
        add(code, { ins(kMov, 2), dst(kOutput, 3, 0x7), src(kTemp, 0) });
      }
      return code;
    };
    require(find(frame(true), 3, true) == 2, "Normal: a tangent or binormal is taken for the normal.");
    require(find(frame(false), 3, true) == -1, "Normal: a tangent frame without the normal does not fall back.");
    require(find(frame(true), 3, false) == 0, "Normal: the rule without the option changed for a tangent frame.");

    // Nothing plain to take: a vertex pushed out along its normal, a reflection, and light in one or all channels.
    {
      Code pushed = start(3);
      add(pushed, { ins(kMad, 4), dst(kOutput, 1, 0x7), src(kInput, 1), src(kConst, 8), src(kInput, 0) });
      require(find(pushed, 3, true) == -1, "Normal: a pushed out position is taken for the normal.");

      Code reflection = start(3);
      add(reflection, { ins(kAdd, 3), dst(kTemp, 0, 0x7), src(kConst, 8), src(kInput, 0, kXyzw, true) });
      add(reflection, { ins(kDp3, 3), dst(kTemp, 0, 0x8), src(kTemp, 0), src(kInput, 1) });
      add(reflection, { ins(kMad, 4), dst(kOutput, 1, 0x7), src(kTemp, 0, kWwww), src(kInput, 1), src(kTemp, 0, kXyzw, true) });
      require(find(reflection, 3, true) == -1, "Normal: a reflection is taken for the normal.");

      Code light = start(3);
      add(light, { ins(kDp3, 3), dst(kTemp, 0, 0x8), src(kInput, 1), src(kConst, 8) });
      add(light, { ins(kMul, 3), dst(kOutput, 1, 0x7), src(kTemp, 0, kWwww), src(kConst, 9) });
      add(light, { ins(kDp3, 3), dst(kOutput, 2, 0x7), src(kInput, 1), src(kConst, 8) });
      require(find(light, 3, true) == -1, "Normal: an amount of light is taken for the normal.");

      Code none;
      declare(none, kInput, 0, kPosition);
      add(none, { ins(kMov, 2), dst(kOutput, 1), src(kInput, 0) });
      require(find(none, 2, true) == -1, "Normal: taken from a mesh without one.");
    }

    // A transform read from a table at a0.x: the normal turned by one bone, or by two blended ones.
    const auto relative = [&](uint32_t num, uint32_t component) {
      return Code { src(kConst, num) | (1u << 13), reg(kAddress, 0) | ((component * 0x55u) << 16) };
    };
    const auto skinned = [&](uint32_t major, uint32_t indexUsage, bool blended) {
      Code code = start(major);
      declare(code, kInput, 4, indexUsage, indexUsage == kTexcoord ? 1 : 0);
      declare(code, kInput, 5, kTexcoord, 2);
      add(code, { ins(kMul, 3), dst(kTemp, 4), src(kInput, 4), src(kConst, 8) });
      add(code, { ins(kMova, 2), dst(kAddress, 0), src(kTemp, 4) });
      for (uint32_t row = 0; row < 3; ++row) {
        add(code, { ins(kMul, 4), dst(kTemp, row) });
        add(code, relative(16 + row, 0));
        code.push_back(src(kInput, 5, kXxxx));
        if (blended) {
          add(code, { ins(kMad, 5), dst(kTemp, row) });
          add(code, relative(16 + row, 1));
          add(code, { src(kInput, 5, 0x55), src(kTemp, row) });
        }
      }
      for (uint32_t row = 0; row < 3; ++row) {
        add(code, { ins(kDp3, 3), dst(kTemp, 3, 1u << row), src(kInput, 1), src(kTemp, row) });
      }
      add(code, { ins(kNrm, 2), dst(kOutput, 1, 0x7), src(kTemp, 3) });
      return code;
    };
    for (const uint32_t major : { 2u, 3u }) {
      for (const bool blended : { false, true }) {
        const Code code = skinned(major, kBlendIndices, blended);
        require(find(code, major, true) == (major == 3 ? 0 : 1), "Normal: a skinned normal is not taken.");
        require(!table(code, major), "Normal: bones are taken for a table of places.");
      }
      const Code code = skinned(major, kTexcoord, false);
      require(find(code, major, true) == (major == 3 ? 0 : 1), "Normal: a plant's normal is not taken.");
      require(table(code, major), "Normal: a table of places is not recognised.");
      require(!table(start(major), major), "Normal: a table of places is seen where no constant is looked up.");
    }
  }

  void testCoveringSamplers() {
    const auto covering = [](std::vector<uint32_t> code, uint32_t paints) {
      code.push_back(0x0000ffff);
      const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
      return dxsoCoveringSamplers(analyzeInputReach(info, DxsoCodeIter(code.data())), paints);
    };
    // s0 is the light, s1 the asphalt, s2 the markings with their mask in alpha.
    const auto road = [](std::initializer_list<uint32_t> mix) {
      std::vector<uint32_t> code;
      for (const uint32_t s : { 0u, 1u, 2u }) {
        code.insert(code.end(), { ins(kTex, 3), dst(kTemp, s), src(kTexture, 0), src(kSampler, s) });
      }
      code.insert(code.end(), mix);
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 3), src(kTemp, 3), src(kTemp, 0) });
      code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 3) });
      return code;
    };
    require(covering(road({ ins(kLrp, 4), dst(kTemp, 3), src(kTemp, 2, kWwww), src(kTemp, 2), src(kTemp, 1) }), 0x6u) == 0x4u,
            "Covering: the markings are not painted over the asphalt.");
    require(covering(road({ ins(kMul, 3), dst(kTemp, 3), src(kTemp, 2), src(kTemp, 1) }), 0x6u) == 0u,
            "Covering: a detail that multiplies the paint is taken for a layer.");
    require(covering(road({ ins(kAdd, 3), dst(kTemp, 3), src(kTemp, 2), src(kTemp, 1) }), 0x6u) == 0u,
            "Covering: two added colours are taken for layers.");
    require(covering(road({ ins(kLrp, 4), dst(kTemp, 3), src(kTemp, 2, kWwww), src(kTemp, 2), src(kTemp, 1) }), 0x2u) == 0u,
            "Covering: found beside a single paint.");
    // The whole set holds the covered paint too, and only where something covers.
    const auto layers = [](std::vector<uint32_t> code) {
      code.push_back(0x0000ffff);
      const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
      return dxsoLayerSamplers(analyzeInputReach(info, DxsoCodeIter(code.data())), 0x6u);
    };
    require(layers(road({ ins(kLrp, 4), dst(kTemp, 3), src(kTemp, 2, kWwww), src(kTemp, 2), src(kTemp, 1) })) == 0x6u,
            "Layers: the asphalt under the markings is missing.");
    require(layers(road({ ins(kMul, 3), dst(kTemp, 3), src(kTemp, 2), src(kTemp, 1) })) == 0u, "Layers: found where nothing covers.");
    // A piece of ground with one paint: the texture is named, but not where two give the colour, and a weight map that only
    // gives its alpha is no paint.
    const auto only = [](std::vector<uint32_t> code, uint32_t paints) {
      code.push_back(0x0000ffff);
      const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
      return dxsoOnlyPaint(analyzeInputReach(info, DxsoCodeIter(code.data())), paints);
    };
    const std::vector<uint32_t> weighted = road({ ins(kMul, 3), dst(kTemp, 3), src(kTemp, 1), src(kTemp, 2, kWwww) });
    require(only(weighted, 0x6u) == 0x2u, "Only paint: the paint faded by a weight map is not found.");
    require(only(weighted, 0x4u) == 0u, "Only paint: a weight map is a paint.");
    require(only(road({ ins(kLrp, 4), dst(kTemp, 3), src(kTemp, 2, kWwww), src(kTemp, 2), src(kTemp, 1) }), 0x6u) == 0u,
            "Only paint: one of two layers is the only paint.");
    require(only(road({ ins(kMov, 2), dst(kTemp, 3), src(kConst, 0) }), 0x6u) == 0u, "Only paint: found in a shader without one.");
    // The distance for the fog comes from a register whose unused w still holds the asphalt's alpha. A dot product of three
    // components does not read it, so the asphalt does not weaken the markings, while one of four does.
    for (const bool three : { true, false }) {
      require(covering(road({ ins(kLrp, 4), dst(kTemp, 3), src(kTemp, 2, kWwww), src(kTemp, 2), src(kTemp, 1),
                              ins(kMov, 2), dst(kTemp, 1, 0x7), src(kConst, 0),
                              ins(three ? kDp3 : kDp4, 3), dst(kTemp, 4), src(kTemp, 1), src(kTemp, 1),
                              ins(kMul, 3), dst(kTemp, 3), src(kTemp, 3), src(kTemp, 4) }), 0x6u) == (three ? 0x4u : 0u),
              "Covering: a dot product reads the wrong components.");
    }
  }

  // The cut's samplers come from the instructions alone: these shaders have no constant table naming them.
  void testCutSamplers() {
    const auto reach = [](std::vector<uint32_t> code) {
      code.push_back(0x0000ffff);
      const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
      return analyzeInputReach(info, DxsoCodeIter(code.data()));
    };
    const DxsoInputReach cap = reach(capAlphaShader());
    require(cap.valid && cap.colour.samplers == 1u && cap.alpha.samplers == 2u, "Cut samplers: the cap's colour and alpha samplers are wrong.");
    require(dxsoCutSamplers(cap) == 2u, "Cut samplers: the cap's alpha-tested mask s1 is not the cut sampler.");
    require(dxsoCutSamplers(reach(maskShader(7, kXyzw, true))) == 4u, "Cut samplers: the texkill mask s2 is not the cut sampler.");

    // A texture whose alpha is tested but which is also the colour is not a mask.
    std::vector<uint32_t> diffuse;
    diffuse.insert(diffuse.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    diffuse.insert(diffuse.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    require(dxsoCutSamplers(reach(diffuse)) == 0u, "Cut samplers: a diffuse texture with alpha is taken for a mask.");

    // A leaf texture feeds the colour and the cut at once. A mask apart from the colour is not such a texture.
    std::vector<uint32_t> leaf;
    leaf.insert(leaf.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    leaf.insert(leaf.end(), { ins(kTexKill, 1), dst(kTemp, 0) });
    leaf.insert(leaf.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    require(dxsoCutSamplers(reach(leaf)) == 1u, "Cut samplers: the leaf texture does not reach the cut.");
    require(dxsoColouredCutSamplers(reach(leaf)) == 1u, "Cut samplers: a leaf texture that cuts is not its colour.");
    require(dxsoColouredCutSamplers(cap) == 0u, "Cut samplers: a mask apart from the colour is taken for the colour.");
    require(dxsoLeafSamplers(reach(leaf)) == 1u, "Leaf samplers: the leaf texture is not found.");
    require(dxsoLeafSamplers(cap) == 0u, "Leaf samplers: a texture no kill reads is a leaf texture.");

    // A palm that fades near the camera: cut where fade * leaf.a < v0.w, lit by a shadow map. The leaf texture is the
    // colour, and the cut follows the fade.
    std::vector<uint32_t> palm;
    palm.insert(palm.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    palm.insert(palm.end(), { ins(kMov, 2), dst(kTemp, 1, 0x1), src(kInput, 0, kWwww) });
    palm.insert(palm.end(), { ins(kMad, 4), dst(kTemp, 1), src(kTexture, 7, kXxxx), src(kTemp, 0, kWwww), src(kTemp, 1, kXxxx, true) });
    palm.insert(palm.end(), { ins(kTexKill, 1), dst(kTemp, 1) });
    palm.insert(palm.end(), { ins(kTex, 3), dst(kTemp, 2), src(kTexture, 3), src(kSampler, 2) });
    palm.insert(palm.end(), { ins(kMul, 3), dst(kTemp, 0, 0x7), src(kTemp, 0), src(kTemp, 2) });
    palm.insert(palm.end(), { ins(kMov, 2), dst(kTemp, 0, 0x8), src(kTexture, 7, kXxxx) });
    palm.insert(palm.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    require(dxsoLeafSamplers(reach(palm)) == 2u, "Leaf samplers: the shadow map hides the palm's leaf texture.");
    const DxsoCutout fading = analyze(palm, 2, 1);
    require(fading.valid && fading.texcoord == 1 && fading.channel == 3 && !fading.negate && !fading.hasGate,
            "Fading palm: the cut is not read.");
    require(fading.biasTexcoord == kDxsoCutoutColor && fading.biasComponent == 3 && fading.biasScale == -1.f && fading.biasConstant == 0.f,
            "Fading palm: wrong threshold.");
    require(fading.fadeTexcoord == 7 && fading.fadeComponent == 0, "Fading palm: the fade is not found.");
    require(analyze(maskShader(7, kXyzw, true), 2, 2).fadeTexcoord < 0, "Fading palm: a plain cut has a fade.");

    // The palm's whole opacity is its fade, so it can be drawn solid with the same cut. With the leaf's alpha as the
    // opacity, or another output, it cannot.
    DxsoCutout solidPalm = fading;
    require(makeFadeSolid(solidPalm, analyzeAlpha(palm)) && solidPalm.biasConstant == fading.biasConstant &&
            solidPalm.fadeTexcoord == 7, "Fading palm: it is not kept solid, or its cut changes.");
    std::vector<uint32_t> seeThrough = palm;
    seeThrough[seeThrough.size() - 4] = src(kTexture, 6, kXxxx);
    require(!makeFadeSolid(solidPalm, analyzeAlpha(seeThrough)), "Fading palm: an opacity from another output is taken for the fade.");
    require(!makeFadeSolid(solidPalm, analyzeAlpha(leaf)), "Fading palm: the leaf's own alpha is taken for the fade.");
    DxsoCutout plainCut = analyze(maskShader(7, kXyzw, true), 2, 2);
    require(!makeFadeSolid(plainCut, analyzeAlpha(palm)), "Fading palm: a cut without a fade is kept solid.");

    // The fades of three palms in one recorded batch, with the game's limit, against fade * alpha - limit < 0. The
    // vertex shader writes the offset as emitVertexCaptureWrite does.
    const float limit = 0.3314f;
    for (const float fade : { 1.f, 0.64f, 0.47f, 0.334f, 0.327f, 0.18f, 0.f }) {
      const float offset = (fading.biasScale * limit + fading.biasConstant) / std::max(fade, 1e-6f);
      bool anyLeft = false;
      for (int step = 0; step <= 1000; ++step) {
        const float alpha = float(step) / 1000.f;
        const float game = fade * alpha - limit;
        const bool cut = alpha + offset < 0.f;
        require(std::abs(game) < 1e-5f || cut == (game < 0.f), "Fading palm: the cut differs from the game's.");
        anyLeft |= !cut;
      }
      require(anyLeft == (fade > limit), "Fading palm: a tree faded below the limit is not cut away whole, or one above it is.");
    }

    // The fade scaled by a constant, and a mask scaled by two outputs, which is not read.
    std::vector<uint32_t> scaled;
    def(scaled, 5, 0.5f, 0.1f, 0.f, 0.f);
    scaled.insert(scaled.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    scaled.insert(scaled.end(), { ins(kMul, 3), dst(kTemp, 1), src(kTexture, 7, kXxxx), src(kConst, 5, kXxxx) });
    scaled.insert(scaled.end(), { ins(kMad, 4), dst(kTemp, 1), src(kTemp, 1, kXxxx), src(kTemp, 0, kWwww), src(kConst, 5, 0x55, true) });
    scaled.insert(scaled.end(), { ins(kTexKill, 1), dst(kTemp, 1) });
    const DxsoCutout half = analyze(scaled, 2, 1);
    require(half.valid && half.fadeTexcoord == 7 && half.biasTexcoord < 0 && std::abs(half.biasConstant + 0.2f) < 1e-6f,
            "Scaled fade: wrong offset.");
    std::vector<uint32_t> twice;
    twice.insert(twice.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    twice.insert(twice.end(), { ins(kMul, 3), dst(kTemp, 1), src(kTexture, 7, kXxxx), src(kTemp, 0, kWwww) });
    twice.insert(twice.end(), { ins(kMad, 4), dst(kTemp, 1), src(kTemp, 1, kXxxx), src(kTexture, 6, kXxxx), src(kInput, 0, kWwww, true) });
    twice.insert(twice.end(), { ins(kTexKill, 1), dst(kTemp, 1) });
    require(!analyze(twice, 2, 1).valid, "Two fades: the cut is read with one of them.");

    // A mask whose alpha cuts and also dims the colour gives no colour of its own.
    std::vector<uint32_t> dimmed;
    dimmed.insert(dimmed.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    dimmed.insert(dimmed.end(), { ins(kTex, 3), dst(kTemp, 1), src(kTexture, 0), src(kSampler, 1) });
    dimmed.insert(dimmed.end(), { ins(kMov, 2), dst(kTemp, 2), src(kTemp, 0, kWwww) });
    dimmed.insert(dimmed.end(), { ins(kTexKill, 1), dst(kTemp, 2) });
    dimmed.insert(dimmed.end(), { ins(kMul, 3), dst(kTemp, 1), src(kTemp, 1), src(kTemp, 2) });
    dimmed.insert(dimmed.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 1) });
    require(dxsoLeafSamplers(reach(dimmed)) == 0u, "Leaf samplers: a mask's alpha is taken for a colour.");

    // A pass whose only colour sampler is bound to a render target has no colour the path tracer can read.
    const DxsoInputReach blob = reach(diffuse);
    require(dxsoColouredOnlyByTargets(blob, 0x1u), "Target colour: a pass coloured by a render target alone is kept.");
    require(!dxsoColouredOnlyByTargets(blob, 0x2u), "Target colour: a render target the colour does not read drops a textured pass.");
    require(!dxsoColouredOnlyByTargets(blob, 0x0u), "Target colour: a textured pass is dropped.");
    std::vector<uint32_t> mixed;
    mixed.insert(mixed.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    mixed.insert(mixed.end(), { ins(kTex, 3), dst(kTemp, 1), src(kTexture, 0), src(kSampler, 1) });
    mixed.insert(mixed.end(), { ins(kMul, 3), dst(kColorOut, 0), src(kTemp, 0), src(kTemp, 1) });
    require(!dxsoColouredOnlyByTargets(reach(mixed), 0x1u) && dxsoColouredOnlyByTargets(reach(mixed), 0x3u),
            "Target colour: a pass that also reads a texture is dropped, or one that reads two targets is kept.");
    std::vector<uint32_t> constant;
    constant.insert(constant.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kConst, 0) });
    require(!dxsoColouredOnlyByTargets(reach(constant), 0xffffu), "Target colour: a pass without a texture is dropped.");

    // A painted layer: s0 is colour and coverage, s1 is a light map that only the colour reads.
    std::vector<uint32_t> paint;
    paint.insert(paint.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    paint.insert(paint.end(), { ins(kTex, 3), dst(kTemp, 1), src(kTexture, 0), src(kSampler, 1) });
    paint.insert(paint.end(), { ins(kMul, 3), dst(kTemp, 0, 0x7), src(kTemp, 0), src(kTemp, 1) });
    paint.insert(paint.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    require(dxsoLitCoverageLayer(reach(paint)), "Lit layer: paint under a light map is taken for a glow.");
    require(!dxsoLitCoverageLayer(blob), "Lit layer: a glow whose colour and alpha are one texture is taken for paint.");
    require(!dxsoLitCoverageLayer(reach(mixed)), "Lit layer: a pass whose alpha reads every colour texture is taken for paint.");
    require(!dxsoLitCoverageLayer(reach(constant)), "Lit layer: a pass without a texture is taken for paint.");
    require(!dxsoLitCoverageLayer(cap), "Lit layer: an alpha that only a separate mask gives is taken for paint.");
  }

  // ps_3_0, a card that fades between two views of a texture atlas: v0 and v1 hold the views' coordinates and v1.z the
  // weight, and oC0.a = 1 - 2 * mask.a for an alpha test of LESS 1/255.
  std::vector<uint32_t> atlasCardShader(bool constantWeight) {
    std::vector<uint32_t> code;
    dclTexcoord(code, 0, 1);
    dclTexcoord(code, 1, 2);
    def(code, 7, 1.f, 2.f, 0.f, 0.25f);
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 1), src(kInput, 0), src(kSampler, 1) });
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 2), src(kInput, 1), src(kSampler, 1) });
    code.insert(code.end(), { ins(kLrp, 4), dst(kTemp, 0), constantWeight ? src(kConst, 7, kWwww) : src(kInput, 1, kZzzz),
                              src(kTemp, 1), src(kTemp, 2) });
    code.insert(code.end(), { ins(kMad, 4), dst(kColorOut, 0, 0x8), src(kConst, 7, 0x55), src(kTemp, 0, kWwww, true), src(kConst, 7, kXxxx) });
    return code;
  }

  void testAtlasCard() {
    for (const bool constantWeight : { false, true }) {
      const DxsoAlphaOutput alpha = analyzeAlpha(atlasCardShader(constantWeight), {}, 3);
      require(alpha.kind == DxsoAlphaOutput::Kind::Mask && alpha.sampler == 1 && alpha.approximate, "Atlas card: the alpha is not read.");
      // An interpolated weight takes the first view, a constant one the view it weighs more.
      require(alpha.cutout.texcoord == (constantWeight ? 2 : 1) && alpha.cutout.uComponent == 0 && alpha.cutout.vComponent == 1,
              "Atlas card: wrong view coordinates.");
      require(alpha.cutout.channel == 3 && alpha.cutout.negate && alpha.scale == 2.f && alpha.cutout.biasConstant == 0.5f &&
              alpha.cutout.biasTexcoord < 0, "Atlas card: wrong cut term.");
    }
  }

  // ps_3_0, the same card's second pass: oC0.a is the interpolated alpha of the two views as it is, so the blended pass
  // softens the edges the first one left.
  std::vector<uint32_t> atlasCardEdgeShader(uint32_t swizzle) {
    std::vector<uint32_t> code;
    dclTexcoord(code, 0, 1);
    dclTexcoord(code, 1, 2);
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 1), src(kInput, 0), src(kSampler, 1) });
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 2), src(kInput, 1), src(kSampler, 1) });
    code.insert(code.end(), { ins(kLrp, 4), dst(kTemp, 0), src(kInput, 1, kZzzz), src(kTemp, 1), src(kTemp, 2) });
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0, 0x8), src(kTemp, 0, swizzle) });
    return code;
  }

  void testSoftEdges() {
    // The first pass keeps alpha 1 - 2 * mask below 0.004, as findCutout turns a less alpha test into a cut.
    const DxsoAlphaOutput first = analyzeAlpha(atlasCardShader(false), {}, 3);
    const float bias = 0.004f / first.scale - first.cutout.biasConstant;
    require(dxsoCutFollowsMask(!first.cutout.negate, -first.cutout.biasScale, bias, 0.f, -1.f), "Soft edges: the card's cut is not its mask.");
    const uint32_t coordinates = uint32_t(first.cutout.texcoord + 1) | (first.cutout.uComponent << 4) | (first.cutout.vComponent << 6);

    DxsoMaskRead mask;
    require(dxsoOpacityIsMask(analyzeAlpha(atlasCardEdgeShader(kWwww), {}, 3), mask), "Soft edges: the second pass is not read.");
    require(mask.sampler == first.sampler && mask.channel == first.cutout.channel && mask.coordinates == coordinates,
            "Soft edges: the two passes of a card read different masks.");
    // An opacity from another channel is another mask. The first pass's own inverted alpha is no mask.
    require(dxsoOpacityIsMask(analyzeAlpha(atlasCardEdgeShader(kXxxx), {}, 3), mask) && mask.channel == 0, "Soft edges: wrong channel.");
    require(!dxsoOpacityIsMask(first, mask), "Soft edges: an inverted alpha is taken for the mask.");

    // Cuts that are inverted, move with a vertex value, have a gate, cut nothing, or take nearly all of the surface.
    require(!dxsoCutFollowsMask(true, 0.f, -0.5f, 0.f, -1.f), "Soft edges: an inverted cut passes.");
    require(!dxsoCutFollowsMask(false, 1.f, -0.5f, 0.f, -1.f), "Soft edges: a moving cut passes.");
    require(!dxsoCutFollowsMask(false, 0.f, -0.5f, 1.f, -1.f), "Soft edges: a gated cut passes.");
    require(!dxsoCutFollowsMask(false, 0.f, -0.5f, 0.f, 0.f), "Soft edges: a gate that cuts nothing passes.");
    require(!dxsoCutFollowsMask(false, 0.f, 0.f, 0.f, -1.f), "Soft edges: a mask that cuts nothing passes.");
    require(!dxsoCutFollowsMask(false, 0.f, -0.95f, 0.f, -1.f), "Soft edges: a cut that leaves almost nothing passes.");
  }

  // ps_3_0, terrain paint over terrain: each paint's share is 4 * (its alpha + a mask channel), each paint is laid over
  // the one before, and oC0 is the mix with its coverage, 1 - (1 - share 0) * (1 - share 1) ..., times a shadow texture.
  // With two paints the mask's channels are picked by dot products with draw constants, with four they are read as they are.
  std::vector<uint32_t> terrainPaintShader(uint32_t paints) {
    std::vector<uint32_t> code;
    const uint32_t literal = paints == 2 ? 2 : 0;
    const uint32_t mask = paints;
    const uint32_t shadow = paints == 2 ? 3 : 6;
    def(code, literal, 4.f, 1.f, 0.f, 0.f);
    dclTexcoord(code, 0, 0);
    dclTexcoord(code, 1, 1);
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 8), src(kInput, 1), src(kSampler, mask) });
    for (uint32_t i = 0; i < paints; ++i) {
      code.insert(code.end(), { ins(kTex, 3), dst(kTemp, i), src(kInput, 0), src(kSampler, i) });
      code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 9, 1u << i), src(kTemp, i, kWwww) });
      if (paints == 2) {
        code.insert(code.end(), { ins(kDp4, 3), dst(kTemp, 10, 1u << i), src(kTemp, 8), src(kConst, i) });
      }
    }
    code.insert(code.end(), { ins(kAdd, 3), dst(kTemp, 9), src(kTemp, paints == 2 ? 10 : 8), src(kTemp, 9) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 9), src(kTemp, 9), src(kConst, literal, kXxxx) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 7, 0x7), src(kTemp, 0), src(kTemp, 9, kXxxx) });
    code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 7, 0x8), src(kTemp, 9, kXxxx) });
    for (uint32_t i = 1; i < paints; ++i) {
      // mad paint, paint.xyzx, c.yyyz, c.zzzy: the paint's colour with an alpha of one.
      code.insert(code.end(), { ins(kMad, 4), dst(kTemp, i), src(kTemp, i, 0x24), src(kConst, literal, 0x95), src(kConst, literal, 0x6A) });
      code.insert(code.end(), { ins(kLrp, 4), dst(kTemp, 7), src(kTemp, 9, i * 0x55), src(kTemp, i), src(kTemp, 7) });
    }
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 8), src(kInput, 0, kZwzw), src(kSampler, shadow) });
    code.insert(code.end(), { ins(kMul, 3), dst(kColorOut, 0, 0x7), src(kTemp, 7), src(kTemp, 8, kXxxx) });
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0, 0x8), src(kTemp, 7, kWwww) });
    return code;
  }

  void testTerrainPaint() {
    for (const uint32_t paints : { 2u, 4u }) {
      std::vector<uint32_t> code = terrainPaintShader(paints);
      // The draw picks the red channel for the first paint and the green one for the second.
      std::vector<float> constants(8 * 4, 0.f);
      constants[0] = 1.f;
      constants[5] = 1.f;
      for (const std::vector<float>& values : { std::vector<float>(), constants }) {
        const DxsoAlphaOutput alpha = analyzeAlpha(code, values, 3);
        for (uint32_t sampler = 0; sampler < 8; ++sampler) {
          require(!dxsoAlphaIsTextureAlpha(alpha, sampler), "Terrain paint: one texture is taken for the whole outline.");
        }
      }
      code.push_back(0x0000ffff);
      const DxsoInputReach reach = analyzeInputReach({ DxsoProgramType::PixelShader, 0, 3 }, DxsoCodeIter(code.data()));
      require(reach.valid && reach.alpha.samplers == (2u << paints) - 1, "Terrain paint: the outline is not every paint and the mask.");
      require(dxsoLitCoverageLayer(reach), "Terrain paint: the layer is taken for a glow.");
    }

    // A marking with its outline in its own texture, and the same one scaled.
    std::vector<uint32_t> own;
    own.insert(own.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 1) });
    std::vector<uint32_t> scaled = own;
    own.insert(own.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    require(dxsoAlphaIsTextureAlpha(analyzeAlpha(own), 1), "Own outline: the texture's alpha is not found.");
    require(!dxsoAlphaIsTextureAlpha(analyzeAlpha(own), 0), "Own outline: another texture is taken for it.");
    def(scaled, 0, 4.f, 4.f, 4.f, 4.f);
    scaled.insert(scaled.end(), { ins(kMul, 3), dst(kTemp, 0), src(kTemp, 0), src(kConst, 0) });
    scaled.insert(scaled.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    require(!dxsoAlphaIsTextureAlpha(analyzeAlpha(scaled), 1), "Own outline: a scaled alpha is taken for the texture's.");
  }

  // ps_3_0, hand-painted ground: oC0's colour is paint 1 * weight.z + paint 2 * weight.y + paint 3 * weight.x +
  // paint 4 * weight.w, with the weight map in s0 and the sum of its channels as oC0's alpha. The variants are near misses
  // that are no such mix: every paint weighted by the same channel, the mix times a shadow texture, and the alpha taken
  // from the last paint.
  enum class MixVariant { Mix, SharedChannel, Shadowed, PaintAlpha };

  std::vector<uint32_t> weightedPaintShader(uint32_t paints, MixVariant variant = MixVariant::Mix) {
    constexpr uint32_t kYyyy = 0x55;
    const uint32_t channels[4] = { kZzzz, kYyyy, kXxxx, kWwww };
    std::vector<uint32_t> code;
    def(code, 0, 1.f, 0.f, 0.f, 0.f);
    dclTexcoord(code, 0, 0);
    dclTexcoord(code, 1, 1);
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 0), src(kInput, 0), src(kSampler, 0) });
    for (uint32_t i = 0; i < paints; ++i) {
      const uint32_t channel = variant == MixVariant::SharedChannel ? kXxxx : channels[i];
      code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 1), src(kInput, 1), src(kSampler, 1 + i) });
      if (i == 0) {
        code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2, 0x7), src(kTemp, 1), src(kTemp, 0, channel) });
      } else {
        code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 2, 0x7), src(kTemp, 1), src(kTemp, 0, channel), src(kTemp, 2) });
      }
    }
    if (variant == MixVariant::Shadowed) {
      code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 3), src(kInput, 0, kZwzw), src(kSampler, 5) });
      code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2, 0x7), src(kTemp, 2), src(kTemp, 3, kXxxx) });
    }
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0, 0x7), src(kTemp, 2) });
    if (variant == MixVariant::PaintAlpha) {
      code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0, 0x8), src(kTemp, 1, kWwww) });
    } else {
      code.insert(code.end(), { ins(kDp4, 3), dst(kColorOut, 0, 0x8), src(kTemp, 0), src(kConst, 0, kXxxx) });
    }
    return code;
  }

  void testWeightedPaints() {
    const auto reach = [](std::vector<uint32_t> code) {
      code.push_back(0x0000ffff);
      return analyzeInputReach({ DxsoProgramType::PixelShader, 0, 3 }, DxsoCodeIter(code.data()));
    };
    for (const uint32_t paints : { 2u, 4u }) {
      const uint32_t mask = ((1u << paints) - 1) << 1;
      const DxsoInputReach mix = reach(weightedPaintShader(paints));
      uint32_t weight = 99;
      require(mix.valid && dxsoWeightedPaints(mix, 0xffffu, &weight) == mask, "Weighted paints: the paints of the mix are not found.");
      require(weight == 0, "Weighted paints: the weight map is not found.");
      require(dxsoWeightedPaints(mix, mask) == mask, "Weighted paints: the mix is not found among its own paints.");
      require(dxsoWeightedPaints(mix, mask & ~2u) == 0u, "Weighted paints: found while one of its paints is no candidate.");
      require(dxsoCoveringSamplers(mix, 0xffffu) == 0u && dxsoLayerSamplers(mix, 0xffffu) == 0u,
              "Weighted paints: a sum of paints is taken for paints laid over each other.");
    }
    require(dxsoWeightedPaints(reach(weightedPaintShader(4, MixVariant::SharedChannel)), 0xffffu) == 0u,
            "Weighted paints: paints added and weighted by one channel are taken for a mix.");
    require(dxsoWeightedPaints(reach(weightedPaintShader(4, MixVariant::Shadowed)), 0xffffu) == 0u,
            "Weighted paints: a mix times a shadow is taken for a mix by the weight map alone.");
    require(dxsoWeightedPaints(reach(weightedPaintShader(4, MixVariant::PaintAlpha)), 0xffffu) == 0u,
            "Weighted paints: found with the alpha of a paint.");
    require(dxsoWeightedPaints(reach(weightedPaintShader(1)), 0xffffu) == 0u, "Weighted paints: found with a single paint.");

    // Terrain paint lays each paint over the one before: those are layers and no mix by a weight map.
    for (const uint32_t paints : { 2u, 4u }) {
      const DxsoInputReach laid = reach(terrainPaintShader(paints));
      const uint32_t mask = (1u << paints) - 1;
      require(laid.valid && dxsoLayerSamplers(laid, mask) == mask, "Laid over: the layers of terrain paint are not found.");
      require(dxsoWeightedPaints(laid, 0xffffu) == 0u, "Laid over: terrain paint is taken for a mix by a weight map.");
    }
  }

  // ps_3_0, terrain: paints 0 to n - 1 in s0 and up, their weights in the channels of v1, a sun on a normal in s7 and a
  // tint in v2. The variants are near misses: every paint with the same weight, each paint with a tint of its own, a glow
  // added to a lit paint, and one paint that multiplies the other. CrossFade mixes the paints by lrp instead.
  enum class TerrainVariant { Weights, CrossFade, SharedWeight, OwnTints, Glow, Detail };

  std::vector<uint32_t> vertexWeightShader(uint32_t paints, TerrainVariant variant) {
    constexpr uint32_t kYyyy = 0x55;
    const uint32_t channels[4] = { kXxxx, kYyyy, kZzzz, kWwww };
    std::vector<uint32_t> code;
    def(code, 0, -0.5f, 0.6f, 0.8f, 1.f);
    for (uint32_t i = 0; i < 4; ++i) {
      dclTexcoord(code, i, i);
    }
    for (uint32_t i = 0; i < paints; ++i) {
      code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 1), src(kInput, 0), src(kSampler, i) });
      const uint32_t weight = variant == TerrainVariant::SharedWeight ? src(kInput, 1, kXxxx)
                            : variant == TerrainVariant::OwnTints ? src(kInput, 1 + i) : src(kInput, 1, channels[i]);
      if (i == 0 && (variant == TerrainVariant::CrossFade || variant == TerrainVariant::Glow || variant == TerrainVariant::Detail)) {
        code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 2, 0x7), src(kTemp, 1) });
      } else if (variant == TerrainVariant::CrossFade) {
        code.insert(code.end(), { ins(kLrp, 4), dst(kTemp, 2, 0x7), weight, src(kTemp, 1), src(kTemp, 2) });
      } else if (variant == TerrainVariant::Detail) {
        code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2, 0x7), src(kTemp, 1), src(kTemp, 2) });
      } else if (i == 0) {
        code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2, 0x7), src(kTemp, 1), weight });
      } else if (variant != TerrainVariant::Glow) {
        code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 2, 0x7), src(kTemp, 1), weight, src(kTemp, 2) });
      }
    }
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 3), src(kInput, 0), src(kSampler, 7) });
    code.insert(code.end(), { ins(kDp3, 3), dst(kTemp, 3), src(kTemp, 3), src(kConst, 0) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2, 0x7), src(kTemp, 2), src(kTemp, 3) });
    code.insert(code.end(), { ins(kMul, 3), dst(kTemp, 2, 0x7), src(kTemp, 2), src(kInput, 3) });
    if (variant == TerrainVariant::Glow) {
      code.insert(code.end(), { ins(kMad, 4), dst(kTemp, 2, 0x7), src(kTemp, 1), src(kInput, 1, kWwww), src(kTemp, 2) });
    }
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0, 0x7), src(kTemp, 2) });
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0, 0x8), src(kConst, 0, kWwww) });
    code.push_back(0x0000ffff);
    return code;
  }

  void testVertexWeightedPaints() {
    const auto reach = [](uint32_t paints, TerrainVariant variant) {
      const std::vector<uint32_t> code = vertexWeightShader(paints, variant);
      return analyzeInputReach({ DxsoProgramType::PixelShader, 0, 3 }, DxsoCodeIter(code.data()));
    };
    for (const uint32_t paints : { 2u, 3u, 4u }) {
      const uint32_t mask = (1u << paints) - 1;
      const DxsoInputReach mix = reach(paints, TerrainVariant::Weights);
      require(mix.valid && dxsoVertexWeightedPaints(mix, 0xffffu) == mask, "Vertex weights: the paints of terrain are not found.");
      require(dxsoVertexWeightedPaints(mix, mask & ~1u) == 0u, "Vertex weights: found while one of the paints is no candidate.");
      require(dxsoWeightedPaints(mix, 0xffffu) == 0u && dxsoLayerSamplers(mix, 0xffffu) == 0u, "Vertex weights: found as another form as well.");
      require(dxsoVertexWeightedPaints(reach(paints, TerrainVariant::CrossFade), 0xffffu) == mask, "Vertex weights: a cross-fade is not found.");
      require(dxsoVertexWeightedPaints(reach(paints, TerrainVariant::SharedWeight), 0xffffu) == 0u, "Vertex weights: one weight for all paints is a mix.");
    }
    require(dxsoVertexWeightedPaints(reach(2, TerrainVariant::OwnTints), 0xffffu) == 0u, "Vertex weights: a tint is taken for a weight.");
    require(dxsoVertexWeightedPaints(reach(2, TerrainVariant::Glow), 0xffffu) == 0u, "Vertex weights: a glow is taken for a layer.");
    require(dxsoVertexWeightedPaints(reach(2, TerrainVariant::Detail), 0xffffu) == 0u, "Vertex weights: a detail texture is taken for a layer.");
    require(dxsoVertexWeightedPaints(reach(1, TerrainVariant::Weights), 0xffffu) == 0u, "Vertex weights: found with a single paint.");
  }

  void testRejected() {
    // The cut is inside flow control.
    std::vector<uint32_t> branched = maskShader(7, kXyzw, true);
    branched.insert(branched.begin() + 6, { ins(kIf, 1), src(kConst, 0) });
    branched.push_back(ins(kEndIf, 0));
    require(!analyze(branched, 2, 2).valid, "A cut inside flow control is recognised.");

    // Without a texkill the alpha test decides, which version 1 leaves solid.
    std::vector<uint32_t> noKill;
    noKill.insert(noKill.end(), { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    noKill.insert(noKill.end(), { ins(kMov, 2), dst(kTemp, 1), src(kTemp, 0) });
    require(!analyze(noKill, 2, 0).valid, "A shader without texkill is recognised.");
  }

  // ps_2_0, a palm's trunk: cut where t7.y < 0, with t7.y also its opacity in oC0.a through a min with the bark's alpha.
  std::vector<uint32_t> trunkShader(bool fadesOut, bool second) {
    constexpr uint32_t kMin = 10;
    std::vector<uint32_t> code;
    code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 0), src(kTexture, 7, 0x55) });
    code.insert(code.end(), { ins(kTexKill, 1), dst(kTemp, 0) });
    if (second) {
      code.insert(code.end(), { ins(kMov, 2), dst(kTemp, 2), src(kTexture, 6, kXxxx) });
      code.insert(code.end(), { ins(kTexKill, 1), dst(kTemp, 2) });
    }
    code.insert(code.end(), { ins(kTex, 3), dst(kTemp, 1), src(kTexture, 1), src(kSampler, 1) });
    if (fadesOut) {
      code.insert(code.end(), { ins(kMin, 3), dst(kTemp, 1, 0x8), src(kTexture, 7, 0x55), src(kTemp, 1, kWwww) });
    }
    code.insert(code.end(), { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 1) });
    return code;
  }

  DxsoCutout analyzeFade(std::vector<uint32_t> code) {
    code.push_back(0x0000ffff);
    return analyzeFadeCut(DxsoProgramInfo { DxsoProgramType::PixelShader, 0, 2 }, DxsoCodeIter(code.data()));
  }

  void testFadeCut() {
    const DxsoCutout trunk = analyzeFade(trunkShader(true, false));
    require(trunk.valid && trunk.maskless && trunk.texcoord < 0 && trunk.biasTexcoord < 0 && trunk.biasConstant < -2.f,
            "Trunk: the fade's cut is not found, or it depends on a mask.");
    require(trunk.hasGate && trunk.gateTexcoord == 7 && trunk.gateComponent == 1 && trunk.gateScale == 1.f && trunk.gateConstant == 0.f,
            "Trunk: wrong gate term.");
    // A trunk kept solid is cut where it is less than half there. A cut that already does more than that stays.
    DxsoCutout solid = trunk;
    require(makeFadeSolid(solid, analyzeAlpha(trunkShader(true, false))) && solid.maskless && solid.gateTexcoord == 7 &&
            solid.gateScale == 1.f && solid.gateConstant == -0.5f, "Trunk: it is not cut at half its fade.");
    DxsoCutout early = trunk;
    early.gateConstant = -0.2f;
    require(makeFadeSolid(early, analyzeAlpha(trunkShader(true, false))) && early.gateConstant == -0.2f,
            "Trunk: a cut of its own is moved.");
    require(!analyzeFade(trunkShader(false, false)).valid, "A clip plane that is no part of the opacity is read as a fade.");
    require(!analyzeFade(trunkShader(true, true)).valid, "One of two kills is read as a fade.");
    require(!analyzeFade(maskShader(7, kXyzw, true)).valid, "A mask's cut is read as a fade.");
  }

}

// Runs the reader over a directory of real pixel shaders, one <name>_s<sampler>.bin file each, and counts the
// recognised cut tests. Used to compare against an offline count before a game run.
int census(const char* pDirectory) {
  uint32_t total = 0;
  uint32_t recognised = 0;
  uint32_t gated = 0;
  for (const auto& entry : std::filesystem::directory_iterator(pDirectory)) {
    const std::string name = entry.path().stem().string();
    const size_t at = name.rfind("_s");
    if (entry.path().extension() != ".bin" || at == std::string::npos) {
      continue;
    }
    const uint32_t sampler = uint32_t(std::stoul(name.substr(at + 2)));
    std::ifstream file(entry.path(), std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<uint32_t> code(bytes.size() / 4 + 1, 0x0000ffffu);
    std::memcpy(code.data(), bytes.data(), bytes.size() & ~size_t(3));
    ++total;
    if ((code[0] >> 16) != 0xFFFFu) {
      std::cout << name << ": not a pixel shader" << std::endl;
      continue;
    }
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, code[0] & 0xFFu, (code[0] >> 8) & 0xFFu };
    const DxsoCutout cutout = analyzeCutout(info, DxsoCodeIter(code.data() + 1), sampler);
    if (cutout.valid) {
      ++recognised;
      gated += cutout.hasGate ? 1 : 0;
    } else {
      std::cout << name << ": not recognised" << std::endl;
    }
  }
  std::cout << "Pixel shaders: " << total << ", cut test recognised: " << recognised << " (" << gated << " with a gate)" << std::endl;
  return 0;
}

// Runs the paint mix rules over a directory of real pixel shaders, one .dxso file each with its version token, and lists
// those mixed by a weight map (dxsoWeightedPaints) and those with paints laid over each other (dxsoLayerSamplers).
int mixCensus(const char* pDirectory) {
  uint32_t total = 0;
  uint32_t weighted = 0;
  uint32_t laid = 0;
  for (const auto& entry : std::filesystem::directory_iterator(pDirectory)) {
    std::ifstream file(entry.path(), std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<uint32_t> code(bytes.size() / 4 + 1, 0x0000ffffu);
    std::memcpy(code.data(), bytes.data(), bytes.size() & ~size_t(3));
    if (code.empty() || (code[0] >> 16) != 0xFFFFu) {
      continue;
    }
    ++total;
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, code[0] & 0xFFu, (code[0] >> 8) & 0xFFu };
    const DxsoInputReach reach = analyzeInputReach(info, DxsoCodeIter(code.data() + 1));
    uint32_t weight = 0;
    const uint32_t mix = dxsoWeightedPaints(reach, 0xffffu, &weight);
    const uint32_t layers = dxsoLayerSamplers(reach, 0xffffu);
    weighted += mix != 0 ? 1 : 0;
    laid += layers != 0 ? 1 : 0;
    if (mix != 0) {
      std::cout << entry.path().stem().string() << ": mix by a weight map, paints 0x" << std::hex << mix << std::dec
                << " weight s" << weight << (layers != 0 ? ", also layers" : "") << std::endl;
    }
  }
  std::cout << "Pixel shaders: " << total << ", mixed by a weight map: " << weighted << ", layers laid over: " << laid << std::endl;
  return 0;
}

int main(int argc, char** argv) {
  if (argc > 2 && std::strcmp(argv[1], "--mixes") == 0) {
    return mixCensus(argv[2]);
  }
  if (argc > 1) {
    return census(argv[1]);
  }
  try {
    testWall();
    testMask();
    testColorGate();
    testScaledMask();
    testRejected();
    testAlphaOutput();
    testCapAlpha();
    testAtlasCard();
    testSoftEdges();
    testTerrainPaint();
    testWeightedPaints();
    testVertexWeightedPaints();
    testSurfaceColour();
    testDistanceFog();
    testCutSamplers();
    testHighlightSamplers();
    testLitSamplers();
    testCorrectionSamplers();
    testLightMapSamplers();
    testCoveringSamplers();
    testColourVanishes();
    testTints();
    testNormalOutputs();
    testConstantAlpha();
    testFoldedAlpha();
    testFadeCut();
  } catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "Cutout analysis tests passed." << std::endl;
  return 0;
}
