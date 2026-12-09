#include "dxso_shader_math.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace dxvk {
  namespace {
    using Op = DxsoMathOp;
    using Vec = std::array<uint32_t, 4>;

    float calculate(Op op, float a, float b, float c) {
      switch (op) {
      case Op::Add: return a + b;
      case Op::Mul: return a * b;
      case Op::Neg: return -a;
      case Op::Abs: return std::abs(a);
      case Op::Min: return std::min(a, b);
      case Op::Max: return std::max(a, b);
      case Op::Rcp: return 1.f / a;
      case Op::Rsq: return 1.f / std::sqrt(std::abs(a));
      case Op::Exp: return std::exp2(a);
      case Op::Log: return std::log2(std::abs(a));
      case Op::Frc: return a - std::floor(a);
      case Op::Pow: return std::pow(std::abs(a), b);
      case Op::Sin: return std::sin(a);
      case Op::Cos: return std::cos(a);
      case Op::Select: return a >= 0 ? b : c;
      default: return std::numeric_limits<float>::quiet_NaN();
      }
    }

    int arity(Op op) {
      switch (op) {
      case Op::Add: case Op::Mul: case Op::Min: case Op::Max: case Op::Pow: return 2;
      case Op::Select: return 3;
      case Op::Neg: case Op::Abs: case Op::Rcp: case Op::Rsq: case Op::Exp: case Op::Log:
      case Op::Frc: case Op::Sin: case Op::Cos: return 1;
      default: return 0;
      }
    }

    bool depends(const DxsoShaderMath& math, uint32_t root, uint32_t target, std::vector<int8_t>& memo) {
      if (root == target) { return true; }
      if (!root || root >= math.nodes.size()) { return false; }
      if (memo[root] >= 0) { return memo[root] != 0; }
      const auto& node = math.nodes[root];
      bool found = false;
      for (int i = 0; i < arity(node.op); ++i) { found |= depends(math, node.args[i], target, memo); }
      memo[root] = found;
      return found;
    }

    // Any input register may hold the surface normal, as in pixel shaders that receive it in a texcoord.
    constexpr int kAnyNormalInput = -2;

    // Matches a light's weight: a clamped linear distance falloff, squared, times a clamped wrapped N.L, with the
    // distance and the light direction taken from a uniform position minus the surface position. Fills everything
    // of the light but its color.
    bool matchLightWeight(const DxsoShaderMath& math, uint32_t weightId, int normalInput, DxsoVertexPointLight& light) {
      const auto uniform = [&](uint32_t n) { return n && math.nodes[n].uniform; };
      const auto literal = [&](uint32_t n, float v) { return math.nodes[n].op == Op::Literal && math.nodes[n].value == v; };
      const auto unclamp = [&](uint32_t n) {
        const auto upper = math.nodes[n];
        if (upper.op != Op::Min) { return 0u; }
        uint32_t lowerId = literal(upper.args[0],1) ? upper.args[1] : literal(upper.args[1],1) ? upper.args[0] : 0;
        const auto lower = math.nodes[lowerId];
        if (lower.op != Op::Max) { return 0u; }
        return literal(lower.args[0],0) ? lower.args[1] : literal(lower.args[1],0) ? lower.args[0] : 0u;
      };
      if (!weightId || weightId >= math.nodes.size()) { return false; }
      const auto weight = math.nodes[weightId];
      if (weight.op != Op::Mul) { return false; }
      uint32_t wrapped = 0, attenuation = 0;
      for (int side = 0; side < 2; ++side) {
        const auto square = math.nodes[weight.args[side]];
        if (square.op == Op::Mul && square.args[0] == square.args[1] && unclamp(square.args[0])) {
          attenuation = unclamp(square.args[0]); wrapped = unclamp(weight.args[1 - side]); break;
        }
      }
      const auto falloff = math.nodes[attenuation];
      const auto wrap = math.nodes[wrapped];
      if (falloff.op != Op::Add || wrap.op != Op::Add) { return false; }
      const auto splitLinear = [&](const DxsoMathNode& sum, uint32_t& offset, uint32_t& slope) {
        bool first = uniform(sum.args[0]);
        offset = sum.args[first ? 0 : 1];
        auto mul = math.nodes[sum.args[first ? 1 : 0]];
        if (!uniform(offset) || mul.op != Op::Mul) { return 0u; }
        bool factor = uniform(mul.args[0]); slope = mul.args[factor ? 0 : 1];
        return uniform(slope) ? mul.args[factor ? 1 : 0] : 0u;
      };
      uint32_t distance = splitLinear(falloff,light.falloffOffset,light.falloffSlope);
      uint32_t diffuse = splitLinear(wrap,light.wrapBias,light.wrapScale);
      const auto distanceNode = math.nodes[distance];
      const auto diffuseNode = math.nodes[diffuse];
      if (distanceNode.op != Op::Mul || diffuseNode.op != Op::Mul) { return false; }
      uint32_t inverseDistance = math.nodes[distanceNode.args[0]].op == Op::Rsq ? distanceNode.args[0] : distanceNode.args[1];
      const auto inverse = math.nodes[inverseDistance];
      if (inverse.op != Op::Rsq) { return false; }
      uint32_t squared = inverse.args[0];
      if (distanceNode.args[0] != squared && distanceNode.args[1] != squared) { return false; }
      if (diffuseNode.args[0] != inverseDistance && diffuseNode.args[1] != inverseDistance) { return false; }
      uint32_t dot = diffuseNode.args[diffuseNode.args[0] == inverseDistance ? 1 : 0];
      std::vector<uint32_t> squares, dotTerms;
      const auto flatten = [&](uint32_t root, std::vector<uint32_t>& result) {
        std::function<void(uint32_t)> visit = [&](uint32_t n) {
          const auto node = math.nodes[n];
          if (node.op == Op::Add && result.size() < 8) { visit(node.args[0]); visit(node.args[1]); }
          else { result.push_back(n); }
        };
        visit(root);
      };
      flatten(squared,squares); flatten(dot,dotTerms);
      if (squares.size() != 3 || dotTerms.size() != 3) { return false; }
      // Memoized per node (0 unknown, 1 true, 2 false), since shared subexpressions would make the walk exponential.
      std::vector<uint8_t> normalOnlyMemo(math.nodes.size(), 0);
      std::function<bool(uint32_t)> normalOnly = [&](uint32_t n) {
        if (uniform(n)) { return true; }
        if (n < normalOnlyMemo.size() && normalOnlyMemo[n]) { return normalOnlyMemo[n] == 1; }
        const auto node = math.nodes[n];
        bool result = true;
        if (node.op == Op::Input) { result = normalInput == kAnyNormalInput || node.reg == uint32_t(normalInput); }
        else if (!arity(node.op)) { result = false; }
        else {
          for (int i = 0; i < arity(node.op); ++i) { if (!normalOnly(node.args[i])) { result = false; break; } }
        }
        if (n < normalOnlyMemo.size()) { normalOnlyMemo[n] = result ? 1 : 2; }
        return result;
      };
      for (uint32_t lane = 0; lane < 3; ++lane) {
        const auto square = math.nodes[squares[lane]];
        if (square.op != Op::Mul || square.args[0] != square.args[1]) { return false; }
        uint32_t delta = square.args[0];
        const auto difference = math.nodes[delta];
        if (difference.op != Op::Add) { return false; }
        bool first = uniform(difference.args[0]);
        light.position[lane] = difference.args[first ? 0 : 1];
        const auto negative = math.nodes[difference.args[first ? 1 : 0]];
        if (!uniform(light.position[lane]) || negative.op != Op::Neg || uniform(negative.args[0])) { return false; }
        light.surfacePosition[lane] = negative.args[0];
        bool matched = false;
        for (auto dotTerm : dotTerms) {
          const auto multiply = math.nodes[dotTerm];
          if (multiply.op != Op::Mul) { continue; }
          uint32_t normal = multiply.args[0] == delta ? multiply.args[1] : multiply.args[1] == delta ? multiply.args[0] : 0;
          if (normal && !uniform(normal) && normalOnly(normal)) { matched = true; break; }
        }
        if (!matched) { return false; }
      }
      return true;
    }

    // Pixel shaders that light per pixel with the same weights multiply each light's weight by one uniform per color
    // channel, as a dot product of the weights with a color row per channel does. The products appear in channel order.
    void findPixelLights(DxsoShaderMath& math) {
      std::unordered_map<uint32_t, std::vector<uint32_t>> coefficients;
      for (uint32_t id = 1; id < math.nodes.size(); ++id) {
        const auto& node = math.nodes[id];
        if (node.op != Op::Mul || node.uniform) { continue; }
        for (int side = 0; side < 2; ++side) {
          const auto& factor = math.nodes[node.args[side]];
          const auto& other = math.nodes[node.args[1 - side]];
          if (factor.op == Op::Constant && !other.uniform && other.op == Op::Mul) {
            coefficients[node.args[1 - side]].push_back(node.args[side]);
            break;
          }
        }
      }
      std::vector<std::pair<uint32_t, DxsoVertexPointLight>> lights;
      for (const auto& [weightId, colors] : coefficients) {
        if (colors.size() != 3 || lights.size() >= 16) { continue; }
        DxsoVertexPointLight light;
        if (!matchLightWeight(math, weightId, kAnyNormalInput, light)) { continue; }
        for (uint32_t lane = 0; lane < 3; ++lane) { light.color[lane] = colors[lane]; }
        lights.emplace_back(weightId, light);
      }
      // Keep the shader's light order, which the weights' node order follows.
      std::sort(lights.begin(), lights.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      for (const auto& entry : lights) { math.pointLights.push_back(entry.second); }
    }

    void findPackedVertexLights(DxsoShaderMath& math, const Vec& color, int normalInput) {
      if (normalInput < 0) { return; }
      const auto uniform = [&](uint32_t n) { return n && math.nodes[n].uniform; };
      const auto product = [&](uint32_t a, uint32_t b) {
        if (!a) { return b; }
        if (math.nodes.size() >= 65536) { return 0u; }
        DxsoMathNode node; node.op = Op::Mul; node.args = { a,b,0 }; node.uniform = true;
        math.nodes.push_back(node);
        return uint32_t(math.nodes.size() - 1);
      };
      std::array<std::unordered_map<uint32_t,uint32_t>,3> terms;
      bool valid = true;
      // The walk follows both arguments of every addition, so a chain that adds a value to itself would double the work
      // per step. It stops at the first invalid term and after a fixed number of visits.
      uint32_t visits = 0;
      for (uint32_t lane = 0; lane < 3; ++lane) {
        std::function<void(uint32_t,uint32_t)> collect = [&](uint32_t id, uint32_t coefficient) {
          if (!valid) { return; }
          if (++visits > 4096) { valid = false; return; }
          if (!id) { valid = false; return; }
          if (uniform(id)) { return; }
          const auto node = math.nodes[id];
          if (node.op == Op::Add) {
            collect(node.args[0],coefficient); collect(node.args[1],coefficient); return;
          }
          if (node.op == Op::Mul && (uniform(node.args[0]) || uniform(node.args[1]))) {
            bool first = uniform(node.args[0]);
            collect(node.args[first ? 1 : 0],product(coefficient,node.args[first ? 0 : 1])); return;
          }
          if (!coefficient || terms[lane].size() >= 16 || !terms[lane].emplace(id,coefficient).second) { valid = false; }
        };
        collect(color[lane],0);
      }
      if (!valid || terms[0].empty() || terms[0].size() != terms[1].size() || terms[0].size() != terms[2].size()) { return; }
      std::vector<DxsoVertexPointLight> lights;
      for (const auto& term : terms[0]) {
        DxsoVertexPointLight light;
        for (uint32_t lane = 0; lane < 3; ++lane) {
          auto found = terms[lane].find(term.first);
          if (found == terms[lane].end()) { return; }
          light.color[lane] = found->second;
        }
        if (!matchLightWeight(math, term.first, normalInput, light)) { return; }
        lights.push_back(light);
      }
      math.pointLights = std::move(lights);
      math.lightColorSemantic = 1;
    }

    void findVertexLights(DxsoShaderMath& math, int colorInput) {
      if (colorInput < 0) { return; }
      const auto uniform = [&](uint32_t n) { return n && math.nodes[n].uniform; };
      const auto unwrapDirection = [&](const std::array<uint32_t, 3>& value, std::array<uint32_t, 3>& delta) {
        uint32_t scale = 0;
        for (int lane = 0; lane < 3; ++lane) {
          const auto& n = math.nodes[value[lane]];
          if (n.op != Op::Mul) { return false; }
          uint32_t factor = math.nodes[n.args[0]].op == Op::Rsq ? n.args[0] : n.args[1];
          if (math.nodes[factor].op != Op::Rsq || (scale && scale != factor)) { return false; }
          scale = factor;
          delta[lane] = n.args[n.args[0] == factor ? 1 : 0];
          if (math.nodes[delta[lane]].op != Op::Add) { return false; }
          const auto& difference = math.nodes[delta[lane]];
          uint32_t varying = uniform(difference.args[0]) ? difference.args[1] : difference.args[0];
          uint32_t constant = difference.args[difference.args[0] == varying ? 1 : 0];
          if (!uniform(constant) || math.nodes[varying].op != Op::Neg) { return false; }
        }
        uint32_t squared = math.nodes[scale].args[0];
        if (math.nodes[squared].op == Op::Max) {
          const auto& clamp = math.nodes[squared];
          squared = uniform(clamp.args[0]) ? clamp.args[1] : clamp.args[0];
        }
        return std::any_of(math.dots.begin(), math.dots.end(), [&](const auto& dot) {
          return dot.result == squared && dot.a == delta && dot.b == delta;
        });
      };
      for (const auto& dot : math.dots) {
        std::array<uint32_t, 3> delta = {};
        if (!unwrapDirection(dot.a, delta) && !unwrapDirection(dot.b, delta)) { continue; }
        DxsoVertexPointLight light;
        bool valid = true;
        for (int lane = 0; lane < 3; ++lane) {
          const auto& n = math.nodes[delta[lane]];
          if (n.op != Op::Add) { valid = false; break; }
          uint32_t constant = uniform(n.args[0]) ? n.args[0] : n.args[1];
          uint32_t varying = n.args[n.args[0] == constant ? 1 : 0];
          if (!uniform(constant) || math.nodes[varying].op != Op::Neg || uniform(math.nodes[varying].args[0])) {
            valid = false; break;
          }
          light.position[lane] = constant;
          light.surfacePosition[lane] = math.nodes[varying].args[0];
        }
        if (!valid) { continue; }
        uint32_t squared = 0;
        for (const auto& distance : math.dots) {
          if (distance.a == delta && distance.b == delta) { squared = distance.result; break; }
        }
        const auto isLiteral = [&](uint32_t n, float value) {
          return math.nodes[n].op == Op::Literal && math.nodes[n].value == value;
        };
        const auto attenuation = [&](uint32_t n) {
          const auto unwrap = [&](uint32_t value, Op op, float bound) {
            const auto& node = math.nodes[value];
            if (node.op != op) { return 0u; }
            return isLiteral(node.args[0],bound) ? node.args[1]
              : isLiteral(node.args[1],bound) ? node.args[0] : 0u;
          };
          uint32_t expression = unwrap(unwrap(n,Op::Min,1.f),Op::Max,0.f);
          const auto& sum = math.nodes[expression];
          if (sum.op != Op::Add) { return false; }
          uint32_t product = isLiteral(sum.args[0],1.f) ? sum.args[1]
            : isLiteral(sum.args[1],1.f) ? sum.args[0] : 0;
          bool negated = math.nodes[product].op == Op::Neg;
          if (negated) { product = math.nodes[product].args[0]; }
          const auto& multiply = math.nodes[product];
          if (multiply.op != Op::Mul) { return false; }
          const auto negativeSquared = [&](uint32_t value) {
            return negated ? value == squared : math.nodes[value].op == Op::Neg && math.nodes[value].args[0] == squared;
          };
          uint32_t candidate = negativeSquared(multiply.args[0]) ? multiply.args[1]
            : negativeSquared(multiply.args[1]) ? multiply.args[0] : 0;
          if (!candidate && !negated) {
            uint32_t other = multiply.args[0] == squared ? multiply.args[1] : multiply.args[1] == squared ? multiply.args[0] : 0;
            if (math.nodes[other].op == Op::Neg) { candidate = math.nodes[other].args[0]; }
          }
          if (!uniform(candidate) || (light.inverseRangeSquared && light.inverseRangeSquared != candidate)) { return false; }
          light.inverseRangeSquared = candidate;
          return true;
        };
        std::vector<int8_t> memo(math.nodes.size(), -1);
        std::array<bool,3> materialColor = {};
        auto contains = [&](uint32_t n) { return depends(math, n, dot.result, memo); };
        std::function<bool(uint32_t, uint32_t, uint32_t&)> coefficient;
        coefficient = [&](uint32_t n, uint32_t lane, uint32_t& output) {
          if (n == dot.result) { output = 0; return true; }
          const auto& node = math.nodes[n];
          if (node.op == Op::Add) {
            bool a = contains(node.args[0]), b = contains(node.args[1]);
            if (a == b) { return false; }
            return coefficient(node.args[a ? 0 : 1], lane, output);
          }
          if (node.op == Op::Min || node.op == Op::Max) {
            bool a = contains(node.args[0]);
            if (!uniform(node.args[a ? 1 : 0])) { return false; }
            return coefficient(node.args[a ? 0 : 1], lane, output);
          }
          if (node.op != Op::Mul) { return false; }
          bool a = contains(node.args[0]), b = contains(node.args[1]);
          if (a == b) { return false; }
          uint32_t other = node.args[a ? 1 : 0];
          if (!coefficient(node.args[a ? 0 : 1], lane, output)) { return false; }
          const auto& factor = math.nodes[other];
          if (factor.op == Op::Input && factor.reg == uint32_t(colorInput) && factor.component == lane) { materialColor[lane] = true; return true; }
          if (uniform(other)) {
            if (output) { return false; }
            output = other;
            return true;
          }
          // The distance attenuation is recovered separately; it is not the light's RGB intensity.
          return attenuation(other);
        };
        for (uint32_t lane = 0; lane < 3; ++lane) {
          valid &= contains(math.color[lane]) && coefficient(math.color[lane], lane, light.color[lane]) && light.color[lane] && materialColor[lane];
        }
        if (valid && light.inverseRangeSquared) { math.pointLights.push_back(light); }
      }
      if (!math.pointLights.empty()) { math.unlitColorInput = colorInput; }
    }
  }

  DxsoShaderMath analyzeShaderMath(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    DxsoShaderMath math;
    math.nodes.emplace_back();
    if (info.majorVersion() < 2 || info.majorVersion() > 3) { return math; }
    std::vector<DxsoInstructionContext> instructions;
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) { instructions.push_back(decoder.getInstructionContext()); }
    std::array<Vec, 256> constants = {};
    std::array<Vec, 16> inputs = {};
    std::array<Vec, DxsoMaxTempRegs> temps = {};
    std::array<Vec, 16> outputs = {};
    std::array<bool, 256> defined = {};
    std::array<int, 16> uvSemantics;
    uvSemantics.fill(-1);
    std::array<bool, 16> texture2D = {};
    int colorOutput = info.type() == DxsoProgramType::PixelShader ? 0 : -1;
    int positionOutput = -1, colorInput = -1, secondaryColorOutput = -1, normalInput = -1;
    const auto append = [&](DxsoMathNode n) {
      if (math.nodes.size() >= 65536) { return 0u; }
      math.nodes.push_back(n);
      return uint32_t(math.nodes.size() - 1);
    };
    const auto literal = [&](float value) { DxsoMathNode n; n.op = Op::Literal; n.value = value; n.uniform = true; return append(n); };
    const auto operation = [&](Op op, uint32_t a, uint32_t b = 0, uint32_t c = 0) {
      if (!a || (arity(op) > 1 && !b) || (arity(op) > 2 && !c)) { return 0u; }
      DxsoMathNode n; n.op = op; n.args = { a,b,c }; n.uniform = true;
      for (int i = 0; i < arity(op); ++i) { n.uniform &= math.nodes[n.args[i]].uniform; }
      return append(n);
    };
    const uint32_t zero = literal(0), one = literal(1);
    for (const auto& ctx : instructions) {
      if (ctx.instruction.opcode == DxsoOpcode::Def && ctx.dst.id.num < 256) {
        defined[ctx.dst.id.num] = true;
        for (int lane = 0; lane < 4; ++lane) { constants[ctx.dst.id.num][lane] = literal(ctx.def.float32[lane]); }
      }
      if (ctx.instruction.opcode == DxsoOpcode::Dcl) {
        if (ctx.dst.id.type == DxsoRegisterType::Sampler && ctx.dst.id.num < 16) {
          texture2D[ctx.dst.id.num] = ctx.dcl.textureType == DxsoTextureType::Texture2D;
        }
        if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dst.id.num < 16) {
          math.inputSemantics[ctx.dst.id.num] = int16_t((uint32_t(ctx.dcl.semantic.usage) << 4) | (ctx.dcl.semantic.usageIndex & 15));
          if (ctx.dcl.semantic.usage == DxsoUsage::Texcoord) { uvSemantics[ctx.dst.id.num] = int(ctx.dcl.semantic.usageIndex); }
          if (ctx.dcl.semantic.usage == DxsoUsage::Color && ctx.dcl.semantic.usageIndex == 0) { colorInput = int(ctx.dst.id.num); }
          if (ctx.dcl.semantic.usage == DxsoUsage::Position && ctx.dcl.semantic.usageIndex == 0) { math.positionInput = int(ctx.dst.id.num); }
          if (ctx.dcl.semantic.usage == DxsoUsage::Normal && ctx.dcl.semantic.usageIndex == 0) { normalInput = int(ctx.dst.id.num); }
        }
        if (ctx.dst.id.type == DxsoRegisterType::Output && ctx.dst.id.num < 16) {
          math.outputSemantics[ctx.dst.id.num] = int16_t((uint32_t(ctx.dcl.semantic.usage) << 4) | (ctx.dcl.semantic.usageIndex & 15));
          if (ctx.dcl.semantic.usage == DxsoUsage::Color && ctx.dcl.semantic.usageIndex == 0) { colorOutput = int(ctx.dst.id.num); }
          if (ctx.dcl.semantic.usage == DxsoUsage::Color && ctx.dcl.semantic.usageIndex == 1) { secondaryColorOutput = int(ctx.dst.id.num); }
          if (ctx.dcl.semantic.usage == DxsoUsage::Position && ctx.dcl.semantic.usageIndex == 0) { positionOutput = int(ctx.dst.id.num); }
        }
      }
    }
    for (uint32_t reg = 0; reg < 16; ++reg) {
      for (uint32_t lane = 0; lane < 4; ++lane) {
        DxsoMathNode n; n.op = Op::Input; n.reg = reg; n.component = lane;
        inputs[reg][lane] = append(n);
      }
    }
    const auto read = [&](const DxsoRegister& reg, uint32_t lane) {
      if (reg.hasRelative) { return 0u; }
      uint32_t result = 0;
      uint32_t component = reg.swizzle[lane];
      if (reg.id.type == DxsoRegisterType::Const && reg.id.num < 256) {
        result = constants[reg.id.num][component];
        if (!result && !defined[reg.id.num]) {
          DxsoMathNode n; n.op = Op::Constant; n.reg = reg.id.num; n.component = component; n.uniform = true;
          result = constants[reg.id.num][component] = append(n);
        }
      }
      if (reg.id.type == DxsoRegisterType::Input && reg.id.num < 16) { result = inputs[reg.id.num][component]; }
      if (reg.id.type == DxsoRegisterType::Temp && reg.id.num < temps.size()) { result = temps[reg.id.num][component]; }
      if (reg.modifier == DxsoRegModifier::Neg) { return operation(Op::Neg, result); }
      if (reg.modifier == DxsoRegModifier::Abs) { return operation(Op::Abs, result); }
      if (reg.modifier == DxsoRegModifier::AbsNeg) { return operation(Op::Neg, operation(Op::Abs, result)); }
      return reg.modifier == DxsoRegModifier::None ? result : 0u;
    };
    const auto dot = [&](const DxsoRegister& a, const DxsoRegister& b, int count) {
      uint32_t result = 0;
      DxsoMathDot record;
      for (int i = 0; i < count; ++i) {
        auto x = read(a, i), y = read(b, i);
        if (i < 3) { record.a[i] = x; record.b[i] = y; }
        uint32_t product = operation(Op::Mul, x, y);
        result = i ? operation(Op::Add, result, product) : product;
      }
      if (count == 3) { record.result = result; math.dots.push_back(record); }
      return result;
    };
    for (const auto& ctx : instructions) {
      auto op = ctx.instruction.opcode;
      if (op == DxsoOpcode::TexKill) { math.usesKill = true; }
      if (ctx.instruction.predicated || ctx.dst.hasRelative) { return math; }
      switch (op) {
      case DxsoOpcode::Call: case DxsoOpcode::CallNz: case DxsoOpcode::Loop: case DxsoOpcode::Ret:
      case DxsoOpcode::EndLoop: case DxsoOpcode::Label: case DxsoOpcode::Rep: case DxsoOpcode::EndRep:
      case DxsoOpcode::If: case DxsoOpcode::Ifc: case DxsoOpcode::Else: case DxsoOpcode::EndIf:
      case DxsoOpcode::Break: case DxsoOpcode::BreakC: case DxsoOpcode::BreakP: return math;
      default: break;
      }
      if (op == DxsoOpcode::Def || op == DxsoOpcode::DefI || op == DxsoOpcode::DefB || op == DxsoOpcode::Dcl ||
          op == DxsoOpcode::Comment || op == DxsoOpcode::Nop || op == DxsoOpcode::End || op == DxsoOpcode::TexKill) { continue; }
      Vec* destination = nullptr;
      if (ctx.dst.id.type == DxsoRegisterType::Temp && ctx.dst.id.num < temps.size()) { destination = &temps[ctx.dst.id.num]; }
      if ((ctx.dst.id.type == DxsoRegisterType::Output || ctx.dst.id.type == DxsoRegisterType::ColorOut ||
           ctx.dst.id.type == DxsoRegisterType::AttributeOut) && ctx.dst.id.num < outputs.size()) { destination = &outputs[ctx.dst.id.num]; }
      if (!destination) { continue; }
      Vec next = *destination;
      uint32_t scalar = 0;
      if (op == DxsoOpcode::Dp3 || op == DxsoOpcode::Dp4) { scalar = dot(ctx.src[0], ctx.src[1], op == DxsoOpcode::Dp3 ? 3 : 4); }
      if (op == DxsoOpcode::Nrm) { scalar = operation(Op::Rsq, dot(ctx.src[0], ctx.src[0], 3)); }
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!ctx.dst.mask[lane]) { continue; }
        // Only the operands this instruction decoded are read. The others hold earlier instructions' operands.
        uint32_t a = ctx.srcCount > 0 ? read(ctx.src[0], lane) : 0;
        uint32_t b = ctx.srcCount > 1 ? read(ctx.src[1], lane) : 0;
        uint32_t c = ctx.srcCount > 2 ? read(ctx.src[2], lane) : 0;
        uint32_t result = 0;
        switch (op) {
        case DxsoOpcode::Mov: result = a; break;
        case DxsoOpcode::Mul: result = operation(Op::Mul, a, b); break;
        case DxsoOpcode::Add: result = operation(Op::Add, a, b); break;
        case DxsoOpcode::Sub: result = operation(Op::Add, a, operation(Op::Neg, b)); break;
        case DxsoOpcode::Mad: result = operation(Op::Add, operation(Op::Mul, a, b), c); break;
        case DxsoOpcode::Lrp: result = operation(Op::Add, operation(Op::Mul, a, b), operation(Op::Mul, operation(Op::Add, one, operation(Op::Neg, a)), c)); break;
        case DxsoOpcode::Dp3: case DxsoOpcode::Dp4: result = scalar; break;
        case DxsoOpcode::Nrm: result = operation(Op::Mul, a, scalar); break;
        case DxsoOpcode::Min: result = operation(Op::Min, a, b); break;
        case DxsoOpcode::Max: result = operation(Op::Max, a, b); break;
        case DxsoOpcode::Pow: result = operation(Op::Pow, read(ctx.src[0], 0), read(ctx.src[1], 0)); break;
        case DxsoOpcode::Rcp: result = operation(Op::Rcp, read(ctx.src[0], 0)); break;
        case DxsoOpcode::Rsq: result = operation(Op::Rsq, read(ctx.src[0], 0)); break;
        case DxsoOpcode::Exp: result = operation(Op::Exp, read(ctx.src[0], 0)); break;
        case DxsoOpcode::Log: result = operation(Op::Log, read(ctx.src[0], 0)); break;
        case DxsoOpcode::Abs: result = operation(Op::Abs, a); break;
        case DxsoOpcode::Frc: result = operation(Op::Frc, a); break;
        case DxsoOpcode::Cmp: result = operation(Op::Select, a, b, c); break;
        case DxsoOpcode::SinCos: result = operation(lane == 0 ? Op::Cos : Op::Sin, read(ctx.src[0], 0)); break;
        case DxsoOpcode::Tex:
          if (ctx.src[1].id.type == DxsoRegisterType::Sampler && !ctx.src[1].hasRelative &&
              ctx.instruction.specificData.texld == DxsoTexLdMode::Regular) {
            DxsoMathNode n; n.op = Op::Texture; n.reg = ctx.src[1].id.num; n.component = ctx.src[1].swizzle[lane]; result = append(n);
            uint32_t u = read(ctx.src[0], 0), v = read(ctx.src[0], 1);
            const auto& un = math.nodes[u]; const auto& vn = math.nodes[v];
            math.nodes[result].value = n.reg < 16 && texture2D[n.reg] && un.op == Op::Input && vn.op == Op::Input &&
              un.reg == vn.reg && un.component == 0 && vn.component == 1 && uvSemantics[un.reg] == 0 ? 1.f : 0.f;
          }
          break;
        default: break;
        }
        if (ctx.dst.saturate) { result = operation(Op::Min, operation(Op::Max, result, zero), one); }
        if (ctx.dst.shift) { result = operation(Op::Mul, result, literal(std::ldexp(1.f, ctx.dst.shift))); }
        next[lane] = result;
      }
      *destination = next;
    }
    math.outputs = outputs;
    if (colorOutput >= 0) { math.color = outputs[colorOutput]; }
    if (positionOutput >= 0) { math.position = outputs[positionOutput]; }
    math.supported = std::all_of(math.color.begin(), math.color.begin() + 3, [](auto n) { return n != 0; });
    if (math.supported && info.type() == DxsoProgramType::VertexShader) { findVertexLights(math, colorInput); }
    if (info.type() == DxsoProgramType::VertexShader && math.pointLights.empty() && secondaryColorOutput >= 0) {
      findPackedVertexLights(math,outputs[secondaryColorOutput],normalInput);
    }
    if (info.type() == DxsoProgramType::PixelShader) { findPixelLights(math); }
    return math;
  }

  bool DxsoShaderMath::evaluate(uint32_t root, const Constants& constants, float& result, const Inputs& inputs) const {
    return evaluateMany(&root, 1, constants, &result, inputs);
  }

  bool DxsoShaderMath::evaluateMany(const uint32_t* roots, size_t count, const Constants& constants, float* results, const Inputs& inputs) const {
    std::vector<float> values(nodes.size(), 0);
    std::vector<uint8_t> state(nodes.size(), 0);
    std::function<bool(uint32_t)> visit = [&](uint32_t id) {
      if (!id || id >= nodes.size()) { return false; }
      if (state[id]) { return state[id] == 1; }
      const auto& n = nodes[id];
      state[id] = 2;
      if (n.op == Op::Literal) { values[id] = n.value; }
      else if (n.op == Op::Constant) { values[id] = constants(n.reg)[n.component]; }
      else if (n.op == Op::Input && inputs) {
        std::array<float, 4> input;
        if (!inputs(n.reg, input)) { return false; }
        values[id] = input[n.component];
      } else {
        if (!arity(n.op)) { return false; }
        for (int i = 0; i < arity(n.op); ++i) { if (!visit(n.args[i])) { return false; } }
        values[id] = calculate(n.op, values[n.args[0]], values[n.args[1]], values[n.args[2]]);
      }
      if (!std::isfinite(values[id])) { return false; }
      state[id] = 1;
      return true;
    };
    for (size_t i = 0; i < count; ++i) {
      if (!visit(roots[i])) { return false; }
      results[i] = values[roots[i]];
    }
    return true;
  }

  bool DxsoShaderMath::emission(const Constants& constants, std::array<float, 3>& coefficient, int& sampler, std::string& reason) const {
    if (!supported || usesKill) { reason = "unsupported control flow, discard, or output"; return false; }
    sampler = -1;
    struct Value { float coefficient = 0; int sampler = -1; bool valid = false; };
    for (uint32_t lane = 0; lane < 3; ++lane) {
      std::vector<Value> memo(nodes.size());
      std::vector<bool> visited(nodes.size(), false);
      std::function<Value(uint32_t)> visit = [&](uint32_t id) -> Value {
        if (!id || id >= nodes.size()) { return {}; }
        if (visited[id]) { return memo[id]; }
        visited[id] = true;
        const auto& n = nodes[id];
        Value value;
        if (n.op == Op::Literal) { value = { n.value,-1,true }; }
        else if (n.op == Op::Constant) { value = { constants(n.reg)[n.component],-1,true }; }
        else if (n.op == Op::Texture && n.component == lane && n.value == 1.f) { value = { 1,int(n.reg),true }; }
        else if (arity(n.op)) {
          std::array<Value, 3> args;
          bool valid = true;
          for (int i = 0; i < arity(n.op); ++i) { args[i] = visit(n.args[i]); valid &= args[i].valid; }
          if (valid) {
            int texture = -1, count = 0;
            for (int i = 0; i < arity(n.op); ++i) { if (args[i].sampler >= 0) { texture = args[i].sampler; ++count; } }
            if (!count || (count == 1 && n.op == Op::Mul)) {
              value = { calculate(n.op,args[0].coefficient,args[1].coefficient,args[2].coefficient),texture,true };
            }
          }
        }
        value.valid &= std::isfinite(value.coefficient);
        memo[id] = value;
        return value;
      };
      Value value = visit(color[lane]);
      if (!value.valid || value.coefficient < 0 || value.coefficient > 65504 || (lane && value.sampler != sampler)) {
        reason = "output needs unsupported varying, texture blending, swizzle, or nonfinite math";
        return false;
      }
      sampler = value.sampler;
      coefficient[lane] = value.coefficient;
    }
    reason.clear();
    return true;
  }
}
