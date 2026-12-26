#include "dxso_surface_colour.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace dxvk {

  namespace {

    // An atom is a constant component, an input component, a texture sample's channel, or a value the expansion does not
    // follow (opaque), packed as kind << 28 | payload.
    enum AtomKind : uint32_t { kConst = 1, kInput = 2, kSample = 3, kOpaque = 4 };

    uint32_t atom(AtomKind kind, uint32_t payload) {
      return (uint32_t(kind) << 28) | payload;
    }
    AtomKind kindOf(uint32_t value) {
      return AtomKind(value >> 28);
    }
    uint32_t constRegister(uint32_t value) {
      return (value & 0x0FFFFFFFu) >> 2;
    }
    uint32_t constComponent(uint32_t value) {
      return value & 3u;
    }

    struct Product {
      float factor = 1.f;
      std::vector<uint32_t> atoms;  // sorted
    };

    // A sum of products. Invalid when it grew past kMaxProducts or came from something not followed at all.
    struct Sum {
      std::vector<Product> products;
    };

    constexpr size_t kMaxProducts = 256;

    struct Expander {
      // Opaque atoms that depend on a texture sample.
      std::vector<bool> opaqueSampled;

      Sum literal(float value) {
        Sum sum;
        if (value != 0.f) {
          sum.products.push_back(Product { value, {} });
        }
        return sum;
      }

      Sum single(uint32_t value) {
        Sum sum;
        sum.products.push_back(Product { 1.f, { value } });
        return sum;
      }

      bool sampled(const Sum& sum) const {
        for (const Product& product : sum.products) {
          for (const uint32_t value : product.atoms) {
            if (kindOf(value) == kSample || (kindOf(value) == kOpaque && opaqueSampled[value & 0x0FFFFFFFu])) {
              return true;
            }
          }
        }
        return false;
      }

      // A value the expansion does not follow, which depends on a sample when one of its sources does.
      Sum opaque(bool fromSample) {
        const uint32_t id = uint32_t(opaqueSampled.size());
        opaqueSampled.push_back(fromSample);
        return single(atom(kOpaque, id));
      }

      static Sum normalize(Sum sum) {
        std::sort(sum.products.begin(), sum.products.end(), [](const Product& a, const Product& b) { return a.atoms < b.atoms; });
        Sum out;
        for (const Product& product : sum.products) {
          if (!out.products.empty() && out.products.back().atoms == product.atoms) {
            out.products.back().factor += product.factor;
          } else {
            out.products.push_back(product);
          }
        }
        out.products.erase(std::remove_if(out.products.begin(), out.products.end(), [](const Product& p) { return p.factor == 0.f; }),
                           out.products.end());
        return out;
      }

      Sum add(const Sum& a, const Sum& b) {
        Sum sum = a;
        sum.products.insert(sum.products.end(), b.products.begin(), b.products.end());
        sum = normalize(std::move(sum));
        return sum.products.size() > kMaxProducts ? opaque(sampled(sum)) : sum;
      }

      Sum scale(Sum sum, float factor) {
        for (Product& product : sum.products) {
          product.factor *= factor;
        }
        return normalize(std::move(sum));
      }

      Sum multiply(const Sum& a, const Sum& b) {
        if (a.products.size() * b.products.size() > kMaxProducts) {
          return opaque(sampled(a) || sampled(b));
        }
        Sum sum;
        for (const Product& x : a.products) {
          for (const Product& y : b.products) {
            Product product;
            product.factor = x.factor * y.factor;
            product.atoms = x.atoms;
            product.atoms.insert(product.atoms.end(), y.atoms.begin(), y.atoms.end());
            std::sort(product.atoms.begin(), product.atoms.end());
            sum.products.push_back(std::move(product));
          }
        }
        return normalize(std::move(sum));
      }
    };

    // The paint a product alone makes of one colour channel: a constant times 1, with at most one texel and one input
    // colour, each read in that channel. constant is -1 for any other product.
    DxsoSurfaceColour::Paint paintOf(const Product& product, uint32_t channel) {
      DxsoSurfaceColour::Paint paint;
      std::array<uint32_t, 5> count = {};
      for (const uint32_t value : product.atoms) {
        if (product.factor != 1.f || (value & 3u) != channel || kindOf(value) == kOpaque || ++count[kindOf(value)] > 1) {
          return DxsoSurfaceColour::Paint();
        }
        const int source = int(constRegister(value));
        (kindOf(value) == kConst ? paint.constant : kindOf(value) == kSample ? paint.sampler : paint.input) = source;
      }
      return count[kConst] == 1 ? paint : DxsoSurfaceColour::Paint();
    }

    // The paint of a surface without light, with constant -1 when there is none. It stands alone in each of r, g and b.
    // Every other product has the same further input component as a factor, which makes the paint smaller in one of them.
    // That input is the amount of fog, whichever way the shader mixes the fog in.
    DxsoSurfaceColour::Paint unlitPaint(const std::array<Sum, 4>& output) {
      const auto same = [](const DxsoSurfaceColour::Paint& a, const DxsoSurfaceColour::Paint& b) {
        return a.constant == b.constant && a.sampler == b.sampler && a.input == b.input;
      };
      const auto fadedBy = [&](const DxsoSurfaceColour::Paint& paint) {
        uint32_t fade = 0;
        for (uint32_t channel = 0; channel < 3; ++channel) {
          const Product* pOwn = nullptr;
          for (const Product& product : output[channel].products) {
            pOwn = same(paintOf(product, channel), paint) ? &product : pOwn;
          }
          if (pOwn == nullptr) {
            return false;
          }
          bool taken = output[channel].products.size() == 1;
          for (const Product& product : output[channel].products) {
            if (&product == pOwn) {
              continue;
            }
            bool fades = false;
            for (const uint32_t value : product.atoms) {
              if (kindOf(value) == kConst || std::find(pOwn->atoms.begin(), pOwn->atoms.end(), value) != pOwn->atoms.end()) {
                continue;
              }
              if (kindOf(value) != kInput || (fade != 0 && value != fade)) {
                return false;
              }
              fade = value;
              fades = true;
            }
            if (!fades) {
              return false;
            }
            taken = taken || (product.factor < 0.f && std::all_of(pOwn->atoms.begin(), pOwn->atoms.end(), [&](uint32_t value) {
              return std::find(product.atoms.begin(), product.atoms.end(), value) != product.atoms.end();
            }));
          }
          if (!taken) {
            return false;
          }
        }
        return true;
      };
      for (const Product& product : output[0].products) {
        const DxsoSurfaceColour::Paint paint = paintOf(product, 0);
        if (paint.constant >= 0 && fadedBy(paint)) {
          return paint;
        }
      }
      return DxsoSurfaceColour::Paint();
    }

    // The texel a constant is added to, with constant -1 when there is none. In each of r, g and b the shader adds the two
    // up and nothing else, and reads each in that channel.
    DxsoSurfaceColour::Paint brightenedTexel(const std::array<Sum, 4>& output) {
      DxsoSurfaceColour::Paint found;
      for (uint32_t channel = 0; channel < 3; ++channel) {
        const std::vector<Product>& products = output[channel].products;
        if (products.size() != 2) {
          return DxsoSurfaceColour::Paint();
        }
        DxsoSurfaceColour::Paint sum;
        for (const Product& product : products) {
          const bool constantAlone = product.atoms.size() == 1 && kindOf(product.atoms[0]) == kConst;
          for (const uint32_t value : product.atoms) {
            const uint32_t kind = kindOf(value);
            int& source = kind == kConst ? sum.constant : kind == kSample ? sum.sampler : sum.input;
            if (product.factor != 1.f || (value & 3u) != channel || kind == kOpaque || (kind == kConst && !constantAlone) || source >= 0) {
              return DxsoSurfaceColour::Paint();
            }
            source = int(constRegister(value));
          }
        }
        const bool same = channel == 0 || (sum.constant == found.constant && sum.sampler == found.sampler && sum.input == found.input);
        if (sum.constant < 0 || sum.sampler < 0 || !same) {
          return DxsoSurfaceColour::Paint();
        }
        found = sum;
      }
      return found;
    }

    // Which texels share every term of a value with each texel. A texel is a sampler's channel, as sampler times 4 plus the
    // channel. Unlike a Sum it cannot grow too large, so it follows a colour through all of its light.
    struct Shared {
      static constexpr uint64_t kAll = ~uint64_t(0);

      bool zero = true;        // no terms
      uint64_t every = kAll;   // the texels in every term
      uint64_t present = 0;    // the texels in any term
      std::array<uint64_t, 64> with = {};  // for each present texel, the texels in every term that has it

      static Shared plain() {
        Shared value;
        value.zero = false;
        value.every = 0;
        return value;
      }

      static Shared texel(uint32_t index) {
        Shared value = plain();
        value.every = value.present = value.with[index] = uint64_t(1) << index;
        return value;
      }

      static Shared add(const Shared& a, const Shared& b) {
        if (a.zero || b.zero) {
          return a.zero ? b : a;
        }
        Shared value = plain();
        value.every = a.every & b.every;
        value.present = a.present | b.present;
        for (uint32_t i = 0; i < value.with.size(); ++i) {
          const uint64_t bit = uint64_t(1) << i;
          value.with[i] = !(value.present & bit) ? 0 : ((a.present & bit) ? a.with[i] : kAll) & ((b.present & bit) ? b.with[i] : kAll);
        }
        return value;
      }

      static Shared multiply(const Shared& a, const Shared& b) {
        if (a.zero || b.zero) {
          return Shared();
        }
        Shared value = plain();
        value.every = a.every | b.every;
        value.present = a.present | b.present;
        for (uint32_t i = 0; i < value.with.size(); ++i) {
          const uint64_t bit = uint64_t(1) << i;
          value.with[i] = !(value.present & bit) ? 0
                        : ((a.present & bit) ? a.with[i] | b.every : kAll) & ((b.present & bit) ? b.with[i] | a.every : kAll);
        }
        return value;
      }

      // Takes in a source of a value that is not followed.
      void lose(const Shared& source) {
        zero = false;
        every = 0;
        present |= source.present;
        with = {};
      }
    };

  }

  DxsoSurfaceColour analyzeSurfaceColour(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    DxsoSurfaceColour result;
    if (info.type() != DxsoProgramType::PixelShader || info.majorVersion() < 2 || info.majorVersion() > 3) {
      result.reason = "not a pixel shader 2.0 or 3.0";
      return result;
    }
    Expander expander;
    std::array<std::array<Sum, 4>, DxsoMaxTempRegs> temps = {};
    std::array<std::array<float, 4>, 256> constants = {};
    std::array<bool, 256> defined = {};
    // 3.0 inputs by register: texcoord n as n, color n as 8 + n, anything else -1.
    std::array<int, 16> inputs;
    inputs.fill(-1);
    std::array<Sum, 4> output = {};
    bool outputWritten = false;
    std::vector<std::array<Shared, 4>> sharedTemps(DxsoMaxTempRegs);
    std::array<Shared, 4> sharedOutput = {};
    // Per colour channel, the products of texels alone that the shader makes: the texels and the number that scales them.
    std::array<std::vector<std::pair<uint64_t, float>>, 3> texelProducts;
    // Per colour channel, the sums of one texel, a second one stored around a number of the shader, and that number, all
    // three times the same further texels.
    struct CorrectedTexel {
      uint64_t base = 0;
      uint64_t correction = 0;
      uint64_t tints = 0;
      float scale = 0.f;
      float shift = 0.f;
      float offset = 0.f;
    };
    std::array<std::vector<CorrectedTexel>, 3> correctedTexels;

    const auto read = [&](const DxsoRegister& reg, uint32_t lane) -> Sum {
      const uint32_t component = reg.swizzle[lane];
      Sum value;
      if (reg.hasRelative) {
        return expander.opaque(false);
      }
      if (reg.id.type == DxsoRegisterType::Temp && reg.id.num < temps.size()) {
        value = temps[reg.id.num][component];
      } else if (reg.id.type == DxsoRegisterType::Const && reg.id.num < constants.size()) {
        value = defined[reg.id.num] ? expander.literal(constants[reg.id.num][component])
                                    : expander.single(atom(kConst, (reg.id.num << 2) | component));
      } else {
        int input = -1;
        if (info.majorVersion() < 3 && reg.id.type == DxsoRegisterType::Texture && reg.id.num < 8) {
          input = int(reg.id.num);
        } else if (info.majorVersion() < 3 && reg.id.type == DxsoRegisterType::Input && reg.id.num < 2) {
          input = 8 + int(reg.id.num);
        } else if (info.majorVersion() >= 3 && reg.id.type == DxsoRegisterType::Input && reg.id.num < inputs.size()) {
          input = inputs[reg.id.num];
        }
        value = input >= 0 ? expander.single(atom(kInput, (uint32_t(input) << 2) | component)) : expander.opaque(false);
      }
      if (reg.modifier == DxsoRegModifier::Neg) {
        return expander.scale(std::move(value), -1.f);
      }
      if (reg.modifier != DxsoRegModifier::None) {
        return expander.opaque(expander.sampled(value));
      }
      return value;
    };

    const auto readShared = [&](const DxsoRegister& reg, uint32_t lane) -> Shared {
      const uint32_t component = reg.swizzle[lane];
      Shared value = Shared::plain();
      if (!reg.hasRelative && reg.id.type == DxsoRegisterType::Temp && reg.id.num < sharedTemps.size()) {
        value = sharedTemps[reg.id.num][component];
      } else if (!reg.hasRelative && reg.id.type == DxsoRegisterType::Const && reg.id.num < constants.size()) {
        value.zero = defined[reg.id.num] && constants[reg.id.num][component] == 0.f;
      }
      if (reg.modifier != DxsoRegModifier::None && reg.modifier != DxsoRegModifier::Neg) {
        value.lose(Shared(value));
      }
      return value;
    };
    const auto shareTexels = [&](const DxsoInstructionContext& ctx, uint32_t lane) -> Shared {
      const auto source = [&](uint32_t i) { return readShared(ctx.src[i], lane); };
      switch (ctx.instruction.opcode) {
      case DxsoOpcode::Tex: {
        const uint32_t texel = (ctx.src[1].id.num << 2) | ctx.src[1].swizzle[lane];
        return ctx.src[1].id.type == DxsoRegisterType::Sampler && texel < 64 ? Shared::texel(texel) : Shared::plain();
      }
      case DxsoOpcode::Mov: return source(0);
      case DxsoOpcode::Add:
      case DxsoOpcode::Sub: return Shared::add(source(0), source(1));
      case DxsoOpcode::Mul: return Shared::multiply(source(0), source(1));
      case DxsoOpcode::Mad: return Shared::add(Shared::multiply(source(0), source(1)), source(2));
      case DxsoOpcode::Lrp:
        return Shared::add(Shared::multiply(source(0), source(1)), Shared::add(source(2), Shared::multiply(source(0), source(2))));
      case DxsoOpcode::Cmp: {
        // One of the two values, so a texel keeps the texels it has beside it in both. One the choice depends on has none.
        Shared value = Shared::add(source(1), source(2));
        const Shared choice = source(0);
        for (uint32_t i = 0; i < value.with.size(); ++i) {
          value.with[i] = (choice.present >> i) & 1 ? 0 : value.with[i];
        }
        value.present |= choice.present;
        value.zero = value.zero && !choice.present;
        value.every = value.zero ? Shared::kAll : value.every & ~choice.present;
        return value;
      }
      case DxsoOpcode::Dp3:
      case DxsoOpcode::Dp4: {
        Shared sum;
        for (uint32_t i = 0; i < (ctx.instruction.opcode == DxsoOpcode::Dp3 ? 3u : 4u); ++i) {
          sum = Shared::add(sum, Shared::multiply(readShared(ctx.src[0], i), readShared(ctx.src[1], i)));
        }
        return sum;
      }
      default: {
        Shared value = Shared::plain();
        for (uint32_t i = 0; i < ctx.srcCount && i < 3; ++i) {
          for (uint32_t l = 0; l < 4 && ctx.src[i].id.type != DxsoRegisterType::Sampler; ++l) {
            value.lose(readShared(ctx.src[i], l));
          }
        }
        return value;
      }
      }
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
        if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dst.id.num < inputs.size()) {
          if (ctx.dcl.semantic.usage == DxsoUsage::Texcoord && ctx.dcl.semantic.usageIndex < 8) {
            inputs[ctx.dst.id.num] = int(ctx.dcl.semantic.usageIndex);
          } else if (ctx.dcl.semantic.usage == DxsoUsage::Color && ctx.dcl.semantic.usageIndex < 2) {
            inputs[ctx.dst.id.num] = 8 + int(ctx.dcl.semantic.usageIndex);
          }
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
      const bool colourOutput = ctx.dst.id.type == DxsoRegisterType::ColorOut && ctx.dst.id.num == 0;
      if (!colourOutput && (ctx.dst.id.type != DxsoRegisterType::Temp || ctx.dst.id.num >= temps.size())) {
        continue;
      }

      std::array<Sum, 4> results = {};
      std::array<Shared, 4> shared = {};
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!ctx.dst.mask[lane]) {
          continue;
        }
        Sum& out = results[lane];
        switch (op) {
        case DxsoOpcode::Tex:
          out = ctx.src[1].id.type == DxsoRegisterType::Sampler
            ? expander.single(atom(kSample, (ctx.src[1].id.num << 2) | ctx.src[1].swizzle[lane]))
            : expander.opaque(true);
          break;
        case DxsoOpcode::Mov: out = read(ctx.src[0], lane); break;
        case DxsoOpcode::Add: out = expander.add(read(ctx.src[0], lane), read(ctx.src[1], lane)); break;
        case DxsoOpcode::Sub: out = expander.add(read(ctx.src[0], lane), expander.scale(read(ctx.src[1], lane), -1.f)); break;
        case DxsoOpcode::Mul: out = expander.multiply(read(ctx.src[0], lane), read(ctx.src[1], lane)); break;
        case DxsoOpcode::Mad: out = expander.add(expander.multiply(read(ctx.src[0], lane), read(ctx.src[1], lane)), read(ctx.src[2], lane)); break;
        case DxsoOpcode::Lrp: {
          // w * x + y - w * y
          const Sum w = read(ctx.src[0], lane);
          const Sum y = read(ctx.src[2], lane);
          out = expander.add(expander.add(expander.multiply(w, read(ctx.src[1], lane)), y), expander.scale(expander.multiply(w, y), -1.f));
          break;
        }
        case DxsoOpcode::Dp3:
        case DxsoOpcode::Dp4: {
          const uint32_t count = op == DxsoOpcode::Dp3 ? 3 : 4;
          for (uint32_t i = 0; i < count; ++i) {
            out = expander.add(out, expander.multiply(read(ctx.src[0], i), read(ctx.src[1], i)));
          }
          break;
        }
        default: {
          bool fromSample = false;
          for (uint32_t i = 0; i < ctx.srcCount && i < 3; ++i) {
            if (ctx.src[i].id.type == DxsoRegisterType::Sampler) {
              fromSample = true;
              continue;
            }
            for (uint32_t l = 0; l < 4; ++l) {
              fromSample = fromSample || expander.sampled(read(ctx.src[i], l));
            }
          }
          out = expander.opaque(fromSample);
          break;
        }
        }
        if (ctx.dst.shift != 0) {
          out = expander.scale(std::move(out), std::ldexp(1.f, ctx.dst.shift));
        }
        shared[lane] = shareTexels(ctx, lane);
        // The texels a product is made of. Returns false when it holds anything else than constants and texels of this channel.
        const auto ownTexels = [&](const Product& product, uint64_t& texels) {
          return std::all_of(product.atoms.begin(), product.atoms.end(), [&](uint32_t value) {
            const uint64_t bit = uint64_t(1) << (value & 63u);
            if (kindOf(value) != kSample || (value & 3u) != lane || (texels & bit) != 0) {
              return kindOf(value) == kConst;
            }
            texels |= bit;
            return true;
          });
        };
        if (lane < 3 && out.products.size() == 1) {
          uint64_t texels = 0;
          if (ownTexels(out.products[0], texels) && (texels & (texels - 1)) != 0) {
            texelProducts[lane].emplace_back(texels, out.products[0].factor);
          }
        } else if (lane < 3 && out.products.size() == 3) {
          std::array<uint64_t, 3> texels = {};
          bool own = true;
          for (uint32_t i = 0; i < 3 && own; ++i) {
            own = ownTexels(out.products[i], texels[i]) &&
              std::all_of(out.products[i].atoms.begin(), out.products[i].atoms.end(), [](uint32_t value) { return kindOf(value) == kSample; });
          }
          const uint64_t shared = texels[0] & texels[1] & texels[2];
          const auto single = [&](uint32_t i) { const uint64_t rest = texels[i] & ~shared; return rest != 0 && (rest & (rest - 1)) == 0; };
          for (uint32_t alone = 0; alone < 3 && own; ++alone) {
            const uint32_t others[2] = { (alone + 1) % 3, (alone + 2) % 3 };
            if (texels[alone] != shared || !single(others[0]) || !single(others[1])) {
              continue;
            }
            for (uint32_t i = 0; i < 2; ++i) {
              const Product& base = out.products[others[i]];
              const Product& correction = out.products[others[1 - i]];
              // The correction's middle value, which changes nothing, lies inside its range.
              const float middle = -out.products[alone].factor / correction.factor;
              if (base.factor > 0.f && middle > 0.f && middle < 1.f) {
                correctedTexels[lane].push_back({ texels[others[i]] & ~shared, texels[others[1 - i]] & ~shared, shared, base.factor,
                                                  correction.factor / base.factor, out.products[alone].factor / base.factor });
              }
            }
          }
        }
      }
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!ctx.dst.mask[lane]) {
          continue;
        }
        if (colourOutput) {
          output[lane] = results[lane];
          sharedOutput[lane] = shared[lane];
          outputWritten = true;
        } else {
          temps[ctx.dst.id.num][lane] = results[lane];
          sharedTemps[ctx.dst.id.num][lane] = shared[lane];
        }
      }
    }
    if (!outputWritten) {
      result.reason = "oC0 is not written";
      return result;
    }

    // A product that is one constant in its own channel times varying values and nothing sampled is a colour the result is
    // blended toward. Returns its register, or -1.
    const auto blendTarget = [&](const Product& product, uint32_t channel) {
      int target = -1;
      bool varying = false;
      for (const uint32_t value : product.atoms) {
        switch (kindOf(value)) {
        case kConst:
          if (constComponent(value) != channel || target >= 0) {
            return -1;
          }
          target = int(constRegister(value));
          break;
        case kInput: varying = true; break;
        case kOpaque:
          if (expander.opaqueSampled[value & 0x0FFFFFFFu]) {
            return -1;
          }
          varying = true;
          break;
        default: return -1;
        }
      }
      return varying ? target : -1;
    };

    // Registers that are only ever added: blend targets in each of r, g and b, and never in a product with a sample. Such a
    // constant, as fog's colour, adds the same to every forced pass of the probe, so zeroing it leaves only the sampled terms.
    {
      std::array<std::vector<int>, 3> targets;
      std::vector<int> withSample;
      for (uint32_t channel = 0; channel < 3; ++channel) {
        for (const Product& product : output[channel].products) {
          const int target = blendTarget(product, channel);
          if (target >= 0) {
            targets[channel].push_back(target);
          }
          bool hasSample = false;
          for (const uint32_t value : product.atoms) {
            hasSample = hasSample || kindOf(value) == kSample || (kindOf(value) == kOpaque && expander.opaqueSampled[value & 0x0FFFFFFFu]);
          }
          for (const uint32_t value : product.atoms) {
            if (hasSample && kindOf(value) == kConst) {
              withSample.push_back(int(constRegister(value)));
            }
          }
        }
      }
      for (const int target : targets[0]) {
        const auto in = [&](const std::vector<int>& list) { return std::find(list.begin(), list.end(), target) != list.end(); };
        if (in(targets[1]) && in(targets[2]) && !in(withSample) && !in(result.addedConstants)) {
          result.addedConstants.push_back(target);
        }
      }
    }

    // The tints of each sampler: the largest product with its texel, the same in r, g and b, whose texels are in every term
    // of the output that has it.
    for (uint32_t base = 0; base < 16; ++base) {
      DxsoSurfaceColour::Tint tint;
      bool found = true;
      for (uint32_t channel = 0; channel < 3 && found; ++channel) {
        const uint64_t own = uint64_t(1) << (base * 4 + channel);
        uint64_t texels = 0;
        float scale = 1.f;
        for (const auto& product : texelProducts[channel]) {
          if ((product.first & own) != 0 && (texels & ~product.first) == 0) {
            texels = product.first;
            scale = product.second;
          }
        }
        uint32_t tints = 0;
        for (uint32_t sampler = 0; sampler < 16; ++sampler) {
          tints |= sampler != base && ((texels >> (sampler * 4 + channel)) & 1) ? 1u << sampler : 0u;
        }
        const Shared& out = sharedOutput[channel];
        found = tints != 0 && scale > 0.f && (out.present & own) != 0 && (texels & ~out.with[base * 4 + channel]) == 0 &&
                (channel == 0 || (tints == tint.tints && scale == tint.scale));
        tint = { base, tints, scale };
      }
      if (found) {
        result.tints.push_back(tint);
        continue;
      }
      // The corrected base: of several sums the last one with the most tints, the same in r, g and b.
      found = true;
      for (uint32_t channel = 0; channel < 3 && found; ++channel) {
        const uint64_t own = uint64_t(1) << (base * 4 + channel);
        const CorrectedTexel* pSum = nullptr;
        for (const CorrectedTexel& sum : correctedTexels[channel]) {
          pSum = sum.base == own && (pSum == nullptr || (pSum->tints & ~sum.tints) == 0) ? &sum : pSum;
        }
        const Shared& out = sharedOutput[channel];
        found = pSum != nullptr && (out.present & own) != 0 && (pSum->tints & ~out.with[base * 4 + channel]) == 0;
        if (!found) {
          break;
        }
        DxsoSurfaceColour::Tint next = { base, 0, pSum->scale, -1, pSum->shift, pSum->offset };
        for (uint32_t sampler = 0; sampler < 16; ++sampler) {
          const uint64_t texel = uint64_t(1) << (sampler * 4 + channel);
          next.tints |= (pSum->tints & texel) ? 1u << sampler : 0u;
          next.correction = (pSum->correction & texel) ? int(sampler) : next.correction;
        }
        found = channel == 0 || (next.tints == tint.tints && next.scale == tint.scale && next.correction == tint.correction &&
                                 next.shift == tint.shift && next.offset == tint.offset);
        tint = next;
      }
      if (found) {
        result.tints.push_back(tint);
      }
    }

    result.constantFactors = true;
    for (uint32_t channel = 0; channel < 3; ++channel) {
      for (const Product& product : output[channel].products) {
        std::vector<uint32_t> factors;
        for (const uint32_t value : product.atoms) {
          if (kindOf(value) == kConst) {
            factors.push_back((constRegister(value) << 2) | constComponent(value));
          }
        }
        result.constantFactors = result.constantFactors && !factors.empty();
        if (std::find(result.factors.begin(), result.factors.end(), factors) == result.factors.end()) {
          result.factors.push_back(std::move(factors));
        }
      }
    }
    if (!result.constantFactors) {
      result.factors.clear();
    }

    // Candidates: constant registers read in their own channel in each of r, g and b.
    std::vector<int> candidates;
    for (const Product& product : output[0].products) {
      for (const uint32_t value : product.atoms) {
        if (kindOf(value) == kConst && constComponent(value) == 0 &&
            std::find(candidates.begin(), candidates.end(), int(constRegister(value))) == candidates.end()) {
          candidates.push_back(int(constRegister(value)));
        }
      }
    }
    std::vector<std::pair<int, int>> found;
    for (const int candidate : candidates) {
      bool fits = true;
      bool lit = false;
      int toward = -1;
      for (uint32_t channel = 0; channel < 3 && fits; ++channel) {
        const uint32_t own = atom(kConst, (uint32_t(candidate) << 2) | channel);
        for (const Product& product : output[channel].products) {
          uint32_t count = 0;
          bool other = false;
          for (const uint32_t value : product.atoms) {
            count += value == own ? 1 : 0;
            other = other || (kindOf(value) == kConst && constRegister(value) == uint32_t(candidate) && value != own);
          }
          if (other || count > 1) {
            fits = false;
            break;
          }
          if (count == 1) {
            lit = true;
            continue;
          }
          const int target = blendTarget(product, channel);
          if (target < 0 || (toward >= 0 && target != toward)) {
            fits = false;
            break;
          }
          toward = target;
        }
      }
      if (fits && lit) {
        found.emplace_back(candidate, toward);
      }
    }
    result.paint = unlitPaint(output);
    result.brightened = brightenedTexel(output);
    const int plain = result.paint.sampler < 0 && result.paint.input < 0 ? result.paint.constant : -1;
    if (found.size() != 1 && plain >= 0) {
      result.valid = true;
      result.unlit = true;
      result.constant = plain;
      return result;
    }
    if (found.size() != 1) {
      result.reason = found.empty() ? "no constant multiplies every lit term" : "more than one constant multiplies every lit term";
      return result;
    }
    result.valid = true;
    result.constant = found[0].first;
    result.blendedToward = found[0].second;
    result.unlit = plain == result.constant;
    return result;
  }

  bool dxsoColourVanishes(const DxsoSurfaceColour& colour, const float* pConstants, uint32_t count) {
    return colour.constantFactors && std::all_of(colour.factors.begin(), colour.factors.end(), [&](const std::vector<uint32_t>& factors) {
      return std::any_of(factors.begin(), factors.end(), [&](uint32_t factor) { return (factor >> 2) < count && pConstants[factor] == 0.f; });
    });
  }

  const DxsoSurfaceColour::Tint* dxsoTintOf(const DxsoSurfaceColour& colour, uint32_t base) {
    const auto found = std::find_if(colour.tints.begin(), colour.tints.end(), [&](const DxsoSurfaceColour::Tint& tint) { return tint.base == base; });
    return found != colour.tints.end() ? &*found : nullptr;
  }

}
