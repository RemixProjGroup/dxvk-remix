#pragma once

#include "dxso_decoder.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace dxvk {
  enum class DxsoMathOp : uint8_t {
    Unknown, Literal, Constant, Input, Texture, Add, Mul, Neg, Abs, Min, Max,
    Rcp, Rsq, Exp, Log, Frc, Pow, Sin, Cos, Select
  };

  struct DxsoMathNode {
    DxsoMathOp op = DxsoMathOp::Unknown;
    std::array<uint32_t, 3> args = {};
    float value = 0;
    uint32_t reg = 0;
    uint32_t component = 0;
    bool uniform = false;
  };

  struct DxsoMathDot {
    std::array<uint32_t, 3> a = {}, b = {};
    uint32_t result = 0;
  };

  struct DxsoVertexPointLight {
    std::array<uint32_t, 3> position = {}, color = {}, surfacePosition = {};
    uint32_t inverseRangeSquared = 0;
    uint32_t falloffOffset = 0, falloffSlope = 0, wrapScale = 0, wrapBias = 0;
  };

  struct DxsoShaderMath {
    using Constants = std::function<std::array<float, 4>(uint32_t)>;
    using Inputs = std::function<bool(uint32_t, std::array<float, 4>&)>;
    std::vector<DxsoMathNode> nodes;
    std::vector<DxsoMathDot> dots;
    std::array<uint32_t, 4> color = {}, position = {};
    std::vector<DxsoVertexPointLight> pointLights;
    // Every output register's value, and the declared semantics of the input and output registers as usage << 4 |
    // usage index, or -1 when undeclared. A pixel shader's input is traced to the vertex shader output that feeds it
    // by these.
    std::array<std::array<uint32_t, 4>, 16> outputs = {};
    std::array<int16_t, 16> inputSemantics = { -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1 };
    std::array<int16_t, 16> outputSemantics = { -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1 };
    int positionInput = -1;
    int unlitColorInput = -1;
    int lightColorSemantic = 0;
    bool supported = false;
    bool usesKill = false;

    bool evaluate(uint32_t node, const Constants& constants, float& value, const Inputs& inputs = {}) const;
    bool evaluateMany(const uint32_t* roots, size_t count, const Constants& constants, float* values, const Inputs& inputs = {}) const;
    bool emission(const Constants& constants, std::array<float, 3>& coefficient, int& sampler, std::string& reason) const;
  };

  DxsoShaderMath analyzeShaderMath(const DxsoProgramInfo& info, DxsoCodeIter iter);
}
