#include "dxso_cutout.h"

#include "dxso_input_reach.h"

#include <array>
#include <cmath>

namespace dxvk {

  namespace {

    // A sum of at most one scaled mask channel, one texcoord component and a constant.
    struct Sum {
      bool valid = false;
      float constant = 0.f;
      // 0 without a mask.
      float maskScale = 0.f;
      uint32_t channel = 0;
      // The coordinates the mask was sampled with.
      int maskTexcoord = -1;
      uint32_t maskU = 0;
      uint32_t maskV = 1;
      // The vertex shader output the mask is multiplied with, -1 for none.
      int fadeTexcoord = -1;
      uint32_t fadeComponent = 0;
      int texcoord = -1;
      uint32_t component = 0;
      float scale = 0.f;

      bool sameMaskCoordinates(const Sum& other) const {
        return maskTexcoord == other.maskTexcoord && maskU == other.maskU && maskV == other.maskV &&
               fadeTexcoord == other.fadeTexcoord && fadeComponent == other.fadeComponent;
      }

      void takeMask(const Sum& other) {
        maskScale = other.maskScale;
        channel = other.channel;
        maskTexcoord = other.maskTexcoord;
        maskU = other.maskU;
        maskV = other.maskV;
        fadeTexcoord = other.fadeTexcoord;
        fadeComponent = other.fadeComponent;
      }

      bool operator == (const Sum& other) const {
        return valid == other.valid && constant == other.constant && maskScale == other.maskScale && channel == other.channel &&
               sameMaskCoordinates(other) && texcoord == other.texcoord && component == other.component && scale == other.scale;
      }
    };

    // A sum, or the max of two sums.
    struct Value {
      Sum a;
      bool isMax = false;
      Sum b;
      // The draw's constants the value was computed from, each as register times 4 plus the component. Kept also when the
      // value is invalid.
      std::bitset<1024> reads;
      bool approximate = false;

      bool valid() const { return a.valid && (!isMax || b.valid); }

      bool operator == (const Value& other) const {
        return a == other.a && isMax == other.isMax && (!isMax || b == other.b);
      }
    };

    Value constantValue(float constant) {
      Value value;
      value.a.valid = true;
      value.a.constant = constant;
      return value;
    }

    bool isConstant(const Value& value) {
      return value.valid() && !value.isMax && value.a.maskScale == 0.f && value.a.texcoord < 0;
    }

    Value negate(Value value) {
      if (value.isMax) {
        return Value {};
      }
      value.a.constant = -value.a.constant;
      value.a.maskScale = -value.a.maskScale;
      value.a.scale = -value.a.scale;
      return value;
    }

    Value add(const Value& x, const Value& y) {
      if (!x.valid() || !y.valid() || x.isMax || y.isMax) {
        return Value {};
      }
      if (x.a.maskScale != 0.f && y.a.maskScale != 0.f) {
        return Value {};
      }
      if (x.a.texcoord >= 0 && y.a.texcoord >= 0 && (x.a.texcoord != y.a.texcoord || x.a.component != y.a.component)) {
        return Value {};
      }
      Value sum = x;
      sum.a.constant += y.a.constant;
      if (y.a.maskScale != 0.f) {
        sum.a.takeMask(y.a);
      }
      if (y.a.texcoord >= 0) {
        sum.a.texcoord = y.a.texcoord;
        sum.a.component = y.a.component;
        sum.a.scale += y.a.scale;
      }
      return sum;
    }

    // A product of a sum and a constant.
    Value multiply(const Value& x, const Value& y) {
      if (!isConstant(x) && !isConstant(y)) {
        return Value {};
      }
      const Value& factor = isConstant(x) ? x : y;
      Value product = isConstant(x) ? y : x;
      if (!product.valid() || product.isMax) {
        return Value {};
      }
      product.a.constant *= factor.a.constant;
      product.a.maskScale *= factor.a.constant;
      product.a.scale *= factor.a.constant;
      return product;
    }

    // A product of a mask channel and a vertex shader output. Anything else is invalid.
    Value multiplyByFade(const Value& x, const Value& y) {
      const auto onlyMask = [](const Value& value) {
        return value.valid() && !value.isMax && value.a.maskScale != 0.f && value.a.texcoord < 0 && value.a.constant == 0.f &&
               value.a.fadeTexcoord < 0;
      };
      const auto onlyOutput = [](const Value& value) {
        return value.valid() && !value.isMax && value.a.maskScale == 0.f && value.a.texcoord >= 0 && value.a.constant == 0.f &&
               value.a.scale > 0.f;
      };
      if (!(onlyMask(x) && onlyOutput(y)) && !(onlyMask(y) && onlyOutput(x))) {
        return Value {};
      }
      const Value& output = onlyMask(x) ? y : x;
      Value product = onlyMask(x) ? x : y;
      product.a.maskScale *= output.a.scale;
      product.a.fadeTexcoord = output.a.texcoord;
      product.a.fadeComponent = output.a.component;
      return product;
    }

    // lrp: w * x + (1 - w) * y. The result can read only one mask, so a weight between 0 and 1 keeps the operand it
    // weighs more and marks the result approximate. An interpolated weight between two samples of the mask, as a card
    // uses to fade from one view of a texture atlas to the next, keeps the first sample.
    Value lerp(const Value& w, const Value& x, const Value& y) {
      if (x.valid() && x == y) {
        return x;
      }
      if (isConstant(w)) {
        const float t = w.a.constant;
        if (t == 0.f) {
          return y;
        }
        if (t == 1.f) {
          return x;
        }
        if (isConstant(x) && isConstant(y)) {
          return constantValue(t * x.a.constant + (1.f - t) * y.a.constant);
        }
        Value picked = t >= 0.5f ? x : y;
        picked.approximate = true;
        return picked;
      }
      if (isConstant(x) && isConstant(y)) {
        return add(multiply(w, constantValue(x.a.constant - y.a.constant)), y);
      }
      if (w.valid() && !w.isMax && w.a.maskScale == 0.f && x.valid() && !x.isMax && x.a.maskScale != 0.f) {
        Value other = y;
        other.a.takeMask(x.a);
        other.a.maskScale = y.a.maskScale;
        other.a.channel = y.a.channel;
        if (other == x) {
          Value picked = x;
          picked.approximate = true;
          return picked;
        }
      }
      return Value {};
    }

    // cmp: x where condition >= 0, else y.
    Value select(const Value& condition, const Value& x, const Value& y) {
      if (x.valid() && x == y) {
        return x;
      }
      if (isConstant(condition)) {
        return condition.a.constant >= 0.f ? x : y;
      }
      return Value {};
    }

    Value maximum(const Value& x, const Value& y) {
      if (!x.valid() || !y.valid() || x.isMax || y.isMax) {
        return Value {};
      }
      Value result;
      result.a = x.a;
      result.isMax = true;
      result.b = y.a;
      return result;
    }

    // What one pass over a pixel shader finds, with the sampler's texture as the mask.
    struct Trace {
      bool valid = false;
      bool sampled = false;
      bool killed = false;
      std::array<Value, 4> kill = {};
      DxsoRegMask killMask = DxsoRegMask(false, false, false, false);
      // The draw's constant registers the tested values of every kill read.
      std::bitset<1024> killReads;
      // The kills whose tested values read no mask, and what the last of them tests.
      uint32_t plainKills = 0;
      std::array<Value, 4> plainKill = {};
      DxsoRegMask plainKillMask = DxsoRegMask(false, false, false, false);
      // The value of oC0.a at the end of the shader.
      bool alphaWritten = false;
      Value alpha;
    };

    // Returns an invalid trace for flow control, predication, relative addressing and shader models other than 2 and 3.
    // A sampler of UINT32_MAX traces without a mask. pConstants, when set, holds the draw's float registers.
    // withFade also reads a mask channel times a vertex shader output.
    Trace traceShader(const DxsoProgramInfo& info, DxsoCodeIter iter, uint32_t sampler, const float* pConstants = nullptr,
                      uint32_t constantCount = 0, bool withFade = false) {
      Trace trace;
      if (info.type() != DxsoProgramType::PixelShader || info.majorVersion() < 2 || info.majorVersion() > 3) {
        return trace;
      }
      std::array<std::array<Value, 4>, DxsoMaxTempRegs> temps = {};
      std::array<std::array<float, 4>, 256> constants = {};
      std::array<bool, 256> defined = {};
      std::array<int, 16> texcoords;
      texcoords.fill(-1);

      bool& sampled = trace.sampled;
      bool& killed = trace.killed;
      std::array<Value, 4>& kill = trace.kill;
      DxsoRegMask& killMask = trace.killMask;

      const auto product = [&](const Value& x, const Value& y) {
        const Value exact = multiply(x, y);
        return exact.valid() || !withFade ? exact : multiplyByFade(x, y);
      };
      const auto read = [&](const DxsoRegister& reg, uint32_t lane) {
        if (reg.hasRelative) {
          return Value {};
        }
        const uint32_t component = reg.swizzle[lane];
        Value value;
        if (reg.id.type == DxsoRegisterType::Temp && reg.id.num < temps.size()) {
          value = temps[reg.id.num][component];
        } else if (reg.id.type == DxsoRegisterType::Const && reg.id.num < constants.size()) {
          // A def overrides the draw's value of its register.
          if (defined[reg.id.num]) {
            value = constantValue(constants[reg.id.num][component]);
          } else {
            if (pConstants != nullptr && reg.id.num < constantCount) {
              value = constantValue(pConstants[reg.id.num * 4 + component]);
            }
            value.reads.set(size_t(reg.id.num) * 4 + component);
          }
        } else {
          // Pixel shader 2.x reads texcoords from t registers, numbered by texcoord index, and the vertex colors from v0
          // and v1. 3.0 reads declared inputs.
          int texcoord = -1;
          if (info.majorVersion() < 3 && reg.id.type == DxsoRegisterType::Texture) {
            texcoord = int(reg.id.num);
          } else if (info.majorVersion() < 3 && reg.id.type == DxsoRegisterType::Input && reg.id.num < 2) {
            texcoord = kDxsoCutoutColor + int(reg.id.num);
          } else if (info.majorVersion() >= 3 && reg.id.type == DxsoRegisterType::Input && reg.id.num < texcoords.size()) {
            texcoord = texcoords[reg.id.num];
          }
          if (texcoord < 0) {
            return Value {};
          }
          value.a.valid = true;
          value.a.texcoord = texcoord;
          value.a.component = component;
          value.a.scale = 1.f;
        }
        Value result = reg.modifier == DxsoRegModifier::Neg ? negate(value)
          : reg.modifier == DxsoRegModifier::None ? value
          : Value {};
        result.reads = value.reads;
        result.approximate = value.approximate;
        return result;
      };

      DxsoDecodeContext decoder(info);
      while (decoder.decodeInstruction(iter)) {
        const DxsoInstructionContext& ctx = decoder.getInstructionContext();
        const DxsoOpcode op = ctx.instruction.opcode;
        if (ctx.instruction.predicated || ctx.instruction.coissue) {
          return Trace {};
        }
        switch (op) {
        case DxsoOpcode::Call: case DxsoOpcode::CallNz: case DxsoOpcode::Loop: case DxsoOpcode::Ret:
        case DxsoOpcode::EndLoop: case DxsoOpcode::Label: case DxsoOpcode::Rep: case DxsoOpcode::EndRep:
        case DxsoOpcode::If: case DxsoOpcode::Ifc: case DxsoOpcode::Else: case DxsoOpcode::EndIf:
        case DxsoOpcode::Break: case DxsoOpcode::BreakC: case DxsoOpcode::BreakP:
          return Trace {};
        default:
          break;
        }

        if (op == DxsoOpcode::Dcl) {
          if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dst.id.num < texcoords.size() &&
              ctx.dcl.semantic.usage == DxsoUsage::Texcoord) {
            texcoords[ctx.dst.id.num] = int(ctx.dcl.semantic.usageIndex);
          } else if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dst.id.num < texcoords.size() &&
                     ctx.dcl.semantic.usage == DxsoUsage::Color && ctx.dcl.semantic.usageIndex < 2) {
            texcoords[ctx.dst.id.num] = kDxsoCutoutColor + int(ctx.dcl.semantic.usageIndex);
          }
          continue;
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
        // Of several kills, the one that reads the mask is the cut. The others, such as a clip test on a texcoord, are left
        // out: the surface then stays where the game also hides it, as it does without a cutout.
        if (op == DxsoOpcode::TexKill) {
          if (ctx.dst.id.type != DxsoRegisterType::Temp || ctx.dst.hasRelative || ctx.dst.id.num >= temps.size()) {
            continue;
          }
          bool readsMask = false;
          for (uint32_t lane = 0; lane < 4; ++lane) {
            const Value& value = temps[ctx.dst.id.num][lane];
            if (ctx.dst.mask[lane]) {
              trace.killReads |= value.reads;
              readsMask |= value.a.maskScale != 0.f || (value.isMax && value.b.maskScale != 0.f);
            }
          }
          if (!readsMask) {
            ++trace.plainKills;
            trace.plainKill = temps[ctx.dst.id.num];
            trace.plainKillMask = ctx.dst.mask;
            continue;
          }
          if (killed) {
            return Trace {};
          }
          killed = true;
          killMask = ctx.dst.mask;
          kill = temps[ctx.dst.id.num];
          continue;
        }
        // oC0.a is kept for translating the alpha test. A saturated write keeps it: the alpha test compares with a
        // reference inside 0..1, so saturating does not change which side of it a value is on.
        const bool alphaOutput = ctx.dst.id.type == DxsoRegisterType::ColorOut && ctx.dst.id.num == 0 && ctx.dst.mask[3];
        if (!alphaOutput && (ctx.dst.id.type != DxsoRegisterType::Temp || ctx.dst.id.num >= temps.size())) {
          continue;
        }
        if (ctx.dst.hasRelative) {
          return Trace {};
        }

        std::array<Value, 4> results = {};
        if (op == DxsoOpcode::Tex) {
          const DxsoRegister& coordinates = ctx.src[0];
          const DxsoRegister& samplerReg = ctx.src[1];
          if (samplerReg.id.type == DxsoRegisterType::Sampler && samplerReg.id.num == sampler) {
            const Value u = read(coordinates, 0);
            const Value v = read(coordinates, 1);
            const bool direct = ctx.instruction.specificData.texld == DxsoTexLdMode::Regular &&
              samplerReg.swizzle == IdentitySwizzle && u.valid() && v.valid() && !u.isMax && !v.isMax &&
              u.a.texcoord >= 0 && u.a.texcoord < kDxsoCutoutColor && u.a.texcoord == v.a.texcoord &&
              u.a.scale == 1.f && v.a.scale == 1.f &&
              u.a.constant == 0.f && v.a.constant == 0.f && u.a.maskScale == 0.f && v.a.maskScale == 0.f;
            if (!direct) {
              return Trace {};
            }
            sampled = true;
            for (uint32_t lane = 0; lane < 4; ++lane) {
              results[lane].a.valid = true;
              results[lane].a.maskScale = 1.f;
              results[lane].a.channel = lane;
              results[lane].a.maskTexcoord = u.a.texcoord;
              results[lane].a.maskU = u.a.component;
              results[lane].a.maskV = v.a.component;
            }
          }
        } else if ((!ctx.dst.saturate || alphaOutput) && ctx.dst.shift == 0) {
          for (uint32_t lane = 0; lane < 4; ++lane) {
            if (!ctx.dst.mask[lane]) {
              continue;
            }
            uint32_t sourceCount = 0;
            switch (op) {
            case DxsoOpcode::Mov: sourceCount = 1; break;
            case DxsoOpcode::Add: case DxsoOpcode::Sub: case DxsoOpcode::Mul: case DxsoOpcode::Max: sourceCount = 2; break;
            case DxsoOpcode::Mad: case DxsoOpcode::Lrp: case DxsoOpcode::Cmp: sourceCount = 3; break;
            default: break;
            }
            std::array<Value, 3> s = {};
            for (uint32_t i = 0; i < sourceCount; ++i) {
              s[i] = read(ctx.src[i], lane);
            }
            switch (op) {
            case DxsoOpcode::Mov: results[lane] = s[0]; break;
            case DxsoOpcode::Add: results[lane] = add(s[0], s[1]); break;
            case DxsoOpcode::Sub: results[lane] = add(s[0], negate(s[1])); break;
            case DxsoOpcode::Mul: results[lane] = product(s[0], s[1]); break;
            case DxsoOpcode::Max: results[lane] = maximum(s[0], s[1]); break;
            case DxsoOpcode::Mad: results[lane] = add(product(s[0], s[1]), s[2]); break;
            case DxsoOpcode::Lrp: results[lane] = lerp(s[0], s[1], s[2]); break;
            case DxsoOpcode::Cmp: results[lane] = select(s[0], s[1], s[2]); break;
            default: break;
            }
            // The result depends on every source, also one a lrp or cmp did not pick. It is approximate only through a
            // source it was computed from, which for lrp and cmp is the weight or condition and the picked operand.
            const bool picks = op == DxsoOpcode::Lrp || op == DxsoOpcode::Cmp;
            for (uint32_t i = 0; i < sourceCount; ++i) {
              results[lane].reads |= s[i].reads;
              if (!picks || i == 0) {
                results[lane].approximate |= s[i].approximate;
              }
            }
          }
        }
        if (alphaOutput) {
          trace.alphaWritten = true;
          trace.alpha = results[3];
          continue;
        }
        for (uint32_t lane = 0; lane < 4; ++lane) {
          if (ctx.dst.mask[lane]) {
            temps[ctx.dst.id.num][lane] = results[lane];
          }
        }
      }
      trace.valid = true;
      return trace;
    }

    // Returns the value that every tested lane of a kill holds, so the pixel is cut exactly when it is below zero.
    // Returns null when a lane could not be read or the lanes differ.
    const Value* killValue(const std::array<Value, 4>& kill, const DxsoRegMask& mask) {
      const Value* pTest = nullptr;
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!mask[lane]) {
          continue;
        }
        if (!kill[lane].valid() || (pTest != nullptr && !(kill[lane] == *pTest))) {
          return nullptr;
        }
        pTest = &kill[lane];
      }
      return pTest;
    }

    DxsoCutout readCutout(const Trace& trace) {
      DxsoCutout unreadable;
      if (!trace.valid) {
        return unreadable;
      }
      unreadable.drawConstants = trace.killReads;
      DxsoCutout cutout;
      const bool sampled = trace.sampled;
      const bool killed = trace.killed;
      const Value* pTest = killed && sampled ? killValue(trace.kill, trace.killMask) : nullptr;
      if (pTest == nullptr) {
        return unreadable;
      }

      Sum maskTerm = pTest->a;
      Sum gateTerm;
      if (pTest->isMax) {
        if ((pTest->a.maskScale != 0.f) == (pTest->b.maskScale != 0.f)) {
          return unreadable;
        }
        maskTerm = pTest->a.maskScale != 0.f ? pTest->a : pTest->b;
        gateTerm = pTest->a.maskScale != 0.f ? pTest->b : pTest->a;
      }
      // Dividing a term by a positive number keeps its sign, so a scaled mask's term is tested as the unscaled mask's.
      const float scale = std::abs(maskTerm.maskScale);
      const float biasScale = maskTerm.scale / scale;
      const float biasConstant = maskTerm.constant / scale;
      if (!(scale > 0.f) || !std::isfinite(scale) || !std::isfinite(biasScale) || !std::isfinite(biasConstant)) {
        return unreadable;
      }

      cutout.texcoord = maskTerm.maskTexcoord;
      cutout.uComponent = maskTerm.maskU;
      cutout.vComponent = maskTerm.maskV;
      cutout.channel = maskTerm.channel;
      cutout.negate = maskTerm.maskScale < 0.f;
      cutout.biasTexcoord = maskTerm.texcoord;
      cutout.biasComponent = maskTerm.component;
      cutout.biasScale = biasScale;
      cutout.biasConstant = biasConstant;
      cutout.fadeTexcoord = maskTerm.fadeTexcoord;
      cutout.fadeComponent = maskTerm.fadeComponent;

      if (pTest->isMax) {
        if (gateTerm.texcoord < 0) {
          // A constant gate either always allows the cut, so it adds nothing, or never does, so nothing is ever cut.
          if (gateTerm.constant >= 0.f) {
            return unreadable;
          }
        } else {
          cutout.hasGate = true;
          cutout.gateTexcoord = gateTerm.texcoord;
          cutout.gateComponent = gateTerm.component;
          cutout.gateScale = gateTerm.scale;
          cutout.gateConstant = gateTerm.constant;
        }
      }
      cutout.drawConstants = trace.killReads;
      cutout.valid = true;
      return cutout;
    }

  }

  DxsoCutout analyzeCutout(const DxsoProgramInfo& info, DxsoCodeIter iter, uint32_t sampler, const float* pConstants,
                           uint32_t constantCount) {
    const DxsoCutout exact = readCutout(traceShader(info, iter, sampler, pConstants, constantCount));
    if (exact.valid) {
      return exact;
    }
    const DxsoCutout fading = readCutout(traceShader(info, iter, sampler, pConstants, constantCount, true));
    return fading.valid ? fading : exact;
  }

  DxsoCutout analyzeFadeCut(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    DxsoCutout cutout;
    const DxsoInputReach reach = analyzeInputReach(info, iter);
    // The kill is a fade when the output it tests is in the opacity too. A clip plane's distance is not.
    if (!reach.valid || reach.kill.samplers != 0 || (reach.kill.inputs & reach.alpha.inputs) != reach.kill.inputs) {
      return cutout;
    }
    const Trace trace = traceShader(info, iter, UINT32_MAX);
    const Value* pTest = trace.valid && trace.plainKills == 1 ? killValue(trace.plainKill, trace.plainKillMask) : nullptr;
    if (pTest == nullptr || pTest->isMax || pTest->a.texcoord < 0) {
      return cutout;
    }
    cutout.valid = true;
    cutout.maskless = true;
    cutout.biasConstant = -1000.f;
    cutout.hasGate = true;
    cutout.gateTexcoord = pTest->a.texcoord;
    cutout.gateComponent = pTest->a.component;
    cutout.gateScale = pTest->a.scale;
    cutout.gateConstant = pTest->a.constant;
    return cutout;
  }

  bool makeFadeSolid(DxsoCutout& cutout, const DxsoAlphaOutput& alpha) {
    const DxsoCutout& opacity = alpha.cutout;
    if (!cutout.valid) {
      return false;
    }
    if (!cutout.maskless) {
      return alpha.kind == DxsoAlphaOutput::Kind::TextureFree && opacity.biasTexcoord >= 0 && opacity.biasScale > 0.f &&
             cutout.fadeTexcoord == opacity.biasTexcoord && cutout.fadeComponent == opacity.biasComponent;
    }
    if (!(cutout.gateScale > 0.f)) {
      return false;
    }
    if (cutout.gateConstant == 0.f) {
      cutout.gateConstant = -0.5f * cutout.gateScale;
    }
    return true;
  }

  DxsoAlphaOutput analyzeAlphaOutput(const DxsoProgramInfo& info, DxsoCodeIter iter, const float* pConstants,
                                     uint32_t constantCount) {
    DxsoAlphaOutput result;
    const Trace plain = traceShader(info, iter, UINT32_MAX, pConstants, constantCount);
    if (!plain.valid || !plain.alphaWritten) {
      return result;
    }
    result.drawConstants = plain.alpha.reads;
    result.approximate = plain.alpha.approximate;
    if (isConstant(plain.alpha)) {
      result.kind = DxsoAlphaOutput::Kind::Constant;
      result.value = plain.alpha.a.constant;
      return result;
    }
    if (plain.alpha.valid() && !plain.alpha.isMax) {
      result.kind = DxsoAlphaOutput::Kind::TextureFree;
      result.cutout.biasTexcoord = plain.alpha.a.texcoord;
      result.cutout.biasComponent = plain.alpha.a.component;
      result.cutout.biasScale = plain.alpha.a.scale;
      result.cutout.biasConstant = plain.alpha.a.constant;
      return result;
    }
    for (uint32_t sampler = 0; sampler < 16; ++sampler) {
      const Trace trace = traceShader(info, iter, sampler, pConstants, constantCount);
      const Value& alpha = trace.alpha;
      const float scale = std::abs(alpha.a.maskScale);
      if (!trace.valid || !trace.sampled || !alpha.valid() || alpha.isMax || !(scale > 0.f) ||
          !std::isfinite(scale) || !std::isfinite(alpha.a.scale / scale) || !std::isfinite(alpha.a.constant / scale)) {
        continue;
      }
      // The mask's coordinates must be a texcoord the capture offers, as for a kill.
      result.kind = DxsoAlphaOutput::Kind::Mask;
      result.sampler = sampler;
      result.scale = scale;
      result.cutout.texcoord = alpha.a.maskTexcoord;
      result.cutout.uComponent = alpha.a.maskU;
      result.cutout.vComponent = alpha.a.maskV;
      result.cutout.channel = alpha.a.channel;
      result.cutout.negate = alpha.a.maskScale < 0.f;
      result.cutout.biasTexcoord = alpha.a.texcoord;
      result.cutout.biasComponent = alpha.a.component;
      result.cutout.biasScale = alpha.a.scale / scale;
      result.cutout.biasConstant = alpha.a.constant / scale;
      result.cutout.valid = true;
      result.approximate = alpha.approximate;
      return result;
    }
    return result;
  }

  bool dxsoAlphaIsTextureAlpha(const DxsoAlphaOutput& alpha, uint32_t sampler) {
    return alpha.kind == DxsoAlphaOutput::Kind::Mask && alpha.sampler == sampler && !alpha.approximate && alpha.scale == 1.f &&
           alpha.cutout.channel == 3 && !alpha.cutout.negate && alpha.cutout.biasScale == 0.f && alpha.cutout.biasConstant == 0.f;
  }

  bool dxsoCutFollowsMask(bool negate, float biasScale, float biasConstant, float gateScale, float gateConstant) {
    return !negate && biasScale == 0.f && biasConstant < 0.f && biasConstant >= -0.75f && gateScale == 0.f && gateConstant < 0.f;
  }

  bool dxsoOpacityIsMask(const DxsoAlphaOutput& alpha, DxsoMaskRead& mask) {
    const DxsoCutout& read = alpha.cutout;
    if (alpha.kind != DxsoAlphaOutput::Kind::Mask || alpha.scale != 1.f || read.negate || read.texcoord < 0 ||
        read.biasTexcoord >= 0 || read.biasConstant != 0.f) {
      return false;
    }
    mask = { alpha.sampler, read.channel, uint32_t(read.texcoord + 1) | (read.uComponent << 4) | (read.vComponent << 6) };
    return true;
  }

}
