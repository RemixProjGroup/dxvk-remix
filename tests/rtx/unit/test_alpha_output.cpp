#include <algorithm>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "../../../src/dxso/dxso_alpha_output.h"

namespace dxvk {
  Logger Logger::s_instance("test_alpha_output.log");
}

namespace {
  using namespace dxvk;
  using Kind = DxsoAlphaOutput::Kind;

  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  enum Type : uint32_t { kTemp = 0, kInput = 1, kConst = 2, kTexture = 3, kColorOut = 8, kSampler = 10 };
  enum Op : uint32_t { kMov = 1, kAdd = 2, kMad = 4, kMul = 5, kLrp = 18, kDcl = 31, kIf = 40, kEndIf = 43, kTex = 66, kDef = 81, kCmp = 88 };

  constexpr uint32_t kXyzw = 0xE4;
  constexpr uint32_t kXxxx = 0x00;
  constexpr uint32_t kYyyy = 0x55;
  constexpr uint32_t kZzzz = 0xAA;
  constexpr uint32_t kWwww = 0xFF;
  constexpr uint32_t kSaturate = 1u << 20;

  uint32_t reg(uint32_t type, uint32_t num) {
    return 0x80000000u | ((type & 7u) << 28) | ((type & 0x18u) << 8) | num;
  }
  uint32_t dst(uint32_t type, uint32_t num, uint32_t mask = 0xF) { return reg(type, num) | (mask << 16); }
  uint32_t src(uint32_t type, uint32_t num, uint32_t swizzle = kXyzw, bool negate = false) {
    return reg(type, num) | (swizzle << 16) | (negate ? (1u << 24) : 0u);
  }
  uint32_t ins(uint32_t op, uint32_t length) { return op | (length << 24); }

  void append(std::vector<uint32_t>& code, std::initializer_list<uint32_t> tokens) { code.insert(code.end(), tokens); }

  void def(std::vector<uint32_t>& code, uint32_t num, float x, float y, float z, float w) {
    const float values[4] = { x, y, z, w };
    append(code, { ins(kDef, 5), dst(kConst, num) });
    for (const float value : values) {
      uint32_t bits;
      std::memcpy(&bits, &value, sizeof(bits));
      code.push_back(bits);
    }
  }

  void dclTexcoord(std::vector<uint32_t>& code, uint32_t input, uint32_t usageIndex) {
    append(code, { ins(kDcl, 2), 0x80000005u | (usageIndex << 16), dst(kInput, input) });
  }

  // constants holds the draw's values of x for registers c0 to c7.
  DxsoAlphaOutput analyze(std::vector<uint32_t> code, uint32_t major = 2, const std::vector<float>& constants = {}) {
    code.push_back(0x0000ffff);
    std::vector<float> registers;
    for (const float x : constants) {
      registers.insert(registers.end(), { x, 0.f, 0.f, 0.f });
    }
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, major };
    return analyzeAlphaOutput(info, DxsoCodeIter(code.data()), registers.empty() ? nullptr : registers.data(), uint32_t(constants.size()));
  }

  // ps_3_0, a distant tree card: it fades between two views of a texture atlas and writes oC0.a = 1 - 2 * alpha.
  std::vector<uint32_t> treeCard() {
    std::vector<uint32_t> code;
    dclTexcoord(code, 0, 1);
    dclTexcoord(code, 1, 2);
    def(code, 7, 1.f, 2.f, 0.f, 0.f);
    append(code, { ins(kTex, 3), dst(kTemp, 1), src(kInput, 0), src(kSampler, 1) });
    append(code, { ins(kTex, 3), dst(kTemp, 2), src(kInput, 1), src(kSampler, 1) });
    append(code, { ins(kLrp, 4), dst(kTemp, 0), src(kInput, 1, kZzzz), src(kTemp, 1), src(kTemp, 2) });
    append(code, { ins(kMad, 4), dst(kColorOut, 0, 0x8), src(kConst, 7, kYyyy), src(kTemp, 0, kWwww, true), src(kConst, 7, kXxxx) });
    return code;
  }

  void testTreeCard() {
    const DxsoAlphaOutput alpha = analyze(treeCard(), 3);
    require(alpha.kind == Kind::Texture && alpha.sampler == 1 && alpha.channel == 3, "Tree card: the texture is not found.");
    require(alpha.scale == -2.f && alpha.offset == 1.f && !alpha.vertexPart, "Tree card: wrong scale or offset.");

    // The game keeps pixels below 1/255, which are the ones with an alpha of 128 or more.
    DxsoAlphaTest test { VK_COMPARE_OP_LESS, 1 };
    require(translateAlphaTest(alpha, test), "Tree card: the test is not translated.");
    require(test.compareOp == VK_COMPARE_OP_GREATER_OR_EQUAL && test.reference == 128, "Tree card: the test keeps other pixels.");
  }

  // ps_2_0, a close tree: oC0.a = v0.w - alpha, with the tree's own limit in v0.w.
  void testVertexLimit() {
    std::vector<uint32_t> code;
    append(code, { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    append(code, { ins(kAdd, 3), dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww, true), src(kInput, 0, kWwww) });
    append(code, { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    const DxsoAlphaOutput alpha = analyze(code);
    require(alpha.kind == Kind::Texture && alpha.sampler == 1 && alpha.channel == 3 && alpha.scale == -1.f && alpha.vertexPart,
            "Close tree: the texture or the vertex part is not found.");
    DxsoAlphaTest test { VK_COMPARE_OP_LESS, 1 };
    require(translateAlphaTest(alpha, test) && test.compareOp == VK_COMPARE_OP_GREATER_OR_EQUAL && test.reference == 128,
            "Close tree: the test does not keep the leaves.");
    test = { VK_COMPARE_OP_GREATER_OR_EQUAL, 1 };
    require(translateAlphaTest(alpha, test) && test.compareOp == VK_COMPARE_OP_LESS_OR_EQUAL && test.reference == 127,
            "Close tree: the opposite test keeps the same side.");
    test = { VK_COMPARE_OP_EQUAL, 1 };
    require(!translateAlphaTest(alpha, test), "Close tree: EQUAL is translated without the vertex part's value.");
  }

  // ps_2_0, leaves: the alpha of s0, or with c4.x above 0.5 a mix by c1.x of s1 and s0.
  std::vector<uint32_t> leaves() {
    std::vector<uint32_t> code;
    def(code, 5, 0.5f, 0.f, 1.f, 0.f);
    append(code, { ins(kTex, 3), dst(kTemp, 3), src(kTexture, 1), src(kSampler, 1) });
    append(code, { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 1), src(kSampler, 0) });
    append(code, { ins(kAdd, 3), dst(kTemp, 4, 0x8), src(kConst, 5, kXxxx), src(kConst, 4, kXxxx, true) });
    append(code, { ins(kLrp, 4), dst(kTemp, 2), src(kConst, 1, kXxxx), src(kTemp, 3), src(kTemp, 0) });
    append(code, { ins(kCmp, 4), dst(kTemp, 0), src(kTemp, 4, kWwww), src(kTemp, 0), src(kTemp, 2) });
    append(code, { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    return code;
  }

  void testDrawConstants() {
    const DxsoAlphaOutput unread = analyze(leaves());
    require(unread.kind == Kind::Unknown && unread.drawConstants.count() == 2 && unread.drawConstants[1] && unread.drawConstants[4],
            "Leaves: the constants the alpha depends on are not listed.");
    const auto sampler = [](float useMix, float weight) {
      const DxsoAlphaOutput alpha = analyze(leaves(), 2, { 0.f, weight, 0.f, 0.f, useMix });
      return alpha.kind == Kind::Texture && alpha.scale == 1.f && alpha.offset == 0.f ? int(alpha.sampler) : -1;
    };
    require(sampler(0.f, 0.7f) == 0, "Leaves: the plain texture is not picked.");
    require(sampler(1.f, 0.f) == 0, "Leaves: a weight of 0 does not pick the second texture of the mix.");
    require(sampler(1.f, 1.f) == 1, "Leaves: a weight of 1 does not pick the first texture of the mix.");
    require(sampler(1.f, 0.7f) == -1, "Leaves: a mix of two textures is taken for one.");
  }

  void testWithoutTexture() {
    std::vector<uint32_t> literal;
    def(literal, 1, 0.f, 0.f, 1.f, 0.f);
    append(literal, { ins(kMov, 2), dst(kColorOut, 0), src(kConst, 1, kZzzz) });
    const DxsoAlphaOutput one = analyze(literal);
    require(one.kind == Kind::Constant && one.value == 1.f, "A literal alpha is not constant.");

    std::vector<uint32_t> interpolated;
    append(interpolated, { ins(kMov, 2), dst(kColorOut, 0), src(kInput, 0) });
    const DxsoAlphaOutput vertex = analyze(interpolated);
    require(vertex.kind == Kind::Interpolated, "A vertex color's alpha is not read as interpolated.");

    DxsoAlphaTest test { VK_COMPARE_OP_GREATER, 128 };
    require(translateAlphaTest(one, test) && test.compareOp == VK_COMPARE_OP_ALWAYS, "A constant alpha that passes still cuts.");
    test = { VK_COMPARE_OP_LESS, 128 };
    require(translateAlphaTest(one, test) && test.compareOp == VK_COMPARE_OP_NEVER, "A constant alpha that fails still draws.");
    test = { VK_COMPARE_OP_LESS, 128 };
    require(translateAlphaTest(vertex, test) && test.compareOp == VK_COMPARE_OP_ALWAYS, "An alpha without a texture cuts texels.");
  }

  void testUnknown() {
    // A texture times a vertex color.
    std::vector<uint32_t> product;
    append(product, { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    append(product, { ins(kMul, 3), dst(kColorOut, 0), src(kTemp, 0), src(kInput, 0) });
    require(analyze(product).kind == Kind::Unknown, "A texture times a vertex color is taken for the texture.");

    // A saturated temporary changes the value, a saturated oC0 does not change the test.
    std::vector<uint32_t> saturated;
    append(saturated, { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    append(saturated, { ins(kAdd, 3), dst(kTemp, 0) | kSaturate, src(kTemp, 0), src(kTemp, 0) });
    append(saturated, { ins(kMov, 2), dst(kColorOut, 0), src(kTemp, 0) });
    require(analyze(saturated).kind == Kind::Unknown, "A saturated sum is read as a sum.");

    std::vector<uint32_t> output;
    append(output, { ins(kTex, 3), dst(kTemp, 0), src(kTexture, 0), src(kSampler, 2) });
    append(output, { ins(kMov, 2), dst(kColorOut, 0) | kSaturate, src(kTemp, 0) });
    const DxsoAlphaOutput plain = analyze(output);
    require(plain.kind == Kind::Texture && plain.sampler == 2 && plain.scale == 1.f && plain.offset == 0.f, "A plain texture alpha is not read.");

    std::vector<uint32_t> branched = output;
    branched.insert(branched.begin(), { ins(kIf, 1), src(kConst, 0), ins(kEndIf, 0) });
    require(analyze(branched).kind == Kind::Unknown, "A shader with flow control is read.");
  }

  void testTranslation() {
    // Every test keeps exactly the values the original keeps.
    const auto compare = [](VkCompareOp op, uint32_t value, uint32_t reference) {
      switch (op) {
      case VK_COMPARE_OP_NEVER: return false;
      case VK_COMPARE_OP_LESS: return value < reference;
      case VK_COMPARE_OP_EQUAL: return value == reference;
      case VK_COMPARE_OP_LESS_OR_EQUAL: return value <= reference;
      case VK_COMPARE_OP_GREATER: return value > reference;
      case VK_COMPARE_OP_NOT_EQUAL: return value != reference;
      case VK_COMPARE_OP_GREATER_OR_EQUAL: return value >= reference;
      default: return true;
      }
    };
    uint32_t translated = 0;
    for (const auto& [scale, offset] : { std::pair { 1.f, 0.f }, { -1.f, 1.f }, { -2.f, 1.f }, { 2.f, 0.f }, { 0.5f, 0.25f }, { 4.f, -1.5f } }) {
      for (uint32_t op = VK_COMPARE_OP_NEVER; op <= VK_COMPARE_OP_ALWAYS; ++op) {
        for (const uint32_t reference : { 0u, 1u, 64u, 127u, 128u, 254u, 255u }) {
          DxsoAlphaOutput output;
          output.kind = Kind::Texture;
          output.scale = scale;
          output.offset = offset;
          DxsoAlphaTest test { VkCompareOp(op), uint8_t(reference) };
          if (!translateAlphaTest(output, test)) {
            require(op == VK_COMPARE_OP_EQUAL || op == VK_COMPARE_OP_NOT_EQUAL, "An ordered comparison was not translated.");
            require(test.compareOp == VkCompareOp(op) && test.reference == reference, "A test that was not translated changed.");
            continue;
          }
          ++translated;
          for (uint32_t alpha = 0; alpha < 256; ++alpha) {
            const float written = std::min(std::max(scale * (float(alpha) / 255.f) + offset, 0.f), 1.f);
            require(compare(test.compareOp, alpha, test.reference) == compare(VkCompareOp(op), uint32_t(written * 255.f + 0.5f), reference),
                    "A translated test keeps other pixels.");
          }
        }
      }
    }
    require(translated > 250, "Too few tests were translated.");
  }
}

int main() {
  try {
    testTreeCard();
    testVertexLimit();
    testDrawConstants();
    testWithoutTexture();
    testUnknown();
    testTranslation();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "All alpha output tests passed." << std::endl;
  return 0;
}
