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
      case Op::Add: case Op::Mul: case Op::Min: case Op::Max: case Op::Pow: case Op::Switch: return 2;
      case Op::Select: return 3;
      case Op::Neg: case Op::Abs: case Op::Rcp: case Op::Rsq: case Op::Exp: case Op::Log:
      case Op::Frc: case Op::Sin: case Op::Cos: case Op::Relative: return 1;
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

  namespace {
    // One instruction to follow, or the end of a written out loop at this nesting depth.
    struct Step {
      uint32_t instruction = 0;
      uint32_t loop = 0;
      bool loopEnd = false;
    };

    // Lists the instructions from first to last in the order they run, with loops written out that repeat a number of
    // times the shader itself gives, as a loop over a list of lights does. Returns false for a loop that is too long, takes
    // its count from the game, or is left from inside a branch.
    bool listSteps(const std::vector<DxsoInstructionContext>& instructions, uint32_t first, uint32_t last, uint32_t loop, std::vector<Step>& steps) {
      constexpr int32_t kMaxRounds = 16;
      constexpr size_t kMaxSteps = 8192;
      uint32_t branches = 0;
      for (uint32_t i = first; i < last; ++i) {
        const DxsoOpcode op = instructions[i].instruction.opcode;
        branches += op == DxsoOpcode::If || op == DxsoOpcode::Ifc ? 1 : 0;
        branches -= op == DxsoOpcode::EndIf && branches != 0 ? 1 : 0;
        if (op == DxsoOpcode::BreakC && (loop == 0 || branches != 0)) { return false; }
        if (op != DxsoOpcode::Rep) {
          steps.push_back({ i, loop, false });
          if (steps.size() > kMaxSteps) { return false; }
          continue;
        }
        uint32_t end = i + 1;
        for (uint32_t depth = 1; end < last; ++end) {
          depth += instructions[end].instruction.opcode == DxsoOpcode::Rep ? 1 : 0;
          depth -= instructions[end].instruction.opcode == DxsoOpcode::EndRep ? 1 : 0;
          if (depth == 0) { break; }
        }
        const DxsoRegisterId count = instructions[i].src[0].id;
        int32_t rounds = -1;
        for (const DxsoInstructionContext& ctx : instructions) {
          if (ctx.instruction.opcode == DxsoOpcode::DefI && count.type == DxsoRegisterType::ConstInt && ctx.dst.id.num == count.num) {
            rounds = ctx.def.int32[0];
          }
        }
        if (end >= last || rounds < 0 || rounds > kMaxRounds) { return false; }
        for (int32_t round = 0; round < rounds; ++round) {
          if (!listSteps(instructions, i + 1, end, loop + 1, steps)) { return false; }
        }
        steps.push_back({ end, loop + 1, true });
        i = end;
      }
      return true;
    }
  }

  DxsoShaderMath analyzeShaderMath(const DxsoProgramInfo& info, DxsoCodeIter iter, bool full) {
    DxsoShaderMath math;
    math.nodes.emplace_back();
    // Pixel shaders of model 1 combine texture stages, which the walk below does not follow.
    if (info.majorVersion() < (info.type() == DxsoProgramType::VertexShader ? 1u : 2u) || info.majorVersion() > 3) { return math; }
    std::vector<DxsoInstructionContext> instructions;
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) { instructions.push_back(decoder.getInstructionContext()); }
    std::array<Vec, 256> constants = {};
    std::array<Vec, 16> inputs = {};
    std::array<Vec, DxsoMaxTempRegs> temps = {};
    std::array<Vec, 16> outputs = {};
    Vec rasterPosition = {};
    Vec address = {};
    std::array<bool, 256> defined = {};
    // Shader model 2 names its texture coordinates by register. They take the upper half of the registers, so that the
    // colours keep theirs: coordinate n is register 8 + n.
    constexpr uint32_t kFirstCoordinate = 8;
    const bool coordinateRegisters = full && info.majorVersion() < 3;
    const bool pixelShader = info.type() == DxsoProgramType::PixelShader;
    if (coordinateRegisters) {
      auto& semantics = pixelShader ? math.inputSemantics : math.outputSemantics;
      for (uint32_t n = 0; n < kFirstCoordinate; ++n) {
        semantics[kFirstCoordinate + n] = int16_t((uint32_t(DxsoUsage::Texcoord) << 4) | n);
        if (n < 2) {
          semantics[n] = int16_t((uint32_t(DxsoUsage::Color) << 4) | n);
        }
      }
    }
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
      bool literals = full;
      for (int i = 0; i < arity(op); ++i) {
        n.uniform &= math.nodes[n.args[i]].uniform;
        literals = literals && math.nodes[n.args[i]].op == Op::Literal;
      }
      // Arithmetic on the shader's own numbers gives a number, so a loop's counter does not look like a choice.
      if (full && op == Op::Select && math.nodes[a].op == Op::Literal) { return math.nodes[a].value >= 0.f ? b : c; }
      if (literals) {
        const float value = calculate(op, math.nodes[a].value, b ? math.nodes[b].value : 0.f, c ? math.nodes[c].value : 0.f);
        if (std::isfinite(value)) { return literal(value); }
      }
      // Compilers write a constant output as an input times zero plus the constant.
      if (full && op == Op::Mul) {
        for (const uint32_t factor : { a, b }) {
          if (math.nodes[factor].op == Op::Literal && math.nodes[factor].value == 0.f) { return factor; }
        }
      }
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
        if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dst.id.num < 16 && !(coordinateRegisters && pixelShader)) {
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
      if (reg.hasRelative && (!full || reg.id.type != DxsoRegisterType::Const || reg.relative.id.type != DxsoRegisterType::Addr)) {
        return 0u;
      }
      uint32_t result = 0;
      uint32_t component = reg.swizzle[lane];
      if (reg.hasRelative) {
        const uint32_t offset = address[reg.relative.swizzle[0]];
        if (offset != 0) {
          DxsoMathNode n; n.op = Op::Relative; n.reg = reg.id.num; n.component = component; n.args[0] = offset;
          n.uniform = math.nodes[offset].uniform;
          result = append(n);
        }
      } else if (reg.id.type == DxsoRegisterType::Const && reg.id.num < 256) {
        result = constants[reg.id.num][component];
        if (!result && !defined[reg.id.num]) {
          DxsoMathNode n; n.op = Op::Constant; n.reg = reg.id.num; n.component = component; n.uniform = true;
          result = constants[reg.id.num][component] = append(n);
        }
      }
      if (reg.id.type == DxsoRegisterType::Input && reg.id.num < 16) { result = inputs[reg.id.num][component]; }
      if (coordinateRegisters && pixelShader && reg.id.type == DxsoRegisterType::Texture && reg.id.num < kFirstCoordinate) {
        result = inputs[kFirstCoordinate + reg.id.num][component];
      }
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
    // The registers before a branch, and after its first side once the second one begins. What follows a conditional
    // break is a branch too, which ends with the loop.
    struct Registers {
      std::array<Vec, DxsoMaxTempRegs> temps;
      std::array<Vec, 16> outputs;
      Vec rasterPosition, address;
    };
    struct Branch {
      // The registers now hold the side taken while the bool constant reg is set, or while condition is not negative.
      Op op = Op::Switch;
      uint32_t reg = 0;
      uint32_t condition = 0;
      // They hold the other one.
      bool negated = false;
      // The loop a conditional break leaves, 0 for a branch.
      uint32_t loop = 0;
      Registers other;
    };
    std::vector<Branch> branches;
    const auto registers = [&]() { return Registers { temps, outputs, rasterPosition, address }; };
    const auto setRegisters = [&](const Registers& from) {
      temps = from.temps; outputs = from.outputs; rasterPosition = from.rasterPosition; address = from.address;
    };
    // The branch on a comparison of the first two operands, whose first side is taken while it holds.
    const auto comparison = [&](const DxsoInstructionContext& ctx) {
      Branch branch;
      branch.op = Op::Select;
      const uint32_t a = read(ctx.src[0], 0), b = read(ctx.src[1], 0);
      const uint32_t difference = operation(Op::Add, a, operation(Op::Neg, b));
      const auto equal = [&]() { return operation(Op::Neg, operation(Op::Abs, difference)); };
      switch (ctx.instruction.specificData.comparison) {
      case DxsoComparison::GreaterEqual: branch.condition = difference; break;
      case DxsoComparison::LessThan:     branch.condition = difference; branch.negated = true; break;
      case DxsoComparison::LessEqual:    branch.condition = operation(Op::Neg, difference); break;
      case DxsoComparison::GreaterThan:  branch.condition = operation(Op::Neg, difference); branch.negated = true; break;
      case DxsoComparison::Equal:        branch.condition = equal(); break;
      case DxsoComparison::NotEqual:     branch.condition = equal(); branch.negated = true; break;
      default: break;
      }
      return branch;
    };
    const auto endBranch = [&]() {
      const Branch& branch = branches.back();
      const auto merge = [&](Vec& now, const Vec& other) {
        for (uint32_t lane = 0; lane < 4; ++lane) {
          if (now[lane] == other[lane]) { continue; }
          const uint32_t first = branch.negated ? other[lane] : now[lane], second = branch.negated ? now[lane] : other[lane];
          const bool uniform = first != 0 && second != 0 && math.nodes[first].uniform && math.nodes[second].uniform;
          DxsoMathNode n; n.op = branch.op; n.reg = branch.reg;
          if (branch.op == Op::Switch) {
            n.args = { first, second, 0 };
            n.uniform = uniform;
            now[lane] = append(n);
          } else if (branch.condition == 0) {
            now[lane] = 0;
          } else if (math.nodes[branch.condition].op == Op::Literal) {
            now[lane] = math.nodes[branch.condition].value >= 0.f ? first : second;
          } else {
            n.args = { branch.condition, first, second };
            n.uniform = uniform && math.nodes[branch.condition].uniform;
            now[lane] = append(n);
          }
        }
      };
      for (uint32_t reg = 0; reg < temps.size(); ++reg) { merge(temps[reg], branch.other.temps[reg]); }
      for (uint32_t reg = 0; reg < outputs.size(); ++reg) { merge(outputs[reg], branch.other.outputs[reg]); }
      merge(rasterPosition, branch.other.rasterPosition);
      merge(address, branch.other.address);
      branches.pop_back();
    };
    std::vector<Step> steps;
    if (!full || !listSteps(instructions, 0, uint32_t(instructions.size()), 0, steps)) {
      // Without loops to write out, every instruction is one step, and a loop among them ends the walk.
      steps.clear();
      for (uint32_t i = 0; i < instructions.size(); ++i) { steps.push_back({ i, 0, false }); }
    }
    for (const Step& step : steps) {
      const DxsoInstructionContext& ctx = instructions[step.instruction];
      auto op = ctx.instruction.opcode;
      if (step.loopEnd) {
        while (!branches.empty() && branches.back().loop == step.loop) { endBranch(); }
        continue;
      }
      if (op == DxsoOpcode::TexKill) { math.usesKill = true; }
      if (full && !ctx.instruction.predicated && op == DxsoOpcode::Ifc) {
        branches.push_back(comparison(ctx));
        branches.back().other = registers();
        continue;
      }
      if (full && !ctx.instruction.predicated && op == DxsoOpcode::BreakC && step.loop != 0) {
        // The rest of the loop runs while the comparison does not hold. Without it, the registers stay as they are now.
        branches.push_back(comparison(ctx));
        branches.back().negated = !branches.back().negated;
        branches.back().loop = step.loop;
        branches.back().other = registers();
        continue;
      }
      if (full && op == DxsoOpcode::If && ctx.src[0].id.type == DxsoRegisterType::ConstBool &&
          (ctx.src[0].modifier == DxsoRegModifier::None || ctx.src[0].modifier == DxsoRegModifier::Not)) {
        // Without an else, the second side is what the registers hold now.
        branches.emplace_back();
        branches.back().reg = ctx.src[0].id.num;
        branches.back().negated = ctx.src[0].modifier == DxsoRegModifier::Not;
        branches.back().other = registers();
        continue;
      }
      if (op == DxsoOpcode::Else && !branches.empty()) {
        const Registers before = branches.back().other;
        branches.back().other = registers();
        branches.back().negated = !branches.back().negated;
        setRegisters(before);
        continue;
      }
      if (op == DxsoOpcode::EndIf && !branches.empty()) {
        endBranch();
        continue;
      }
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
      if (coordinateRegisters && !pixelShader && ctx.dst.id.type == DxsoRegisterType::TexcoordOut) {
        destination = ctx.dst.id.num < kFirstCoordinate ? &outputs[kFirstCoordinate + ctx.dst.id.num] : nullptr;
      }
      if (full && !pixelShader && ctx.dst.id.type == DxsoRegisterType::Addr) { destination = &address; }
      if (info.type() == DxsoProgramType::VertexShader && info.majorVersion() < 3 &&
          ctx.dst.id.type == DxsoRegisterType::RasterizerOut && ctx.dst.id.num == RasterOutPosition) { destination = &rasterPosition; }
      if (!destination) { continue; }
      Vec next = *destination;
      uint32_t scalar = 0;
      if (op == DxsoOpcode::Dp3 || op == DxsoOpcode::Dp4) { scalar = dot(ctx.src[0], ctx.src[1], op == DxsoOpcode::Dp3 ? 3 : 4); }
      if (full && op == DxsoOpcode::Dp2Add) { scalar = operation(Op::Add, dot(ctx.src[0], ctx.src[1], 2), read(ctx.src[2], 0)); }
      if (op == DxsoOpcode::Nrm) { scalar = operation(Op::Rsq, dot(ctx.src[0], ctx.src[0], 3)); }
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!ctx.dst.mask[lane]) { continue; }
        // Only the operands this instruction decoded are read. The others hold earlier instructions' operands.
        uint32_t a = ctx.srcCount > 0 ? read(ctx.src[0], lane) : 0;
        uint32_t b = ctx.srcCount > 1 ? read(ctx.src[1], lane) : 0;
        uint32_t c = ctx.srcCount > 2 ? read(ctx.src[2], lane) : 0;
        uint32_t result = 0;
        switch (op) {
        // Model 1 writes the address register with mov, which rounds down.
        case DxsoOpcode::Mov: result = destination == &address ? operation(Op::Add, a, operation(Op::Neg, operation(Op::Frc, a))) : a; break;
        case DxsoOpcode::Mova: result = full ? a : 0; break;
        case DxsoOpcode::Mul: result = operation(Op::Mul, a, b); break;
        case DxsoOpcode::Add: result = operation(Op::Add, a, b); break;
        case DxsoOpcode::Sub: result = operation(Op::Add, a, operation(Op::Neg, b)); break;
        case DxsoOpcode::Mad: result = operation(Op::Add, operation(Op::Mul, a, b), c); break;
        case DxsoOpcode::Lrp: result = operation(Op::Add, operation(Op::Mul, a, b), operation(Op::Mul, operation(Op::Add, one, operation(Op::Neg, a)), c)); break;
        case DxsoOpcode::Dp3: case DxsoOpcode::Dp4: result = scalar; break;
        // Each lane is the first source times one row, and the rows follow each other from the second source on.
        case DxsoOpcode::M4x4: case DxsoOpcode::M4x3: case DxsoOpcode::M3x4: case DxsoOpcode::M3x3: case DxsoOpcode::M3x2:
          if (full) {
            DxsoRegister row = ctx.src[1];
            row.id.num += lane;
            result = dot(ctx.src[0], row, op == DxsoOpcode::M4x4 || op == DxsoOpcode::M4x3 ? 4 : 3);
          }
          break;
        case DxsoOpcode::Nrm: result = operation(Op::Mul, a, scalar); break;
        case DxsoOpcode::Dp2Add: result = scalar; break;
        case DxsoOpcode::Crs:
          if (full && lane < 3) {
            const uint32_t next = (lane + 1) % 3, last = (lane + 2) % 3;
            result = operation(Op::Add, operation(Op::Mul, read(ctx.src[0], next), read(ctx.src[1], last)),
                               operation(Op::Neg, operation(Op::Mul, read(ctx.src[0], last), read(ctx.src[1], next))));
          }
          break;
        case DxsoOpcode::Sge: case DxsoOpcode::Slt:
          if (full) {
            const uint32_t difference = operation(Op::Add, a, operation(Op::Neg, b));
            result = op == DxsoOpcode::Sge ? operation(Op::Select, difference, one, zero) : operation(Op::Select, difference, zero, one);
          }
          break;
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
        // Which mip level a read takes, by a bias, a level of its own or its slopes, does not change where it reads.
        case DxsoOpcode::Tex: case DxsoOpcode::TexLdl: case DxsoOpcode::TexLdd:
          if (ctx.src[1].id.type == DxsoRegisterType::Sampler && !ctx.src[1].hasRelative &&
              (full || (op == DxsoOpcode::Tex && ctx.instruction.specificData.texld == DxsoTexLdMode::Regular))) {
            const bool projected = op == DxsoOpcode::Tex && ctx.instruction.specificData.texld == DxsoTexLdMode::Project;
            uint32_t u = read(ctx.src[0], 0), v = read(ctx.src[0], 1);
            if (projected) {
              const uint32_t scale = operation(Op::Rcp, read(ctx.src[0], 3));
              u = operation(Op::Mul, u, scale); v = operation(Op::Mul, v, scale);
            }
            DxsoMathNode n; n.op = Op::Texture; n.reg = ctx.src[1].id.num; n.component = ctx.src[1].swizzle[lane]; result = append(n);
            if (full) { math.nodes[result].args = { u,v,0 }; }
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
    if (info.type() == DxsoProgramType::VertexShader) { math.clipPosition = info.majorVersion() < 3 ? rasterPosition : math.position; }
    math.supported = std::all_of(math.color.begin(), math.color.begin() + 3, [](auto n) { return n != 0; });
    if (math.supported && info.type() == DxsoProgramType::VertexShader) { findVertexLights(math, colorInput); }
    if (info.type() == DxsoProgramType::VertexShader && math.pointLights.empty() && secondaryColorOutput >= 0) {
      findPackedVertexLights(math,outputs[secondaryColorOutput],normalInput);
    }
    if (info.type() == DxsoProgramType::PixelShader) { findPixelLights(math); }
    return math;
  }

  bool DxsoShaderMath::evaluate(uint32_t root, const Constants& constants, float& result, const Inputs& inputs, const Inputs& textures,
                                const Bools& bools) const {
    return evaluateMany(&root, 1, constants, &result, inputs, textures, bools);
  }

  bool DxsoShaderMath::evaluateMany(const uint32_t* roots, size_t count, const Constants& constants, float* results, const Inputs& inputs,
                                    const Inputs& textures, const Bools& bools, bool legacyMultiply) const {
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
      } else if (n.op == Op::Texture && textures) {
        std::array<float, 4> texel;
        if (!textures(n.reg, texel)) { return false; }
        values[id] = texel[n.component];
      } else if (n.op == Op::Select) {
        // Only the side that is taken has to give a number.
        if (!visit(n.args[0])) { return false; }
        const uint32_t taken = n.args[values[n.args[0]] >= 0.f ? 1 : 2];
        if (!visit(taken)) { return false; }
        values[id] = values[taken];
      } else if (n.op == Op::Switch && bools) {
        const uint32_t taken = n.args[bools(n.reg) ? 0 : 1];
        if (!visit(taken)) { return false; }
        values[id] = values[taken];
      } else if (n.op == Op::Relative) {
        if (!visit(n.args[0])) { return false; }
        constexpr float kRegisters = 256.f;
        const float reg = std::round(values[n.args[0]]) + float(n.reg);
        if (!(reg >= 0.f && reg < kRegisters)) { return false; }
        values[id] = constants(uint32_t(reg))[n.component];
      } else {
        if (!arity(n.op)) { return false; }
        for (int i = 0; i < arity(n.op); ++i) { if (!visit(n.args[i])) { return false; } }
        const float a = values[n.args[0]];
        const float b = values[n.args[1]];
        values[id] = legacyMultiply && n.op == Op::Mul && (a == 0.f || b == 0.f) ? 0.f : calculate(n.op, a, b, values[n.args[2]]);
      }
      if (!legacyMultiply && !std::isfinite(values[id])) { return false; }
      state[id] = 1;
      return true;
    };
    for (size_t i = 0; i < count; ++i) {
      if (!visit(roots[i]) || !std::isfinite(values[roots[i]])) { return false; }
      results[i] = values[roots[i]];
    }
    return true;
  }

  DxsoShaderEvaluator::DxsoShaderEvaluator(const DxsoShaderMath& math, std::vector<uint32_t> roots, const DxsoShaderMath::Constants& constants,
                                           const DxsoShaderMath::Bools& bools, bool legacyMultiply)
    : m_roots(std::move(roots)), m_values(math.nodes.size(), 0.f), m_legacyMultiply(legacyMultiply) {
    constexpr uint32_t kRegisters = 256;
    enum : uint8_t { kNew, kFixed, kVarying, kFailed };
    std::vector<uint8_t> state(math.nodes.size(), kNew);
    std::function<uint8_t(uint32_t)> visit = [&](uint32_t id) -> uint8_t {
      if (!id || id >= math.nodes.size()) { return kFailed; }
      if (state[id] != kNew) { return state[id]; }
      const DxsoMathNode& n = math.nodes[id];
      // A node that reads itself fails, as in evaluateMany.
      state[id] = kFailed;
      Step step { n.op, id, n.args, n.reg, n.component };
      uint8_t result = kFixed;
      if (n.op == Op::Literal) { m_values[id] = n.value; }
      else if (n.op == Op::Constant) { m_values[id] = constants(n.reg)[n.component]; }
      else if (n.op == Op::Input || n.op == Op::Texture) {
        if (n.reg >= std::tuple_size_v<Registers>) { return kFailed; }
        result = kVarying;
      } else if (n.op == Op::Switch && bools) {
        step.args[0] = n.args[bools(n.reg) ? 0 : 1];
        result = visit(step.args[0]);
        if (result == kFixed) { m_values[id] = m_values[step.args[0]]; }
      } else if (n.op == Op::Relative) {
        result = visit(n.args[0]);
        if (result == kFixed) {
          const float reg = std::round(m_values[n.args[0]]) + float(n.reg);
          if (!(reg >= 0.f && reg < float(kRegisters))) { return kFailed; }
          m_values[id] = constants(uint32_t(reg))[n.component];
        } else if (result == kVarying && m_registers.empty()) {
          for (uint32_t reg = 0; reg < kRegisters; ++reg) { m_registers.push_back(constants(reg)); }
        }
      } else {
        if (!arity(n.op)) { return kFailed; }
        for (int i = 0; i < arity(n.op); ++i) { result = std::max(result, visit(n.args[i])); }
        if (result == kFixed) { m_values[id] = multiplied(n.op, m_values[n.args[0]], m_values[n.args[1]], m_values[n.args[2]]); }
      }
      if (result == kFixed && !m_legacyMultiply && !std::isfinite(m_values[id])) { result = kFailed; }
      if (result == kVarying) { m_steps.push_back(step); }
      return state[id] = result;
    };
    m_valid = true;
    for (uint32_t root : m_roots) { m_valid = visit(root) != kFailed && m_valid; }
  }

  float DxsoShaderEvaluator::multiplied(DxsoMathOp op, float a, float b, float c) const {
    return m_legacyMultiply && op == Op::Mul && (a == 0.f || b == 0.f) ? 0.f : calculate(op, a, b, c);
  }

  bool DxsoShaderEvaluator::evaluate(const Registers& inputs, const Registers& textures, float* results) {
    if (!m_valid) { return false; }
    float* values = m_values.data();
    for (const Step& s : m_steps) {
      float value;
      switch (s.op) {
      case Op::Input: value = inputs[s.reg][s.component]; break;
      case Op::Texture: value = textures[s.reg][s.component]; break;
      case Op::Switch: value = values[s.args[0]]; break;
      case Op::Relative: {
        const float reg = std::round(values[s.args[0]]) + float(s.reg);
        if (!(reg >= 0.f && reg < float(m_registers.size()))) { return false; }
        value = m_registers[uint32_t(reg)][s.component];
        break;
      }
      default: value = multiplied(s.op, values[s.args[0]], values[s.args[1]], values[s.args[2]]); break;
      }
      if (!m_legacyMultiply && !std::isfinite(value)) { return false; }
      values[s.node] = value;
    }
    for (size_t i = 0; i < m_roots.size(); ++i) {
      results[i] = values[m_roots[i]];
      if (!std::isfinite(results[i])) { return false; }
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
  namespace {
    using Vec3 = std::array<float, 3>;

    Vec3 minus(const Vec3& a, const Vec3& b) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
    Vec3 blend(const Vec3& a, float x, const Vec3& b, float y) { return { a[0] * x + b[0] * y, a[1] * x + b[1] * y, a[2] * x + b[2] * y }; }
    float dot3(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    Vec3 cross3(const Vec3& a, const Vec3& b) {
      return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    }
    float length3(const Vec3& a) { return std::sqrt(dot3(a, a)); }

    // The cosine between two directions, or 0 when one of them is none.
    float cosine(const Vec3& a, const Vec3& b) {
      const float lengths = length3(a) * length3(b);
      return lengths > 0.f && std::isfinite(lengths) ? dot3(a, b) / lengths : 0.f;
    }

    // What the part of a pixel shader below a node reads: the channels of one sampler, and the input registers.
    struct ReadBy {
      uint32_t channels = 0;
      uint32_t inputs = 0;
    };
    ReadBy readBy(const DxsoShaderMath& math, uint32_t root, uint32_t sampler, std::vector<uint8_t>& seen) {
      ReadBy result;
      std::vector<uint32_t> stack { root };
      std::fill(seen.begin(), seen.end(), uint8_t(0));
      while (!stack.empty()) {
        const uint32_t id = stack.back();
        stack.pop_back();
        if (id == 0 || id >= math.nodes.size() || seen[id]) {
          continue;
        }
        seen[id] = 1;
        const DxsoMathNode& n = math.nodes[id];
        result.channels |= n.op == Op::Texture && n.reg == sampler ? 1u << n.component : 0u;
        result.inputs |= n.op == Op::Input ? 1u << n.reg : 0u;
        for (int i = 0; i < arity(n.op); ++i) {
          stack.push_back(n.args[i]);
        }
      }
      return result;
    }

    // The coordinates a pixel shader reads a sampler at, as two nodes, or zeros when it reads it at several.
    std::array<uint32_t, 2> coordinatesOf(const DxsoShaderMath& math, uint32_t sampler) {
      std::array<uint32_t, 2> result = {};
      for (const DxsoMathNode& n : math.nodes) {
        if (n.op != Op::Texture || n.reg != sampler) {
          continue;
        }
        if (n.args[0] == 0 || n.args[1] == 0 || (result[0] != 0 && (result[0] != n.args[0] || result[1] != n.args[1]))) {
          return {};
        }
        result = { n.args[0], n.args[1] };
      }
      return result;
    }
  }

  namespace {
    // Everything the part of a shader below some nodes reads.
    struct Reads {
      std::vector<uint32_t> constants;
      // The nodes of the input components.
      std::vector<uint32_t> inputs;
      // Constants looked up by a number, such as bones.
      bool indexed = false;
      bool textures = false;
    };
    Reads readsOf(const DxsoShaderMath& math, std::vector<uint32_t> stack) {
      Reads result;
      std::vector<uint8_t> seen(math.nodes.size(), 0);
      while (!stack.empty()) {
        const uint32_t id = stack.back();
        stack.pop_back();
        if (id == 0 || id >= math.nodes.size() || seen[id]) {
          continue;
        }
        seen[id] = 1;
        const DxsoMathNode& n = math.nodes[id];
        if (n.op == Op::Constant && std::find(result.constants.begin(), result.constants.end(), n.reg) == result.constants.end()) {
          result.constants.push_back(n.reg);
        }
        if (n.op == Op::Input) {
          result.inputs.push_back(id);
        }
        result.indexed |= n.op == Op::Relative;
        result.textures |= n.op == Op::Texture;
        for (int i = 0; i < arity(n.op); ++i) {
          stack.push_back(n.args[i]);
        }
      }
      return result;
    }

    int outputFor(const DxsoShaderMath& vs, int16_t semantic) {
      for (uint32_t out = 0; out < vs.outputSemantics.size() && semantic >= 0; ++out) {
        if (vs.outputSemantics[out] == semantic) {
          return int(out);
        }
      }
      return -1;
    }

    // The x, y and z a vertex shader multiplies with its clip matrix, as nodes, or zeros when they are not found.
    std::array<uint32_t, 3> positionBeforeClip(const DxsoShaderMath& vs) {
      // The matrix components in the sum that makes the clip x, and what each is multiplied by.
      std::vector<std::pair<uint32_t, uint32_t>> terms;
      std::vector<uint32_t> stack { vs.clipPosition[0] };
      while (!stack.empty()) {
        const DxsoMathNode& n = vs.nodes[stack.back()];
        stack.pop_back();
        if (n.op == Op::Add) {
          stack.push_back(n.args[0]);
          stack.push_back(n.args[1]);
        }
        for (uint32_t side = 0; side < 2 && n.op == Op::Mul; ++side) {
          const DxsoMathNode& factor = vs.nodes[n.args[side]];
          if (factor.op == Op::Constant && !vs.nodes[n.args[1 - side]].uniform) {
            terms.emplace_back(factor.reg * 4 + factor.component, n.args[1 - side]);
          }
        }
      }
      if (terms.size() < 3) {
        return {};
      }
      std::sort(terms.begin(), terms.end());
      // The matrix lies in the registers by rows or by columns.
      const uint32_t step = terms[1].first - terms[0].first;
      if ((step != 1 && step != 4) || terms[2].first - terms[1].first != step || (step == 1 && terms[0].first % 4 != 0)) {
        return {};
      }
      return { terms[0].second, terms[1].second, terms[2].second };
    }

    // The values of a few nodes of one shader for many vertices or pixels. evaluateMany finds its way through the shader
    // again in every call. This does it once per set of constants, together with everything the constants alone decide.
    class RepeatedEvaluation {
    public:
      // The constants stay in use, so what the functions refer to has to outlive this object.
      RepeatedEvaluation(const DxsoShaderMath& math, std::vector<uint32_t> roots, DxsoShaderMath::Constants constants, DxsoShaderMath::Bools bools)
        : m_math(math)
        , m_roots(std::move(roots))
        , m_constants(std::move(constants))
        , m_bools(std::move(bools))
        , m_nodes(math.nodes.size()) {
        for (uint32_t& root : m_roots) {
          root = root < m_nodes.size() ? root : 0;
          prepare(root);
        }
      }

      // Writes one value per root, not a number where the shader is not followed.
      // Returns whether all of them are followed.
      bool run(const DxsoShaderMath::Inputs& inputs, const DxsoShaderMath::Inputs& textures, float* pResults) {
        for (const Step& step : m_steps) {
          std::array<float, 4> read = {};
          bool known = true;
          float value = 0.f;
          switch (step.op) {
          case Op::Input:
            known = inputs && inputs(step.reg, read);
            value = read[step.component];
            break;
          case Op::Texture:
            known = textures && textures(step.reg, read);
            value = read[step.component];
            break;
          case Op::Select: {
            const Node& taken = m_nodes[step.args[m_nodes[step.args[0]].value >= 0.f ? 1 : 2]];
            known = m_nodes[step.args[0]].known && taken.known;
            value = taken.value;
            break;
          }
          default:
            known = compute(step, value);
          }
          m_nodes[step.id].value = value;
          m_nodes[step.id].known = known && std::isfinite(value);
        }
        bool all = true;
        for (size_t i = 0; i < m_roots.size(); ++i) {
          const Node& root = m_nodes[m_roots[i]];
          pResults[i] = root.known ? root.value : std::numeric_limits<float>::quiet_NaN();
          all &= root.known;
        }
        return all;
      }

    private:
      struct Node {
        float value = 0.f;
        bool known = false;
        bool prepared = false;
        // The inputs or textures change it, so it has a step.
        bool varying = false;
      };
      struct Step {
        uint32_t id = 0;
        Op op = Op::Unknown;
        // Stands for a selection whose side the constants decide.
        bool copy = false;
        uint32_t reg = 0;
        uint32_t component = 0;
        std::array<uint32_t, 3> args = {};
      };

      // A node that reads neither an input nor a texture itself, from its arguments' values.
      bool compute(const Step& step, float& value) const {
        const Node& first = m_nodes[step.args[0]];
        if (step.copy) {
          value = first.value;
          return first.known;
        }
        switch (step.op) {
        case Op::Literal:
          value = m_math.nodes[step.id].value;
          return true;
        case Op::Constant:
          value = m_constants(step.reg)[step.component];
          return true;
        case Op::Relative: {
          constexpr float kRegisters = 256.f;
          const float reg = std::round(first.value) + float(step.reg);
          if (!first.known || !(reg >= 0.f && reg < kRegisters)) {
            return false;
          }
          value = m_constants(uint32_t(reg))[step.component];
          return true;
        }
        default:
          break;
        }
        const int count = arity(step.op);
        bool known = count != 0;
        for (int i = 0; i < count; ++i) {
          known &= m_nodes[step.args[i]].known;
        }
        value = known ? calculate(step.op, first.value, m_nodes[step.args[1]].value, m_nodes[step.args[2]].value) : 0.f;
        return known;
      }

      // Works a node out when the constants alone decide it, and otherwise adds the steps it takes. A node's arguments
      // come before it.
      void prepare(uint32_t id) {
        if (id == 0 || m_nodes[id].prepared) {
          return;
        }
        m_nodes[id].prepared = true;
        const DxsoMathNode& n = m_math.nodes[id];
        Step step;
        step.id = id;
        step.op = n.op;
        step.reg = n.reg;
        step.component = n.component;
        for (int i = 0; i < arity(n.op); ++i) {
          step.args[i] = n.args[i] < m_nodes.size() ? n.args[i] : 0;
        }
        // Only the side that is taken has to give a number.
        std::optional<uint32_t> taken;
        if (n.op == Op::Switch && m_bools) {
          taken = step.args[m_bools(n.reg) ? 0 : 1];
        } else if (n.op == Op::Select) {
          prepare(step.args[0]);
          const Node& condition = m_nodes[step.args[0]];
          if (!condition.varying) {
            taken = condition.known ? step.args[condition.value >= 0.f ? 1 : 2] : 0;
          }
        }
        if (taken) {
          step.copy = true;
          step.args = { *taken, 0, 0 };
        }
        bool varying = n.op == Op::Input || n.op == Op::Texture;
        for (uint32_t arg : step.args) {
          prepare(arg);
          varying |= m_nodes[arg].varying;
        }
        if (step.copy) {
          step.op = Op::Unknown;
        }
        m_nodes[id].varying = varying;
        if (varying) {
          m_steps.push_back(step);
          return;
        }
        float value = 0.f;
        const bool known = compute(step, value);
        m_nodes[id].value = value;
        m_nodes[id].known = known && std::isfinite(value);
      }

      const DxsoShaderMath& m_math;
      std::vector<uint32_t> m_roots;
      DxsoShaderMath::Constants m_constants;
      DxsoShaderMath::Bools m_bools;
      std::vector<Node> m_nodes;
      std::vector<Step> m_steps;
    };

    // A vector in which a pixel shader may hold the surface's normal, or the pieces to work it out from.
    struct NormalCandidate {
      // The vector worked out from the map.
      std::array<uint32_t, 3> map = {};
      // Zeros when `map` is a direction in the world. Otherwise `map` stays along the map's own axes, and the shaders
      // turned this light or view direction to them. They take it from one constant register.
      std::array<uint32_t, 3> light = {};
      bool lightInVertexShader = false;
      uint32_t lightRegister = 0;
      // What `light` reads from the vertex shader: the vertex shader's nodes, and the pixel shader's input components
      // (register times 4 plus lane) they arrive in.
      std::vector<uint32_t> feeds, feedTargets;
      // The vertex position in the space the light was turned from, as vertex shader nodes.
      std::array<uint32_t, 3> position = {};
    };

    std::optional<NormalCandidate> findTurnedLight(const DxsoShaderMath& vs, const DxsoShaderMath& ps, const std::array<uint32_t, 3>& map,
                                                   const std::array<uint32_t, 3>& light) {
      if (vs.positionInput < 0) {
        return std::nullopt;
      }
      NormalCandidate result;
      result.map = map;
      result.light = light;
      const Reads pixel = readsOf(ps, { light.begin(), light.end() });
      if (pixel.textures || pixel.indexed) {
        return std::nullopt;
      }
      for (uint32_t id : pixel.inputs) {
        const DxsoMathNode& input = ps.nodes[id];
        const int out = outputFor(vs, ps.inputSemantics[input.reg]);
        if (out < 0 || vs.outputs[out][input.component] == 0) {
          return std::nullopt;
        }
        result.feeds.push_back(vs.outputs[out][input.component]);
        result.feedTargets.push_back(input.reg * 4 + input.component);
      }
      const Reads vertex = readsOf(vs, result.feeds);
      // With a second register it is open which one holds the light. A row of a matrix that turns the axes answers a
      // change the same way.
      if (vertex.textures || pixel.constants.size() + vertex.constants.size() != 1) {
        return std::nullopt;
      }
      result.lightInVertexShader = pixel.constants.empty();
      result.lightRegister = result.lightInVertexShader ? vertex.constants[0] : pixel.constants[0];
      // A light that reads no axes of the vertex was not turned, and the map holds directions of the mesh or the world.
      if (std::none_of(vertex.inputs.begin(), vertex.inputs.end(), [&](uint32_t id) { return int(vs.nodes[id].reg) != vs.positionInput; })) {
        return std::nullopt;
      }
      if (vertex.indexed) {
        // The axes are turned by bones, and so is the position the clip matrix takes.
        result.position = positionBeforeClip(vs);
        const Reads position = readsOf(vs, { result.position.begin(), result.position.end() });
        if (result.position[0] == 0 || !position.indexed || !position.constants.empty()) {
          return std::nullopt;
        }
      } else {
        for (uint32_t id = 1; id < vs.nodes.size(); ++id) {
          const DxsoMathNode& n = vs.nodes[id];
          if (n.op == Op::Input && int(n.reg) == vs.positionInput && n.component < 3) {
            result.position[n.component] = id;
          }
        }
      }
      return result;
    }
  }

  const char* bumpDirectionText(BumpDirection direction) {
    switch (direction) {
    case BumpDirection::Proven: return "proven";
    case BumpDirection::NoNormal: return "neither the map's normal nor a light is turned by the surface's axes";
    case BumpDirection::NotFollowed: return "a step of the shaders is not followed";
    case BumpDirection::OtherCoordinates: return "the map and the colour have different texture coordinates";
    case BumpDirection::NotAlongCoordinates: return "the map's axes do not follow the texture coordinates";
    case BumpDirection::Mixed: return "the direction differs within the draw";
    case BumpDirection::NoTriangles: return "no usable triangle";
    }
    return "unknown";
  }

  DxsoBumpFrame measureBumpFrame(const DxsoBumpDraw& draw) {
    const DxsoShaderMath& vs = *draw.pVertexMath;
    const DxsoShaderMath& ps = *draw.pPixelMath;
    DxsoBumpFrame result;
    if (std::any_of(vs.clipPosition.begin(), vs.clipPosition.end(), [](uint32_t node) { return node == 0; })) {
      result.direction = BumpDirection::NotFollowed;
      return result;
    }

    // The vectors worked out from the map that the shader measures or lights with. One that also reads the shader's
    // inputs has been turned by the surface's own axes and comes first. One that does not holds world directions when
    // the shader lights it with a constant direction. Before both of them come the vectors whose light was turned to the
    // map instead, since such a vector can also read inputs, such as the weights of blended maps.
    std::vector<uint8_t> seen(ps.nodes.size(), 0);
    std::vector<std::array<uint32_t, 3>> turned, plain;
    std::vector<NormalCandidate> candidates;
    uint32_t readInputs = 0;
    const auto add = [](std::vector<std::array<uint32_t, 3>>& list, const std::array<uint32_t, 3>& lanes) {
      if (std::find(list.begin(), list.end(), lanes) == list.end()) {
        list.push_back(lanes);
      }
    };
    for (const DxsoMathDot& dot : ps.dots) {
      for (uint32_t side = 0; side < 2; ++side) {
        const std::array<uint32_t, 3>& lanes = side == 0 ? dot.a : dot.b;
        const std::array<uint32_t, 3>& other = side == 0 ? dot.b : dot.a;
        if (std::any_of(lanes.begin(), lanes.end(), [](uint32_t node) { return node == 0; })) {
          continue;
        }
        ReadBy reads;
        for (uint32_t lane : lanes) {
          const ReadBy one = readBy(ps, lane, draw.sampler, seen);
          reads.channels |= one.channels;
          reads.inputs |= one.inputs;
        }
        // Two channels at least: X and Y.
        if ((reads.channels & (reads.channels - 1)) == 0) {
          continue;
        }
        constexpr size_t kMaxTurnedLights = 4;
        if (candidates.size() < kMaxTurnedLights && std::none_of(other.begin(), other.end(), [](uint32_t node) { return node == 0; })) {
          if (const auto light = findTurnedLight(vs, ps, lanes, other)) {
            candidates.push_back(*light);
          }
        }
        if (reads.inputs != 0) {
          add(turned, lanes);
          readInputs |= reads.inputs;
        } else if (std::all_of(other.begin(), other.end(), [&](uint32_t node) { return node != 0 && ps.nodes[node].uniform; })) {
          add(plain, lanes);
        }
      }
    }
    turned.insert(turned.end(), plain.begin(), plain.end());
    for (const std::array<uint32_t, 3>& lanes : turned) {
      candidates.emplace_back().map = lanes;
    }
    if (candidates.empty()) {
      result.direction = BumpDirection::NoNormal;
      return result;
    }
    const std::array<uint32_t, 2> mapCoordinates = coordinatesOf(ps, draw.sampler);
    const std::array<uint32_t, 2> colourCoordinates = coordinatesOf(ps, draw.colourSampler);
    if (mapCoordinates[0] == 0 || colourCoordinates[0] == 0) {
      result.direction = BumpDirection::NotFollowed;
      return result;
    }

    for (uint32_t axis = 0; axis < 2; ++axis) {
      readInputs |= readBy(ps, mapCoordinates[axis], draw.sampler, seen).inputs | readBy(ps, colourCoordinates[axis], draw.sampler, seen).inputs;
    }

    // The vertex shader's outputs, per pixel shader input the normal and the coordinates read.
    std::array<int, 16> feeds;
    for (uint32_t reg = 0; reg < feeds.size(); ++reg) {
      feeds[reg] = (readInputs & (1u << reg)) != 0 ? outputFor(vs, ps.inputSemantics[reg]) : -1;
    }
    using Registers = std::array<std::array<float, 4>, 16>;
    struct Vertex {
      // Not a number where the vertex shader's value is not followed, which ends any evaluation that reads it.
      Registers outputs;
      Vec3 position = {};
      std::array<float, 2> coordinates = {};
    };
    const auto attributesOf = [&draw](size_t corner) {
      return [&source = draw.vertices[corner]](uint32_t reg, std::array<float, 4>& value) {
        if (reg >= source.inputs.size() || !(source.known & (1u << reg))) {
          return false;
        }
        value = source.inputs[reg];
        return true;
      };
    };
    std::vector<uint32_t> outputNodes, outputTargets;
    for (uint32_t reg = 0; reg < feeds.size(); ++reg) {
      for (uint32_t lane = 0; lane < 4 && feeds[reg] >= 0; ++lane) {
        outputNodes.push_back(vs.outputs[feeds[reg]][lane]);
        outputTargets.push_back(reg * 4 + lane);
      }
    }
    RepeatedEvaluation vertexOutputs(vs, outputNodes, draw.vertexConstants, draw.vertexBools);
    RepeatedEvaluation clipPosition(vs, { vs.clipPosition.begin(), vs.clipPosition.end() },
                                    draw.positionConstants ? draw.positionConstants : draw.vertexConstants, draw.vertexBools);
    RepeatedEvaluation coordinates(ps, { colourCoordinates[0], colourCoordinates[1], mapCoordinates[0], mapCoordinates[1] },
                                   draw.pixelConstants, draw.pixelBools);
    // The outputs of each corner are the same for every candidate.
    std::vector<Registers> outputs;
    std::vector<float> results(std::max<size_t>(outputNodes.size(), 4));

    enum : uint32_t { kUnfollowed, kOffCoordinates, kOffAxes, kGood, kOutcomes };
    // The area of the triangles per outcome, for the candidate tried last.
    std::array<float, kOutcomes> area = {};
    BumpDirection problem = BumpDirection::NoTriangles;
    const size_t triangles = draw.vertices.size() / 3;
    for (const NormalCandidate& candidate : candidates) {
      const bool lightTurned = candidate.light[0] != 0;
      RepeatedEvaluation normal(ps, { candidate.map.begin(), candidate.map.end() }, draw.pixelConstants, draw.pixelBools);
      std::optional<RepeatedEvaluation> position;
      // What the turned light reads and the light itself, for a light that comes from each way along x, y and z. Only one
      // of the two shaders reads the light, and the other one needs no evaluation of its own per way.
      std::vector<RepeatedEvaluation> lightFeeds, lights;
      if (lightTurned) {
        position.emplace(vs, std::vector<uint32_t>(candidate.position.begin(), candidate.position.end()), draw.vertexConstants, draw.vertexBools);
        const auto moved = [&candidate](const DxsoShaderMath::Constants& constants, uint32_t way) -> DxsoShaderMath::Constants {
          return [&constants, &candidate, way](uint32_t reg) {
            // From far away a lamp is a direction too.
            constexpr float kFar = 16777216.f;
            std::array<float, 4> value = constants(reg);
            for (uint32_t lane = 0; lane < 3 && reg == candidate.lightRegister; ++lane) {
              value[lane] = lane != way / 2 ? 0.f : way % 2 == 0 ? kFar : -kFar;
            }
            return value;
          };
        };
        const std::vector<uint32_t> lanes(candidate.light.begin(), candidate.light.end());
        for (uint32_t way = 0; way < 6; ++way) {
          if (candidate.lightInVertexShader || way == 0) {
            lightFeeds.emplace_back(vs, candidate.feeds, candidate.lightInVertexShader ? moved(draw.vertexConstants, way) : draw.vertexConstants, draw.vertexBools);
          }
          if (!candidate.lightInVertexShader || way == 0) {
            lights.emplace_back(ps, lanes, candidate.lightInVertexShader ? draw.pixelConstants : moved(draw.pixelConstants, way), draw.pixelBools);
          }
        }
        results.resize(std::max(results.size(), candidate.feeds.size()));
      }
      area = {};
      // The area per pair of directions: bit 0 set when X is turned over, bit 1 when Y is.
      std::array<float, 4> votes = {};
      // The cosines between the map's axes and the texture coordinates, times the area, for the same pairs.
      std::array<std::array<float, 2>, 4> along = {};
      for (size_t t = 0; t < triangles; ++t) {
        // A candidate that fits none of the first triangles fits no draw.
        constexpr size_t kFirstTriangles = 8;
        if (t == kFirstTriangles && area[kGood] == 0.f && area[kUnfollowed] + area[kOffCoordinates] + area[kOffAxes] > 0.f) {
          break;
        }
        std::array<Vertex, 3> corners;
        bool followed = true;
        while (outputs.size() < (t + 1) * 3) {
          vertexOutputs.run(attributesOf(outputs.size()), {}, results.data());
          Registers& registers = outputs.emplace_back();
          for (auto& output : registers) {
            output.fill(std::numeric_limits<float>::quiet_NaN());
          }
          for (size_t i = 0; i < outputTargets.size(); ++i) {
            registers[outputTargets[i] / 4][outputTargets[i] % 4] = results[i];
          }
        }
        for (uint32_t c = 0; c < 3 && followed; ++c) {
          Vertex& vertex = corners[c];
          vertex.outputs = outputs[t * 3 + c];
          if (lightTurned) {
            followed = position->run(attributesOf(t * 3 + c), {}, vertex.position.data());
          } else {
            float clip[4];
            if (!clipPosition.run(attributesOf(t * 3 + c), {}, clip)) {
              followed = false;
              break;
            }
            std::array<float, 4> world = {};
            for (uint32_t row = 0; row < 4; ++row) {
              for (uint32_t column = 0; column < 4; ++column) {
                world[row] += draw.clipToWorld[column][row] * clip[column];
              }
            }
            for (uint32_t lane = 0; lane < 3; ++lane) {
              vertex.position[lane] = world[lane] / world[3];
              followed &= std::isfinite(vertex.position[lane]);
            }
          }
        }
        if (!followed) {
          area[kUnfollowed] += 1.f;
          continue;
        }
        const Vec3 e1 = minus(corners[0].position, corners[2].position), e2 = minus(corners[1].position, corners[2].position);
        const Vec3 face = cross3(e1, e2);
        const float size = length3(face) * 0.5f;
        if (!(size > 0.f) || !std::isfinite(size)) {
          continue;
        }

        // A pixel's inputs at one corner, or between the three.
        const auto pixelInputs = [](const Registers& registers) -> DxsoShaderMath::Inputs {
          return [&registers](uint32_t reg, std::array<float, 4>& value) { value = registers[reg]; return true; };
        };
        Registers middle = {};
        for (uint32_t reg = 0; reg < middle.size(); ++reg) {
          for (uint32_t lane = 0; lane < 4; ++lane) {
            middle[reg][lane] = (corners[0].outputs[reg][lane] + corners[1].outputs[reg][lane] + corners[2].outputs[reg][lane]) / 3.f;
          }
        }
        // The map's own axes in the space the light was turned from: how the turned light answers when the light comes
        // from each way along x, y and z.
        std::array<Vec3, 3> axes = {};
        Registers between = {};
        for (uint32_t way = 0; way < 6 && lightTurned && followed; ++way) {
          if (way < lightFeeds.size()) {
            between = {};
            for (uint32_t c = 0; c < 3 && followed; ++c) {
              followed = lightFeeds[way].run(attributesOf(t * 3 + c), {}, results.data());
              for (size_t i = 0; i < candidate.feeds.size() && followed; ++i) {
                between[candidate.feedTargets[i] / 4][candidate.feedTargets[i] % 4] += results[i] / 3.f;
              }
            }
          }
          float light[3];
          followed = followed && lights[way < lights.size() ? way : 0].run(pixelInputs(between), {}, light);
          for (uint32_t axis = 0; axis < 3 && followed; ++axis) {
            axes[axis][way / 2] += way % 2 == 0 ? light[axis] : -light[axis];
          }
        }
        // Samplers other than the map read as middle grey, which moves no coordinates in a parallax shader.
        const DxsoShaderMath::Inputs grey = [](uint32_t, std::array<float, 4>& texel) {
          texel = { 0.5f, 0.5f, 0.5f, 0.5f };
          return true;
        };
        bool sameCoordinates = true;
        for (int c = 0; c < 3 && followed; ++c) {
          float values[4];
          followed &= coordinates.run(pixelInputs(corners[c].outputs), grey, values);
          corners[c].coordinates = { values[0], values[1] };
          for (uint32_t axis = 0; axis < 2; ++axis) {
            sameCoordinates &= std::abs(values[axis] - values[2 + axis]) <= 1e-4f * (1.f + std::abs(values[axis]));
          }
        }
        // The normal with the map flat and bent each way. The map's other samplers read as middle grey.
        constexpr float kBend = 0.3f;
        const float bends[5][2] = { { 0.f, 0.f }, { kBend, 0.f }, { -kBend, 0.f }, { 0.f, kBend }, { 0.f, -kBend } };
        std::array<Vec3, 5> normals;
        for (uint32_t b = 0; b < 5 && followed; ++b) {
          const float x = 0.5f + 0.5f * bends[b][0], y = 0.5f + 0.5f * bends[b][1];
          const DxsoShaderMath::Inputs textures = [&](uint32_t sampler, std::array<float, 4>& texel) {
            texel = { 0.5f, 0.5f, 0.5f, 0.5f };
            if (sampler == draw.sampler) {
              const float z = 0.5f + 0.5f * std::sqrt(1.f - bends[b][0] * bends[b][0] - bends[b][1] * bends[b][1]);
              texel = draw.alphaGreen ? std::array<float, 4> { y, y, y, x } : std::array<float, 4> { x, y, z, 1.f };
            }
            return true;
          };
          followed &= normal.run(pixelInputs(middle), textures, normals[b].data());
          if (lightTurned) {
            const Vec3 along = normals[b];
            for (uint32_t lane = 0; lane < 3; ++lane) {
              normals[b][lane] = along[0] * axes[0][lane] + along[1] * axes[1][lane] + along[2] * axes[2][lane];
            }
          }
        }
        if (!followed) {
          area[kUnfollowed] += size;
          continue;
        }
        if (!sameCoordinates) {
          area[kOffCoordinates] += size;
          continue;
        }

        // The way the colour runs over the triangle, as the ray tracer works it out: U and V laid into the plane across
        // the normal.
        const auto& uv = corners;
        const float u1 = uv[0].coordinates[0] - uv[2].coordinates[0], v1 = uv[0].coordinates[1] - uv[2].coordinates[1];
        const float u2 = uv[1].coordinates[0] - uv[2].coordinates[0], v2 = uv[1].coordinates[1] - uv[2].coordinates[1];
        const float determinant = u1 * v2 - v1 * u2;
        if (std::abs(determinant) < 1e-8f) {
          // The ray tracer makes up axes here, and the map has one colour along one way.
          continue;
        }
        const Vec3& flat = normals[0];
        const float flatSquared = dot3(flat, flat);
        const auto across = [&](const Vec3& direction) { return blend(direction, 1.f, flat, -dot3(direction, flat) / flatSquared); };
        const float turn = determinant < 0.f ? -1.f : 1.f;
        const Vec3 alongU = across(blend(e1, v2 * turn, e2, -v1 * turn)), alongV = across(blend(e1, -u2 * turn, e2, u1 * turn));
        const float cosX = cosine(across(minus(normals[1], normals[2])), alongU);
        const float cosY = cosine(across(minus(normals[3], normals[4])), alongV);
        // Pictures are stretched here and there on rocks and other uneven shapes, so one triangle may be further off
        // than the whole draw.
        constexpr float kAlong = 0.5f, kFacing = 0.5f;
        if (!(std::abs(cosine(flat, face)) >= kFacing) || !(std::abs(cosX) >= kAlong) || !(std::abs(cosY) >= kAlong)) {
          area[kOffAxes] += size;
          continue;
        }
        area[kGood] += size;
        const size_t pair = (cosX < 0.f ? 1 : 0) | (cosY < 0.f ? 2 : 0);
        votes[pair] += size;
        along[pair][0] += size * std::abs(cosX);
        along[pair][1] += size * std::abs(cosY);
      }

      const float total = area[kUnfollowed] + area[kOffCoordinates] + area[kOffAxes] + area[kGood];
      if (!(total > 0.f)) {
        continue;
      }
      const size_t best = size_t(std::max_element(votes.begin(), votes.end()) - votes.begin());
      constexpr float kMostArea = 0.9f;
      // 30 degrees on average.
      constexpr float kAverageAlong = 0.866f;
      const bool followsCoordinates = std::min(along[best][0], along[best][1]) >= kAverageAlong * votes[best];
      if (votes[best] >= kMostArea * total && followsCoordinates) {
        result.direction = BumpDirection::Proven;
        result.flipX = (best & 1) != 0;
        result.flipY = (best & 2) != 0;
        return result;
      }
      // The candidate that came furthest gives the reason.
      const BumpDirection reason = area[kGood] >= kMostArea * total && followsCoordinates ? BumpDirection::Mixed
        : area[kOffCoordinates] > 0.f ? BumpDirection::OtherCoordinates
        : area[kUnfollowed] > 0.5f * total ? BumpDirection::NotFollowed : BumpDirection::NotAlongCoordinates;
      const auto rank = [](BumpDirection value) {
        return value == BumpDirection::Mixed ? 4 : value == BumpDirection::OtherCoordinates ? 3
          : value == BumpDirection::NotAlongCoordinates ? 2 : value == BumpDirection::NotFollowed ? 1 : 0;
      };
      problem = rank(reason) > rank(problem) ? reason : problem;
    }
    result.direction = problem;
    return result;
  }

  namespace {
    // A made-up number for one register component in one sample, the same each time it is asked for.
    float sampleValue(uint32_t sample, uint32_t kind, uint32_t reg, uint32_t lane) {
      uint32_t x = (sample + 1) * 0x9e3779b9u ^ (kind + 1) * 0x85ebca6bu ^ (reg + 1) * 0xc2b2ae35u ^ (lane + 1) * 0x27d4eb2fu;
      x = (x ^ (x >> 15)) * 0x2c1b3c6du;
      x = (x ^ (x >> 12)) * 0x297a2d39u;
      return float((x ^ (x >> 15)) & 0xffffu) / 65535.f;
    }
  }

  bool evaluateClipPositions(const DxsoShaderMath& math, const DxsoShaderMath::Constants& constants,
                             const std::array<float, 4>* points, size_t count, float (*clip)[4]) {
    if (math.positionInput < 0 || std::any_of(math.clipPosition.begin(), math.clipPosition.end(), [](uint32_t node) { return node == 0; })) {
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      const auto inputs = [&](uint32_t reg, std::array<float, 4>& value) {
        if (reg != uint32_t(math.positionInput)) {
          return false;
        }
        value = points[i];
        return true;
      };
      if (!math.evaluateMany(math.clipPosition.data(), 4, constants, clip[i], inputs)) {
        return false;
      }
    }
    return true;
  }

  std::vector<uint32_t> constantChoices(const DxsoShaderMath& math) {
    constexpr size_t kMaxChoices = 64;
    std::vector<uint32_t> choices;
    for (uint32_t id = 1; id < math.nodes.size() && choices.size() < kMaxChoices; ++id) {
      const DxsoMathNode& node = math.nodes[id];
      const bool selects = node.op == Op::Select && node.args[0] != 0 && math.nodes[node.args[0]].uniform &&
                           math.nodes[node.args[0]].op != Op::Literal;
      if (selects || node.op == Op::Switch) {
        choices.push_back(id);
      }
    }
    return choices;
  }

  std::optional<uint64_t> takenChoices(const DxsoShaderMath& math, const std::vector<uint32_t>& choices,
                                       const DxsoShaderMath::Constants& constants, const DxsoShaderMath::Bools& bools) {
    std::vector<uint32_t> conditions;
    for (const uint32_t id : choices) {
      if (math.nodes[id].op == Op::Select) {
        conditions.push_back(math.nodes[id].args[0]);
      }
    }
    std::vector<float> values(conditions.size());
    if (!conditions.empty() && !math.evaluateMany(conditions.data(), conditions.size(), constants, values.data(), {}, {}, bools)) {
      return std::nullopt;
    }
    uint64_t taken = 0;
    size_t condition = 0;
    for (size_t i = 0; i < choices.size(); ++i) {
      const DxsoMathNode& node = math.nodes[choices[i]];
      const bool first = node.op == Op::Switch ? bools(node.reg) : values[condition++] >= 0.f;
      taken |= uint64_t(first ? 1 : 0) << i;
    }
    return taken;
  }

  DxsoShaderMath withChoices(DxsoShaderMath math, const std::vector<uint32_t>& choices, uint64_t taken) {
    // A node's arguments come before it, so a choice inside another one is replaced first.
    for (size_t i = 0; i < choices.size(); ++i) {
      const DxsoMathNode node = math.nodes[choices[i]];
      const uint32_t firstSide = node.op == Op::Switch ? 0 : 1;
      math.nodes[choices[i]] = math.nodes[node.args[firstSide + (((taken >> i) & 1) != 0 ? 0 : 1)]];
    }
    return math;
  }

  DxsoVertexColorUse findVertexColorUse(const DxsoShaderMath& math, uint32_t sampler) {
    constexpr uint32_t kSamples = 24;
    constexpr uint32_t kNeeded = 6;
    constexpr float kTolerance = 1e-3f;
    enum Kind : uint32_t { kConstant, kInput, kTexel, kOtherTexel, kBool };
    using Lanes = std::array<float, 4>;
    using Fill = std::function<void(uint32_t, Lanes&)>;

    // One channel of oC0 in one sample. `input` and `texel` change the made-up values of an input register and a texel.
    const auto output = [&](uint32_t lane, uint32_t sample, Kind texels, const Fill& input, const Fill& texel, float& result) {
      const auto values = [sample](Kind kind, uint32_t reg) {
        Lanes value;
        for (uint32_t i = 0; i < 4; ++i) { value[i] = sampleValue(sample, kind, reg, i); }
        return value;
      };
      const auto constants = [&](uint32_t reg) {
        // Every second sample has negative constants too.
        Lanes value = values(kConstant, reg);
        for (float& v : value) { v = (sample & 1) != 0 ? 2.f * v - 1.f : v; }
        return value;
      };
      const auto inputs = [&](uint32_t reg, Lanes& value) { value = values(kInput, reg); input(reg, value); return true; };
      const auto textures = [&](uint32_t reg, Lanes& value) { value = values(texels, reg); texel(reg, value); return true; };
      const auto bools = [&](uint32_t reg) { return sampleValue(sample, kBool, reg, 0) > 0.5f; };
      return math.outputs[0][lane] != 0 && math.evaluate(math.outputs[0][lane], constants, result, inputs, textures, bools);
    };
    // Sets one channel of one register, and changes its other channels among the first `moved`.
    const auto set = [](uint32_t reg, uint32_t lane, float own, uint32_t moved) {
      return [reg, lane, own, moved](uint32_t r, Lanes& value) {
        if (r == reg) {
          for (uint32_t i = 0; i < 4; ++i) { value[i] = i == lane ? own : i < moved ? 1.f - value[i] : value[i]; }
        }
      };
    };
    const Fill asIs = [](uint32_t, Lanes&) {};

    const bool hasTexture = sampler != kNoColourSampler;
    // Whether the register scales the colour. Every texture has to go with it, or with `own` the color of `sampler`: a
    // highlight whose strength another texture holds stays without the surface's color.
    const auto scalesColor = [&](uint32_t reg, bool own) {
      const auto other = [&](uint32_t lane, uint32_t sample, const Fill& input, float& result) {
        const Fill ownColor = [&](uint32_t r, Lanes& value) {
          for (uint32_t i = 0; r == sampler && i < 3; ++i) { value[i] = sampleValue(sample, kOtherTexel, r, i); }
        };
        return output(lane, sample, own ? kTexel : kOtherTexel, input, own ? ownColor : asIs, result);
      };
      for (uint32_t lane = 0; lane < 3; ++lane) {
        uint32_t shown = 0, textured = 0;
        for (uint32_t sample = 0; sample < kSamples; ++sample) {
          float none, otherNone, full, otherFull;
          if (!output(lane, sample, kTexel, set(reg, lane, 0.f, 0), asIs, none) ||
              !other(lane, sample, set(reg, lane, 0.f, 0), otherNone) ||
              !output(lane, sample, kTexel, set(reg, lane, 1.f, 0), asIs, full) ||
              !other(lane, sample, set(reg, lane, 1.f, 0), otherFull)) {
            continue;
          }
          const float tolerance = kTolerance * std::max(1.f, std::max(std::abs(none), std::abs(full)));
          if (std::abs(otherNone - none) > tolerance) {
            return false;
          }
          // This sample's constants hide the surface, as a light that is off does.
          const float span = full - none;
          if (std::abs(span) <= 10.f * tolerance) {
            continue;
          }
          float value;
          for (const float part : { 0.25f, 0.6f }) {
            if (!output(lane, sample, kTexel, set(reg, lane, part, 0), asIs, value) ||
                std::abs(value - (none + span * part)) > tolerance) {
              return false;
            }
          }
          // Another color channel that changes the result makes it a mix of channels, such as a grey tone. The alpha may
          // have a use of its own, such as the weight of a layer.
          if (!output(lane, sample, kTexel, set(reg, lane, 1.f, 3), asIs, value) || std::abs(value - full) > tolerance) {
            return false;
          }
          ++shown;
          textured += std::abs(otherFull - full) > tolerance ? 1 : 0;
        }
        if (shown < kNeeded || (hasTexture && textured * 2 < kNeeded)) {
          return false;
        }
      }
      return true;
    };

    // Whether oC0's alpha is the texel's alpha times one component of the register, scaled by what neither changes.
    const auto scalesAlpha = [&](uint32_t reg, uint32_t component) {
      constexpr uint32_t kAlpha = 3;
      uint32_t shown = 0;
      for (uint32_t sample = 0; sample < kSamples; ++sample) {
        const auto at = [&](float texel, float own, bool moveTexel, bool moveInput, float& result) {
          return output(kAlpha, sample, kTexel, set(reg, component, own, moveInput ? 3 : 0), set(sampler, kAlpha, texel, moveTexel ? 3 : 0), result);
        };
        float none, onlyTexel, onlyInput, both;
        if (!at(0.f, 0.f, false, false, none) || !at(1.f, 0.f, false, false, onlyTexel) || !at(0.f, 1.f, false, false, onlyInput) ||
            !at(1.f, 1.f, false, false, both)) {
          continue;
        }
        // Nothing is added to the product: what is added would show the sheet's whole square.
        const float tolerance = kTolerance * std::max(1.f, std::abs(both));
        if (std::abs(none) > tolerance || std::abs(onlyTexel) > tolerance || (hasTexture && std::abs(onlyInput) > tolerance)) {
          return false;
        }
        if (std::abs(both) <= 10.f * tolerance) {
          continue;
        }
        constexpr std::array<std::array<float, 2>, 3> kPoints = { { { 0.5f, 0.5f }, { 0.75f, 0.25f }, { 0.2f, 0.9f } } };
        float value;
        for (const auto& [texel, own] : kPoints) {
          if (!at(texel, own, false, false, value) || std::abs(value - both * (hasTexture ? texel : 1.f) * own) > tolerance) {
            return false;
          }
        }
        if (!at(1.f, 1.f, true, false, value) || std::abs(value - both) > tolerance ||
            !at(1.f, 1.f, false, true, value) || std::abs(value - both) > tolerance) {
          return false;
        }
        ++shown;
      }
      return shown >= kNeeded;
    };

    DxsoVertexColorUse use;
    for (uint32_t sample = 0; sample < kSamples && !use.evaluated; ++sample) {
      float value;
      use.evaluated = output(0, sample, kTexel, asIs, asIs, value) && output(1, sample, kTexel, asIs, asIs, value) &&
                      output(2, sample, kTexel, asIs, asIs, value);
    }
    for (uint32_t reg = 0; reg < math.inputSemantics.size(); ++reg) {
      if (math.inputSemantics[reg] >= 0) {
        use.color |= uint16_t(scalesColor(reg, false) || (hasTexture && scalesColor(reg, true)) ? 1u << reg : 0u);
        use.alpha |= uint16_t(scalesAlpha(reg, 3) ? 1u << reg : 0u);
        for (uint32_t component = 0; component < 3; ++component) {
          use.fades |= uint64_t(scalesAlpha(reg, component) ? 1u : 0u) << (reg * 4 + component);
        }
      }
    }
    return use;
  }

  DxsoWeightedTint findWeightedTint(const DxsoShaderMath& math, uint32_t sampler, uint64_t weights) {
    constexpr uint32_t kSamples = 24;
    constexpr uint32_t kNeeded = 6;
    constexpr float kTolerance = 1e-2f;
    enum Kind : uint32_t { kConstant, kInput, kTexel, kBool };
    using Lanes = std::array<float, 4>;

    // The registers that reach each channel of the colour with the component of the same name.
    std::array<std::vector<uint32_t>, 3> read;
    uint64_t inputs = 0;
    for (uint32_t lane = 0; lane < 3; ++lane) {
      std::vector<bool> seen(math.nodes.size(), false);
      std::vector<uint32_t> open(1, math.outputs[0][lane]);
      while (!open.empty()) {
        const uint32_t id = open.back();
        open.pop_back();
        if (id == 0 || id >= math.nodes.size() || seen[id]) {
          continue;
        }
        seen[id] = true;
        const DxsoMathNode& node = math.nodes[id];
        if (node.op == Op::Constant && node.component == lane) {
          read[lane].push_back(node.reg);
        } else if (node.op == Op::Input && node.reg < 16) {
          inputs |= uint64_t(1) << (node.reg * 4 + node.component);
        }
        open.insert(open.end(), node.args.begin(), node.args.end());
      }
      std::sort(read[lane].begin(), read[lane].end());
      read[lane].erase(std::unique(read[lane].begin(), read[lane].end()), read[lane].end());
    }
    std::vector<uint32_t> registers;
    for (const uint32_t reg : read[0]) {
      if (std::binary_search(read[1].begin(), read[1].end(), reg) && std::binary_search(read[2].begin(), read[2].end(), reg)) {
        registers.push_back(reg);
      }
    }

    for (const uint32_t constant : registers) {
      for (uint32_t weight = 0; weight < 64; ++weight) {
        if ((((weights & inputs) >> weight) & 1u) == 0) {
          continue;
        }
        // How much one channel of the sampler's texel adds to the same channel of oC0. moveOthers changes the tint's other
        // channels.
        const auto slope = [&](uint32_t sample, uint32_t lane, float tint, float amount, bool moveOthers) {
          const auto values = [sample](Kind kind, uint32_t reg) {
            Lanes value;
            for (uint32_t i = 0; i < 4; ++i) { value[i] = sampleValue(sample, kind, reg, i); }
            return value;
          };
          std::array<float, 2> ends;
          for (uint32_t end = 0; end < 2; ++end) {
            const auto constants = [&](uint32_t reg) {
              Lanes value = values(kConstant, reg);
              for (uint32_t i = 0; reg == constant && i < 3; ++i) { value[i] = i == lane ? tint : moveOthers ? 1.f - value[i] : value[i]; }
              return value;
            };
            const auto registerInputs = [&](uint32_t reg, Lanes& value) {
              value = values(kInput, reg);
              if (reg == weight / 4) { value[weight % 4] = amount; }
              return true;
            };
            const auto textures = [&](uint32_t reg, Lanes& value) {
              value = values(kTexel, reg);
              if (reg == sampler) { value[lane] = float(end); }
              return true;
            };
            const auto bools = [&](uint32_t reg) { return sampleValue(sample, kBool, reg, 0) > 0.5f; };
            if (math.outputs[0][lane] == 0 || !math.evaluate(math.outputs[0][lane], constants, ends[end], registerInputs, textures, bools)) {
              return std::numeric_limits<float>::quiet_NaN();
            }
          }
          return ends[1] - ends[0];
        };
        DxsoWeightedTint tint;
        uint32_t shown = 0;
        bool holds = true;
        for (uint32_t sample = 0; sample < kSamples && holds; ++sample) {
          for (uint32_t lane = 0; lane < 3 && holds; ++lane) {
            const float plain = slope(sample, lane, 0.3f, 0.f, false);
            // This sample's values hide the surface, as a cutout does.
            if (!(std::abs(plain) > 1e-3f)) {
              continue;
            }
            const float offset = slope(sample, lane, 0.f, 1.f, false) / plain;
            const float gain = slope(sample, lane, 1.f, 1.f, false) / plain - offset;
            if (shown == 0) {
              tint = { int(constant), weight / 4, weight % 4, gain, offset };
            }
            const auto agrees = [&](float a, float b) { return std::abs(a - b) <= kTolerance * std::max(1.f, std::abs(b)); };
            holds = agrees(slope(sample, lane, 0.8f, 0.f, true) / plain, 1.f) && std::abs(gain) > 10.f * kTolerance &&
                    agrees(gain, tint.gain) && agrees(offset, tint.offset) &&
                    agrees(slope(sample, lane, 0.4f, 0.3f, true) / plain, 1.f + 0.3f * (gain * 0.4f + offset - 1.f));
            ++shown;
          }
        }
        if (holds && shown >= 3 * kNeeded) {
          return tint;
        }
      }
    }
    return {};
  }

  namespace {
    int outputRegister(const DxsoShaderMath& math, int16_t semantic) {
      const auto found = std::find(math.outputSemantics.begin(), math.outputSemantics.end(), semantic);
      return found == math.outputSemantics.end() || semantic < 0 ? -1 : int(found - math.outputSemantics.begin());
    }

    uint16_t inputsRead(const DxsoShaderMath& math, const uint32_t* roots, uint32_t count) {
      std::vector<bool> seen(math.nodes.size(), false);
      std::vector<uint32_t> open(roots, roots + count);
      uint16_t read = 0;
      while (!open.empty()) {
        const uint32_t id = open.back();
        open.pop_back();
        if (id == 0 || id >= math.nodes.size()) {
          return UINT16_MAX;
        }
        if (seen[id]) {
          continue;
        }
        seen[id] = true;
        const DxsoMathNode& node = math.nodes[id];
        if (node.op == Op::Unknown) {
          return UINT16_MAX;
        }
        read |= node.op == Op::Input ? uint16_t(1u << (node.reg & 15)) : uint16_t(0);
        const uint32_t arguments = node.op == Op::Relative ? 1 : uint32_t(arity(node.op));
        open.insert(open.end(), node.args.begin(), node.args.begin() + arguments);
      }
      return read;
    }
  }

  uint16_t outputInputs(const DxsoShaderMath& math, int16_t outputSemantic, uint32_t firstLane, uint32_t lanes) {
    const int reg = outputRegister(math, outputSemantic);
    return reg < 0 ? UINT16_MAX : inputsRead(math, math.outputs[reg].data() + firstLane, lanes);
  }

  uint16_t positionInputs(const DxsoShaderMath& math) {
    return inputsRead(math, math.clipPosition.data(), uint32_t(math.clipPosition.size()));
  }

  int copiedInput(const DxsoShaderMath& math, int16_t outputSemantic, uint32_t firstLane, uint32_t lanes) {
    const int reg = outputRegister(math, outputSemantic);
    int input = -1;
    for (uint32_t lane = firstLane; lane < firstLane + lanes; ++lane) {
      const uint32_t id = reg < 0 ? 0 : math.outputs[reg][lane];
      const DxsoMathNode& node = math.nodes[id];
      if (id == 0 || node.op != Op::Input || node.component != lane || (input >= 0 && uint32_t(input) != node.reg)) {
        return -1;
      }
      input = int(node.reg);
    }
    return input;
  }

  DxsoKnownInputs literalInputs(const DxsoShaderMath& pixelMath, const DxsoShaderMath& vertexMath) {
    DxsoKnownInputs known;
    for (uint32_t reg = 0; reg < known.size(); ++reg) {
      known[reg].fill(std::numeric_limits<float>::quiet_NaN());
      const int output = outputRegister(vertexMath, pixelMath.inputSemantics[reg]);
      for (uint32_t lane = 0; output >= 0 && lane < 4; ++lane) {
        const DxsoMathNode& node = vertexMath.nodes[vertexMath.outputs[output][lane]];
        if (node.op == Op::Literal) {
          known[reg][lane] = node.value;
        }
      }
    }
    return known;
  }

  namespace {
    // Calls `visit` once for every node a value is worked out from. A texture read counts, its coordinates do not.
    template<typename Visit>
    void visitNodes(const DxsoShaderMath& math, std::vector<uint32_t> open, const Visit& visit) {
      std::vector<bool> seen(math.nodes.size(), false);
      while (!open.empty()) {
        const uint32_t id = open.back();
        open.pop_back();
        if (id >= math.nodes.size() || seen[id]) {
          continue;
        }
        seen[id] = true;
        visit(id, math.nodes[id]);
        open.insert(open.end(), math.nodes[id].args.begin(), math.nodes[id].args.begin() + arity(math.nodes[id].op));
      }
    }

    // The float constants that reach the roots, as sorted register times 4 plus component.
    // Empty when a register is picked by address or a node was not followed.
    std::optional<std::vector<uint32_t>> constantsOf(const DxsoShaderMath& math, std::vector<uint32_t> roots) {
      std::vector<uint32_t> constants;
      bool followed = true;
      visitNodes(math, std::move(roots), [&](uint32_t id, const DxsoMathNode& node) {
        followed &= id != 0 && node.op != Op::Unknown && node.op != Op::Relative;
        if (node.op == Op::Constant) {
          constants.push_back(node.reg * 4 + node.component);
        }
      });
      if (!followed) {
        return std::nullopt;
      }
      std::sort(constants.begin(), constants.end());
      constants.erase(std::unique(constants.begin(), constants.end()), constants.end());
      return constants;
    }
  }

  std::optional<std::vector<uint32_t>> choiceConstants(const DxsoShaderMath& math, const std::vector<uint32_t>& choices) {
    std::vector<uint32_t> conditions;
    for (const uint32_t id : choices) {
      if (math.nodes[id].op == Op::Select) {
        conditions.push_back(math.nodes[id].args[0]);
      }
    }
    return constantsOf(math, std::move(conditions));
  }

  std::optional<std::vector<uint32_t>> outputConstants(const DxsoShaderMath& math, int16_t outputSemantic, uint32_t lane) {
    const int reg = outputRegister(math, outputSemantic);
    return reg < 0 ? std::nullopt : constantsOf(math, { math.outputs[reg][lane] });
  }

  std::optional<std::vector<uint32_t>> alphaConstants(const DxsoShaderMath& math) {
    return constantsOf(math, { math.outputs[0][3] });
  }

  std::optional<float> constantOpacity(const DxsoShaderMath& math, uint32_t sampler, int vertexAlpha, const DxsoKnownInputs& known,
                                       const DxsoShaderMath::Constants& constants, const DxsoShaderMath::Bools& bools) {
    constexpr uint32_t kAlpha = 3;
    constexpr float kTolerance = 1e-3f;
    // More open values than this are only tried all at zero and all at one.
    constexpr size_t kMaxTriedApart = 4;
    using Lanes = std::array<float, 4>;
    struct OpenValue { bool texel; uint32_t reg; uint32_t lane; };
    std::vector<OpenValue> open;
    const uint32_t root = math.outputs[0][kAlpha];
    visitNodes(math, { root }, [&](uint32_t, const DxsoMathNode& node) {
      const bool texel = node.op == Op::Texture;
      const bool product = node.component == kAlpha && (texel ? node.reg == sampler : vertexAlpha >= 0 && node.reg == uint32_t(vertexAlpha));
      if (product || (!texel && (node.op != Op::Input || !std::isnan(known[node.reg & 15][node.component])))) {
        return;
      }
      const auto same = [&](const OpenValue& value) { return value.texel == texel && value.reg == node.reg && value.lane == node.component; };
      if (std::none_of(open.begin(), open.end(), same)) {
        open.push_back({ texel, node.reg, node.component });
      }
    });

    const bool apart = open.size() <= kMaxTriedApart;
    const uint32_t tries = apart ? 1u << open.size() : 2u;
    std::optional<float> largest;
    for (uint32_t bits = 0; bits < tries; ++bits) {
      const auto alphaAt = [&](float texelAlpha, float inputAlpha, float& result) {
        const auto fill = [&](bool texel, uint32_t reg, Lanes& value) {
          for (uint32_t lane = 0; lane < 4; ++lane) {
            const float literal = texel ? 0.f : known[reg & 15][lane];
            value[lane] = std::isnan(literal) ? 0.f : literal;
          }
          for (uint32_t i = 0; i < open.size(); ++i) {
            if (open[i].texel == texel && open[i].reg == reg) {
              value[open[i].lane] = ((bits >> (apart ? i : 0)) & 1) != 0 ? 1.f : 0.f;
            }
          }
          if (texel ? reg == sampler : vertexAlpha >= 0 && reg == uint32_t(vertexAlpha)) {
            value[kAlpha] = texel ? texelAlpha : inputAlpha;
          }
          return true;
        };
        return root != 0 && math.evaluate(root, constants, result, [&](uint32_t reg, Lanes& value) { return fill(false, reg, value); },
                                          [&](uint32_t reg, Lanes& value) { return fill(true, reg, value); }, bools);
      };
      float full, none, half;
      // A division by an open value that is zero has no answer.
      if (!alphaAt(1.f, 1.f, full) || !alphaAt(0.f, 1.f, none) || !alphaAt(0.5f, 1.f, half)) {
        continue;
      }
      const float tolerance = kTolerance * std::max(1.f, std::abs(full));
      if (sampler != kNoColourSampler && (std::abs(none) > tolerance || std::abs(half - 0.5f * full) > tolerance)) {
        return std::nullopt;
      }
      if (vertexAlpha >= 0 && (!alphaAt(1.f, 0.f, none) || !alphaAt(1.f, 0.5f, half) || std::abs(none) > tolerance ||
                               std::abs(half - 0.5f * full) > tolerance)) {
        return std::nullopt;
      }
      largest = std::max(largest.value_or(0.f), full);
    }
    return largest;
  }

  namespace {
    // The channels of a sampler's texel that a value reads, as a bit mask.
    uint32_t texelLanes(const DxsoShaderMath& math, uint32_t root, uint32_t sampler) {
      uint32_t lanes = 0;
      visitNodes(math, { root }, [&](uint32_t, const DxsoMathNode& node) {
        lanes |= node.op == Op::Texture && node.reg == sampler ? 1u << (node.component & 3) : 0u;
      });
      return lanes;
    }

    // Whether two values are worked out the same way. A compiler may repeat one product for every colour channel.
    // `budget` bounds the comparisons, and a pair past it counts as different.
    bool sameValue(const DxsoShaderMath& math, uint32_t a, uint32_t b, uint32_t& budget) {
      if (a == b) {
        return true;
      }
      if (a == 0 || b == 0 || budget == 0) {
        return false;
      }
      --budget;
      const DxsoMathNode& x = math.nodes[a];
      const DxsoMathNode& y = math.nodes[b];
      if (x.op != y.op || x.op == Op::Unknown || x.reg != y.reg || x.component != y.component || x.value != y.value) {
        return false;
      }
      for (uint32_t arg = 0; arg < x.args.size(); ++arg) {
        if (!sameValue(math, x.args[arg], y.args[arg], budget)) {
          return false;
        }
      }
      return true;
    }

    // Takes the factor all three products share that reads the alpha of the sampler's texel alone out of them.
    // Returns the factor, and sets the lanes to the products without it.
    // Returns 0, and leaves the lanes as they are, when there is none.
    uint32_t splitAlphaFactor(DxsoShaderMath& math, std::array<uint32_t, 3>& lanes, uint32_t sampler, uint32_t depth) {
      constexpr uint32_t kMaxDepth = 16;
      if (depth == kMaxDepth || std::any_of(lanes.begin(), lanes.end(), [&](uint32_t id) { return math.nodes[id].op != Op::Mul; })) {
        return 0;
      }
      const auto side = [&](uint32_t lane, uint32_t arg) { return math.nodes[lanes[lane]].args[arg]; };
      for (uint32_t arg = 0; arg < 2; ++arg) {
        const uint32_t factor = side(0, arg);
        if (texelLanes(math, factor, sampler) != 8u) {
          continue;
        }
        // The side of each lane that holds the factor. 2 stands for none.
        std::array<uint32_t, 3> held = { arg, 2, 2 };
        for (uint32_t lane = 1; lane < 3; ++lane) {
          for (uint32_t other = 0; other < 2 && held[lane] == 2; ++other) {
            uint32_t budget = 256;
            held[lane] = sameValue(math, factor, side(lane, other), budget) ? other : 2;
          }
        }
        if (held[1] != 2 && held[2] != 2) {
          for (uint32_t lane = 0; lane < 3; ++lane) {
            lanes[lane] = side(lane, 1 - held[lane]);
          }
          return factor;
        }
      }
      for (uint32_t arg = 0; arg < 2; ++arg) {
        std::array<uint32_t, 3> inner = { side(0, arg), side(1, arg), side(2, arg) };
        const uint32_t factor = splitAlphaFactor(math, inner, sampler, depth + 1);
        if (factor != 0) {
          for (uint32_t lane = 0; lane < 3; ++lane) {
            DxsoMathNode product = math.nodes[lanes[lane]];
            product.args[arg] = inner[lane];
            lanes[lane] = uint32_t(math.nodes.size());
            math.nodes.push_back(product);
          }
          return factor;
        }
      }
      return 0;
    }
  }

  bool takeColourOpacity(DxsoShaderMath& math, uint32_t sampler, bool keepsAlpha) {
    auto& output = math.outputs[0];
    if (output[3] == 0 || (texelLanes(math, output[3], sampler) & 8u) != 0) {
      return false;
    }
    std::array<uint32_t, 3> colour = { output[0], output[1], output[2] };
    const uint32_t factor = splitAlphaFactor(math, colour, sampler, 0);
    if (factor == 0) {
      return false;
    }
    std::copy(colour.begin(), colour.end(), output.begin());
    uint32_t alpha = factor;
    if (keepsAlpha) {
      DxsoMathNode product;
      product.op = Op::Mul;
      product.args = { factor, output[3], 0 };
      product.uniform = math.nodes[factor].uniform && math.nodes[output[3]].uniform;
      alpha = uint32_t(math.nodes.size());
      math.nodes.push_back(product);
    }
    output[3] = alpha;
    return true;
  }

  bool canShowTexture(const DxsoShaderMath& pixelMath, uint32_t samplers, const DxsoShaderMath::Constants& constants,
                      const DxsoShaderMath::Bools& bools) {
    const auto& output = pixelMath.outputs[0];
    RepeatedEvaluation pixel(pixelMath, { output[0], output[1], output[2] }, constants, bools);
    // A fixed row of scattered values from 0 to 1.
    // Positive directions and bright normal maps face each other, so the lights shine on the surface.
    const auto scattered = [](uint32_t index) {
      const float value = float(index + 1) * 0.6180339887f;
      return value - std::floor(value);
    };
    constexpr uint32_t kTrials = 8;
    constexpr uint32_t kRegisters = 32;
    for (uint32_t trial = 0; trial < kTrials; ++trial) {
      const auto inputs = [&](uint32_t reg, std::array<float, 4>& value) {
        for (uint32_t lane = 0; lane < 4; ++lane) {
          value[lane] = scattered(((trial * 2) * kRegisters + reg) * 4 + lane);
        }
        return true;
      };
      for (uint32_t sampler = 0; sampler < 16; ++sampler) {
        if (((samplers >> sampler) & 1) == 0) {
          continue;
        }
        // The sampler's colour is black, then red, green and blue. The other samplers and its alpha keep their values.
        std::array<std::array<float, 3>, 4> shown = {};
        bool followed = true;
        for (uint32_t pass = 0; pass < shown.size(); ++pass) {
          const auto textures = [&](uint32_t reg, std::array<float, 4>& value) {
            for (uint32_t lane = 0; lane < 4; ++lane) {
              value[lane] = reg == sampler && lane < 3 ? (lane + 1 == pass ? 1.f : 0.f)
                                                       : 0.5f + 0.5f * scattered(((trial * 2 + 1) * kRegisters + reg) * 4 + lane);
            }
            return true;
          };
          followed = followed && pixel.run(inputs, textures, shown[pass].data());
        }
        if (!followed) {
          continue;
        }
        // A colour moves its own output channel only. A normal map or a mask moves all of them together.
        constexpr float kVisible = 1e-3f;
        constexpr float kOwnShare = 0.9f;
        bool any = false;
        bool own = true;
        for (uint32_t channel = 0; channel < 3; ++channel) {
          float all = 0.f;
          for (uint32_t lane = 0; lane < 3; ++lane) {
            all += std::abs(shown[channel + 1][lane] - shown[0][lane]);
          }
          if (all > kVisible) {
            any = true;
            own &= shown[channel + 1][channel] - shown[0][channel] >= kOwnShare * all;
          }
        }
        if (any && own) {
          return true;
        }
      }
    }
    return false;
  }
}
