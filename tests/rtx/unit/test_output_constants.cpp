#include <iostream>
#include <stdexcept>
#include <vector>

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

  void testBreakInsideBranchTaintsLoop() {
    // rep i0 / if_gt c7.x, c8.x / break / endif / mov o1, c9 / endrep
    const DxsoOutputConstants outputs = analyze(withEnd(kSm3, {
      0x01000026, 0xf0e40000,
      0x02010029, 0xa0000007, 0xa0000008,
      0x0000002c,
      0x0000002b,
      0x02000001, 0xe00f0001, 0xa0e40009,
      0x00000027 }), 3);
    require(output(outputs, DxsoUsage::Texcoord, 0) == registers({ 4, 7, 8, 9 }),
            "A break inside a branch did not add the branch's condition to the loop's writes.");
    require(output(outputs, DxsoUsage::Position, 0) == registers({ 0, 1, 2, 3 }), "A loop's break leaked into an output written before it.");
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
}

int main() {
  try {
    testOutputsAreSeparate();
    testConditionTaintsWrites();
    testBreakInsideBranchTaintsLoop();
    testRelativeReadsTakeTheRest();
    testCallsAreNotAnalysed();
    testShaderModel2();
  } catch (const std::exception& e) {
    std::cerr << "test_output_constants failed: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "test_output_constants passed" << std::endl;
  return 0;
}
