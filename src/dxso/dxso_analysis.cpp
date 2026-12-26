#include "dxso_analysis.h"

#include <cmath>

namespace dxvk {

  DxsoBaseColor analyzeBaseColor(const DxsoProgramInfo& info, DxsoCodeIter iter, bool separateLighting,
                                 DxsoSamplerTexcoords* pSamplerTexcoords) {
    if (info.type() != DxsoProgramType::PixelShader || info.majorVersion() < 2 || info.majorVersion() > 3) {
      return {};
    }
    const uint32_t normalSamplers = separateLighting ? analyzeSamplerRoles(info,iter).normalMask : 0;
    struct Term {
      bool valid = false;
      bool opacity = false;
      bool varying = false;
      bool normal = false;
      bool normalization = false;
      bool lighting = false;
      bool uniformExpression = false;
      int sampler = -1;
      int constant = -1;
      int color = -1;
      int component = -1;
      float gain = 1.f;
    };
    struct Coord { int index = -1; uint32_t component = 0; };
    using Value = std::array<Term, 4>;
    std::array<Value, DxsoMaxTempRegs> temps = {};
    std::array<Value, 4> outputs = {};
    std::array<std::array<float, 4>, 256> constants = {};
    std::array<bool, 256> defined = {};
    std::array<int, 16> colors;
    std::array<int, 16> texcoords;
    colors.fill(-1); texcoords.fill(-1);
    // Pixel shader 2.x declares its inputs without usage. v0 and v1 are always the diffuse and specular colors.
    if (info.majorVersion() < 3) { colors[0] = 0; colors[1] = 1; }
    std::array<std::array<Coord, 4>, DxsoMaxTempRegs> coordinates = {};
    std::array<std::array<Coord, 2>, 16> samplerCoords = {};
    std::array<bool, 16> sampled = {};
    // For a sampler read at a second coordinate: that coordinate, and the one a lrp of the two reads takes first.
    std::array<std::array<Coord, 2>, 16> secondCoords = {};
    std::array<std::array<Coord, 2>, 16> blendedCoords = {};
    std::array<bool, 16> blended = {};
    std::array<bool, 16> ambiguous = {};
    // The sampler and coordinate a temporary register's value was read with, -1 for any other value.
    struct Read { int sampler = -1; std::array<Coord, 2> uv; };
    std::array<Read, DxsoMaxTempRegs> reads = {};
    const auto sameCoords = [](const std::array<Coord, 2>& a, const std::array<Coord, 2>& b) {
      return a[0].index == b[0].index && a[1].index == b[1].index && a[0].component == b[0].component && a[1].component == b[1].component;
    };
    const auto readCoord = [&](const DxsoRegister& reg, uint32_t lane) {
      if (reg.hasRelative || reg.modifier != DxsoRegModifier::None) { return Coord {}; }
      if (reg.id.type == DxsoRegisterType::Input && reg.id.num < texcoords.size()) {
        return Coord { texcoords[reg.id.num], reg.swizzle[lane] };
      }
      // Pixel shader 2.x reads texture coordinate n from register tn.
      if (info.majorVersion() < 3 && reg.id.type == DxsoRegisterType::Texture && reg.id.num < 8) {
        return Coord { int(reg.id.num), reg.swizzle[lane] };
      }
      if (reg.id.type == DxsoRegisterType::Temp && reg.id.num < coordinates.size()) {
        return coordinates[reg.id.num][reg.swizzle[lane]];
      }
      return Coord {};
    };
    const auto read = [&](const DxsoRegister& reg, uint32_t lane) {
      if (reg.hasRelative) { return Term {}; }
      const uint32_t component = reg.swizzle[lane];
      if (reg.id.type == DxsoRegisterType::Temp && reg.id.num < temps.size()) {
        auto t = temps[reg.id.num][component];
        if (reg.modifier != DxsoRegModifier::None && !(separateLighting && (t.varying || t.lighting || t.uniformExpression))) { return Term {}; }
        if (reg.modifier != DxsoRegModifier::None && t.uniformExpression && !t.lighting) { t.valid = false; }
        return t;
      }
      if (reg.modifier != DxsoRegModifier::None && !(separateLighting && reg.id.type == DxsoRegisterType::Const)) { return Term {}; }
      if (reg.id.type == DxsoRegisterType::Const && reg.id.num < constants.size()) {
        Term t; t.valid = reg.modifier == DxsoRegModifier::None; t.uniformExpression = true;
        if (defined[reg.id.num]) { t.gain = constants[reg.id.num][component]; }
        else { t.constant = int(reg.id.num); t.component = int(component); }
        return t;
      }
      if (reg.id.type == DxsoRegisterType::Input && reg.id.num < colors.size()) {
        Term t;
        if (colors[reg.id.num] == 0) { t.valid = true; t.color = 0; t.component = int(component); }
        else if (texcoords[reg.id.num] >= 0 && component == 3) { t.valid = true; t.opacity = true; }
        else if (separateLighting) { t.varying = true; }
        return t;
      }
      return Term {};
    };
    const auto lightingOnly = [](const Term& t) { return t.lighting && t.sampler < 0 && t.color < 0; };
    const auto light = [] { Term t; t.valid = true; t.lighting = true; return t; };
    const auto multiply = [&](Term a, const Term& b) {
      if (separateLighting) {
        if (a.varying || b.varying) {
          Term t; t.varying = true;
          t.normal = a.normal || b.normal || (a.varying && b.normalization) || (b.varying && a.normalization);
          return t;
        }
        if ((lightingOnly(a) && (b.valid || b.uniformExpression) && b.sampler < 0 && b.color < 0) ||
            (lightingOnly(b) && (a.valid || a.uniformExpression) && a.sampler < 0 && a.color < 0)) { return light(); }
      }
      if (!a.valid || !b.valid || (a.sampler >= 0 && b.sampler >= 0) ||
          (a.constant >= 0 && b.constant >= 0) || (a.color >= 0 && b.color >= 0)) { return Term {}; }
      if (a.component >= 0 && b.component >= 0 && a.component != b.component) { return Term {}; }
      a.sampler = std::max(a.sampler, b.sampler);
      a.constant = std::max(a.constant, b.constant);
      a.color = std::max(a.color, b.color);
      a.component = std::max(a.component, b.component);
      a.opacity |= b.opacity;
      a.lighting |= b.lighting;
      a.gain *= b.gain;
      return a;
    };
    const auto scalar = [](const Term& t) { return t.valid && t.sampler < 0 && t.constant < 0 && t.color < 0 && !t.opacity; };
    const auto uniform = [](const Term& t) { return (t.valid || t.uniformExpression) && t.sampler < 0 && t.color < 0 && !t.opacity; };
    const auto add = [&](const Term& a, const Term& b) {
      if (separateLighting) {
        if ((a.normal && scalar(b)) || (b.normal && scalar(a))) { return light(); }
        if (lightingOnly(a) && lightingOnly(b)) { return light(); }
        if (lightingOnly(a) && uniform(b)) { return light(); }
        if (lightingOnly(b) && uniform(a)) { return light(); }
        if (a.valid && a.sampler >= 0 && a.lighting && lightingOnly(b)) { return a; }
        if (b.valid && b.sampler >= 0 && b.lighting && lightingOnly(a)) { return b; }
      }
      if (a.valid && b.valid && a.sampler == b.sampler && a.constant == b.constant && a.color == b.color &&
          a.component == b.component && a.opacity == b.opacity) { auto t = a; t.gain += b.gain; return t; }
      Term t;
      t.varying = a.varying || b.varying;
      t.normal = a.normal || b.normal;
      return t;
    };
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      const auto& ctx = decoder.getInstructionContext();
      const auto op = ctx.instruction.opcode;
      if (ctx.instruction.predicated || ctx.dst.hasRelative) { return {}; }
      switch (op) {
      case DxsoOpcode::Call: case DxsoOpcode::CallNz: case DxsoOpcode::Loop: case DxsoOpcode::Ret:
      case DxsoOpcode::EndLoop: case DxsoOpcode::Label: case DxsoOpcode::Rep: case DxsoOpcode::EndRep:
      case DxsoOpcode::If: case DxsoOpcode::Ifc: case DxsoOpcode::Else: case DxsoOpcode::EndIf:
      case DxsoOpcode::Break: case DxsoOpcode::BreakC: case DxsoOpcode::BreakP: return {};
      default: break;
      }
      if (op == DxsoOpcode::Dcl) {
        if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dst.id.num < colors.size()) {
          if (ctx.dcl.semantic.usage == DxsoUsage::Color) { colors[ctx.dst.id.num] = int(ctx.dcl.semantic.usageIndex); }
          if (ctx.dcl.semantic.usage == DxsoUsage::Texcoord) { texcoords[ctx.dst.id.num] = int(ctx.dcl.semantic.usageIndex); }
        }
        continue;
      }
      if (op == DxsoOpcode::Def) {
        if (ctx.dst.id.num < constants.size()) {
          defined[ctx.dst.id.num] = true;
          for (uint32_t lane = 0; lane < 4; ++lane) { constants[ctx.dst.id.num][lane] = ctx.def.float32[lane]; }
        }
        continue;
      }
      if (op == DxsoOpcode::Nop || op == DxsoOpcode::Comment || op == DxsoOpcode::TexKill) { continue; }
      Value* pDestination = nullptr;
      if (ctx.dst.id.type == DxsoRegisterType::Temp && ctx.dst.id.num < temps.size()) { pDestination = &temps[ctx.dst.id.num]; }
      if (ctx.dst.id.type == DxsoRegisterType::ColorOut && ctx.dst.id.num < outputs.size()) { pDestination = &outputs[ctx.dst.id.num]; }
      if (pDestination == nullptr) { continue; }
      Value next = *pDestination;
      std::array<Coord, 4> nextCoord = {};
      int sample = -1;
      if (op == DxsoOpcode::Tex && ctx.src[1].id.type == DxsoRegisterType::Sampler && ctx.src[1].id.num < sampled.size()) {
        sample = int(ctx.src[1].id.num);
        const std::array<Coord, 2> uv = { readCoord(ctx.src[0], 0), readCoord(ctx.src[0], 1) };
        if (!sampled[sample]) { samplerCoords[sample] = uv; sampled[sample] = true; }
        else if (!sameCoords(samplerCoords[sample], uv)) {
          ambiguous[sample] = ambiguous[sample] || (secondCoords[sample][0].index >= 0 && !sameCoords(secondCoords[sample], uv)) ||
                              uv[0].index < 0;
          secondCoords[sample] = uv;
        }
        if (ctx.dst.id.type == DxsoRegisterType::Temp) { reads[ctx.dst.id.num] = { sample, uv }; }
      } else {
        const DxsoRegisterType weight = ctx.src[0].id.type;
        const bool interpolated = weight == DxsoRegisterType::Input || (info.majorVersion() < 3 && weight == DxsoRegisterType::Texture);
        if (op == DxsoOpcode::Lrp && interpolated && !ctx.src[1].hasRelative && !ctx.src[2].hasRelative &&
            ctx.src[1].id.type == DxsoRegisterType::Temp && ctx.src[1].id.num < reads.size() &&
            ctx.src[2].id.type == DxsoRegisterType::Temp && ctx.src[2].id.num < reads.size()) {
          const Read& first = reads[ctx.src[1].id.num];
          const Read& second = reads[ctx.src[2].id.num];
          if (first.sampler >= 0 && first.sampler == second.sampler && !sameCoords(first.uv, second.uv)) {
            auto& taken = blendedCoords[first.sampler];
            ambiguous[first.sampler] = ambiguous[first.sampler] || (blended[first.sampler] && !sameCoords(taken, first.uv));
            taken = first.uv;
            blended[first.sampler] = true;
          }
        }
        if (ctx.dst.id.type == DxsoRegisterType::Temp) { reads[ctx.dst.id.num] = {}; }
      }
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!ctx.dst.mask[lane]) {
          if (ctx.dst.id.type == DxsoRegisterType::Temp) { nextCoord[lane] = coordinates[ctx.dst.id.num][lane]; }
          continue;
        }
        Term t;
        if (sample >= 0) {
          if (separateLighting && (normalSamplers & (1u << sample))) { t.varying = true; }
          else { t.valid = true; t.sampler = sample; t.component = int(lane); }
        }
        else if (op == DxsoOpcode::Mov) { t = read(ctx.src[0], lane); nextCoord[lane] = readCoord(ctx.src[0], lane); }
        else if (op == DxsoOpcode::Mul) { t = multiply(read(ctx.src[0], lane), read(ctx.src[1], lane)); }
        else if (op == DxsoOpcode::Add) {
          const auto a = read(ctx.src[0], lane), b = read(ctx.src[1], lane);
          t = add(a, b);
        } else if (op == DxsoOpcode::Mad) {
          const auto c = read(ctx.src[2], lane);
          if (scalar(c) && c.gain == 0.f) { t = multiply(read(ctx.src[0], lane), read(ctx.src[1], lane)); }
          else if (separateLighting) { t = add(multiply(read(ctx.src[0], lane), read(ctx.src[1], lane)), c); }
        } else if (op == DxsoOpcode::Rcp || op == DxsoOpcode::Rsq) {
          const auto a = read(ctx.src[0], lane);
          if (a.valid && a.opacity && a.sampler < 0 && a.constant < 0 && a.color < 0) { t = a; }
          else if (separateLighting) { t = a; if (!a.lighting) { t.valid = false; } }
        } else if (separateLighting && op == DxsoOpcode::Lrp) {
          const auto a = read(ctx.src[0],lane), b = read(ctx.src[1],lane), c = read(ctx.src[2],lane);
          if (uniform(a) && ((lightingOnly(b) && uniform(c)) || (lightingOnly(c) && uniform(b)) ||
                             (lightingOnly(b) && lightingOnly(c)))) { t = light(); }
        } else if (separateLighting && (op == DxsoOpcode::Dp3 || op == DxsoOpcode::Nrm)) {
          bool normal = false, varying = false;
          for (uint32_t component = 0; component < 3; ++component) {
            auto a = read(ctx.src[0], component);
            auto b = op == DxsoOpcode::Dp3 ? read(ctx.src[1], component) : Term {};
            normal |= a.normal || b.normal;
            varying |= a.varying || b.varying;
          }
          if (op == DxsoOpcode::Nrm) { t.varying = varying; t.normal = varying; }
          else if (normal) { t = light(); }
          else {
            t.varying = varying;
            t.normalization = varying && ctx.src[0].id.type == ctx.src[1].id.type &&
              ctx.src[0].id.num == ctx.src[1].id.num && ctx.src[0].swizzle == ctx.src[1].swizzle;
          }
        } else if (separateLighting && (op == DxsoOpcode::Abs || op == DxsoOpcode::Max || op == DxsoOpcode::Min ||
                   op == DxsoOpcode::Pow || op == DxsoOpcode::Exp || op == DxsoOpcode::Log || op == DxsoOpcode::Frc)) {
          auto a = read(ctx.src[0], lane);
          auto b = read(ctx.src[1], lane);
          if (a.lighting || b.lighting || a.normal || b.normal) { t = light(); }
          else { t.varying = a.varying || b.varying; t.normal = a.normal || b.normal; }
        }
        if (separateLighting && sample < 0) {
          uint32_t sources = op == DxsoOpcode::Mov || op == DxsoOpcode::Rcp || op == DxsoOpcode::Rsq ||
            op == DxsoOpcode::Abs || op == DxsoOpcode::Frc || op == DxsoOpcode::Exp || op == DxsoOpcode::Log ||
            op == DxsoOpcode::SinCos ? 1u : op == DxsoOpcode::Mad || op == DxsoOpcode::Lrp ? 3u : 2u;
          t.uniformExpression = true;
          sources = std::min(sources, ctx.srcCount);
          for (uint32_t source = 0; source < sources; ++source) { t.uniformExpression &= read(ctx.src[source],lane).uniformExpression; }
        }
        if (ctx.dst.shift != 0) { t.valid = false; }
        next[lane] = t;
      }
      *pDestination = next;
      if (ctx.dst.id.type == DxsoRegisterType::Temp) { coordinates[ctx.dst.id.num] = nextCoord; }
    }
    for (uint32_t sampler = 0; sampler < samplerCoords.size(); ++sampler) {
      if (ambiguous[sampler] || (secondCoords[sampler][0].index >= 0 && !blended[sampler])) {
        samplerCoords[sampler] = {};
      } else if (blended[sampler]) {
        samplerCoords[sampler] = blendedCoords[sampler];
      }
    }
    if (pSamplerTexcoords != nullptr) {
      for (uint32_t sampler = 0; sampler < samplerCoords.size(); ++sampler) {
        const auto& uv = samplerCoords[sampler];
        if (sampled[sampler] && uv[0].index >= 0 && uv[0].index == uv[1].index && uv[0].component < 4 && uv[1].component < 4) {
          (*pSamplerTexcoords)[sampler] = { uv[0].index, uv[0].component | (uv[1].component << 2) };
        }
      }
    }
    // A clean textured primary output is the material.
    // Secondary targets only supply an unlit material when the primary output contains lighting, because G-buffer
    // passes also write uniform data such as light directions to them.
    for (uint32_t target : { 0u, 1u, 2u, 3u }) {
      const auto& rgb = outputs[target];
      const auto& r = rgb[0];
      if (!r.valid || (r.sampler < 0 && (target == 0 || r.constant < 0)) || r.gain <= 0.f) { continue; }
      bool same = true;
      for (uint32_t lane = 0; lane < 3; ++lane) {
        const auto& t = rgb[lane];
        same &= t.valid && t.sampler == r.sampler && t.constant == r.constant && t.color == r.color && t.gain == r.gain &&
                t.component == int(lane);
      }
      if (!same || (r.gain != 1.f && r.gain != 2.f && r.gain != 4.f)) { continue; }
      DxsoBaseColor material;
      material.valid = true;
      material.sampler = r.sampler;
      material.constant = r.constant;
      material.vertexColor = r.color == 0;
      material.gain = r.gain;
      if (r.sampler >= 0) {
        const auto& uv = samplerCoords[r.sampler];
        if (uv[0].index >= 0 && uv[0].index == uv[1].index && uv[0].component < 4 && uv[1].component < 4) {
          material.texcoord = uv[0].index;
          material.texcoordSwizzle = uv[0].component | (uv[1].component << 2);
        }
      }
      return material;
    }
    return {};
  }

  namespace {
    // A value known as scale times one channel of one texel plus bias. A literal has the scale 0 and no texel.
    struct Affine {
      bool known = false;
      uint32_t texel = 0;
      float scale = 0.f;
      float bias = 0.f;

      // Whether the texel's range of 0 to 1 is centred on 0, as a normal map is unpacked. Shaders write this in many ways,
      // such as 2x - 1, or x - 0.5 and then a sum with itself. Some move the centre by half a step of 8 bits.
      bool centred() const {
        constexpr float kStep = 1.f / 255.f;
        return known && scale != 0.f && std::abs(bias + 0.5f * scale) <= kStep * std::abs(scale);
      }
    };

    Affine affineSum(const Affine& a, const Affine& b) {
      const bool oneTexel = a.texel == b.texel || a.texel == 0 || b.texel == 0;
      return a.known && b.known && oneTexel ? Affine { true, a.texel != 0 ? a.texel : b.texel, a.scale + b.scale, a.bias + b.bias } : Affine {};
    }

    Affine affineProduct(const Affine& a, const Affine& b) {
      const Affine& factor = a.texel == 0 ? a : b;
      const Affine& other = a.texel == 0 ? b : a;
      return a.known && b.known && factor.texel == 0 ? Affine { true, other.texel, other.scale * factor.bias, other.bias * factor.bias } : Affine {};
    }

    // A mix of two texels with the same scale and bias, such as two levels of detail of one map, is a texel too.
    Affine affineMix(const Affine& a, const Affine& b, uint32_t& lastTexel) {
      if (!a.known || !b.known || a.scale == 0.f || a.scale != b.scale || a.bias != b.bias) { return Affine {}; }
      return Affine { true, a.texel == b.texel ? a.texel : ++lastTexel, a.scale, a.bias };
    }

    // The channels of the 16 samplers' texels are 1 to 64, and mixes of texels count on from there.
    constexpr uint32_t kTexels = 64;

    // The roles from the shader's evaluated values, which also cover branches, short loops and every kind of texture
    // read. A texture is a normal map when its values, centred on zero, go into a dot product and none of its channels
    // reaches the colour otherwise.
    DxsoSamplerRoles rolesFromMath(const DxsoShaderMath& math) {
      if (!math.supported) { return {}; }
      struct Value {
        uint32_t sampled = 0;
        uint32_t signedSample = 0;
        uint32_t normal = 0;
        // The channels that reach the value as colour, four bits per sampler.
        uint64_t color = 0;
        Affine affine;
      };
      std::vector<Value> values(math.nodes.size());
      std::vector<const DxsoMathDot*> dots(math.nodes.size(), nullptr);
      for (const DxsoMathDot& dot : math.dots) {
        if (dot.result != 0) { dots[dot.result] = &dot; }
      }
      const auto merge = [&](Value& to, uint32_t from) {
        to.sampled |= values[from].sampled;
        to.signedSample |= values[from].signedSample;
        to.normal |= values[from].normal;
        to.color |= values[from].color;
      };
      uint32_t lastTexel = kTexels;
      for (uint32_t id = 1; id < math.nodes.size(); ++id) {
        const DxsoMathNode& node = math.nodes[id];
        Value value;
        if (const DxsoMathDot* pDot = dots[id]) {
          for (uint32_t axis = 0; axis < 3; ++axis) {
            merge(value, pDot->a[axis]);
            merge(value, pDot->b[axis]);
          }
          value.normal |= value.signedSample;
          value.color = 0;
          values[id] = value;
          continue;
        }
        const Affine negative { true, 0, 0.f, -1.f };
        const auto affine = [&](uint32_t arg) { return values[node.args[arg]].affine; };
        switch (node.op) {
        case DxsoMathOp::Literal:
          value.affine = Affine { true, 0, 0.f, node.value };
          break;
        case DxsoMathOp::Texture:
          if (node.reg < 16 && node.component < 4) {
            value.sampled = 1u << node.reg;
            value.color = 1ull << (node.reg * 4 + node.component);
            value.affine = Affine { true, node.reg * 4 + node.component + 1, 1.f, 0.f };
          }
          break;
        case DxsoMathOp::Add:
          merge(value, node.args[0]); merge(value, node.args[1]);
          value.affine = affineSum(affine(0), affine(1));
          break;
        case DxsoMathOp::Mul: {
          merge(value, node.args[0]); merge(value, node.args[1]);
          value.affine = affineProduct(affine(0), affine(1));
          // A vector times one over its own length is a direction.
          for (uint32_t arg = 0; arg < 2; ++arg) {
            const DxsoMathNode& length = math.nodes[node.args[arg]];
            const DxsoMathDot* pLength = length.op == DxsoMathOp::Rsq ? dots[length.args[0]] : nullptr;
            const uint32_t other = node.args[1 - arg];
            if (pLength != nullptr && pLength->a == pLength->b && (pLength->a[0] == other || pLength->a[1] == other || pLength->a[2] == other)) {
              value.normal |= value.signedSample;
              value.color = 0;
            }
          }
          break;
        }
        case DxsoMathOp::Neg:
          merge(value, node.args[0]);
          value.affine = affineProduct(affine(0), negative);
          break;
        case DxsoMathOp::Select:
          merge(value, node.args[0]); merge(value, node.args[1]); merge(value, node.args[2]);
          value.affine = affineMix(affine(1), affine(2), lastTexel);
          break;
        case DxsoMathOp::Switch:
          merge(value, node.args[0]); merge(value, node.args[1]);
          value.affine = affineMix(affine(0), affine(1), lastTexel);
          break;
        case DxsoMathOp::Min: case DxsoMathOp::Max:
          merge(value, node.args[0]); merge(value, node.args[1]);
          break;
        case DxsoMathOp::Abs: case DxsoMathOp::Frc:
          merge(value, node.args[0]);
          break;
        case DxsoMathOp::Pow:
          merge(value, node.args[0]); merge(value, node.args[1]);
          value.color = 0;
          break;
        case DxsoMathOp::Rcp: case DxsoMathOp::Rsq: case DxsoMathOp::Exp: case DxsoMathOp::Log: case DxsoMathOp::Sin: case DxsoMathOp::Cos:
          merge(value, node.args[0]);
          value.color = 0;
          break;
        default:
          break;
        }
        if (value.affine.centred()) { value.signedSample |= value.sampled; }
        values[id] = value;
      }
      DxsoSamplerRoles roles;
      for (uint32_t target = 0; target < 4; ++target) {
        const std::array<uint32_t, 4>& output = math.outputs[target];
        for (uint32_t sampler = 0; sampler < 16; ++sampler) {
          uint32_t channels[3];
          for (uint32_t lane = 0; lane < 3; ++lane) {
            channels[lane] = uint32_t(values[output[lane]].color >> (sampler * 4)) & 0xfu;
          }
          // One channel that reaches red, green and blue alike is a mask or a strength.
          const bool one = channels[0] == channels[1] && channels[1] == channels[2] && (channels[0] & (channels[0] - 1)) == 0;
          roles.colorMask |= (channels[0] | channels[1] | channels[2]) != 0 && !one ? 1u << sampler : 0u;
        }
        for (uint32_t lane = 0; lane < 3; ++lane) { roles.normalMask |= values[output[lane]].normal; }
      }
      roles.normalMask &= ~roles.colorMask;
      roles.analyzed = true;
      return roles;
    }

    DxsoSamplerRoles rolesFromInstructions(const DxsoProgramInfo& info, DxsoCodeIter iter);
  }

  DxsoSamplerRoles analyzeSamplerRoles(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    if (info.type() != DxsoProgramType::PixelShader || info.majorVersion() > 3 ||
        (info.majorVersion() == 1 && info.minorVersion() > 3)) {
      return {};
    }
    const DxsoSamplerRoles roles = rolesFromInstructions(info, iter);
    return roles.analyzed || info.majorVersion() < 2 ? roles : rolesFromMath(analyzeShaderMath(info, iter, true));
  }

  namespace {
  // Follows the instructions one by one. No answer for a shader with one it does not know.
  DxsoSamplerRoles rolesFromInstructions(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    struct Lane {
      uint32_t sampled = 0;
      uint32_t signedSample = 0;
      uint32_t normal = 0;
      uint32_t color = 0;
      Affine affine;
    };
    using Value = std::array<Lane, 4>;
    std::array<Value, DxsoMaxTempRegs> temps = {};
    std::array<Value, DxsoMaxTextureRegs> textures = {};
    std::array<std::array<float, 4>, 256> constants = {};
    std::array<bool, 256> defined = {};
    std::array<Value, 4> outputs = {};
    uint32_t lastTexel = kTexels;
    const auto merge = [](Lane& dst, const Lane& src) {
      dst.sampled |= src.sampled;
      dst.signedSample |= src.signedSample;
      dst.normal |= src.normal;
      dst.color |= src.color;
    };
    const auto read = [&](const DxsoRegister& reg, uint32_t lane) {
      Lane value;
      const uint32_t component = reg.swizzle[lane];
      if (reg.id.type == DxsoRegisterType::Temp && reg.id.num < temps.size()) {
        value = temps[reg.id.num][component];
      } else if (reg.id.type == DxsoRegisterType::Texture && reg.id.num < textures.size()) {
        value = textures[reg.id.num][component];
      } else if (reg.id.type == DxsoRegisterType::Const && reg.id.num < defined.size() && defined[reg.id.num]) {
        value.affine = Affine { true, 0, 0.f, constants[reg.id.num][component] };
      }
      const auto scaled = [&](float scale, float bias) {
        value.affine = affineSum(affineProduct(value.affine, Affine { true, 0, 0.f, scale }), Affine { true, 0, 0.f, bias });
      };
      switch (reg.modifier) {
      case DxsoRegModifier::None: break;
      case DxsoRegModifier::Neg: scaled(-1.f, 0.f); break;
      case DxsoRegModifier::Bias: scaled(1.f, -0.5f); break;
      case DxsoRegModifier::BiasNeg: scaled(-1.f, 0.5f); break;
      case DxsoRegModifier::Sign: scaled(2.f, -1.f); break;
      case DxsoRegModifier::SignNeg: scaled(-2.f, 1.f); break;
      case DxsoRegModifier::Comp: scaled(-1.f, 1.f); break;
      case DxsoRegModifier::X2: scaled(2.f, 0.f); break;
      case DxsoRegModifier::X2Neg: scaled(-2.f, 0.f); break;
      default: value.affine = Affine {}; break;
      }
      if (reg.modifier == DxsoRegModifier::Sign || reg.modifier == DxsoRegModifier::SignNeg || value.affine.centred()) {
        value.signedSample |= value.sampled;
      }
      if (reg.swizzle[0] == reg.swizzle[1] && reg.swizzle[1] == reg.swizzle[2]) {
        value.color = 0;
      }
      return value;
    };
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      const auto& ctx = decoder.getInstructionContext();
      const auto op = ctx.instruction.opcode;
      if (op == DxsoOpcode::Nop || op == DxsoOpcode::Comment || op == DxsoOpcode::Dcl || op == DxsoOpcode::TexKill) {
        continue;
      }
      if (ctx.instruction.predicated || ctx.dst.hasRelative) {
        return {};
      }
      if (op == DxsoOpcode::Def) {
        if (ctx.dst.id.num < constants.size()) {
          defined[ctx.dst.id.num] = true;
          for (uint32_t lane = 0; lane < 4; ++lane) {
            constants[ctx.dst.id.num][lane] = ctx.def.float32[lane];
          }
        }
        continue;
      }
      Value* pDestination = nullptr;
      if (ctx.dst.id.type == DxsoRegisterType::Temp && ctx.dst.id.num < temps.size()) {
        pDestination = &temps[ctx.dst.id.num];
      } else if (ctx.dst.id.type == DxsoRegisterType::Texture && ctx.dst.id.num < textures.size()) {
        pDestination = &textures[ctx.dst.id.num];
      } else if (ctx.dst.id.type == DxsoRegisterType::ColorOut && ctx.dst.id.num < outputs.size()) {
        pDestination = &outputs[ctx.dst.id.num];
      }
      if (pDestination == nullptr) {
        return {};
      }
      Value value = *pDestination;
      if (op == DxsoOpcode::Tex) {
        const uint32_t stage = info.majorVersion() == 1 ? ctx.dst.id.num : ctx.src[1].id.num;
        if (stage >= 16 || (info.majorVersion() > 1 && ctx.src[1].id.type != DxsoRegisterType::Sampler)) {
          return {};
        }
        for (uint32_t lane = 0; lane < 4; ++lane) {
          value[lane] = Lane { 1u << stage, 0, 0, 1u << stage, Affine { true, stage * 4 + lane + 1, 1.f, 0.f } };
        }
      } else {
        uint32_t sourceCount = 0;
        switch (op) {
        case DxsoOpcode::Mov: case DxsoOpcode::Abs: case DxsoOpcode::Nrm: case DxsoOpcode::Frc:
        case DxsoOpcode::Rcp: case DxsoOpcode::Rsq: case DxsoOpcode::Exp: case DxsoOpcode::Log:
          sourceCount = 1;
          break;
        case DxsoOpcode::Mul: case DxsoOpcode::Add: case DxsoOpcode::Sub:
        case DxsoOpcode::Dp3: case DxsoOpcode::Dp4: case DxsoOpcode::Max: case DxsoOpcode::Min: case DxsoOpcode::Pow:
          sourceCount = 2;
          break;
        case DxsoOpcode::Mad: case DxsoOpcode::Lrp: case DxsoOpcode::Cmp:
          sourceCount = 3;
          break;
        default:
          return {};
        }
        for (uint32_t source = 0; source < sourceCount; ++source) {
          if (ctx.src[source].hasRelative) {
            return {};
          }
        }
        for (uint32_t lane = 0; lane < 4; ++lane) {
          if (!ctx.dst.mask[lane]) {
            continue;
          }
          Lane result;
          const bool vectorOp = op == DxsoOpcode::Dp3 || op == DxsoOpcode::Dp4 || op == DxsoOpcode::Nrm;
          for (uint32_t source = 0; source < sourceCount; ++source) {
            if (vectorOp) {
              const uint32_t components = op == DxsoOpcode::Dp4 ? 4 : 3;
              for (uint32_t component = 0; component < components; ++component) {
                merge(result, read(ctx.src[source], component));
              }
            } else {
              merge(result, read(ctx.src[source], lane));
            }
          }
          const auto affine = [&](uint32_t source) { return read(ctx.src[source], lane).affine; };
          switch (op) {
          case DxsoOpcode::Mov: result.affine = affine(0); break;
          case DxsoOpcode::Add: result.affine = affineSum(affine(0), affine(1)); break;
          case DxsoOpcode::Sub: result.affine = affineSum(affine(0), affineProduct(affine(1), Affine { true, 0, 0.f, -1.f })); break;
          case DxsoOpcode::Mul: result.affine = affineProduct(affine(0), affine(1)); break;
          case DxsoOpcode::Mad: result.affine = affineSum(affineProduct(affine(0), affine(1)), affine(2)); break;
          case DxsoOpcode::Lrp: case DxsoOpcode::Cmp: result.affine = affineMix(affine(1), affine(2), lastTexel); break;
          default: break;
          }
          // A clamped or shifted result is no longer the value worked out here.
          if (ctx.dst.saturate || ctx.dst.shift != 0) {
            result.affine = Affine {};
          }
          if (result.affine.centred()) {
            result.signedSample |= result.sampled;
          }
          if (vectorOp) {
            result.normal |= result.signedSample;
          }
          if (vectorOp || op == DxsoOpcode::Pow || op == DxsoOpcode::Rcp || op == DxsoOpcode::Rsq ||
              op == DxsoOpcode::Exp || op == DxsoOpcode::Log) {
            result.color = 0;
          }
          value[lane] = result;
        }
      }
      *pDestination = value;
    }
    if (info.majorVersion() == 1) {
      outputs[0] = temps[0];
    }
    Lane rgb;
    for (const auto& output : outputs) {
      for (uint32_t lane = 0; lane < 3; ++lane) {
        merge(rgb, output[lane]);
      }
    }
    DxsoSamplerRoles roles;
    roles.colorMask = rgb.color;
    roles.normalMask = rgb.normal & ~rgb.color;
    roles.analyzed = true;
    return roles;
  }
  }

  uint32_t analyzeTextureModulation(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    if (info.type() != DxsoProgramType::PixelShader || info.majorVersion() != 1 || info.minorVersion() > 3) {
      return 0;
    }
    struct Product {
      uint32_t factors = 0;
      int32_t shift = 0;
    };
    using Value = std::array<Product, 4>;
    std::array<Value, DxsoMaxTempRegs> temps = {};
    Value texture = {};
    const auto read = [&](const DxsoRegister& reg, uint32_t lane) {
      if (reg.hasRelative || reg.modifier != DxsoRegModifier::None || reg.swizzle[lane] != lane) {
        return Product();
      }
      if (reg.id.type == DxsoRegisterType::Input && reg.id.num == 0) {
        return Product { 2, 0 };
      }
      if (reg.id.type == DxsoRegisterType::Texture && reg.id.num == 0) {
        return texture[lane];
      }
      if (reg.id.type == DxsoRegisterType::Temp && reg.id.num < temps.size()) {
        return temps[reg.id.num][lane];
      }
      return Product();
    };
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      const auto& ctx = decoder.getInstructionContext();
      const auto op = ctx.instruction.opcode;
      if (op == DxsoOpcode::Nop || op == DxsoOpcode::Comment || op == DxsoOpcode::End) {
        continue;
      }
      if (ctx.instruction.predicated || ctx.dst.hasRelative || ctx.dst.saturate) {
        return 0;
      }
      if (op == DxsoOpcode::Tex) {
        if (ctx.dst.id.type != DxsoRegisterType::Texture || ctx.dst.id.num != 0) {
          return 0;
        }
        texture.fill(Product { 1, 0 });
        continue;
      }
      if ((op != DxsoOpcode::Mov && op != DxsoOpcode::Mul) ||
          ctx.dst.id.type != DxsoRegisterType::Temp || ctx.dst.id.num >= temps.size()) {
        return 0;
      }
      Value value = temps[ctx.dst.id.num];
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!ctx.dst.mask[lane]) {
          continue;
        }
        Product result = read(ctx.src[0], lane);
        if (op == DxsoOpcode::Mul) {
          const Product other = read(ctx.src[1], lane);
          if (!result.factors || !other.factors || (result.factors & other.factors)) {
            return 0;
          }
          result.factors |= other.factors;
          result.shift += other.shift;
        }
        result.shift += ctx.dst.shift;
        value[lane] = result;
      }
      temps[ctx.dst.id.num] = value;
    }
    const Value& output = temps[0];
    if (output[3].factors != 3 || output[3].shift != 0 || output[0].shift < 0 || output[0].shift > 2) {
      return 0;
    }
    for (uint32_t lane = 0; lane < 3; ++lane) {
      if (output[lane].factors != 3 || output[lane].shift != output[0].shift) {
        return 0;
      }
    }
    return 1u << output[0].shift;
  }

  DxsoAnalyzer::DxsoAnalyzer(
    DxsoAnalysisInfo& analysis)
    : m_analysis(&analysis) { }

  void DxsoAnalyzer::processInstruction(
    const DxsoInstructionContext& ctx) {
    DxsoOpcode opcode = ctx.instruction.opcode;

    // Co-issued CNDs are issued before their parents,
    // except when the parent is a CND.
    if (opcode == DxsoOpcode::Cnd &&
        m_parentOpcode != DxsoOpcode::Cnd &&
        ctx.instruction.coissue) {
      m_analysis->coissues.push_back(ctx);
    }

    if (opcode == DxsoOpcode::TexKill)
      m_analysis->usesKill = true;

    if (opcode == DxsoOpcode::DsX
     || opcode == DxsoOpcode::DsY

     || opcode == DxsoOpcode::Tex
     || opcode == DxsoOpcode::TexCoord
     || opcode == DxsoOpcode::TexBem
     || opcode == DxsoOpcode::TexBemL
     || opcode == DxsoOpcode::TexReg2Ar
     || opcode == DxsoOpcode::TexReg2Gb
     || opcode == DxsoOpcode::TexM3x2Pad
     || opcode == DxsoOpcode::TexM3x2Tex
     || opcode == DxsoOpcode::TexM3x3Pad
     || opcode == DxsoOpcode::TexM3x3Tex
     || opcode == DxsoOpcode::TexM3x3Spec
     || opcode == DxsoOpcode::TexM3x3VSpec
     || opcode == DxsoOpcode::TexReg2Rgb
     || opcode == DxsoOpcode::TexDp3Tex
     || opcode == DxsoOpcode::TexM3x2Depth
     || opcode == DxsoOpcode::TexDp3
     || opcode == DxsoOpcode::TexM3x3
     //  Explicit LOD.
     //|| opcode == DxsoOpcode::TexLdd
     //|| opcode == DxsoOpcode::TexLdl
     || opcode == DxsoOpcode::TexDepth)
      m_analysis->usesDerivatives = true;

    m_parentOpcode = ctx.instruction.opcode;
  }

  void DxsoAnalyzer::finalize(size_t tokenCount) {
    m_analysis->bytecodeByteLength = tokenCount * sizeof(uint32_t);
  }

}
