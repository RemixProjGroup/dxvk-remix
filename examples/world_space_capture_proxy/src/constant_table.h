#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Adds a constant table to shader bytecode that has none.
// The table is a comment behind the version token, tagged "CTAB", in which the HLSL compiler keeps the names, types
// and registers of a shader's constants. Remix reads it to find matrices and textures by name.
namespace proxy {

  // The values are those of D3DXREGISTER_SET.
  enum class RegisterSet : uint16_t {
    Bool = 0,
    Int4 = 1,
    Float4 = 2,
    Sampler = 3,
  };

  // The values are those of D3DXPARAMETER_CLASS.
  enum class ParameterClass : uint16_t {
    Scalar = 0,
    Vector = 1,
    MatrixRows = 2,
    // Each register holds one column, which is what HLSL does unless the shader says row_major.
    MatrixColumns = 3,
    Object = 4,
  };

  // The values are those of D3DXPARAMETER_TYPE.
  enum class ParameterType : uint16_t {
    Bool = 1,
    Int = 2,
    Float = 3,
    Sampler = 10,
  };

  struct ShaderConstant {
    std::string name;
    RegisterSet registerSet = RegisterSet::Float4;
    uint16_t firstRegister = 0;
    uint16_t registerCount = 1;
    ParameterClass parameterClass = ParameterClass::Vector;
    ParameterType type = ParameterType::Float;
    uint16_t rows = 1;
    uint16_t columns = 4;
    // The length of an array, 1 for a constant that is not an array.
    uint16_t elements = 1;
  };

  // Returns the length of the bytecode in tokens, with the version and end tokens.
  // Returns 0 if there is no end token within maxTokens.
  size_t getShaderLength(const uint32_t* pCode, size_t maxTokens);

  bool hasConstantTable(const uint32_t* pCode, size_t tokenCount);

  // Returns a copy of the bytecode with a table of these constants behind the version token.
  // Returns an empty vector if the shader is not shader model 2 or 3, already has a table or has no end token,
  // or if the table is too large for a comment.
  std::vector<uint32_t> addConstantTable(const uint32_t* pCode, size_t tokenCount, const std::vector<ShaderConstant>& constants);

}
