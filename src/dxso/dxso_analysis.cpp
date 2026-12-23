#include "dxso_analysis.h"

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
        else if (samplerCoords[sample][0].index != uv[0].index || samplerCoords[sample][1].index != uv[1].index ||
                 samplerCoords[sample][0].component != uv[0].component || samplerCoords[sample][1].component != uv[1].component) {
          samplerCoords[sample] = {};
        }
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
    if (pSamplerTexcoords != nullptr) {
      for (uint32_t sampler = 0; sampler < samplerCoords.size(); ++sampler) {
        const auto& uv = samplerCoords[sampler];
        if (uv[0].index >= 0 && uv[0].index == uv[1].index && uv[0].component < 4 && uv[1].component < 4) {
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


  DxsoSamplerRoles analyzeSamplerRoles(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    if (info.type() != DxsoProgramType::PixelShader || info.majorVersion() > 3 ||
        (info.majorVersion() == 1 && info.minorVersion() > 3)) {
      return {};
    }
    struct Lane {
      uint32_t sampled = 0;
      uint32_t signedSample = 0;
      uint32_t normal = 0;
      uint32_t color = 0;
    };
    using Value = std::array<Lane, 4>;
    std::array<Value, DxsoMaxTempRegs> temps = {};
    std::array<Value, DxsoMaxTextureRegs> textures = {};
    std::array<std::array<float, 4>, 256> constants = {};
    std::array<bool, 256> defined = {};
    std::array<Value, 4> outputs = {};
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
      }
      if (reg.modifier == DxsoRegModifier::Sign || reg.modifier == DxsoRegModifier::SignNeg) {
        value.signedSample |= value.sampled;
      }
      if (reg.swizzle[0] == reg.swizzle[1] && reg.swizzle[1] == reg.swizzle[2]) {
        value.color = 0;
      }
      return value;
    };
    const auto literal = [&](const DxsoRegister& reg, uint32_t lane, float expected) {
      return reg.id.type == DxsoRegisterType::Const && reg.id.num < defined.size() && defined[reg.id.num] &&
        reg.modifier == DxsoRegModifier::None && constants[reg.id.num][reg.swizzle[lane]] == expected;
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
        for (auto& lane : value) {
          lane = Lane { 1u << stage, 0, 0, 1u << stage };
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
          if (op == DxsoOpcode::Mad && literal(ctx.src[1], lane, 2.f) && literal(ctx.src[2], lane, -1.f)) {
            result.signedSample |= read(ctx.src[0], lane).sampled;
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
