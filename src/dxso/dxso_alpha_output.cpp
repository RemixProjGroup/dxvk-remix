#include "dxso_alpha_output.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace dxvk {

  namespace {

    // A constant, plus at most one scaled texture channel, plus vertex shader outputs whose amount is not followed.
    struct Value {
      bool valid = false;
      float constant = 0.f;
      // 0 without a texture.
      float textureScale = 0.f;
      uint32_t sampler = 0;
      uint32_t channel = 0;
      bool vertexPart = false;
      // The draw's constant registers the value was computed from, kept also when the value is invalid.
      std::bitset<256> reads;

      bool isConstant() const { return valid && textureScale == 0.f && !vertexPart; }

      // Two samples of one texture at different coordinates count as the same value.
      bool sameAs(const Value& other) const {
        return valid && other.valid && !vertexPart && !other.vertexPart && constant == other.constant &&
               textureScale == other.textureScale && (textureScale == 0.f || (sampler == other.sampler && channel == other.channel));
      }
    };

    Value constantValue(float constant) {
      Value value;
      value.valid = true;
      value.constant = constant;
      return value;
    }

    Value scaled(Value value, float factor) {
      value.constant *= factor;
      value.textureScale *= factor;
      value.vertexPart &= factor != 0.f;
      return value;
    }

    Value add(const Value& x, const Value& y) {
      if (!x.valid || !y.valid || (x.textureScale != 0.f && y.textureScale != 0.f)) {
        return Value {};
      }
      Value sum = x.textureScale != 0.f ? x : y;
      sum.constant = x.constant + y.constant;
      sum.vertexPart = x.vertexPart || y.vertexPart;
      return sum;
    }

    Value multiply(const Value& x, const Value& y) {
      if (!x.valid || !y.valid) {
        return Value {};
      }
      return x.isConstant() ? scaled(y, x.constant) : y.isConstant() ? scaled(x, y.constant) : Value {};
    }

    // lrp: w * x + (1 - w) * y. Equal operands need no weight, such as two views of a texture atlas that a card fades
    // between.
    Value interpolate(const Value& w, const Value& x, const Value& y) {
      if (x.sameAs(y)) {
        return x;
      }
      if (!w.isConstant()) {
        return Value {};
      }
      return w.constant == 0.f ? y : w.constant == 1.f ? x : add(scaled(x, w.constant), scaled(y, 1.f - w.constant));
    }

    // cmp: x where the condition is 0 or more, else y.
    Value select(const Value& condition, const Value& x, const Value& y) {
      return x.sameAs(y) ? x : !condition.isConstant() ? Value {} : condition.constant >= 0.f ? x : y;
    }

    bool isFlowControl(DxsoOpcode op) {
      switch (op) {
      case DxsoOpcode::Call: case DxsoOpcode::CallNz: case DxsoOpcode::Loop: case DxsoOpcode::Ret:
      case DxsoOpcode::EndLoop: case DxsoOpcode::Label: case DxsoOpcode::Rep: case DxsoOpcode::EndRep:
      case DxsoOpcode::If: case DxsoOpcode::Ifc: case DxsoOpcode::Else: case DxsoOpcode::EndIf:
      case DxsoOpcode::Break: case DxsoOpcode::BreakC: case DxsoOpcode::BreakP:
        return true;
      default:
        return false;
      }
    }

  }

  DxsoAlphaOutput analyzeAlphaOutput(const DxsoProgramInfo& info, DxsoCodeIter iter, const float* pConstants,
                                     uint32_t constantCount) {
    DxsoAlphaOutput result;
    if (info.type() != DxsoProgramType::PixelShader || info.majorVersion() < 2 || info.majorVersion() > 3) {
      return result;
    }
    std::array<std::array<Value, 4>, DxsoMaxTempRegs> temps = {};
    std::array<std::array<float, 4>, 256> literals = {};
    std::bitset<256> defined;
    Value alpha;

    const auto read = [&](const DxsoRegister& reg, uint32_t lane) {
      Value value;
      if (reg.hasRelative || (reg.modifier != DxsoRegModifier::None && reg.modifier != DxsoRegModifier::Neg)) {
        return value;
      }
      const uint32_t component = reg.swizzle[lane];
      if (reg.id.type == DxsoRegisterType::Temp && reg.id.num < temps.size()) {
        value = temps[reg.id.num][component];
      } else if (reg.id.type == DxsoRegisterType::Const && reg.id.num < literals.size()) {
        if (defined[reg.id.num]) {
          value = constantValue(literals[reg.id.num][component]);
        } else {
          if (pConstants != nullptr && reg.id.num < constantCount) {
            value = constantValue(pConstants[reg.id.num * 4 + component]);
          }
          value.reads.set(reg.id.num);
        }
      } else if (reg.id.type == DxsoRegisterType::Input || reg.id.type == DxsoRegisterType::Texture) {
        value.valid = true;
        value.vertexPart = true;
      }
      return reg.modifier == DxsoRegModifier::Neg ? scaled(value, -1.f) : value;
    };

    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      const DxsoInstructionContext& ctx = decoder.getInstructionContext();
      const DxsoOpcode op = ctx.instruction.opcode;
      if (ctx.instruction.predicated || ctx.instruction.coissue || isFlowControl(op)) {
        return result;
      }
      if (op == DxsoOpcode::Def && ctx.dst.id.num < literals.size()) {
        defined.set(ctx.dst.id.num);
        std::copy_n(ctx.def.float32, 4, literals[ctx.dst.id.num].begin());
      }
      const bool writesTemp = ctx.dst.id.type == DxsoRegisterType::Temp && ctx.dst.id.num < temps.size();
      const bool writesAlpha = ctx.dst.id.type == DxsoRegisterType::ColorOut && ctx.dst.id.num == 0 && ctx.dst.mask[3];
      if (op == DxsoOpcode::Dcl || op == DxsoOpcode::Def || op == DxsoOpcode::TexKill || (!writesTemp && !writesAlpha)) {
        continue;
      }
      if (ctx.dst.hasRelative) {
        return result;
      }

      std::array<Value, 4> results = {};
      const bool samples = (op == DxsoOpcode::Tex || op == DxsoOpcode::TexLdl || op == DxsoOpcode::TexLdd) &&
                           ctx.src[1].id.type == DxsoRegisterType::Sampler;
      // The alpha test compares with a reference inside 0..1, so a saturated oC0 keeps every value on its side of it.
      const bool plainWrite = ctx.dst.shift == 0 && (!ctx.dst.saturate || writesAlpha);
      for (uint32_t lane = 0; lane < 4 && plainWrite; ++lane) {
        if (!ctx.dst.mask[lane]) {
          continue;
        }
        Value& value = results[lane];
        if (samples) {
          value.valid = true;
          value.textureScale = 1.f;
          value.sampler = ctx.src[1].id.num;
          value.channel = ctx.src[1].swizzle[lane];
          continue;
        }
        std::array<Value, 3> s = {};
        for (uint32_t i = 0; i < std::min(ctx.srcCount, 3u); ++i) {
          s[i] = read(ctx.src[i], lane);
        }
        switch (op) {
        case DxsoOpcode::Mov: value = s[0]; break;
        case DxsoOpcode::Add: value = add(s[0], s[1]); break;
        case DxsoOpcode::Sub: value = add(s[0], scaled(s[1], -1.f)); break;
        case DxsoOpcode::Mul: value = multiply(s[0], s[1]); break;
        case DxsoOpcode::Mad: value = add(multiply(s[0], s[1]), s[2]); break;
        case DxsoOpcode::Lrp: value = interpolate(s[0], s[1], s[2]); break;
        case DxsoOpcode::Cmp: value = select(s[0], s[1], s[2]); break;
        default: break;
        }
        // The value depends on every source, also one that a lrp or cmp did not pick.
        value.reads |= s[0].reads | s[1].reads | s[2].reads;
      }
      if (writesAlpha) {
        alpha = results[3];
        continue;
      }
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (ctx.dst.mask[lane]) {
          temps[ctx.dst.id.num][lane] = results[lane];
        }
      }
    }

    result.drawConstants = alpha.reads;
    if (!alpha.valid || !std::isfinite(alpha.constant) || !std::isfinite(alpha.textureScale)) {
      return result;
    }
    if (alpha.textureScale != 0.f) {
      result.kind = DxsoAlphaOutput::Kind::Texture;
      result.sampler = alpha.sampler;
      result.channel = alpha.channel;
      result.scale = alpha.textureScale;
      result.offset = alpha.constant;
      result.vertexPart = alpha.vertexPart;
    } else {
      result.kind = alpha.vertexPart ? DxsoAlphaOutput::Kind::Interpolated : DxsoAlphaOutput::Kind::Constant;
      result.value = alpha.vertexPart ? 0.f : alpha.constant;
    }
    return result;
  }

  bool translateAlphaTest(const DxsoAlphaOutput& alpha, DxsoAlphaTest& test) {
    const VkCompareOp op = test.compareOp;
    if (alpha.kind == DxsoAlphaOutput::Kind::Unknown) {
      return false;
    }
    if (alpha.kind == DxsoAlphaOutput::Kind::Interpolated) {
      test = { VK_COMPARE_OP_ALWAYS, 0 };
      return true;
    }
    if (alpha.kind == DxsoAlphaOutput::Kind::Texture && alpha.scale == 1.f && alpha.offset == 0.f && !alpha.vertexPart) {
      return true;
    }
    if (alpha.vertexPart && op != VK_COMPARE_OP_NEVER && op != VK_COMPARE_OP_ALWAYS) {
      const bool above = op == VK_COMPARE_OP_GREATER || op == VK_COMPARE_OP_GREATER_OR_EQUAL;
      if (!above && op != VK_COMPARE_OP_LESS && op != VK_COMPARE_OP_LESS_OR_EQUAL) {
        return false;
      }
      test = above == (alpha.scale > 0.f) ? DxsoAlphaTest { VK_COMPARE_OP_GREATER_OR_EQUAL, 128 }
                                          : DxsoAlphaTest { VK_COMPARE_OP_LESS_OR_EQUAL, 127 };
      return true;
    }

    const auto passes = [&](uint32_t texel) {
      const float output = alpha.kind == DxsoAlphaOutput::Kind::Constant ? alpha.value : alpha.scale * (float(texel) / 255.f) + alpha.offset;
      const uint32_t value = uint32_t(std::lround(std::clamp(output, 0.f, 1.f) * 255.f));
      const uint32_t reference = test.reference;
      switch (op) {
      case VK_COMPARE_OP_NEVER: return false;
      case VK_COMPARE_OP_LESS: return value < reference;
      case VK_COMPARE_OP_EQUAL: return value == reference;
      case VK_COMPARE_OP_LESS_OR_EQUAL: return value <= reference;
      case VK_COMPARE_OP_GREATER: return value > reference;
      case VK_COMPARE_OP_NOT_EQUAL: return value != reference;
      case VK_COMPARE_OP_GREATER_OR_EQUAL: return value >= reference;
      default: return true;
      }
    };

    // The output rises or falls with the texel throughout, so one comparison is enough unless the passing values lie
    // between two that fail, or the other way round, as EQUAL and NOTEQUAL can give.
    uint32_t changes = 0;
    uint32_t firstAfterChange = 0;
    for (uint32_t texel = 1; texel < 256; ++texel) {
      if (passes(texel) != passes(texel - 1)) {
        ++changes;
        firstAfterChange = texel;
      }
    }
    if (changes > 1) {
      return false;
    }
    const bool highest = passes(255);
    if (changes == 0) {
      test = { highest ? VK_COMPARE_OP_ALWAYS : VK_COMPARE_OP_NEVER, 0 };
    } else if (highest) {
      test = { VK_COMPARE_OP_GREATER_OR_EQUAL, uint8_t(firstAfterChange) };
    } else {
      test = { VK_COMPARE_OP_LESS_OR_EQUAL, uint8_t(firstAfterChange - 1) };
    }
    return true;
  }

}
