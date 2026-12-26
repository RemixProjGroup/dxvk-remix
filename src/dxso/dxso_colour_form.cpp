#include "dxso_colour_form.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace dxvk {

  namespace {

    constexpr size_t kMaxTerms = 64;

    using Term = DxsoConstantSum::Term;

    void addTerm(DxsoConstantSum& sum, const Term& term) {
      const auto same = std::find_if(sum.terms.begin(), sum.terms.end(), [&](const Term& other) {
        return other.constants == term.constants && other.alphas == term.alphas && other.facing == term.facing;
      });
      if (same == sum.terms.end()) {
        sum.terms.push_back(term);
      } else {
        same->factor += term.factor;
      }
    }

    void dropZeros(DxsoConstantSum& sum) {
      sum.terms.erase(std::remove_if(sum.terms.begin(), sum.terms.end(), [](const Term& term) { return term.factor == 0.f; }),
                      sum.terms.end());
    }

    DxsoConstantSum addSums(DxsoConstantSum a, const DxsoConstantSum& b) {
      for (const Term& term : b.terms) {
        addTerm(a, term);
      }
      dropZeros(a);
      return a;
    }

    std::vector<uint32_t> joined(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
      std::vector<uint32_t> all = a;
      all.insert(all.end(), b.begin(), b.end());
      std::sort(all.begin(), all.end());
      return all;
    }

    DxsoConstantSum multiplySums(const DxsoConstantSum& a, const DxsoConstantSum& b) {
      DxsoConstantSum sum;
      for (const Term& x : a.terms) {
        for (const Term& y : b.terms) {
          addTerm(sum, Term { x.factor * y.factor, joined(x.constants, y.constants), joined(x.alphas, y.alphas), x.facing + y.facing });
        }
      }
      dropZeros(sum);
      return sum;
    }

    // One lane of a register: plain + the sum of texel * share + anything else (rest).
    struct Value {
      DxsoConstantSum plain;
      // Texels as sampler times 4 plus the channel.
      std::vector<std::pair<uint32_t, DxsoConstantSum>> texels;
      bool rest = false;
      // Texels multiplied by something that is not followed.
      uint64_t lost = 0;
      // The inputs it is made of, not through a texture.
      std::bitset<256> inputs;
      // A lane of a vector of length one.
      bool unit = false;
      // The dot product of two such vectors.
      bool unitDot = false;
      // The squared length of a register's x, y and z, or its inverse length, by the register and how often it was
      // written. 0 for anything else.
      uint64_t squaredLength = 0;
      uint64_t inverseLength = 0;
      // The texel, as sampler times 4 plus the channel, that the value is at full strength or mixed with constants. -1 for
      // anything else.
      int picture = -1;

      bool zero() const {
        return plain.terms.empty() && texels.empty() && !rest;
      }
      uint64_t allTexels() const {
        uint64_t all = lost;
        for (const auto& texel : texels) {
          all |= uint64_t(1) << texel.first;
        }
        for (const Term& term : plain.terms) {
          for (const uint32_t sampler : term.alphas) {
            all |= uint64_t(1) << (sampler * 4 + 3);
          }
        }
        return all;
      }
    };

    // A value that depends on its sources in a way that is not followed.
    void lose(Value& value, const Value& source) {
      value.rest = true;
      value.lost |= source.allTexels();
      value.inputs |= source.inputs;
    }

    // Drops the texels that also reach the value in a way that is not followed, and a sum that grew too large.
    void settle(Value& value) {
      const auto tooLarge = [](const DxsoConstantSum& sum) { return sum.terms.size() > kMaxTerms; };
      for (const auto& texel : value.texels) {
        if (tooLarge(texel.second)) {
          value.lost |= uint64_t(1) << texel.first;
        }
      }
      if (tooLarge(value.plain)) {
        value.lost = value.allTexels();
        value.plain.terms.clear();
        value.rest = true;
      }
      value.texels.erase(std::remove_if(value.texels.begin(), value.texels.end(), [&](const auto& texel) {
        const bool gone = ((value.lost >> texel.first) & 1) != 0;
        value.rest = value.rest || gone;
        return gone || texel.second.terms.empty();
      }), value.texels.end());
    }

    Value addValues(const Value& a, const Value& b, float scale = 1.f) {
      Value value = a;
      value.unit = value.unitDot = false;
      value.squaredLength = value.inverseLength = 0;
      value.picture = -1;
      const auto scaled = [&](DxsoConstantSum sum) {
        for (Term& term : sum.terms) {
          term.factor *= scale;
        }
        return sum;
      };
      value.plain = addSums(std::move(value.plain), scaled(b.plain));
      for (const auto& texel : b.texels) {
        const auto same = std::find_if(value.texels.begin(), value.texels.end(), [&](const auto& other) { return other.first == texel.first; });
        if (same == value.texels.end()) {
          value.texels.emplace_back(texel.first, scaled(texel.second));
        } else {
          same->second = addSums(std::move(same->second), scaled(texel.second));
        }
      }
      value.rest = value.rest || b.rest;
      value.lost |= b.lost;
      value.inputs |= b.inputs;
      settle(value);
      return value;
    }

    Value multiplyValues(const Value& a, const Value& b) {
      Value value;
      if (a.zero() || b.zero()) {
        return value;
      }
      value.inputs = a.inputs | b.inputs;
      value.lost = a.lost | b.lost;
      value.plain = multiplySums(a.plain, b.plain);
      const bool aVaries = a.rest || !a.texels.empty();
      const bool bVaries = b.rest || !b.texels.empty();
      value.rest = (a.rest || b.rest) || (aVaries && bVaries);
      const auto take = [&](const Value& from, const Value& by, bool byVaries) {
        for (const auto& texel : from.texels) {
          if (byVaries) {
            value.lost |= uint64_t(1) << texel.first;
          } else {
            value.texels.emplace_back(texel.first, multiplySums(texel.second, by.plain));
          }
        }
        // An alpha of a texture in the constant part is multiplied by the varying part too.
        if (byVaries) {
          value.lost |= from.allTexels() & ~value.lost & uint64_t(0x8888888888888888ull);
        }
      };
      take(a, b, bVaries);
      take(b, a, aVaries);
      settle(value);
      return value;
    }

    Value literalValue(float literal) {
      Value value;
      if (literal != 0.f) {
        value.plain.terms.push_back(Term { literal, {}, {}, 0 });
      }
      return value;
    }

  }

  float DxsoConstantSum::value(const float* pConstants, uint32_t count) const {
    float sum = 0.f;
    for (const Term& term : terms) {
      if (!term.alphas.empty()) {
        continue;
      }
      float product = term.factor;
      for (const uint32_t component : term.constants) {
        product *= (component >> 2) < count ? pConstants[component] : 0.f;
      }
      sum += product;
    }
    return sum;
  }

  bool DxsoConstantSum::reads() const {
    return std::any_of(terms.begin(), terms.end(), [](const Term& term) { return !term.alphas.empty(); });
  }

  bool DxsoConstantSum::alphaFactor(const float* pConstants, uint32_t count, uint32_t& sampler, float& factor) const {
    DxsoConstantSum rest;
    bool found = false;
    for (const Term& term : terms) {
      if (term.alphas.empty()) {
        continue;
      }
      if (term.alphas.size() != 1 || (found && term.alphas[0] != sampler)) {
        return false;
      }
      found = true;
      sampler = term.alphas[0];
      rest.terms.push_back(Term { term.factor, term.constants, {}, 0 });
    }
    factor = rest.value(pConstants, count);
    return found;
  }

  DxsoColourForm analyzeColourForm(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    DxsoColourForm result;
    if (info.type() != DxsoProgramType::PixelShader || info.majorVersion() < 2 || info.majorVersion() > 3) {
      result.reason = "not a pixel shader 2.0 or 3.0";
      return result;
    }
    std::vector<std::array<Value, 4>> temps(DxsoMaxTempRegs);
    std::array<std::array<float, 4>, 256> constants = {};
    std::array<bool, 256> defined = {};
    // How many components of its coordinates each sampler reads by its declared type, all four without one.
    std::array<uint32_t, 16> coordinateLanes;
    coordinateLanes.fill(4);
    // 3.0 inputs by register, as dxsoSemanticKey, or -1.
    std::array<int, 16> inputs;
    inputs.fill(-1);
    std::array<Value, 4> output;
    bool outputWritten = false;

    std::array<uint32_t, DxsoMaxTempRegs> writes = {};
    const auto registerKey = [&](const DxsoRegister& reg) -> uint64_t {
      const bool temp = reg.id.type == DxsoRegisterType::Temp && reg.id.num < writes.size();
      const bool plain = reg.swizzle[0] == 0 && reg.swizzle[1] == 1 && reg.swizzle[2] == 2 && !reg.hasRelative &&
                         (reg.modifier == DxsoRegModifier::None || reg.modifier == DxsoRegModifier::Neg);
      return plain ? (uint64_t(1) << 63) | (uint64_t(reg.id.type) << 48) | (uint64_t(reg.id.num) << 32) | (temp ? writes[reg.id.num] : 0u) : 0u;
    };

    const auto read = [&](const DxsoRegister& reg, uint32_t lane) -> Value {
      const uint32_t component = reg.swizzle[lane];
      Value value;
      if (!reg.hasRelative && reg.id.type == DxsoRegisterType::Temp && reg.id.num < temps.size()) {
        value = temps[reg.id.num][component];
      } else if (!reg.hasRelative && reg.id.type == DxsoRegisterType::Const && reg.id.num < constants.size()) {
        if (defined[reg.id.num]) {
          value = literalValue(constants[reg.id.num][component]);
        } else {
          value.plain.terms.push_back(Term { 1.f, { (reg.id.num << 2) | component }, {}, 0 });
        }
      } else {
        value.rest = true;
        int key = -1;
        if (reg.id.type == DxsoRegisterType::MiscType && reg.id.num == MiscTypePosition) {
          key = int(dxsoSemanticKey(DxsoUsage::PositionT, 0));
        } else if (info.majorVersion() < 3 && reg.id.type == DxsoRegisterType::Texture && reg.id.num < 16) {
          key = int(dxsoSemanticKey(DxsoUsage::Texcoord, reg.id.num));
        } else if (info.majorVersion() < 3 && reg.id.type == DxsoRegisterType::Input && reg.id.num < 16) {
          key = int(dxsoSemanticKey(DxsoUsage::Color, reg.id.num));
        } else if (info.majorVersion() >= 3 && reg.id.type == DxsoRegisterType::Input && reg.id.num < inputs.size() && !reg.hasRelative) {
          key = inputs[reg.id.num];
        }
        if (key >= 0 && key < 256) {
          value.inputs.set(size_t(key));
        }
      }
      if (reg.modifier == DxsoRegModifier::Neg) {
        Value negated = addValues(Value(), value, -1.f);
        negated.unit = value.unit;
        return negated;
      }
      if (reg.modifier != DxsoRegModifier::None) {
        Value lost;
        lose(lost, value);
        return lost;
      }
      return value;
    };

    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      const DxsoInstructionContext& ctx = decoder.getInstructionContext();
      const DxsoOpcode op = ctx.instruction.opcode;
      if (ctx.instruction.predicated || ctx.instruction.coissue) {
        result.reason = "predicated or co-issued instructions";
        return result;
      }
      switch (op) {
      case DxsoOpcode::Call: case DxsoOpcode::CallNz: case DxsoOpcode::Loop: case DxsoOpcode::Ret:
      case DxsoOpcode::EndLoop: case DxsoOpcode::Label: case DxsoOpcode::Rep: case DxsoOpcode::EndRep:
      case DxsoOpcode::If: case DxsoOpcode::Ifc: case DxsoOpcode::Else: case DxsoOpcode::EndIf:
      case DxsoOpcode::Break: case DxsoOpcode::BreakC: case DxsoOpcode::BreakP:
        result.reason = "flow control";
        return result;
      default:
        break;
      }
      if (op == DxsoOpcode::Dcl) {
        if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dst.id.num < inputs.size() && ctx.dcl.semantic.usageIndex < 16) {
          inputs[ctx.dst.id.num] = int(dxsoSemanticKey(ctx.dcl.semantic.usage, ctx.dcl.semantic.usageIndex));
        } else if (ctx.dst.id.type == DxsoRegisterType::Sampler && ctx.dst.id.num < coordinateLanes.size()) {
          coordinateLanes[ctx.dst.id.num] = ctx.dcl.textureType == DxsoTextureType::Texture2D ? 2 : 3;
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
      const bool sample = op == DxsoOpcode::Tex || op == DxsoOpcode::TexLdl || op == DxsoOpcode::TexLdd;
      const bool bound = sample && ctx.src[1].id.type == DxsoRegisterType::Sampler && ctx.src[1].id.num < 16;
      if (bound) {
        for (uint32_t lane = 0; lane < 4; ++lane) {
          const Value coordinate = read(ctx.src[0], lane);
          result.coordinates[ctx.src[1].id.num] |= coordinate.inputs;
          // A 2.0 shader hands over a whole register, whose other components can hold anything.
          const bool divides = lane == 3 && op == DxsoOpcode::Tex && ctx.instruction.specificData.texld == DxsoTexLdMode::Project;
          if (lane < coordinateLanes[ctx.src[1].id.num] || divides) {
            result.coordinateTexels[ctx.src[1].id.num] |= coordinate.allTexels();
          }
        }
      }
      const bool colourOutput = ctx.dst.id.type == DxsoRegisterType::ColorOut && ctx.dst.id.num == 0;
      if (!colourOutput && (ctx.dst.id.type != DxsoRegisterType::Temp || ctx.dst.id.num >= temps.size())) {
        continue;
      }

      std::array<Value, 4> results;
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!ctx.dst.mask[lane]) {
          continue;
        }
        Value& out = results[lane];
        const auto source = [&](uint32_t i) { return read(ctx.src[i], lane); };
        if (sample) {
          if (!bound) {
            out.rest = true;
          } else if (ctx.src[1].swizzle[lane] == 3) {
            out.plain.terms.push_back(Term { 1.f, {}, { ctx.src[1].id.num }, 0 });
          } else {
            out.texels.emplace_back((ctx.src[1].id.num << 2) | ctx.src[1].swizzle[lane], literalValue(1.f).plain);
            out.picture = int(out.texels[0].first);
          }
        } else {
          switch (op) {
          case DxsoOpcode::Mov: out = source(0); break;
          case DxsoOpcode::Nrm:
          case DxsoOpcode::Rsq:
            lose(out, source(0));
            out.unit = op == DxsoOpcode::Nrm;
            out.inverseLength = source(0).squaredLength;
            break;
          case DxsoOpcode::Add: out = addValues(source(0), source(1)); break;
          case DxsoOpcode::Sub: out = addValues(source(0), source(1), -1.f); break;
          case DxsoOpcode::Mul:
            out = multiplyValues(source(0), source(1));
            for (uint32_t i = 0; i < 2; ++i) {
              const uint64_t length = source(i).inverseLength;
              out.unit = out.unit || (length != 0 && length == registerKey(ctx.src[1 - i]));
            }
            break;
          case DxsoOpcode::Mad: out = addValues(multiplyValues(source(0), source(1)), source(2)); break;
          case DxsoOpcode::Lrp: {
            const Value weight = source(0);
            out = addValues(multiplyValues(weight, source(1)), multiplyValues(addValues(literalValue(1.f), weight, -1.f), source(2)));
            const auto constant = [](const Value& value) { return !value.rest && value.texels.empty() && !value.plain.reads(); };
            out.picture = constant(source(1)) ? source(2).picture : constant(source(2)) ? source(1).picture : -1;
            break;
          }
          case DxsoOpcode::Dp3:
          case DxsoOpcode::Dp4:
            for (uint32_t i = 0; i < (op == DxsoOpcode::Dp3 ? 3u : 4u); ++i) {
              out = addValues(out, multiplyValues(read(ctx.src[0], i), read(ctx.src[1], i)));
            }
            if (op == DxsoOpcode::Dp3) {
              const uint64_t keys[2] = { registerKey(ctx.src[0]), registerKey(ctx.src[1]) };
              out.squaredLength = keys[0] == keys[1] ? keys[0] : 0;
              out.unitDot = keys[0] != keys[1];
              for (uint32_t i = 0; i < 3; ++i) {
                out.unitDot = out.unitDot && read(ctx.src[0], i).unit && read(ctx.src[1], i).unit;
              }
            }
            break;
          default:
            out.rest = true;
            for (uint32_t i = 0; i < ctx.srcCount && i < 3; ++i) {
              for (uint32_t l = 0; l < 4 && ctx.src[i].id.type != DxsoRegisterType::Sampler; ++l) {
                lose(out, read(ctx.src[i], l));
              }
            }
            break;
          }
        }
        if (ctx.dst.saturate && out.unitDot) {
          const std::bitset<256> made = out.inputs;
          out = literalValue(1.f);
          out.plain.terms[0].facing = 1;
          out.inputs = made;
        }
        if (ctx.dst.shift != 0) {
          out = addValues(Value(), out, std::ldexp(1.f, ctx.dst.shift));
        }
      }
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!ctx.dst.mask[lane]) {
          continue;
        }
        (colourOutput ? output[lane] : temps[ctx.dst.id.num][lane]) = std::move(results[lane]);
        outputWritten = outputWritten || colourOutput;
      }
      if (!colourOutput) {
        ++writes[ctx.dst.id.num];
      }
    }
    if (!outputWritten) {
      result.reason = "oC0 is not written";
      return result;
    }

    result.valid = true;
    uint64_t lost = 0;
    for (uint32_t channel = 0; channel < 4; ++channel) {
      result.plain[channel] = output[channel].plain;
      result.rest[channel] = output[channel].rest;
      result.reached[channel] = output[channel].allTexels();
      lost |= channel < 3 ? output[channel].lost : 0;
    }
    result.rest[3] = result.rest[3] || !output[3].texels.empty();
    const int picture = output[0].picture;
    if (picture >= 0 && (picture & 3) == 0 && output[1].picture == picture + 1 && output[2].picture == picture + 2) {
      result.pictureSampler = picture >> 2;
    }
    for (uint32_t sampler = 0; sampler < 16; ++sampler) {
      DxsoColourForm::Scaled scaled;
      scaled.sampler = sampler;
      uint32_t own = 0;
      bool other = ((lost >> (sampler * 4)) & 7) != 0;
      for (uint32_t channel = 0; channel < 3; ++channel) {
        for (const auto& texel : output[channel].texels) {
          if ((texel.first >> 2) != sampler) {
            continue;
          }
          if ((texel.first & 3) == channel) {
            scaled.share[channel] = texel.second;
            ++own;
          } else {
            other = true;
          }
        }
      }
      if (own == 3 && !other) {
        result.scaled.push_back(std::move(scaled));
      } else if (own != 0 || other) {
        result.rest[0] = result.rest[1] = result.rest[2] = true;
      }
    }
    return result;
  }

  uint32_t dxsoPositionSamplers(const DxsoColourForm& ps, const DxsoInputReach& vs) {
    if (!ps.valid || !vs.valid) {
      return 0;
    }
    uint32_t samplers = 0;
    for (uint32_t sampler = 0; sampler < ps.coordinates.size(); ++sampler) {
      bool position = ps.coordinates[sampler][dxsoSemanticKey(DxsoUsage::PositionT, 0)];
      for (const auto& output : vs.outputs) {
        if (output.first >= ps.coordinates[sampler].size() || !ps.coordinates[sampler][output.first]) {
          continue;
        }
        bool fromPosition = false;
        bool fromTexcoord = false;
        for (uint32_t index = 0; index < 16; ++index) {
          fromPosition = fromPosition || output.second.inputs[dxsoSemanticKey(DxsoUsage::Position, index)];
          fromTexcoord = fromTexcoord || output.second.inputs[dxsoSemanticKey(DxsoUsage::Texcoord, index)];
        }
        position = position || (fromPosition && !fromTexcoord);
      }
      samplers |= position ? 1u << sampler : 0u;
    }
    return samplers;
  }

  uint32_t dxsoMeshSamplers(const DxsoColourForm& ps, const DxsoInputReach& vs) {
    if (!ps.valid || !vs.valid) {
      return 0;
    }
    uint32_t samplers = 0;
    for (uint32_t sampler = 0; sampler < ps.coordinates.size(); ++sampler) {
      if (ps.coordinates[sampler].none() || ps.coordinateTexels[sampler] != 0) {
        continue;
      }
      size_t fromTexcoord = 0;
      for (const auto& output : vs.outputs) {
        if (output.first >= ps.coordinates[sampler].size() || !ps.coordinates[sampler][output.first]) {
          continue;
        }
        bool texcoord = false;
        for (uint32_t index = 0; index < 16; ++index) {
          texcoord = texcoord || output.second.inputs[dxsoSemanticKey(DxsoUsage::Texcoord, index)];
        }
        fromTexcoord += texcoord ? 1 : 0;
      }
      samplers |= fromTexcoord == ps.coordinates[sampler].count() ? 1u << sampler : 0u;
    }
    return samplers;
  }

  int dxsoMirrorSampler(const DxsoColourForm& ps, const DxsoInputReach& vs) {
    if (!ps.valid || !vs.valid || ps.pictureSampler < 0) {
      return -1;
    }
    bool fromNormal = false;
    bool fromPosition = false;
    for (const auto& output : vs.outputs) {
      if (output.first >= ps.coordinates[ps.pictureSampler].size() || !ps.coordinates[ps.pictureSampler][output.first]) {
        continue;
      }
      for (uint32_t index = 0; index < 16; ++index) {
        fromNormal = fromNormal || output.second.inputs[dxsoSemanticKey(DxsoUsage::Normal, index)];
        fromPosition = fromPosition || output.second.inputs[dxsoSemanticKey(DxsoUsage::Position, index)];
      }
    }
    return fromNormal && fromPosition ? ps.pictureSampler : -1;
  }

  bool dxsoConstantAlpha(const DxsoColourForm& colour, const float* pConstants, uint32_t count, float& alpha) {
    if (!colour.valid || colour.rest[3] || colour.plain[3].reads()) {
      return false;
    }
    alpha = colour.plain[3].value(pConstants, count);
    return std::isfinite(alpha);
  }

  bool dxsoMayBeFlatPaint(const DxsoColourForm& colour) {
    if (!colour.valid || !colour.scaled.empty() || colour.rest[3]) {
      return false;
    }
    for (uint32_t channel = 0; channel < 3; ++channel) {
      const auto& terms = colour.plain[channel].terms;
      if (colour.rest[channel] || std::any_of(terms.begin(), terms.end(), [](const auto& term) { return !term.alphas.empty() || term.facing != 0; })) {
        return false;
      }
    }
    const auto& alpha = colour.plain[3].terms;
    return !alpha.empty() && std::all_of(alpha.begin(), alpha.end(), [](const auto& term) { return !term.alphas.empty() && term.facing == 0; });
  }

  bool dxsoFlatPaint(const DxsoColourForm& colour, const float* pConstants, uint32_t count, DxsoFlatPaint& paint) {
    if (!dxsoMayBeFlatPaint(colour)) {
      return false;
    }
    for (uint32_t channel = 0; channel < 3; ++channel) {
      paint.colour[channel] = colour.plain[channel].value(pConstants, count);
    }
    return colour.plain[3].alphaFactor(pConstants, count, paint.sampler, paint.opacity) && std::isfinite(paint.opacity) &&
           std::isfinite(paint.colour[0]) && std::isfinite(paint.colour[1]) && std::isfinite(paint.colour[2]);
  }

  DxsoSeeThrough dxsoSeeThrough(const DxsoColourForm& colour, uint32_t targets, bool blended, const float* pConstants, uint32_t count) {
    DxsoSeeThrough result;
    if (!colour.valid || blended) {
      return result;
    }
    const auto found = std::find_if(colour.scaled.begin(), colour.scaled.end(), [&](const DxsoColourForm::Scaled& scaled) {
      return ((targets >> scaled.sampler) & 1) != 0;
    });
    if (found == colour.scaled.end()) {
      return result;
    }
    const auto& share = found->share;
    const bool masked = share[0].reads() || share[1].reads() || share[2].reads();
    if (masked) {
      // The only form read with a texture is 1 - alpha * constant in every channel, a paint with its own outline.
      uint32_t sampler = 0;
      float factor = 0.f;
      if (!share[0].alphaFactor(pConstants, count, sampler, factor) || std::fabs(share[0].value(pConstants, count) - 1.f) > 1e-3f) {
        return result;
      }
      for (uint32_t channel = 1; channel < 3; ++channel) {
        uint32_t otherSampler = 0;
        float otherFactor = 0.f;
        if (!share[channel].alphaFactor(pConstants, count, otherSampler, otherFactor) || otherSampler != sampler ||
            std::fabs(otherFactor - factor) > 1e-3f || std::fabs(share[channel].value(pConstants, count) - 1.f) > 1e-3f) {
          return result;
        }
      }
      result.kind = DxsoSeeThrough::Kind::Paint;
      result.opacity = std::clamp(-factor, 0.f, 1.f);
      result.alphaSampler = int(sampler);
      return result;
    }
    // A copy at full strength that no constant weakens only has something added to it, such as a pool's reflection.
    if (std::all_of(share.begin(), share.end(), [&](const DxsoConstantSum& sum) {
          return sum.value(pConstants, count) >= 1.f &&
                 std::all_of(sum.terms.begin(), sum.terms.end(), [](const auto& term) { return term.constants.empty(); });
        })) {
      return result;
    }
    bool ownConstant = false;
    float through = 0.f;
    for (uint32_t channel = 0; channel < 3; ++channel) {
      const float scene = share[channel].value(pConstants, count);
      if (!std::isfinite(scene)) {
        return result;
      }
      through = (std::max)(through, scene);
      result.tint[channel] = std::clamp(scene + colour.plain[channel].value(pConstants, count), 0.f, 1.f);
      const auto& terms = colour.plain[channel].terms;
      ownConstant = ownConstant || std::any_of(terms.begin(), terms.end(), [](const auto& term) { return term.alphas.empty() && term.facing == 0; });
    }
    result.kind = ownConstant ? DxsoSeeThrough::Kind::Glass : DxsoSeeThrough::Kind::Paint;
    result.opacity = std::clamp(1.f - through, 0.f, 1.f);
    return result;
  }

  DxsoWater dxsoWater(const DxsoColourForm& colour, uint32_t targets, bool blended) {
    DxsoWater result;
    if (!colour.valid) {
      return result;
    }
    for (uint32_t sampler = 0; sampler < 16; ++sampler) {
      if (((targets >> sampler) & 1) == 0) {
        continue;
      }
      // Each colour channel takes the copy's own colour channel and no other one of it, so it is the scene and not a depth
      // or a mask read from it. Its alpha may weigh it too.
      bool scene = true;
      for (uint32_t channel = 0; channel < 3; ++channel) {
        const uint64_t own = (colour.reached[channel] >> (sampler * 4)) & 0x7;
        scene = scene && own == (uint64_t(1) << channel);
      }
      // A surface with a paint of its own, a texture read at the mesh's coordinates whose colour reaches the output channel
      // by channel, is a painted object that refracts, not water.
      bool painted = false;
      for (uint32_t other = 0; other < 16 && !painted; ++other) {
        bool paint = other != sampler && ((targets >> other) & 1) == 0 && colour.coordinateTexels[other] == 0 && colour.coordinates[other].any();
        for (uint32_t channel = 0; channel < 3 && paint; ++channel) {
          paint = ((colour.reached[channel] >> (other * 4)) & 0x7) == (uint64_t(1) << channel);
        }
        painted = paint;
      }
      if (painted) {
        continue;
      }
      // A copy weakened by constants (or texture alphas) is glass or paint, refraction or not (dxsoSeeThrough). Water
      // weighs it by a value of the pixel, such as a Fresnel term or the depth, or shows it whole and adds a reflection.
      const bool constantShare = std::any_of(colour.scaled.begin(), colour.scaled.end(), [&](const DxsoColourForm::Scaled& scaled) {
        const bool whole = std::all_of(scaled.share.begin(), scaled.share.end(), [](const DxsoConstantSum& sum) {
          return !sum.reads() && sum.value(nullptr, 0) >= 1.f &&
                 std::all_of(sum.terms.begin(), sum.terms.end(), [](const auto& term) { return term.constants.empty(); });
        });
        return scaled.sampler == sampler && !whole;
      });
      const bool wholeCopy = std::any_of(colour.scaled.begin(), colour.scaled.end(),
                                         [&](const DxsoColourForm::Scaled& scaled) { return scaled.sampler == sampler; });
      if (!scene || constantShare || (blended && wholeCopy)) {
        continue;
      }
      // The texels that bend where the copy is read, from textures that are not a copy of the scene themselves.
      uint32_t bend = 0;
      uint32_t normals = 0;
      for (uint32_t other = 0; other < 16; ++other) {
        const uint64_t channels = (colour.coordinateTexels[sampler] >> (other * 4)) & 0xF;
        if (other != sampler && ((targets >> other) & 1) == 0 && channels != 0) {
          bend |= 1u << other;
          normals |= (channels & 0x3) == 0x3 ? 1u << other : 0u;
        }
      }
      if (bend == 0) {
        continue;
      }
      result.valid = true;
      result.copySampler = sampler;
      result.bendSamplers = bend;
      result.normalSamplers = normals;
      return result;
    }
    return result;
  }

}
