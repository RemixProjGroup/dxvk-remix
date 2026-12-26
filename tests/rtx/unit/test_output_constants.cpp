#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <random>
#include <stdexcept>
#include <vector>

#include "../../../src/d3d9/d3d9_position_w_memo.h"
#include "../../../src/dxso/dxso_output_constants.h"

namespace dxvk {
  Logger Logger::s_instance("test_output_constants.log");
}

namespace {
  using namespace dxvk;

  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  DxsoConstantMask registers(std::initializer_list<uint32_t> list) {
    DxsoConstantMask mask = {};
    for (const uint32_t reg : list) {
      mask[reg / 64] |= uint64_t(1) << (reg % 64);
    }
    return mask;
  }

  DxsoConstantMask output(const DxsoOutputConstants& outputs, DxsoUsage usage, uint32_t index) {
    DxsoConstantMask mask = {};
    require(outputs.addOutput(usage, index, mask), "A written output is missing from the analysis.");
    return mask;
  }

  DxsoOutputConstants analyze(const std::vector<uint32_t>& code, uint32_t major) {
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 0, major };
    return analyzeOutputConstants(info, DxsoCodeIter(code.data()));
  }

  // vs_3_0: position = v0 * c0..c3, texcoord0 = v1 * c4, texcoord1 = (v0 + c5) * c6.
  const std::vector<uint32_t> kSm3 = {
    0x0200001f, 0x80000000, 0x900f0000,
    0x0200001f, 0x80000005, 0x900f0001,
    0x0200001f, 0x80000000, 0xe00f0000,
    0x0200001f, 0x80000005, 0xe00f0001,
    0x0200001f, 0x80010005, 0xe00f0002,
    0x03000009, 0xe0010000, 0x90e40000, 0xa0e40000,
    0x03000009, 0xe0020000, 0x90e40000, 0xa0e40001,
    0x03000009, 0xe0040000, 0x90e40000, 0xa0e40002,
    0x03000009, 0xe0080000, 0x90e40000, 0xa0e40003,
    0x03000005, 0xe00f0001, 0x90e40001, 0xa0e40004,
    0x03000002, 0x800f0000, 0x90e40000, 0xa0e40005,
    0x03000005, 0xe00f0002, 0x80e40000, 0xa0e40006,
  };

  std::vector<uint32_t> withEnd(std::vector<uint32_t> code, std::initializer_list<uint32_t> tail = {}) {
    code.insert(code.end(), tail);
    code.push_back(0x0000ffff);
    return code;
  }

  void testOutputsAreSeparate() {
    const DxsoOutputConstants outputs = analyze(withEnd(kSm3), 3);
    require(outputs.valid, "A plain vs_3_0 shader was not analysed.");
    require(output(outputs, DxsoUsage::Position, 0) == registers({ 0, 1, 2, 3 }), "The position lost or gained constants.");
    require(output(outputs, DxsoUsage::Texcoord, 0) == registers({ 4 }), "Texcoord 0 lost or gained constants.");
    require(output(outputs, DxsoUsage::Texcoord, 1) == registers({ 5, 6 }), "A temporary did not carry its constants to texcoord 1.");
    DxsoConstantMask unused = {};
    require(!outputs.addOutput(DxsoUsage::Color, 0, unused), "An unwritten output was reported.");
  }

  void testConditionTaintsWrites() {
    // if_gt c7.x, c8.x / mov o1, c9 / endif
    const DxsoOutputConstants outputs = analyze(withEnd(kSm3, {
      0x02010029, 0xa0000007, 0xa0000008,
      0x02000001, 0xe00f0001, 0xa0e40009,
      0x0000002b }), 3);
    require(output(outputs, DxsoUsage::Texcoord, 0) == registers({ 4, 7, 8, 9 }),
            "A conditional write lost the earlier value or the condition's constants.");
    require(output(outputs, DxsoUsage::Position, 0) == registers({ 0, 1, 2, 3 }), "A condition leaked into an output it does not guard.");
  }

  void testRelativeReadsTakeTheRest() {
    // mova a0.x, c10.x / mov o1, c20[a0.x]
    const DxsoOutputConstants outputs = analyze(withEnd(kSm3, {
      0x0200002e, 0xb0010000, 0xa000000a,
      0x02000001, 0xe00f0001, 0xa0e42014, 0xb0000000 }), 3);
    DxsoConstantMask expected = registers({ 10 });
    for (uint32_t reg = 20; reg < 256; reg++) {
      expected[reg / 64] |= uint64_t(1) << (reg % 64);
    }
    require(output(outputs, DxsoUsage::Texcoord, 0) == expected,
            "A relative read did not count its base register and every register above it, and the index's constants.");
  }

  void testCallsAreNotAnalysed() {
    // call l0 / ret / label l0 / ret
    const DxsoOutputConstants outputs = analyze(withEnd(kSm3, {
      0x01000019, 0xa0001000, 0x0000001c, 0x0100001e, 0xa0001000, 0x0000001c }), 3);
    require(!outputs.valid, "A shader with subroutines was analysed.");
  }

  void testShaderModel2() {
    // def c2 / mov oPos, c0 / mov oT0, c1 / mov oD0, c2
    const DxsoOutputConstants outputs = analyze({
      0x05000051, 0xa00f0002, 0x3f800000, 0x3f800000, 0x3f800000, 0x3f800000,
      0x02000001, 0xc00f0000, 0xa0e40000,
      0x02000001, 0xe00f0000, 0xa0e40001,
      0x02000001, 0xd00f0000, 0xa0e40002,
      0x0000ffff }, 2);
    require(outputs.valid, "A plain vs_2_0 shader was not analysed.");
    require(output(outputs, DxsoUsage::Position, 0) == registers({ 0 }), "oPos lost its constant.");
    require(output(outputs, DxsoUsage::Texcoord, 0) == registers({ 1 }), "oT0 lost its constant.");
    require(output(outputs, DxsoUsage::Color, 0) == registers({}), "A literal constant from def was counted.");
  }

  // Model 1 has no instruction lengths, writes the address register with mov, and reads relative constants without
  // naming the index.
  void testShaderModel1() {
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 1, 1 };
    // dcl_position v0 / dcl_texcoord v1 / m4x4 oPos, v0, c0 / mov a0.x, v1.x / mov oT0, c20[a0.x]
    const std::vector<uint32_t> code = {
      0x0000001f, 0x80000000, 0x900f0000,
      0x0000001f, 0x80000005, 0x900f0001,
      0x00000014, 0xc00f0000, 0x90e40000, 0xa0e40000,
      0x00000001, 0xb0010000, 0x90000001,
      0x00000001, 0xe00f0000, 0xa0e42014,
      0x0000ffff };

    const DxsoOutputConstants outputs = analyzeOutputConstants(info, DxsoCodeIter(code.data()));
    require(outputs.valid, "A plain vs_1_1 shader was not analysed.");
    require(output(outputs, DxsoUsage::Position, 0) == registers({ 0, 1, 2, 3 }), "vs_1_1: the position lost or gained constants.");
    require((output(outputs, DxsoUsage::Texcoord, 0)[0] & 0xfffffu) == 0, "vs_1_1: a relative read counts registers below its base.");

    const auto rows = [](uint32_t reg) {
      return reg == 3 ? std::array<float, 4> { 0.f, 0.f, 0.f, 1.f } : std::array<float, 4> { 0.5f, 0.5f, 0.5f, 0.5f };
    };
    require(evaluatePositionW(extractPositionW(info, DxsoCodeIter(code.data())), rows, [](uint32_t) { return false; }).fixed,
            "vs_1_1: a w of 1 was not found.");

    const DxsoVertexProgram program = extractVertexProgram(info, DxsoCodeIter(code.data()));
    require(program.valid() && program.relativeFirst == 20 && !program.addressFromConstants, "vs_1_1: the shader was not taken.");
    std::vector<std::array<float, 4>> constants(256, std::array<float, 4> { 0.f, 0.f, 0.f, 0.f });
    for (uint32_t i = 0; i < 4; ++i) {
      constants[i][i] = 2.f;
    }
    constants[22] = { 7.f, 0.f, 0.f, 0.f };
    constants[23] = { 9.f, 0.f, 0.f, 0.f };
    std::array<std::array<float, 4>, DxsoVertexProgram::kInputs> inputs {};
    inputs[0] = { 1.f, 2.f, 3.f, 1.f };
    inputs[1] = { 2.9f, 0.f, 0.f, 0.f };
    std::array<std::array<float, 4>, DxsoVertexProgram::kOutputs> out;
    require(runVertexProgram(program, constants.data(), inputs, out), "vs_1_1: the shader did not run.");
    require(out[0][0] == 2.f && out[0][2] == 6.f && out[0][3] == 2.f, "vs_1_1: the matrix macro is wrong.");
    require(out[5][0] == 7.f, "vs_1_1: the index was not rounded down.");
    // Output oT0 is slot 5, and the position reads its constants by name.
    DxsoOutputReach reached = {};
    DxsoOutputReach expected = {};
    expected[5] = registers({ 22 });
    require(vertexProgramReach(program, inputs, reached) && reached == expected, "vs_1_1: index 2.9 did not reach c22 alone.");

    // expp oT0, v1.x, and rcp r0.x, v1 without a repeated component
    const std::vector<uint32_t> partial = { 0x0000004e, 0xe00f0000, 0x90000001, 0x0000ffff };
    const std::vector<uint32_t> unrepeated = { 0x00000006, 0x80010000, 0x90e40001, 0x0000ffff };
    require(!extractVertexProgram(info, DxsoCodeIter(partial.data())).valid(), "vs_1_1: expp was taken.");
    require(!extractVertexProgram(info, DxsoCodeIter(unrepeated.data())).valid(), "vs_1_1: a scalar read of a whole register was taken.");
  }

  // What the capture change test hashes for texcoord 0 with these constants.
  struct KeptValues {
    std::vector<float> registers;
    DxsoOutputConstants::FoldedValues folded;
    bool operator==(const KeptValues& other) const { return registers == other.registers && folded == other.folded; }
    bool operator!=(const KeptValues& other) const { return !(*this == other); }
  };

  KeptValues keptTexcoord(const DxsoOutputConstants& outputs, const std::map<uint32_t, std::array<float, 4>>& constants,
                          std::initializer_list<uint32_t> replaced = {}) {
    DxsoKeptConstants kept;
    require(outputs.addOutput(DxsoUsage::Texcoord, 0, kept), "Texcoord 0 is missing from the analysis.");
    KeptValues values;
    values.registers.assign(256 * 4, 0.5f);
    for (const auto& [reg, value] : constants) {
      std::copy(value.begin(), value.end(), values.registers.begin() + reg * 4);
    }
    values.folded = outputs.keepConstants(kept, registers(replaced), values.registers.data(), 256);
    return values;
  }

  void testScrolledCoordinate() {
    // mov r0.w, c24.x / mul r1.xy, r0.w, c23 / mul r2.xy, r1, c25.y / mad o1.xy, v1, c26, r2: a coordinate scrolled by
    // scale c24.x × speed c23.xy × time c25.y.
    const std::vector<uint32_t> scroll = withEnd(kSm3, {
      0x02000001, 0x80080000, 0xa0000018,
      0x03000005, 0x80030001, 0x80ff0000, 0xa0e40017,
      0x03000005, 0x80030002, 0x80e40001, 0xa0550019,
      0x04000004, 0xe00f0001, 0x90e40001, 0xa0e4001a, 0x80440002 });
    const DxsoOutputConstants outputs = analyze(scroll, 3);
    require(output(outputs, DxsoUsage::Texcoord, 0) == registers({ 23, 24, 25, 26 }), "A scrolled coordinate lost or gained constants.");

    using Values = std::map<uint32_t, std::array<float, 4>>;
    const Values still = { { 23, { 0.f, 0.f, 0.f, 0.f } }, { 24, { 1.f, 0.f, 0.f, 0.f } }, { 25, { 0.f, 1.f, 0.f, 7.f } }, { 26, { 2.f, 2.f, 0.f, 0.f } } };
    const auto with = [](Values values, uint32_t reg, std::array<float, 4> value) {
      values[reg] = value;
      return values;
    };
    const KeptValues base = keptTexcoord(outputs, still);
    require(base == keptTexcoord(outputs, with(still, 25, { 0.f, 1.f, 0.f, 8.f })), "A component the shader does not read was counted.");
    require(base == keptTexcoord(outputs, with(still, 25, { 0.f, 2.f, 0.f, 7.f })), "Time changed a coordinate with a scroll speed of 0.");
    require(base == keptTexcoord(outputs, with(still, 25, { 0.f, -2.f, 0.f, 7.f })), "A negative time changed a coordinate with a scroll speed of 0.");
    require(base != keptTexcoord(outputs, with(still, 26, { 3.f, 2.f, 0.f, 0.f })), "A changed coordinate scale was not seen.");

    const Values moving = with(still, 23, { 0.25f, 0.f, 0.f, 0.f });
    require(base != keptTexcoord(outputs, moving), "A scroll that starts was not seen.");
    require(keptTexcoord(outputs, moving) != keptTexcoord(outputs, with(moving, 25, { 0.f, 2.f, 0.f, 7.f })), "A scrolling coordinate was not seen.");

    // With the speed replaced by a stand-in, or an infinite speed, the product says nothing about time.
    require(keptTexcoord(outputs, still, { 23 }) != keptTexcoord(outputs, with(still, 25, { 0.f, 2.f, 0.f, 7.f }), { 23 }),
            "Time was dropped through a register that does not hold the draw's value.");
    const Values infinite = with(with(still, 23, { INFINITY, INFINITY, 0.f, 0.f }), 24, { 0.f, 0.f, 0.f, 0.f });
    require(keptTexcoord(outputs, infinite) != keptTexcoord(outputs, with(infinite, 25, { 0.f, 2.f, 0.f, 7.f })),
            "Time was dropped by a product that is not finite.");

    // Under a condition, whole registers count: if b0 / the same code / endif.
    std::vector<uint32_t> branch = kSm3;
    branch.insert(branch.end(), { 0x01000028, 0xe0e40800 });
    branch.insert(branch.end(), scroll.begin() + kSm3.size(), scroll.end() - 1);
    branch.push_back(0x0000002b);
    const DxsoOutputConstants conditional = analyze(withEnd(branch), 3);
    require(conditional.valid && conditional.folds.empty(), "Code under a condition was folded.");
    require(keptTexcoord(conditional, still) != keptTexcoord(conditional, with(still, 25, { 0.f, 2.f, 0.f, 7.f })),
            "Code under a condition lost a constant.");
  }

  // The six dcl tokens of kSm3, for shaders that compute the position differently.
  std::vector<uint32_t> sm3Declarations() {
    return std::vector<uint32_t>(kSm3.begin(), kSm3.begin() + 15);
  }

  // dp4 r1.x .. r1.w, v0, c0 .. c3: the clip position, with the tag matrix in c0 to c3.
  void appendClip(std::vector<uint32_t>& code) {
    code.insert(code.end(), {
      0x03000009, 0x80010001, 0x90e40000, 0xa0e40000,
      0x03000009, 0x80020001, 0x90e40000, 0xa0e40001,
      0x03000009, 0x80040001, 0x90e40000, 0xa0e40002,
      0x03000009, 0x80080001, 0x90e40000, 0xa0e40003 });
  }

  using Constants = std::map<uint32_t, std::array<float, 4>>;

  // A placement with a translation, with rows in registers c0 to c3, and the same placement with columns in registers.
  const Constants kRows = { { 0, { 1.f, 0.f, 0.f, 10.f } }, { 1, { 0.f, 1.f, 0.f, 20.f } }, { 2, { 0.f, 0.f, 1.f, 30.f } }, { 3, { 0.f, 0.f, 0.f, 1.f } } };
  const Constants kColumns = { { 0, { 1.f, 0.f, 0.f, 0.f } }, { 1, { 0.f, 1.f, 0.f, 0.f } }, { 2, { 0.f, 0.f, 1.f, 0.f } }, { 3, { 10.f, 20.f, 30.f, 1.f } } };

  // Evaluates the position's w with the given constants, and 0.5 in every other component.
  DxsoPositionWValue evaluate(const std::vector<uint32_t>& code, const Constants& constants, const Constants& more = {}, bool b0 = false) {
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 0, 3 };
    const DxsoPositionW w = extractPositionW(info, DxsoCodeIter(code.data()));
    return evaluatePositionW(w, [&](uint32_t reg) -> std::array<float, 4> {
      const auto found = constants.find(reg);
      if (found != constants.end()) {
        return found->second;
      }
      const auto other = more.find(reg);
      return other != more.end() ? other->second : std::array<float, 4> { 0.5f, 0.5f, 0.5f, 0.5f };
    }, [&](uint32_t reg) { return reg == 0 && b0; });
  }

  bool hasSignature(const DxsoPositionWValue& value, uint32_t reg, uint32_t component, uint32_t one) {
    return std::find(value.signature.begin(), value.signature.end(), reg * 8 + component * 2 + one) != value.signature.end();
  }

  void testHiddenSetFixed() {
    // A plain dp4 chain reads the w row c3 alone.
    require(evaluate(withEnd(kSm3), kRows).fixed, "A plain dp4 chain was not fixed.");
    require(!evaluate(withEnd(kSm3), kColumns).fixed, "A dp4 chain whose c3 is not (0, 0, 0, 1) was fixed.");

    // m4x4 o0, v0, c0 reads c3 for w.
    std::vector<uint32_t> m4x4 = sm3Declarations();
    m4x4.insert(m4x4.end(), { 0x03000014, 0xe00f0000, 0x90e40000, 0xa0e40000 });
    require(evaluate(withEnd(m4x4), kRows).fixed, "An m4x4 position was not fixed.");

    // mul r0, v0.x, c0 / mad r0, v0.y, c1, r0 / mad r0, v0.z, c2, r0 / mad o0, v0.w, c3, r0 reads c0.w to c3.w.
    std::vector<uint32_t> chain = sm3Declarations();
    chain.insert(chain.end(), {
      0x03000005, 0x800f0000, 0x90000000, 0xa0e40000,
      0x04000004, 0x800f0000, 0x90550000, 0xa0e40001, 0x80e40000,
      0x04000004, 0x800f0000, 0x90aa0000, 0xa0e40002, 0x80e40000,
      0x04000004, 0xe00f0000, 0x90ff0000, 0xa0e40003, 0x80e40000 });
    require(evaluate(withEnd(chain), kColumns).fixed, "A mul and mad chain was not fixed.");
    require(!evaluate(withEnd(chain), kRows).fixed, "A mul and mad chain whose w components are not (0, 0, 0, 1) was fixed.");

    // def c49, 1, 0, 0, 0 / dp4 clip / mov o0.xyz, r1 / mov o0.w, c49.x: w is a literal.
    std::vector<uint32_t> literal = sm3Declarations();
    literal.insert(literal.end(), { 0x05000051, 0xa00f0031, 0x3f800000, 0, 0, 0 });
    appendClip(literal);
    literal.insert(literal.end(), { 0x02000001, 0xe0070000, 0x80e40001, 0x02000001, 0xe0080000, 0xa0000031 });
    require(evaluate(withEnd(literal), kRows).fixed, "A literal w was not fixed.");
  }

  // The memo stands in for the evaluation: whatever it knows has to be fixed with the signature it was filled for.
  void requireMemoAgrees(const std::vector<uint32_t>& code, const Constants& base) {
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 0, 3 };
    const DxsoPositionW w = extractPositionW(info, DxsoCodeIter(code.data()));
    PositionWMemo memo(w);
    std::mt19937 random(11);
    const std::array<float, 6> values = { 0.f, 1.f, -0.f, 0.5f, -3.f, std::numeric_limits<float>::quiet_NaN() };
    std::vector<uint32_t> signature;
    uint32_t remembered = 0;
    uint32_t known = 0;
    for (uint32_t draw = 0; draw < 2000; ++draw) {
      Constants constants = base;
      for (uint32_t i = 0; i < draw % 4; ++i) {
        auto entry = constants.begin();
        std::advance(entry, random() % constants.size());
        entry->second[random() % 4] = values[random() % values.size()];
      }
      const bool b0 = random() % 2 != 0;
      const auto constant = [&](uint32_t reg) -> std::array<float, 4> {
        const auto found = constants.find(reg);
        return found != constants.end() ? found->second : std::array<float, 4> { 0.5f, 0.5f, 0.5f, 0.5f };
      };
      const auto boolConstant = [&](uint32_t reg) { return reg == 0 && b0; };
      const DxsoPositionWValue value = evaluatePositionW(w, constant, boolConstant);
      if (memo.knows(constant, boolConstant)) {
        ++known;
        require(value.fixed && value.signature == signature, "The memo knew a draw whose answer differs.");
      } else if (value.fixed && (remembered == 0 || value.signature == signature)) {
        signature = value.signature;
        memo.remember();
        ++remembered;
        require(memo.knows(constant, boolConstant), "The memo did not know the draw it was filled with.");
      }
      std::vector<uint32_t> listed;
      std::vector<uint32_t> kept;
      require(positionWInputs(w, constant, boolConstant, listed) == memo.inputs(constant, boolConstant, kept) && listed == kept,
              "The memo listed other inputs.");
    }
    require(remembered == 0 || known > remembered, "The memo hardly ever knew a draw.");
  }

  void testMemo() {
    // The dp4 chain, the matrix macro and the mul and mad chain of testHiddenSetFixed.
    requireMemoAgrees(withEnd(kSm3), kRows);
    std::vector<uint32_t> m4x4 = sm3Declarations();
    m4x4.insert(m4x4.end(), { 0x03000014, 0xe00f0000, 0x90e40000, 0xa0e40000 });
    requireMemoAgrees(withEnd(m4x4), kRows);
    std::vector<uint32_t> chain = sm3Declarations();
    chain.insert(chain.end(), {
      0x03000005, 0x800f0000, 0x90000000, 0xa0e40000,
      0x04000004, 0x800f0000, 0x90550000, 0xa0e40001, 0x80e40000,
      0x04000004, 0x800f0000, 0x90aa0000, 0xa0e40002, 0x80e40000,
      0x04000004, 0xe00f0000, 0x90ff0000, 0xa0e40003, 0x80e40000 });
    requireMemoAgrees(withEnd(chain), kColumns);

    // A static if whose branches write the position from other constants: if b0 / dp4 chain / else / mov o0, c20 / endif.
    std::vector<uint32_t> branch = sm3Declarations();
    branch.insert(branch.end(), { 0x01000028, 0xe0e40800 });
    branch.insert(branch.end(), kSm3.begin() + 15, kSm3.begin() + 31);
    branch.insert(branch.end(), { 0x0000002a, 0x02000001, 0xe00f0000, 0xa0e40014, 0x0000002b });
    Constants both = kRows;
    both[20] = { 0.f, 0.f, 0.f, 1.f };
    requireMemoAgrees(withEnd(branch), both);
  }

  // A world matrix in c8 to c10 or c11, then the tag matrix: dp4 r0.x, v0, c8 / dp4 r0.y, v0, c9 / dp4 r0.z, v0, c10,
  // then worldW, then dp4 o0.x .. o0.w, r0, c0 .. c3.
  std::vector<uint32_t> worldThenTag(std::initializer_list<uint32_t> worldW) {
    std::vector<uint32_t> code = sm3Declarations();
    code.insert(code.end(), { 0x05000051, 0xa00f0031, 0x3f800000, 0, 0, 0 });
    code.insert(code.end(), {
      0x03000009, 0x80010000, 0x90e40000, 0xa0e40008,
      0x03000009, 0x80020000, 0x90e40000, 0xa0e40009,
      0x03000009, 0x80040000, 0x90e40000, 0xa0e4000a });
    code.insert(code.end(), worldW);
    code.insert(code.end(), {
      0x03000009, 0xe0010000, 0x80e40000, 0xa0e40000,
      0x03000009, 0xe0020000, 0x80e40000, 0xa0e40001,
      0x03000009, 0xe0040000, 0x80e40000, 0xa0e40002,
      0x03000009, 0xe0080000, 0x80e40000, 0xa0e40003 });
    return withEnd(code);
  }

  void testZeroEntriesDropFactors() {
    // world.w from def 1.0: the tag row's zeros drop world.xyz and the world matrix with them.
    const Constants world = { { 8, { 0.3f, 0.6f, 0.2f, 5.f } }, { 9, { 0.1f, 0.7f, 0.4f, 6.f } }, { 10, { 0.9f, 0.2f, 0.3f, 7.f } } };
    const DxsoPositionWValue literal = evaluate(worldThenTag({ 0x02000001, 0x80080000, 0xa0000031 }), kRows, world);
    require(literal.fixed, "A world matrix followed by the tag matrix, with world w a literal, was not fixed.");
    require(!hasSignature(literal, 8, 0, 0) && hasSignature(literal, 3, 3, 1) && hasSignature(literal, 3, 0, 0),
            "The signature kept a dropped factor's constant or lost the tag row.");

    // world.w from dp4 r0.w, v0, c11: fixed only while c11 holds (0, 0, 0, 1) in this draw.
    const std::initializer_list<uint32_t> constantRow = { 0x03000009, 0x80080000, 0x90e40000, 0xa0e4000b };
    Constants unitRow = world;
    unitRow[11] = { 0.f, 0.f, 0.f, 1.f };
    const DxsoPositionWValue unit = evaluate(worldThenTag(constantRow), kRows, unitRow);
    require(unit.fixed && hasSignature(unit, 11, 3, 1) && hasSignature(unit, 11, 2, 0), "A world w row of (0, 0, 0, 1) was not fixed with its values.");
    Constants otherRow = world;
    otherRow[11] = { 0.f, 0.f, 0.25f, 1.f };
    require(!evaluate(worldThenTag(constantRow), kRows, otherRow).fixed, "A world w row that is not (0, 0, 0, 1) was fixed.");
  }

  void testStaticBranches() {
    // if b0 / dp4 o0, v0, c0 .. c3 / else / mov o0, c20 / endif.
    std::vector<uint32_t> code = sm3Declarations();
    code.push_back(0x01000028);
    code.push_back(0xe0e40800);
    code.insert(code.end(), kSm3.begin() + 15, kSm3.begin() + 31);
    code.insert(code.end(), { 0x0000002a, 0x02000001, 0xe00f0000, 0xa0e40014, 0x0000002b });
    const DxsoPositionWValue taken = evaluate(withEnd(code), kRows, {}, true);
    require(taken.fixed && std::find(taken.signature.begin(), taken.signature.end(), kDxsoBoolSignature + 1) != taken.signature.end(),
            "A static if whose taken branch places the vertex was not fixed with its bool in the signature.");
    require(!evaluate(withEnd(code), kRows, {}, false).fixed, "A static if whose taken branch reads a changing constant was fixed.");
  }

  void testHiddenSetMayChange() {
    // A region cut: add r0, -r1, c13.xxyz / mov r2, v1 / slt r2.w, c12.y, r2.w / mad o0, r2.w, r0, r1.
    std::vector<uint32_t> region = sm3Declarations();
    appendClip(region);
    region.insert(region.end(), {
      0x03000002, 0x800f0000, 0x81e40001, 0xa090000d,
      0x02000001, 0x800f0002, 0x90e40001,
      0x0300000c, 0x80080002, 0xa055000c, 0x80ff0002,
      0x04000004, 0xe00f0000, 0x80ff0002, 0x80e40000, 0x80e40001 });
    require(!evaluate(withEnd(region), kRows).fixed, "A region cut was fixed.");

    // A distance fade: def c49, 1, 0, 0, 0 / add r3.x, v0.x, -c47.x / slt r2.w, r3.x, c48.x / add r2.w, -r2.w, c49.x /
    // mul o0, r1, r2.w.
    std::vector<uint32_t> fade = sm3Declarations();
    fade.insert(fade.end(), { 0x05000051, 0xa00f0031, 0x3f800000, 0, 0, 0 });
    appendClip(fade);
    fade.insert(fade.end(), {
      0x03000002, 0x80010003, 0x90000000, 0xa100002f,
      0x0300000c, 0x80080002, 0x80000003, 0xa0000030,
      0x03000002, 0x80080002, 0x81ff0002, 0xa0000031,
      0x03000005, 0xe00f0000, 0x80e40001, 0x80ff0002 });
    const DxsoPositionWValue faded = evaluate(withEnd(fade), kRows);
    require(!faded.fixed && faded.reason.find("c47") != std::string::npos, "A distance fade was fixed, or its reason lost the camera constant.");

    // An instruction the evaluation does not know: dsx r2, v0 / mul o0, r1, r2.x.
    std::vector<uint32_t> unknown = sm3Declarations();
    appendClip(unknown);
    unknown.insert(unknown.end(), { 0x0200005b, 0x800f0002, 0x90e40000, 0x03000005, 0xe00f0000, 0x80e40001, 0x80000002 });
    const DxsoPositionWValue unfollowed = evaluate(withEnd(unknown), kRows);
    require(!unfollowed.fixed && unfollowed.reason.find("does not follow") != std::string::npos, "A w through an unknown instruction was fixed.");

    // A dynamic if on the predicate register: if p0.x / endif / dp4 chain.
    std::vector<uint32_t> predicate = sm3Declarations();
    predicate.insert(predicate.end(), { 0x01000028, 0xb0001000, 0x0000002b });
    predicate.insert(predicate.end(), kSm3.begin() + 15, kSm3.begin() + 31);
    const DxsoPositionWValue dynamicIf = evaluate(withEnd(predicate), kRows);
    require(!dynamicIf.fixed && dynamicIf.reason.find("predicate") != std::string::npos, "A position after a dynamic if was fixed.");

    // Flow control before the position: rep i0 / endrep / dp4 chain.
    std::vector<uint32_t> loop = sm3Declarations();
    loop.insert(loop.end(), { 0x01000026, 0xf0e40000, 0x00000027 });
    loop.insert(loop.end(), kSm3.begin() + 15, kSm3.begin() + 31);
    const DxsoPositionWValue looped = evaluate(withEnd(loop), kRows);
    require(!looped.fixed && looped.reason.find("flow control") != std::string::npos, "A position after a loop was fixed.");

    // A shader that could not be analysed.
    require(!evaluatePositionW(DxsoPositionW(), [](uint32_t) { return std::array<float, 4> {}; }, [](uint32_t) { return false; }).fixed,
            "A shader that was not analysed was fixed.");
  }

  // positionWInputs with the given constants, and 0.5 in every other component.
  bool wInputs(const std::vector<uint32_t>& code, const Constants& constants, std::vector<uint32_t>& out, bool b0 = false) {
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 0, 3 };
    const DxsoPositionW w = extractPositionW(info, DxsoCodeIter(code.data()));
    return positionWInputs(w, [&](uint32_t reg) -> std::array<float, 4> {
      const auto found = constants.find(reg);
      return found != constants.end() ? found->second : std::array<float, 4> { 0.5f, 0.5f, 0.5f, 0.5f };
    }, [&](uint32_t reg) { return reg == 0 && b0; }, out);
  }

  void testHiddenSetInputs() {
    // The region cut of testHiddenSetMayChange: w reads the tag matrix c0 to c3, the region's c12 and c13.
    std::vector<uint32_t> region = sm3Declarations();
    appendClip(region);
    region.insert(region.end(), {
      0x03000002, 0x800f0000, 0x81e40001, 0xa090000d,
      0x02000001, 0x800f0002, 0x90e40001,
      0x0300000c, 0x80080002, 0xa055000c, 0x80ff0002,
      0x04000004, 0xe00f0000, 0x80ff0002, 0x80e40000, 0x80e40001 });
    const std::vector<uint32_t> code = withEnd(region);
    std::vector<uint32_t> base;
    require(wInputs(code, kRows, base), "The region cut's w inputs were not listed.");
    // Float entries are a register and its four components.
    std::vector<uint32_t> registers;
    for (size_t i = 0; i + 4 < base.size(); i += 5) {
      registers.push_back(base[i]);
    }
    require(base.size() % 5 == 0 && std::is_sorted(registers.begin(), registers.end()) &&
            std::find(registers.begin(), registers.end(), 3) != registers.end() &&
            std::find(registers.begin(), registers.end(), 12) != registers.end() &&
            std::find(registers.begin(), registers.end(), 13) != registers.end(),
            "The region cut's w inputs lack the tag matrix's w row, c12 or c13, or are not in register order.");

    // The same draw again, and a draw that changes only a constant w does not read, hide the same vertices.
    std::vector<uint32_t> again;
    Constants unread = kRows;
    unread[40] = { 9.f, 9.f, 9.f, 9.f };
    require(wInputs(code, unread, again) && again == base, "A constant w does not read changed its inputs.");

    // A moved region, or another tag matrix, may hide other vertices.
    Constants moved = kRows;
    moved[12] = { 0.5f, 0.75f, 0.5f, 0.5f };
    std::vector<uint32_t> other;
    require(wInputs(code, moved, other) && other != base, "A moved region kept the same inputs.");
    Constants placed = kRows;
    placed[3] = { 0.f, 0.f, 0.f, 2.f };
    require(wInputs(code, placed, other) && other != base, "Another tag matrix kept the same inputs.");

    // A static if lists its bool constant and its value.
    std::vector<uint32_t> branch = sm3Declarations();
    branch.push_back(0x01000028);
    branch.push_back(0xe0e40800);
    branch.insert(branch.end(), kSm3.begin() + 15, kSm3.begin() + 31);
    branch.insert(branch.end(), { 0x0000002a, 0x02000001, 0xe00f0000, 0xa0e40014, 0x0000002b });
    std::vector<uint32_t> off;
    std::vector<uint32_t> on;
    require(wInputs(withEnd(branch), kRows, off, false) && wInputs(withEnd(branch), kRows, on, true) && off != on &&
            std::find(on.begin(), on.end(), kDxsoBoolSignature) != on.end(), "A static if's bool constant was not listed with its value.");

    // A loop before the position, and a shader that was not analysed, have no list.
    std::vector<uint32_t> loop = sm3Declarations();
    loop.insert(loop.end(), { 0x01000026, 0xf0e40000, 0x00000027 });
    loop.insert(loop.end(), kSm3.begin() + 15, kSm3.begin() + 31);
    require(!wInputs(withEnd(loop), kRows, other), "A position after a loop had a list of w inputs.");
    require(!positionWInputs(DxsoPositionW(), [](uint32_t) { return std::array<float, 4> {}; }, [](uint32_t) { return false; }, other),
            "A shader that was not analysed had a list of w inputs.");
  }
}

namespace {
  using namespace dxvk;

  DxsoVertexProgram program(const std::vector<uint32_t>& code) {
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 0, 3 };
    return extractVertexProgram(info, DxsoCodeIter(code.data()));
  }

  void testVertexProgram() {
    // vs_3_0: dcl_position v0, dcl_normal v1, dcl_position o0, dcl_color o1,
    //   rcp r0.w, v0.w / mul r1.xyz, r0.w, v0 / mov o0, r1 / mad o1.xyz, v1.w, c17, r1
    // A packed position divided by its w, and the lamp colour added in proportion to the normal's w.
    const std::vector<uint32_t> code = withEnd({
      0x0200001f, 0x80000000, 0x900f0000,
      0x0200001f, 0x80000003, 0x900f0001,
      0x0200001f, 0x80000000, 0xe00f0000,
      0x0200001f, 0x8000000a, 0xe00f0001,
      0x02000006, 0x80080000, 0x90ff0000,
      0x03000005, 0x80070001, 0x80ff0000, 0x90e40000,
      0x02000001, 0xe00f0000, 0x80e40001,
      0x04000004, 0xe0070001, 0x90ff0001, 0xa0e40011, 0x80e40001,
    });
    const DxsoVertexProgram vertex = program(code);
    require(vertex.valid() && vertex.inputs.size() == 2 && vertex.positionSlot == 5, "A straight-line shader was not taken.");
    std::vector<std::array<float, 4>> constants(256, std::array<float, 4> { 0.f, 0.f, 0.f, 0.f });
    constants[17] = { 2.f, 1.95f, 1.7f, 1.f };
    std::array<std::array<float, 4>, DxsoVertexProgram::kInputs> inputs {};
    inputs[0] = { 100.f, 200.f, -300.f, 100.f };
    inputs[1] = { 0.f, 0.f, 1.f, 0.5f };
    std::array<std::array<float, 4>, DxsoVertexProgram::kOutputs> lit;
    require(runVertexProgram(vertex, constants.data(), inputs, lit), "The shader did not run.");
    require(lit[5][0] == 1.f && lit[5][1] == 2.f && lit[5][2] == -3.f, "The position was not divided by its w.");
    constants[17] = { 0.f, 0.f, 0.f, 0.f };
    std::array<std::array<float, 4>, DxsoVertexProgram::kOutputs> dark;
    require(runVertexProgram(vertex, constants.data(), inputs, dark), "The shader did not run without the lamp colour.");
    require(std::abs(lit[6][0] - dark[6][0] - 1.f) < 1e-6f && std::abs(lit[6][2] - dark[6][2] - 0.85f) < 1e-6f,
            "The colour output does not differ by the mask times the lamp colour.");

    // def c29, 2, -1, 1, 0 / mad r0, c29.x, v1, c29.y: literals take part.
    const DxsoVertexProgram literal = program(withEnd({
      0x0200001f, 0x80000003, 0x900f0001,
      0x0200001f, 0x8000000a, 0xe00f0001,
      0x05000051, 0xa00f001d, 0x40000000, 0xbf800000, 0x3f800000, 0x00000000,
      0x04000004, 0xe00f0001, 0xa000001d, 0x90e40001, 0xa055001d,
    }));
    require(literal.valid(), "A shader with a literal was not taken.");
    require(runVertexProgram(literal, constants.data(), inputs, lit) && lit[6][2] == 1.f && lit[6][3] == 0.f,
            "A literal was misread.");

    // rep i0 is flow control, which the evaluator does not run.
    const DxsoVertexProgram loop = program(withEnd({ 0x01000026, 0xf0e40000, 0x00000027 }));
    require(!loop.valid(), "A shader with flow control was taken.");
    require(!vertexProgramAtFarPlane(loop), "A shader that cannot run was put on the far plane.");

    // mova a0.x, v1.x / mov o1, c20[a0.x]: each vertex picks its own register, as a bone palette does.
    require(vertex.relativeFirst == UINT32_MAX, "A shader without relative reads reported one.");
    const DxsoVertexProgram indexed = program(withEnd(kSm3, {
      0x0200002e, 0xb0010000, 0x90000001,
      0x02000001, 0xe00f0001, 0xa0e42014, 0xb0000000 }));
    require(indexed.valid() && indexed.relativeFirst == 20, "A relative read's first register was not recorded.");
    constants[20] = { 1.f, 0.f, 0.f, 0.f };
    constants[23] = { 2.f, 0.f, 0.f, 0.f };
    std::array<std::array<float, 4>, DxsoVertexProgram::kOutputs> picked;
    inputs[1] = { 0.f, 0.f, 0.f, 0.f };
    require(runVertexProgram(indexed, constants.data(), inputs, picked) && picked[6][0] == 1.f, "Index 0 did not read c20.");
    inputs[1] = { 3.f, 0.f, 0.f, 0.f };
    require(runVertexProgram(indexed, constants.data(), inputs, picked) && picked[6][0] == 2.f, "Index 3 did not read c23.");

    // The registers the relative read reaches follow from the vertex alone.
    require(!indexed.addressFromConstants, "An index taken from a vertex was taken for one taken from a constant.");
    // Output o1 is slot 6, and no other output reads a constant.
    const auto onlySlot6 = [](const DxsoOutputReach& reach, const DxsoConstantMask& expected) {
      DxsoOutputReach all = {};
      all[6] = expected;
      return reach == all;
    };
    DxsoOutputReach reached = {};
    require(vertexProgramReach(indexed, inputs, reached) && onlySlot6(reached, registers({ 23 })), "Index 3 did not reach c23 alone.");
    inputs[1] = { 1.f, 0.f, 0.f, 0.f };
    require(vertexProgramReach(indexed, inputs, reached) && onlySlot6(reached, registers({ 21, 23 })), "The reach of two vertices was not added up.");
    inputs[1] = { 300.f, 0.f, 0.f, 0.f };
    require(!vertexProgramReach(indexed, inputs, reached), "A read past c255 was taken.");

    // mova a0.x, c5.x / mov o1, c20[a0.x]: the index comes from a constant, so the vertices do not tell the reach.
    const DxsoVertexProgram fromConstant = program(withEnd(kSm3, {
      0x0200002e, 0xb0010000, 0xa0000005,
      0x02000001, 0xe00f0001, 0xa0e42014, 0xb0000000 }));
    require(fromConstant.valid() && fromConstant.addressFromConstants, "An index taken from a constant was not found.");
    require(!vertexProgramReach(fromConstant, inputs, reached), "The reach of an index taken from a constant was given.");

    // A register that held a constant's value is reused for the index, as a compiler does when it runs short:
    // def c29, 3, 0, 0, 0 / mov r0, c5 / mul r0.w, v1.x, c29.x / mova a0.x, r0.w / mov o1, c20[a0.x].
    const DxsoVertexProgram reused = program(withEnd(kSm3, {
      0x05000051, 0xa00f001d, 0x40400000, 0x00000000, 0x00000000, 0x00000000,
      0x02000001, 0x800f0000, 0xa0e40005,
      0x03000005, 0x80080000, 0x90000001, 0xa000001d,
      0x0200002e, 0xb0010000, 0x80ff0000,
      0x02000001, 0xe00f0001, 0xa0e42014, 0xb0000000 }));
    require(reused.valid() && !reused.addressFromConstants, "An index in a register that held a constant before was taken for a constant.");
    reached = {};
    inputs[1] = { 2.f, 0.f, 0.f, 0.f };
    require(vertexProgramReach(reused, inputs, reached) && onlySlot6(reached, registers({ 26 })), "Index 2 times 3 did not reach c26 alone.");

    // The same code with mova a0.x, r0.x: that component still holds c5's value.
    const DxsoVertexProgram kept = program(withEnd(kSm3, {
      0x05000051, 0xa00f001d, 0x40400000, 0x00000000, 0x00000000, 0x00000000,
      0x02000001, 0x800f0000, 0xa0e40005,
      0x03000005, 0x80080000, 0x90000001, 0xa000001d,
      0x0200002e, 0xb0010000, 0x80000000,
      0x02000001, 0xe00f0001, 0xa0e42014, 0xb0000000 }));
    require(kept.valid() && kept.addressFromConstants, "A component that keeps a constant's value was not found.");

    // mov r0.x, c5 / mov r0.yzw, v1 / dp3 r1.w, r0, v1 / mova a0.x, r1.w: dp3 reads r0.x whatever it writes.
    const DxsoVertexProgram dotted = program(withEnd(kSm3, {
      0x02000001, 0x80010000, 0xa0e40005,
      0x02000001, 0x800e0000, 0x90e40001,
      0x03000008, 0x80080001, 0x80e40000, 0x90e40001,
      0x0200002e, 0xb0010000, 0x80ff0001,
      0x02000001, 0xe00f0001, 0xa0e42014, 0xb0000000 }));
    require(dotted.valid() && dotted.addressFromConstants, "A constant that reaches the index through dp3 was not found.");

    // Two outputs of one shader: a place from the table at c0 and a colour from the table at c40, plus a tint c60 by
    // name. def c2, 1, 1, 1, 1 lies inside the first table and is never the application's value.
    // mova a0.x, v1.x / mov r0, c0[a0.x] / mul r1.xyz, c60, r0.w / mov o0, r0 / mad o1, c40[a0.x], r1, c61.
    const DxsoVertexProgram placed = program(withEnd({
      0x05000051, 0xa00f0002, 0x3f800000, 0x3f800000, 0x3f800000, 0x3f800000,
      0x0200001f, 0x80000000, 0xe00f0000,
      0x0200001f, 0x8000000a, 0xe00f0001,
      0x0200002e, 0xb0010000, 0x90000001,
      0x03000001, 0x800f0000, 0xa0e42000, 0xb0000000,
      0x03000005, 0x80070001, 0xa0e4003c, 0x80ff0000,
      0x02000001, 0xe00f0000, 0x80e40000,
      0x05000004, 0xe0070001, 0xa0e42028, 0xb0000000, 0x80e40001, 0xa0e4003d }));
    require(placed.valid() && !placed.addressFromConstants, "A shader that places copies was not taken.");
    reached = {};
    for (const float copy : { 1.f, 2.f, 3.f }) {
      inputs[1] = { copy, 0.f, 0.f, 0.f };
      require(vertexProgramReach(placed, inputs, reached), "A copy's reach was not found.");
    }
    require(reached[5] == registers({ 1, 3 }), "The place does not read its own table alone, or took the literal c2.");
    require(reached[6] == registers({ 1, 3, 41, 42, 43 }), "The colour does not read both tables.");
    DxsoKeptConstants place;
    addOutputReads(placed, 5, reached, place);
    DxsoKeptConstants colour;
    addOutputReads(placed, 6, reached, colour);
    const auto components = [](const DxsoKeptConstants& kept, uint32_t reg) {
      return uint32_t(kept.components[reg / 16] >> ((reg % 16) * 4)) & 0xFu;
    };
    require(components(place, 1) == 0xF && components(place, 2) == 0 && components(place, 4) == 0 && components(place, 41) == 0 &&
            components(place, 60) == 0 && components(place, 61) == 0, "The place depends on a constant that does not reach it.");
    require(components(colour, 60) == 0x7 && components(colour, 61) == 0x7 && components(colour, 42) == 0xF && components(colour, 44) == 0,
            "The colour does not take the tint's three components and its own copies alone.");
  }

  // Programs of random instructions, each run vertex by vertex and as one batch.
  void testBatch() {
    using Batch = DxsoVertexBatch;
    const std::vector<DxsoOpcode> opcodes = {
      DxsoOpcode::Mov, DxsoOpcode::Add, DxsoOpcode::Sub, DxsoOpcode::Mad, DxsoOpcode::Mul, DxsoOpcode::Rcp, DxsoOpcode::Rsq,
      DxsoOpcode::Dp3, DxsoOpcode::Dp4, DxsoOpcode::Min, DxsoOpcode::Max, DxsoOpcode::Slt, DxsoOpcode::Sge, DxsoOpcode::Exp,
      DxsoOpcode::Log, DxsoOpcode::ExpP, DxsoOpcode::LogP, DxsoOpcode::Lrp, DxsoOpcode::Frc, DxsoOpcode::M4x4, DxsoOpcode::M4x3,
      DxsoOpcode::M3x4, DxsoOpcode::M3x3, DxsoOpcode::M3x2, DxsoOpcode::Pow, DxsoOpcode::Crs, DxsoOpcode::Sgn, DxsoOpcode::Abs,
      DxsoOpcode::Nrm, DxsoOpcode::SinCos, DxsoOpcode::Lit, DxsoOpcode::Dst, DxsoOpcode::Mova, DxsoOpcode::Mova };
    const std::vector<DxsoRegModifier> modifiers = {
      DxsoRegModifier::None, DxsoRegModifier::None, DxsoRegModifier::None, DxsoRegModifier::Neg, DxsoRegModifier::Bias,
      DxsoRegModifier::BiasNeg, DxsoRegModifier::Sign, DxsoRegModifier::SignNeg, DxsoRegModifier::Comp, DxsoRegModifier::X2,
      DxsoRegModifier::X2Neg, DxsoRegModifier::Abs, DxsoRegModifier::AbsNeg };
    std::mt19937 random(7);
    const auto below = [&](uint32_t count) { return uint32_t(random() % count); };
    const auto number = [&] { return float(int32_t(below(4001)) - 2000) / 500.f; };
    uint32_t compared = 0;
    uint32_t failed = 0;
    for (uint32_t round = 0; round < 4000; ++round) {
      DxsoVertexProgram program;
      program.majorVersion = 3;
      for (uint32_t i = 0; i < 6; ++i) {
        program.literals.push_back({ below(40), { number(), number(), number(), number() } });
      }
      const uint32_t length = 1 + below(40);
      for (uint32_t i = 0; i < length; ++i) {
        DxsoInstructionContext ctx {};
        ctx.instruction.opcode = opcodes[below(uint32_t(opcodes.size()))];
        ctx.srcCount = 3;
        const bool address = ctx.instruction.opcode == DxsoOpcode::Mova;
        ctx.dst.id = address ? DxsoRegisterId { DxsoRegisterType::Addr, 0 }
                   : below(3) == 0 ? DxsoRegisterId { DxsoRegisterType::Output, below(4) } : DxsoRegisterId { DxsoRegisterType::Temp, below(6) };
        ctx.dst.mask = DxsoRegMask(uint8_t(1 + below(15)));
        ctx.dst.saturate = !address && below(8) == 0;
        ctx.dst.shift = !address && below(8) == 0 ? int8_t(int32_t(below(5)) - 2) : int8_t(0);
        for (uint32_t s = 0; s < 3; ++s) {
          DxsoRegister& src = ctx.src[s];
          const uint32_t kind = below(10);
          src.id = kind < 4 ? DxsoRegisterId { DxsoRegisterType::Temp, below(6) }
                 : kind < 6 ? DxsoRegisterId { DxsoRegisterType::Input, below(4) }
                 : kind < 9 ? DxsoRegisterId { DxsoRegisterType::Const, below(40) } : DxsoRegisterId { DxsoRegisterType::Addr, 0 };
          src.swizzle = DxsoRegSwizzle(uint8_t(below(256)));
          src.modifier = modifiers[below(uint32_t(modifiers.size()))];
          src.hasRelative = src.id.type == DxsoRegisterType::Const && below(4) == 0;
          src.id.num += src.hasRelative ? 20 : 0;
          src.relative.id = { DxsoRegisterType::Addr, 0 };
          src.relative.swizzle = DxsoRegSwizzle(uint8_t(below(256)));
        }
        program.code.push_back(ctx);
      }
      std::vector<std::array<float, 4>> constants(256);
      for (auto& value : constants) {
        value = { number(), number(), number(), number() };
      }
      std::array<std::array<std::array<float, 4>, DxsoVertexProgram::kInputs>, Batch::kVertices> vertices {};
      Batch::Inputs lanes {};
      for (uint32_t v = 0; v < Batch::kVertices; ++v) {
        for (uint32_t reg = 0; reg < 4; ++reg) {
          for (uint32_t c = 0; c < 4; ++c) {
            vertices[v][reg][c] = lanes[reg][c][v] = number();
          }
        }
      }
      const uint32_t slots = 1 + below((1u << DxsoVertexProgram::kOutputs) - 1);
      const Batch batch(program, slots);
      require(batch.valid(), "A straight-line program could not be laid out as a batch.");
      // A matrix macro on v3 reads up to v6.
      for (uint32_t reg = 7; reg < DxsoVertexProgram::kInputs; ++reg) {
        require(((batch.inputs() >> reg) & 1u) == 0, "A batch asks for an input that no instruction reads.");
      }
      Batch::Outputs together;
      const bool ran = batch.run(constants.data(), lanes, together);
      bool each = true;
      for (uint32_t v = 0; v < Batch::kVertices; ++v) {
        std::array<std::array<float, 4>, DxsoVertexProgram::kOutputs> alone;
        if (!runVertexProgram(program, constants.data(), vertices[v], alone, true)) {
          each = false;
          continue;
        }
        for (uint32_t slot = 0; ran && slot < alone.size(); ++slot) {
          for (uint32_t c = 0; ((slots >> slot) & 1u) != 0 && c < 4; ++c) {
            const float x = alone[slot][c];
            const float y = together[slot][c][v];
            require(x == y || (std::isnan(x) && std::isnan(y)), "A batch and a single vertex have different results.");
            ++compared;
          }
        }
      }
      // A batch leaves out instructions no wanted output needs, so it can only run where a single vertex does not.
      require(ran || !each, "A batch did not run although each of its vertices does.");
      failed += ran ? 0 : 1;
    }
    require(compared > 100000 && failed < 2000, "Too few random programs ran.");
    require(!Batch(program(withEnd({ 0x01000026, 0xf0e40000, 0x00000027 })), 1).valid(), "A shader with flow control was taken.");
  }

  void testLighting() {
    // lit o1, c3, and dst o1, c3, c4.
    const DxsoVertexProgram lit = program(withEnd(kSm3, { 0x02000010, 0xe00f0001, 0xa0e40003 }));
    require(lit.valid() && lit.lighting, "A shader with lit was not taken, or not marked.");
    std::vector<std::array<float, 4>> constants(256, std::array<float, 4> { 0.f, 0.f, 0.f, 0.f });
    constants[3] = { 0.5f, 0.25f, 0.f, 2.f };
    constants[4] = { 0.f, 3.f, 0.f, 7.f };
    std::array<std::array<float, 4>, DxsoVertexProgram::kInputs> inputs {};
    std::array<std::array<float, 4>, DxsoVertexProgram::kOutputs> out;
    require(!runVertexProgram(lit, constants.data(), inputs, out), "lit ran for a caller that did not ask for it.");
    require(runVertexProgram(lit, constants.data(), inputs, out, true), "lit did not run.");
    require(out[6][0] == 1.f && out[6][1] == 0.5f && std::abs(out[6][2] - 0.0625f) < 1e-7f && out[6][3] == 1.f, "lit gave a wrong value.");
    constants[3] = { -0.5f, 0.25f, 0.f, 2.f };
    require(runVertexProgram(lit, constants.data(), inputs, out, true) && out[6][1] == 0.f && out[6][2] == 0.f,
            "lit lit a surface that faces away.");
    const DxsoVertexProgram dst = program(withEnd(kSm3, { 0x03000011, 0xe00f0001, 0xa0e40003, 0xa0e40004 }));
    require(dst.valid() && dst.lighting && runVertexProgram(dst, constants.data(), inputs, out, true), "dst did not run.");
    require(out[6][0] == 1.f && out[6][1] == 0.75f && out[6][2] == 0.f && out[6][3] == 7.f, "dst gave a wrong value.");
  }

  void testFarPlane() {
    // dcl_position v0, dcl_position o0 / dp4 r0.x, v0, c0 / dp4 r0.y, v0, c1 / dp4 r0.z, v0, c2 / dp4 r0.w, v0, c3 / mov o0, r0.
    // The last word is r0 read as xyzw, or as xyww.
    const auto transformed = [](uint32_t source) {
      return program(withEnd({
        0x0200001f, 0x80000000, 0x900f0000,
        0x0200001f, 0x80000000, 0xe00f0000,
        0x03000009, 0x80010000, 0x90e40000, 0xa0e40000,
        0x03000009, 0x80020000, 0x90e40000, 0xa0e40001,
        0x03000009, 0x80040000, 0x90e40000, 0xa0e40002,
        0x03000009, 0x80080000, 0x90e40000, 0xa0e40003,
        0x02000001, 0xe00f0000, source,
      }));
    };
    require(transformed(0x80f40000).valid() && vertexProgramAtFarPlane(transformed(0x80f40000)),
            "A position with z = w is not on the far plane.");
    require(transformed(0x80e40000).valid() && !vertexProgramAtFarPlane(transformed(0x80e40000)),
            "An ordinary transform is on the far plane.");
    // def c4 / dcl_position v0, dcl_position o0 / dp4 o0.x, v0, c0 / dp4 o0.y, v0, c1 / dp4 r0.x, v0, c3 / mul o0.zw, r0.x, c4.xyxy.
    const auto scaled = [](uint32_t depth) {
      return program(withEnd({
        0x05000051, 0xa00f0004, depth, 0x3f800000, 0x00000000, 0x00000000,
        0x0200001f, 0x80000000, 0x900f0000,
        0x0200001f, 0x80000000, 0xe00f0000,
        0x03000009, 0xe0010000, 0x90e40000, 0xa0e40000,
        0x03000009, 0xe0020000, 0x90e40000, 0xa0e40001,
        0x03000009, 0x80010000, 0x90e40000, 0xa0e40003,
        0x03000005, 0xe00c0000, 0x80000000, 0xa0440004,
      }));
    };
    // 0.9999 and 0.5.
    require(scaled(0x3f7ff972).valid() && vertexProgramAtFarPlane(scaled(0x3f7ff972)),
            "A position with z = 0.9999 w is not on the far plane.");
    require(scaled(0x3f000000).valid() && !vertexProgramAtFarPlane(scaled(0x3f000000)),
            "A position in the middle of the depth range is on the far plane.");
    // mov o0, v0.w: z = w, but w is the same for every vertex, so it is a screen-space pass.
    require(!vertexProgramAtFarPlane(program(withEnd({
      0x0200001f, 0x80000000, 0x900f0000, 0x0200001f, 0x80000000, 0xe00f0000, 0x02000001, 0xe00f0000, 0x90ff0000,
    }))), "A screen-space pass is on the far plane.");
  }
}

int main() {
  try {
    testOutputsAreSeparate();
    testConditionTaintsWrites();
    testRelativeReadsTakeTheRest();
    testCallsAreNotAnalysed();
    testShaderModel2();
    testShaderModel1();
    testScrolledCoordinate();
    testHiddenSetFixed();
    testZeroEntriesDropFactors();
    testStaticBranches();
    testHiddenSetMayChange();
    testHiddenSetInputs();
    testMemo();
    testVertexProgram();
    testBatch();
    testLighting();
    testFarPlane();
  } catch (const std::exception& e) {
    std::cerr << "test_output_constants failed: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "test_output_constants passed" << std::endl;
  return 0;
}
