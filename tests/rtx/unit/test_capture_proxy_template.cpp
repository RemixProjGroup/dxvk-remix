#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "../../../examples/world_space_capture_proxy/src/constant_table.h"
#include "../../../examples/world_space_capture_proxy/src/shader_names.h"
#include "../../../src/dxso/dxso_ctab.h"

// The proxy template in examples/world_space_capture_proxy writes constant tables that the runtime has to read.

namespace {
  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  // vs_3_0: position = v0 * c0..c3 with one dot product per component.
  const std::vector<uint32_t> kVertexShader = {
    0xfffe0300,
    0x0200001f, 0x80000000, 0x900f0000,
    0x0200001f, 0x80000000, 0xe00f0000,
    0x03000009, 0xe0010000, 0x90e40000, 0xa0e40000,
    0x03000009, 0xe0020000, 0x90e40000, 0xa0e40001,
    0x03000009, 0xe0040000, 0x90e40000, 0xa0e40002,
    0x03000009, 0xe0080000, 0x90e40000, 0xa0e40003,
    0x0000ffff,
  };

  // vs_1_1 with "def c5", whose first number reads as a comment token and whose second reads as the end token.
  const std::vector<uint32_t> kShaderModel1 = {
    0xfffe0101,
    0x00000051, 0xa00f0005, 0x3f7ffffe, 0x0000ffff, 0x00000000, 0x00000000,
    0x00000001, 0xc00f0000, 0x90e40000,
    0x0000ffff,
  };

  const char* const kNames = R"(# A comment.
vs 0123456789abcdef
  float4x4     WorldViewProjection  c0    # Another comment.
  float4x3     World                c4
  float4x3[2]  Bones                c10
  float4       CameraPosition       c20
  float        Time                 c21

ps *
  sampler      DiffuseMap           s2
)";

  proxy::ShaderNames loadNames(const char* text, size_t expectedMessages) {
    std::istringstream file(text);
    proxy::ShaderNames names;
    require(names.load(file).size() == expectedMessages, "The names file gave an unexpected number of messages.");
    return names;
  }

  // Reads the table with the runtime's reader, which starts behind the "CTAB" tag.
  std::vector<dxvk::DxsoCtab::Constant> readTable(const std::vector<uint32_t>& code) {
    require(code.size() > 3 && (code[1] & 0xffff) == 0xfffe, "No comment follows the version token.");
    dxvk::DxsoReader reader(reinterpret_cast<const char*>(code.data() + 3));
    return dxvk::DxsoCtab(reader, (code[1] >> 16) & 0x7fff).m_constantData;
  }

  void checkConstant(const dxvk::DxsoCtab::Constant& constant, const char* name, uint32_t registerSet, uint32_t firstRegister,
                     uint32_t registerCount, bool matrix) {
    require(constant.name == name, "The runtime reads another name.");
    require(constant.registerSet == registerSet, "The runtime reads another register set.");
    require(constant.registerIndex == firstRegister && constant.registerCount == registerCount, "The runtime reads other registers.");
    require(constant.isMatrix() == matrix && (!matrix || constant.transposed), "The runtime reads another matrix layout.");
  }

  void testRuntimeReadsTable() {
    const proxy::ShaderNames names = loadNames(kNames, 0);
    const auto* pConstants = names.find(false, 0x0123456789abcdef);
    require(pConstants != nullptr, "The vertex shader's names were not found.");

    const std::vector<uint32_t> code = proxy::addConstantTable(kVertexShader.data(), kVertexShader.size(), *pConstants);
    const auto constants = readTable(code);
    require(constants.size() == 5, "The runtime reads another number of constants.");
    checkConstant(constants[0], "WorldViewProjection", 2, 0, 4, true);
    checkConstant(constants[1], "World", 2, 4, 3, true);
    checkConstant(constants[2], "Bones", 2, 10, 6, false);
    checkConstant(constants[3], "CameraPosition", 2, 20, 1, false);
    checkConstant(constants[4], "Time", 2, 21, 1, false);

    const size_t instructions = 2 + ((code[1] >> 16) & 0x7fff);
    require(code[0] == kVertexShader[0], "The version token changed.");
    require(std::vector<uint32_t>(code.begin() + instructions, code.end()) ==
            std::vector<uint32_t>(kVertexShader.begin() + 1, kVertexShader.end()), "The instructions changed.");
    require(proxy::getShaderLength(code.data(), code.size()) == code.size(), "The new bytecode has no valid length.");
    require(proxy::hasConstantTable(code.data(), code.size()), "The new table is not recognized.");
    require(proxy::addConstantTable(code.data(), code.size(), *pConstants).empty(), "A second table was added.");
  }

  void testShadersWithoutAnEntry() {
    const proxy::ShaderNames names = loadNames(kNames, 0);
    require(names.find(false, 1) == nullptr, "An unknown vertex shader got names.");
    const auto* pConstants = names.find(true, 1);
    require(pConstants != nullptr && pConstants->size() == 1, "The entry for all other pixel shaders was not used.");

    // ps_3_0 with an end token only.
    const std::vector<uint32_t> pixelShader = { 0xffff0300, 0x0000ffff };
    const auto constants = readTable(proxy::addConstantTable(pixelShader.data(), pixelShader.size(), *pConstants));
    require(constants.size() == 1, "The runtime reads another number of samplers.");
    checkConstant(constants[0], "DiffuseMap", 3, 2, 1, false);
  }

  void testShadersLeftAlone() {
    const std::vector<proxy::ShaderConstant> constants(1);
    require(proxy::getShaderLength(kShaderModel1.data(), kShaderModel1.size()) == kShaderModel1.size(),
            "The numbers of a def were read as tokens.");
    require(proxy::addConstantTable(kShaderModel1.data(), kShaderModel1.size(), constants).empty(),
            "A shader model 1 shader got a table.");
    require(proxy::addConstantTable(kVertexShader.data(), kVertexShader.size() - 1, constants).empty(),
            "A shader without an end token got a table.");
    require(proxy::addConstantTable(kVertexShader.data(), kVertexShader.size(), std::vector<proxy::ShaderConstant>(4000)).empty(),
            "A table that does not fit a comment was added.");
  }

  void testBadLines() {
    const proxy::ShaderNames names = loadNames(R"(float4 Early c0
vs 0123456789abcdef
  float4x4 PastTheEnd c253
  float4x4 LastRegisters c252
  int4 Loop i0
  sampler Wrong c0
  float5 Wrong c0
  float4[0] Wrong c0
  float4 Two Words c0
vs 123
  float4 Orphan c0
gs *
)", 10);
    const auto* pConstants = names.find(false, 0x0123456789abcdef);
    require(pConstants != nullptr && pConstants->size() == 1 && pConstants->front().name == "LastRegisters",
            "A line that cannot be read was not left out.");
  }
}

int main() {
  try {
    testRuntimeReadsTable();
    testShadersWithoutAnEntry();
    testShadersLeftAlone();
    testBadLines();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Capture proxy template tests passed." << std::endl;
  return 0;
}
