#include "dxso_input_reach.h"

#include <algorithm>
#include <array>
#include <unordered_map>
#include <vector>

#include "../util/util_bit.h"

namespace dxvk {

  const DxsoInputReach::Reach* DxsoInputReach::output(uint32_t semantic) const {
    for (const auto& [key, reach] : outputs) {
      if (key == semantic) {
        return &reach;
      }
    }
    return nullptr;
  }

  namespace {

    using Reach = DxsoInputReach::Reach;

    void merge(Reach& into, const Reach& from) {
      into.inputs |= from.inputs;
      into.samplers |= from.samplers;
      into.texelColours |= from.texelColours;
      into.plainColours |= from.plainColours;
      into.highlightColours |= from.highlightColours;
    }

    // Channels of interpolated inputs, one bit each: 4 for each of the 16 color and 16 texture coordinate registers in the
    // lower half, and the same in the upper half for one minus the channel.
    using InputChannels = std::bitset<256>;

    InputChannels oneMinus(const InputChannels& channels) {
      return (channels << 128) | (channels >> 128);
    }

    // What one component of a register holds while the shader is followed.
    struct Lane : Reach {
      // Names the value: every write gives a new one, and a plain copy keeps it. 0 for none.
      uint32_t value = 0;
      // The values a dot product read, when this is its result, also scaled by a constant.
      std::array<uint32_t, 8> dotOf = {};
      // A dot product went into it.
      bool dotted = false;
      // A direction mirrored at a normal went into it: a vector scaled by its own dot product with another.
      bool mirrored = false;
      // The logarithm of a value a dot product went into, also scaled: an exponential makes it a power.
      bool logarithm = false;
      // It is a highlight or a product with one: zero wherever the highlight is. A highlight is a power of a dot
      // product, or a texel read in a mirrored direction, such as a reflection.
      bool highlight = false;
      bool constant = false;
      // The samplers below 16 whose texel colour is a factor or a term of it, not read through a dot product or a power,
      // and what multiplies each (DxsoInputReach::factors).
      uint32_t scaled = 0;
      std::array<uint32_t, 16> factors = {};
      // The channels of each such texel that went into it, one bit each.
      std::array<uint8_t, 16> channels = {};
      // For each such texel, the channels of the texels that multiply it (DxsoInputReach::factorChannels).
      std::array<uint8_t, 16> factorChannels = {};
      // The channels of each sampler below 16 whose texel went into it unchanged or through per-component instructions,
      // alpha included.
      std::array<uint8_t, 16> texelChannels = {};
      // The same for the inputs, and for each texel in scaled the channels of the inputs that multiply it.
      InputChannels inputChannels;
      std::array<InputChannels, 16> inputFactors = {};
      // A number the shader itself holds (def).
      bool literal = false;
      float number = 0.f;
      // The sampler below 16 whose texel colour is all of it, scaled by such numbers above zero, as one bit.
      uint32_t texel = 0;
      // Such a number was taken from that texel, so it is a change in both directions and no colour.
      bool centred = false;
      // The samplers whose centred texel was added to another texel colour on the way (DxsoInputReach::corrections).
      uint32_t corrections = 0;
    };

    void merge(Lane& into, const Lane& from) {
      merge(static_cast<Reach&>(into), static_cast<const Reach&>(from));
      into.scaled |= from.scaled;
      for (uint32_t i = 0; i < into.factors.size(); ++i) {
        into.factors[i] |= from.factors[i];
        into.channels[i] |= from.channels[i];
        into.factorChannels[i] |= from.factorChannels[i];
        into.texelChannels[i] |= from.texelChannels[i];
        into.inputFactors[i] |= from.inputFactors[i];
      }
      into.inputChannels |= from.inputChannels;
      into.dotted = into.dotted || from.dotted;
      into.mirrored = into.mirrored || from.mirrored;
      into.corrections |= from.corrections;
    }

    bool dotProductOf(const Lane& dot, const Lane& vector) {
      return vector.value != 0 && std::find(dot.dotOf.begin(), dot.dotOf.end(), vector.value) != dot.dotOf.end();
    }

    void multiply(Lane& result, const Lane& a, const Lane& b, const InputChannels& channels) {
      const uint32_t factor = b.samplers | (b.dotted ? DxsoInputReach::kVaryingFactor : 0u);
      for (uint32_t i = 0; i < result.factors.size(); ++i) {
        if (!((a.scaled >> i) & 1)) {
          continue;
        }
        result.factors[i] |= factor & ~(1u << i);
        result.inputFactors[i] |= channels;
        for (uint32_t j = 0; j < b.texelChannels.size(); ++j) {
          result.factorChannels[i] |= j != i ? b.texelChannels[j] : uint8_t(0);
        }
      }
    }

    void multiply(Lane& result, const Lane& a, const Lane& b) {
      multiply(result, a, b, b.inputChannels);
    }

    // What a + b holds of a single texel, and whether it corrects one texel by another.
    void addTexels(Lane& result, const Lane& a, const Lane& b) {
      result.texel = 0;
      result.centred = false;
      const auto shift = [&result](const Lane& texel, const Lane& number) {
        if (texel.texel != 0 && number.literal) {
          result.texel = texel.texel;
          result.centred = texel.centred || number.number < 0.f;
        }
      };
      const auto correct = [&result](const Lane& change, const Lane& colour) {
        if (change.centred && !colour.centred && (colour.scaled & ~change.texel) != 0) {
          result.corrections |= change.texel;
        }
      };
      if (a.texel != 0 && a.value != 0 && a.value == b.value) {
        result.texel = a.texel;
        result.centred = a.centred;
        return;
      }
      shift(a, b);
      shift(b, a);
      correct(a, b);
      correct(b, a);
    }

    Lane negated(Lane lane) {
      lane.number = -lane.number;
      lane.texel = 0;
      lane.centred = false;
      return lane;
    }

    // A texel multiplied by a highlight shows only inside it.
    Lane product(const Lane& a, const Lane& b) {
      Lane result;
      merge(result, a);
      merge(result, b);
      multiply(result, a, b);
      multiply(result, b, a);
      result.mirrored = result.mirrored || dotProductOf(a, b) || dotProductOf(b, a);
      result.logarithm = a.logarithm || b.logarithm;
      if (a.constant || b.constant) {
        result.dotOf = a.constant ? b.dotOf : a.dotOf;
      }
      const Lane& texel = a.literal ? b : a;
      const Lane& number = a.literal ? a : b;
      if (texel.texel != 0 && number.literal && number.number > 0.f) {
        result.texel = texel.texel;
        result.centred = texel.centred;
      }
      result.highlight = a.highlight || b.highlight;
      if (result.highlight) {
        result.highlightColours |= result.plainColours;
        result.plainColours = 0;
      }
      return result;
    }

    // The result of an instruction that reads its sources lane by lane.
    Lane combine(DxsoOpcode op, const std::array<Lane, 4>& source, uint32_t count) {
      Lane result;
      if (op == DxsoOpcode::Mul) {
        return product(source[0], source[1]);
      }
      if (op == DxsoOpcode::Mad) {
        result = product(source[0], source[1]);
        const Lane first = result;
        merge(result, source[2]);
        addTexels(result, first, source[2]);
        result.highlight = result.highlight && source[2].highlight;
        result.logarithm = false;
        result.dotOf = {};
        return result;
      }
      for (uint32_t i = 0; i < count; ++i) {
        merge(result, source[i]);
      }
      // A texel that only shapes a highlight, such as a gloss map in its exponent, gives it no colour.
      const auto power = [&result](bool highlight) {
        result.highlight = highlight;
        result.plainColours = 0;
        result.scaled = 0;
        result.factors = {};
        result.channels = {};
        result.factorChannels = {};
        result.texelChannels = {};
        result.inputChannels = {};
        result.inputFactors = {};
        result.corrections = 0;
      };
      switch (op) {
      case DxsoOpcode::Mov:
        result = source[0];
        break;
      case DxsoOpcode::Abs:
        result = source[0];
        result.literal = false;
        result.texel = 0;
        result.centred = false;
        break;
      case DxsoOpcode::Add: case DxsoOpcode::Sub:
        addTexels(result, source[0], op == DxsoOpcode::Sub ? negated(source[1]) : source[1]);
        result.highlight = source[0].highlight && source[1].highlight;
        if (source[0].value != 0 && source[0].value == source[1].value) {
          result.dotOf = source[0].dotOf;
        }
        break;
      case DxsoOpcode::Lrp:
        // The weight multiplies both ends and is no colour itself.
        result.scaled = source[1].scaled | source[2].scaled;
        for (uint32_t i = 0; i < result.channels.size(); ++i) {
          result.channels[i] = uint8_t(source[1].channels[i] | source[2].channels[i]);
        }
        multiply(result, source[1], source[0]);
        multiply(result, source[2], source[0], oneMinus(source[0].inputChannels));
        break;
      case DxsoOpcode::Log: case DxsoOpcode::LogP:
        result.logarithm = source[0].dotted;
        break;
      case DxsoOpcode::Exp: case DxsoOpcode::ExpP:
        if (source[0].logarithm) {
          power(true);
        }
        break;
      case DxsoOpcode::Pow:
        power(source[0].dotted);
        break;
      case DxsoOpcode::Min: case DxsoOpcode::Max: case DxsoOpcode::Cmp: {
        // Clamped by a constant, or chosen against one, such as no highlight on a surface turned from the light.
        const Lane& a = source[count - 2];
        const Lane& b = source[count - 1];
        result.highlight = (a.highlight || a.constant) && (b.highlight || b.constant) && (a.highlight || b.highlight);
        break;
      }
      default:
        break;
      }
      return result;
    }

    // A mix by a weight map (dxsoWeightedPaints): every paint is multiplied by one channel of the weight map alone, no two
    // paints by the same channel, and the alpha and the rest of the colour come from the weight map.
    void findWeightedPaints(DxsoInputReach& reach) {
      const uint32_t paints = reach.scaledColours;
      const uint32_t weight = reach.alpha.samplers;
      if (bit::popcnt(paints) < 2 || bit::popcnt(weight) != 1 || weight >= (1u << reach.factors.size()) || (paints & weight) != 0 ||
          reach.colour.samplers != (paints | weight)) {
        return;
      }
      uint8_t used = 0;
      for (uint32_t i = 0; i < reach.factors.size(); ++i) {
        if (!((paints >> i) & 1)) {
          continue;
        }
        const uint8_t channel = reach.factorChannels[i];
        if (reach.factors[i] != weight || bit::popcnt(uint32_t(channel)) != 1 || (used & channel) != 0) {
          return;
        }
        used |= channel;
      }
      reach.weightedPaints = paints;
      reach.weightMap = bit::tzcnt(weight);
    }

    // A mix by vertex weights (dxsoVertexWeightedPaints). inputFactors holds what multiplies each paint in each channel of
    // oC0's colour: what all paints have in common is light, tint or fog, and the rest is a paint's own weight.
    void findVertexWeightedPaints(DxsoInputReach& reach, const std::array<std::array<InputChannels, 16>, 3>& inputFactors) {
      const uint32_t paints = reach.scaledColours;
      if (bit::popcnt(paints) < 2) {
        return;
      }
      const uint32_t first = bit::tzcnt(paints);
      std::array<InputChannels, 3> common;
      common.fill(InputChannels().set());
      for (uint32_t i = first; i < reach.factors.size(); ++i) {
        if (!((paints >> i) & 1)) {
          continue;
        }
        if ((reach.factors[i] & paints) != 0 || reach.factors[i] != reach.factors[first]) {
          return;
        }
        for (uint32_t lane = 0; lane < common.size(); ++lane) {
          common[lane] &= inputFactors[lane][i];
        }
      }
      std::vector<InputChannels> weights;
      for (uint32_t i = first; i < reach.factors.size(); ++i) {
        if (!((paints >> i) & 1)) {
          continue;
        }
        const InputChannels weight = inputFactors[0][i] & ~common[0];
        // A weight is one number for the whole paint, while a tint has one for each channel.
        if (weight.none() || weight != (inputFactors[1][i] & ~common[1]) || weight != (inputFactors[2][i] & ~common[2]) ||
            std::find(weights.begin(), weights.end(), weight) != weights.end()) {
          return;
        }
        weights.push_back(weight);
      }
      reach.vertexWeightedPaints = paints;
    }

    // Instructions whose result lane reads only the same lane of each source, through its swizzle.
    bool perLane(DxsoOpcode op) {
      switch (op) {
      case DxsoOpcode::Mov: case DxsoOpcode::Add: case DxsoOpcode::Sub: case DxsoOpcode::Mul: case DxsoOpcode::Mad:
      case DxsoOpcode::Lrp: case DxsoOpcode::Cmp: case DxsoOpcode::Min: case DxsoOpcode::Max: case DxsoOpcode::Slt:
      case DxsoOpcode::Sge: case DxsoOpcode::Abs: case DxsoOpcode::Frc: case DxsoOpcode::Rcp: case DxsoOpcode::Rsq:
      case DxsoOpcode::Exp: case DxsoOpcode::ExpP: case DxsoOpcode::Log: case DxsoOpcode::LogP: case DxsoOpcode::Pow:
      case DxsoOpcode::Sgn: case DxsoOpcode::Mova:
        return true;
      default:
        return false;
      }
    }

  }

  // The rules are in documentation/WorldSpaceShaderCapture.md, "Distance fog passes".
  std::string dxsoDistanceFogBreak(const DxsoInputReach& vs, const DxsoInputReach& ps) {
    if (!vs.valid || !ps.valid) {
      return "a shader could not be followed";
    }
    if (ps.colour.samplers || ps.alpha.samplers) {
      return "a texture reaches the output";
    }
    if (ps.alpha.inputs.none()) {
      return "the alpha is constant";
    }
    std::bitset<256> position;
    for (uint32_t index = 0; index < 16; ++index) {
      position.set(dxsoSemanticKey(DxsoUsage::Position, index));
    }
    const std::bitset<256> inputs = ps.colour.inputs | ps.alpha.inputs;
    for (uint32_t semantic = 0; semantic < inputs.size(); ++semantic) {
      if (!inputs.test(semantic)) {
        continue;
      }
      const DxsoInputReach::Reach* pOutput = vs.output(semantic);
      if (pOutput == nullptr) {
        return "a pixel shader input has no vertex shader output";
      }
      if (pOutput->samplers || (pOutput->inputs & ~position).any()) {
        return "a vertex input other than the position reaches the output";
      }
    }
    return std::string();
  }

  uint32_t dxsoCutSamplers(const DxsoInputReach& ps) {
    return ps.valid ? ps.kill.samplers | (ps.alpha.samplers & ~ps.colour.samplers) : 0u;
  }

  uint32_t dxsoColouredCutSamplers(const DxsoInputReach& ps) {
    return ps.valid ? ps.colour.samplers & (ps.kill.samplers | ps.alpha.samplers) : 0u;
  }

  uint32_t dxsoLeafSamplers(const DxsoInputReach& ps) {
    return ps.valid ? ps.kill.samplers & ps.colour.texelColours : 0u;
  }

  uint32_t dxsoHighlightSamplers(const DxsoInputReach& ps, uint32_t paints) {
    const uint32_t plain = ps.colour.plainColours;
    return ps.valid && (plain & paints) != 0 ? ps.colour.highlightColours & ~plain : 0u;
  }

  uint32_t dxsoCorrectionSamplers(const DxsoInputReach& ps, uint32_t paints) {
    return ps.valid && (paints & ~ps.corrections) != 0 ? ps.corrections & paints : 0u;
  }

  uint32_t dxsoMostLitSamplers(const DxsoInputReach& ps, uint32_t candidates) {
    uint32_t most = 0;
    uint32_t best = 0;
    for (uint32_t i = 0; ps.valid && i < ps.factors.size(); ++i) {
      if (((candidates & ps.scaledColours) >> i) & 1) {
        const uint32_t count = uint32_t(std::bitset<32>(ps.factors[i] & ~ps.corrections).count());
        if (count > most) {
          most = count;
          best = 0;
        }
        best |= count != 0 && count == most ? 1u << i : 0u;
      }
    }
    return best;
  }

  uint32_t dxsoUnlitSamplers(const DxsoInputReach& ps, uint32_t candidates, uint32_t lights) {
    uint32_t unlit = 0;
    bool lit = false;
    for (uint32_t i = 0; ps.valid && i < ps.factors.size(); ++i) {
      if (((candidates & ps.scaledColours) >> i) & 1) {
        const bool own = (ps.factors[i] & (lights | DxsoInputReach::kVaryingFactor)) != 0;
        lit = lit || own;
        unlit |= own ? 0u : 1u << i;
      }
    }
    return lit ? unlit : 0u;
  }

  uint32_t dxsoLightMapSamplers(const DxsoInputReach& ps, uint32_t candidates, uint32_t lights) {
    uint32_t lightMaps = 0;
    const uint32_t colours = ps.valid ? candidates & ps.scaledColours : 0u;
    for (uint32_t i = 0; i < ps.factors.size(); ++i) {
      if (!((colours >> i) & 1) || (ps.factors[i] & lights) != 0) {
        continue;
      }
      // Dot products do not count as light here: they also weigh painted layers by a mask.
      for (uint32_t paint = 0; paint < ps.factors.size(); ++paint) {
        if (((colours >> paint) & 1) && (ps.factors[paint] & lights) != 0 &&
            ((ps.factors[paint] >> i) & 1) && ((ps.factors[i] >> paint) & 1)) {
          lightMaps |= 1u << i;
        }
      }
    }
    return lightMaps;
  }

  uint32_t dxsoCoveringSamplers(const DxsoInputReach& ps, uint32_t paints) {
    uint32_t covering = 0;
    const uint32_t colours = ps.valid ? paints & ps.scaledColours : 0u;
    for (uint32_t cover = 0; cover < ps.factors.size(); ++cover) {
      if (!((colours >> cover) & 1)) {
        continue;
      }
      for (uint32_t base = 0; base < ps.factors.size(); ++base) {
        if (base != cover && ((colours >> base) & 1) && ((ps.factors[base] >> cover) & 1) && !((ps.factors[cover] >> base) & 1)) {
          covering |= 1u << cover;
        }
      }
    }
    return covering;
  }

  uint32_t dxsoLayerSamplers(const DxsoInputReach& ps, uint32_t paints) {
    const uint32_t covering = dxsoCoveringSamplers(ps, paints);
    uint32_t layers = covering;
    for (uint32_t base = 0; base < ps.factors.size(); ++base) {
      layers |= ((paints & ps.scaledColours) >> base) & 1 && (ps.factors[base] & covering & ~(1u << base)) != 0 ? 1u << base : 0u;
    }
    return layers;
  }

  uint32_t dxsoWeightedPaints(const DxsoInputReach& ps, uint32_t paints, uint32_t* pWeight) {
    if (!ps.valid || ps.weightedPaints == 0 || (ps.weightedPaints & ~paints) != 0) {
      return 0u;
    }
    if (pWeight != nullptr) {
      *pWeight = ps.weightMap;
    }
    return ps.weightedPaints;
  }

  uint32_t dxsoVertexWeightedPaints(const DxsoInputReach& ps, uint32_t paints) {
    return ps.valid && (ps.vertexWeightedPaints & ~paints) == 0 ? ps.vertexWeightedPaints : 0u;
  }

  uint32_t dxsoOnlyPaint(const DxsoInputReach& ps, uint32_t paints) {
    const uint32_t colours = ps.valid ? paints & ps.scaledColours : 0u;
    return (colours & (colours - 1)) == 0 ? colours : 0u;
  }

  bool dxsoColouredOnlyByTargets(const DxsoInputReach& ps, uint32_t targets) {
    return ps.valid && ps.colour.samplers != 0 && (ps.colour.samplers & ~targets) == 0;
  }

  bool dxsoLitCoverageLayer(const DxsoInputReach& ps) {
    const uint32_t colour = ps.colour.samplers;
    const uint32_t alpha = ps.alpha.samplers;
    return ps.valid && alpha != 0 && (alpha & ~colour) == 0 && (colour & ~alpha) != 0;
  }

  DxsoInputReach analyzeInputReach(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    DxsoInputReach result;
    const bool pixel = info.type() == DxsoProgramType::PixelShader;
    // Vertex shader 1.1 has the registers of 2.0. Pixel shader 1.x reads and writes others.
    if (info.majorVersion() < (pixel ? 2u : 1u) || info.majorVersion() > 3) {
      result.reason = pixel ? "not pixel shader 2.0 or 3.0" : "not vertex shader 1.1 to 3.0";
      return result;
    }
    std::array<std::array<Lane, 4>, DxsoMaxTempRegs> temps = {};
    // Declared input and output semantics by register, -1 when not declared.
    std::array<int, 32> inputs;
    std::array<int, 32> outputs;
    inputs.fill(-1);
    outputs.fill(-1);
    // Outputs by register: vertex shader 3.0 output registers, or 2.0 texcoord (8 + n) and color (16 + n) outputs.
    std::array<std::array<Lane, 4>, 32> written = {};

    const auto inputSemantic = [&](const DxsoRegister& reg) -> int {
      if (reg.id.type == DxsoRegisterType::Input && reg.id.num < inputs.size() && inputs[reg.id.num] >= 0) {
        return inputs[reg.id.num];
      }
      if (pixel && info.majorVersion() < 3) {
        if (reg.id.type == DxsoRegisterType::Texture && reg.id.num < 8) {
          return int(dxsoSemanticKey(DxsoUsage::Texcoord, reg.id.num));
        }
        if (reg.id.type == DxsoRegisterType::Input && reg.id.num < 2) {
          return int(dxsoSemanticKey(DxsoUsage::Color, reg.id.num));
        }
      }
      return -1;
    };
    // Names for the values the shader writes. Inputs have fixed names above them.
    constexpr uint32_t kInputValues = 1u << 24;
    uint32_t values = 0;
    // The channels of oC0's colour each sampler gives from its own same channel.
    std::array<uint32_t, 16> ownChannels = {};
    // The input channels that multiply each of them there.
    std::array<std::array<InputChannels, 16>, 3> inputFactors = {};
    // The samplers declared for 2D textures.
    std::array<bool, 32> flat = {};
    // The numbers the shader holds itself, by constant register.
    std::unordered_map<uint32_t, std::array<float, 4>> numbers;
    // The samplers that correct another's texel in each channel of oC0's colour.
    std::array<uint32_t, 3> corrections = {};

    const auto read = [&](const DxsoRegister& reg, uint32_t lane) {
      Lane reach;
      if (reg.id.type == DxsoRegisterType::Temp && reg.id.num < temps.size()) {
        reach = temps[reg.id.num][reg.swizzle[lane]];
      } else if (reg.id.type == DxsoRegisterType::Sampler && reg.id.num < 32) {
        reach.samplers = 1u << reg.id.num;
      } else if (const int semantic = inputSemantic(reg); semantic >= 0 && semantic < 256) {
        reach.inputs.set(size_t(semantic));
      } else if (reg.id.type == DxsoRegisterType::Input || reg.id.type == DxsoRegisterType::MiscType ||
                 (pixel && reg.id.type == DxsoRegisterType::Texture)) {
        // An undeclared input, the face or the pixel position: it varies, so it counts as an input no rule accepts.
        reach.inputs.set(255);
      } else {
        reach.constant = true;
        const auto number = reg.id.type == DxsoRegisterType::Const && !reg.hasRelative ? numbers.find(reg.id.num) : numbers.end();
        if (number != numbers.end()) {
          reach.literal = true;
          reach.number = number->second[reg.swizzle[lane]];
        }
      }
      if (reg.modifier == DxsoRegModifier::Neg) {
        reach = negated(reach);
      } else if (reg.modifier != DxsoRegModifier::None) {
        reach.literal = false;
        reach.texel = 0;
        reach.centred = false;
      }
      if (reg.id.type == DxsoRegisterType::Input || reg.id.type == DxsoRegisterType::Texture) {
        reach.value = kInputValues + (reg.id.type == DxsoRegisterType::Input ? 0u : 1024u) + reg.id.num * 4 + reg.swizzle[lane];
        if (pixel && reg.id.num < 16) {
          reach.inputChannels.set((reg.id.type == DxsoRegisterType::Input ? 0u : 64u) + reg.id.num * 4 + reg.swizzle[lane]);
        }
      }
      return reach;
    };

    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      const DxsoInstructionContext& ctx = decoder.getInstructionContext();
      const DxsoOpcode op = ctx.instruction.opcode;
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
      if (ctx.instruction.predicated) {
        result.reason = "predicated instructions";
        return result;
      }
      if (op == DxsoOpcode::Dcl) {
        if (ctx.dst.id.type == DxsoRegisterType::Sampler && ctx.dst.id.num < flat.size()) {
          flat[ctx.dst.id.num] = ctx.dcl.textureType == DxsoTextureType::Texture2D;
        }
        // Pixel shader 2.0 declarations carry no usage, so their registers keep the fixed meaning in inputSemantic.
        if (pixel && info.majorVersion() < 3) {
          continue;
        }
        const int semantic = int(dxsoSemanticKey(ctx.dcl.semantic.usage, ctx.dcl.semantic.usageIndex & 15));
        if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dst.id.num < inputs.size()) {
          inputs[ctx.dst.id.num] = semantic;
        } else if (!pixel && ctx.dst.id.type == DxsoRegisterType::Output && ctx.dst.id.num < outputs.size()) {
          outputs[ctx.dst.id.num] = semantic;
        }
        continue;
      }
      if (op == DxsoOpcode::TexKill) {
        // Shader model 2 and 3 texkill tests the x, y and z of its register.
        for (uint32_t lane = 0; lane < 3; ++lane) {
          merge(result.kill, read(ctx.dst, lane));
        }
        result.kill.written = true;
        continue;
      }
      if (op == DxsoOpcode::Def) {
        numbers[ctx.dst.id.num] = { ctx.def.float32[0], ctx.def.float32[1], ctx.def.float32[2], ctx.def.float32[3] };
        continue;
      }
      if (op == DxsoOpcode::DefI || op == DxsoOpcode::DefB || op == DxsoOpcode::Nop || op == DxsoOpcode::Comment) {
        continue;
      }

      // Where the result goes: a temp, oC0, or a vertex shader output.
      std::array<Lane, 4>* pDestination = nullptr;
      int pixelOutput = -1;
      if (ctx.dst.id.type == DxsoRegisterType::Temp && ctx.dst.id.num < temps.size()) {
        pDestination = &temps[ctx.dst.id.num];
      } else if (pixel && ctx.dst.id.type == DxsoRegisterType::ColorOut && ctx.dst.id.num == 0) {
        pixelOutput = 0;
      } else if (!pixel && ctx.dst.id.type == DxsoRegisterType::Output && ctx.dst.id.num < written.size()) {
        // 3.0 output registers and 2.0 texcoord outputs share the register type.
        pDestination = &written[info.majorVersion() >= 3 ? ctx.dst.id.num : 8 + (ctx.dst.id.num & 7)];
      } else if (!pixel && ctx.dst.id.type == DxsoRegisterType::AttributeOut && ctx.dst.id.num < 2) {
        pDestination = &written[16 + ctx.dst.id.num];
      } else {
        continue;
      }

      std::array<Lane, 4> results = {};
      Lane all;
      if (!perLane(op)) {
        // A dot product reads only the components it multiplies. What an earlier instruction left in the others does not
        // reach its result.
        const bool dot = op == DxsoOpcode::Dp3 || op == DxsoOpcode::Dp4 || op == DxsoOpcode::Dp2Add;
        const uint32_t lanes = op == DxsoOpcode::Dp2Add ? 2 : op == DxsoOpcode::Dp3 ? 3 : 4;
        for (uint32_t i = 0; i < ctx.srcCount; ++i) {
          for (uint32_t lane = 0; lane < lanes; ++lane) {
            merge(all, read(ctx.src[i], lane));
          }
        }
        if (dot) {
          all.dotted = true;
          for (uint32_t i = 0; i < 2; ++i) {
            for (uint32_t lane = 0; lane < lanes; ++lane) {
              all.dotOf[i * 4 + lane] = read(ctx.src[i], lane).value;
            }
          }
        }
      }
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (!ctx.dst.mask[lane]) {
          continue;
        }
        if (perLane(op)) {
          std::array<Lane, 4> source = {};
          for (uint32_t i = 0; i < ctx.srcCount; ++i) {
            source[i] = read(ctx.src[i], lane);
          }
          results[lane] = combine(op, source, ctx.srcCount);
        } else {
          results[lane] = all;
        }
        if (op == DxsoOpcode::Tex || op == DxsoOpcode::TexLdl || op == DxsoOpcode::TexLdd) {
          const DxsoRegister& sampler = ctx.src[1];
          const bool known = sampler.id.type == DxsoRegisterType::Sampler && sampler.id.num < 32;
          results[lane].texelColours = known && sampler.swizzle[lane] < 3 ? 1u << sampler.id.num : 0u;
          // Only the coordinate components the texture reads: the rest of the register can hold anything.
          const uint32_t components = known && flat[sampler.id.num] ? 2 : 3;
          results[lane].highlight = false;
          for (uint32_t i = 0; i < components; ++i) {
            results[lane].highlight = results[lane].highlight || read(ctx.src[0], i).mirrored;
          }
          results[lane].plainColours = results[lane].highlight ? 0u : results[lane].texelColours;
          results[lane].highlightColours = results[lane].highlight ? results[lane].texelColours : 0u;
          results[lane].dotted = false;
          results[lane].mirrored = false;
        }
        results[lane].written = true;
        if (!perLane(op)) {
          const bool texel = op == DxsoOpcode::Tex || op == DxsoOpcode::TexLdl || op == DxsoOpcode::TexLdd;
          results[lane].scaled = texel ? results[lane].texelColours & 0xffffu : 0u;
          results[lane].factors = {};
          results[lane].channels = {};
          results[lane].factorChannels = {};
          results[lane].texelChannels = {};
          results[lane].inputChannels = {};
          results[lane].inputFactors = {};
          results[lane].corrections = 0;
          results[lane].texel = results[lane].scaled;
          if (texel && ctx.src[1].id.type == DxsoRegisterType::Sampler && ctx.src[1].id.num < results[lane].texelChannels.size()) {
            results[lane].texelChannels[ctx.src[1].id.num] = uint8_t(1u << ctx.src[1].swizzle[lane]);
          }
          if (results[lane].scaled != 0) {
            results[lane].channels[ctx.src[1].id.num] = uint8_t(1u << ctx.src[1].swizzle[lane]);
          }
        }
        if (op != DxsoOpcode::Mov || results[lane].value == 0) {
          results[lane].value = ++values;
        }
      }
      if (pixelOutput == 0) {
        for (uint32_t lane = 0; lane < 4; ++lane) {
          if (ctx.dst.mask[lane]) {
            Reach& into = lane == 3 ? result.alpha : result.colour;
            merge(into, results[lane]);
            into.written = true;
            if (lane != 3) {
              corrections[lane] |= results[lane].corrections;
            }
            // One channel spread over the colour, as of a shadow or a mask, is no paint.
            for (uint32_t i = 0; lane != 3 && i < result.factors.size(); ++i) {
              if ((results[lane].scaled >> i) & 1 && results[lane].channels[i] == 1u << lane) {
                result.factors[i] |= results[lane].factors[i];
                result.factorChannels[i] |= results[lane].factorChannels[i];
                inputFactors[lane][i] |= results[lane].inputFactors[i];
                ++ownChannels[i];
              }
            }
          }
        }
        continue;
      }
      for (uint32_t lane = 0; lane < 4; ++lane) {
        if (ctx.dst.mask[lane]) {
          (*pDestination)[lane] = results[lane];
        }
      }
    }

    for (uint32_t i = 0; i < ownChannels.size(); ++i) {
      result.scaledColours |= ownChannels[i] == 3 ? 1u << i : 0u;
    }
    if (pixel) {
      result.corrections = corrections[0] & corrections[1] & corrections[2];
      findWeightedPaints(result);
      findVertexWeightedPaints(result, inputFactors);
    }

    if (!pixel) {
      for (uint32_t reg = 0; reg < written.size(); ++reg) {
        int semantic = -1;
        if (info.majorVersion() >= 3) {
          semantic = outputs[reg];
        } else if (reg >= 8 && reg < 16) {
          semantic = int(dxsoSemanticKey(DxsoUsage::Texcoord, reg - 8));
        } else if (reg >= 16 && reg < 18) {
          semantic = int(dxsoSemanticKey(DxsoUsage::Color, reg - 16));
        }
        if (semantic < 0) {
          continue;
        }
        Reach reach;
        for (const Lane& lane : written[reg]) {
          merge(reach, lane);
          reach.written = reach.written || lane.written;
        }
        if (reach.written) {
          result.outputs.emplace_back(uint32_t(semantic), reach);
        }
      }
    }
    result.valid = true;
    return result;
  }

  bool dxsoNormalOutput(const DxsoProgramInfo& info, DxsoCodeIter iter, bool plainOnly, DxsoUsage& usage, uint32_t& usageIndex) {
    std::vector<DxsoInstructionContext> code;
    {
      DxsoDecodeContext decoder(info);
      while (decoder.decodeInstruction(iter)) {
        code.push_back(decoder.getInstructionContext());
      }
    }
    const auto key = [](const DxsoRegisterId& id) { return (uint32_t(id.type) << 16) | id.num; };

    // The normal input, and the semantic of each output register.
    std::unordered_map<uint32_t, uint32_t> normal;
    // The components that hold a position or another direction of the mesh, for plainOnly.
    std::unordered_map<uint32_t, uint32_t> other;
    std::unordered_map<uint32_t, DxsoSemantic> outputs;
    for (const DxsoInstructionContext& ctx : code) {
      if (ctx.instruction.opcode != DxsoOpcode::Dcl) {
        continue;
      }
      if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dcl.semantic.usage == DxsoUsage::Normal && ctx.dcl.semantic.usageIndex == 0) {
        normal[key(ctx.dst.id)] = 0xFu;
      } else if (plainOnly && ctx.dst.id.type == DxsoRegisterType::Input &&
                 (ctx.dcl.semantic.usage == DxsoUsage::Tangent || ctx.dcl.semantic.usage == DxsoUsage::Binormal ||
                  (ctx.dcl.semantic.usage == DxsoUsage::Position && ctx.dcl.semantic.usageIndex == 0))) {
        // A later position set can hold the turn of an instance, and a later normal set a morph's offset. Both belong to
        // the normal's transform.
        other[key(ctx.dst.id)] = 0xFu;
      }
      if (ctx.dst.id.type == DxsoRegisterType::Output) {
        outputs[key(ctx.dst.id)] = ctx.dcl.semantic;
      }
    }
    if (normal.empty()) {
      return false;
    }
    // Below shader model 3 an output register has no declaration: oT0 to oT7 are texcoord 0 to 7.
    if (plainOnly && info.majorVersion() < 3) {
      for (uint32_t i = 0; i < 8; ++i) {
        outputs[key({ DxsoRegisterType::Output, i })] = { DxsoUsage::Texcoord, i };
      }
    }

    // Each register's components that hold the normal: carried by component-wise operations, and built one component at
    // a time by dot products with a transform. A cross product mixes in another vector and is not followed.
    std::unordered_map<uint32_t, uint32_t> outputMasks;
    std::vector<uint32_t> outputOrder;
    for (const DxsoInstructionContext& ctx : code) {
      const DxsoOpcode op = ctx.instruction.opcode;
      if (op == DxsoOpcode::Dcl || op == DxsoOpcode::Def || op == DxsoOpcode::DefI || op == DxsoOpcode::DefB) {
        continue;
      }
      uint32_t written = 0;
      for (uint32_t c = 0; c < 4; ++c) {
        written |= ctx.dst.mask[c] ? (1u << c) : 0u;
      }
      const bool dot = op == DxsoOpcode::Dp3 || op == DxsoOpcode::Dp4;
      const bool carries = op == DxsoOpcode::Mov || op == DxsoOpcode::Mul || op == DxsoOpcode::Mad || op == DxsoOpcode::Add ||
                           op == DxsoOpcode::Nrm || dot || op == DxsoOpcode::M3x3 || op == DxsoOpcode::M4x3 || op == DxsoOpcode::M3x4;
      // The written components that read what held holds. A dot product, a matrix macro and a normalization read x, y
      // and z into every component.
      const auto reads = [&](const std::unordered_map<uint32_t, uint32_t>& held, uint32_t s) {
        if (s >= ctx.srcCount || ctx.src[s].id.type == DxsoRegisterType::Const) {
          return 0u;
        }
        const auto found = held.find(key(ctx.src[s].id));
        if (found == held.end()) {
          return 0u;
        }
        const bool whole = dot || op == DxsoOpcode::M3x3 || op == DxsoOpcode::M4x3 || op == DxsoOpcode::M3x4 ||
                           op == DxsoOpcode::M4x4 || op == DxsoOpcode::Nrm;
        uint32_t components = 0;
        for (uint32_t c = 0; c < 4; ++c) {
          if (whole ? c < 3 && ((found->second >> ctx.src[s].swizzle[c]) & 1u)
                    : ((written >> c) & 1u) && ((found->second >> ctx.src[s].swizzle[c]) & 1u)) {
            components |= whole ? written : 1u << c;
          }
        }
        return components;
      };
      // What the normal turns into when it meets a position, a tangent or itself is another direction: a tangent frame, a
      // reflection, or a vertex pushed out along its normal. A transform blended from bones reads none of these.
      // The normal's dot product with itself is its length, which only scales it.
      uint32_t mixed = 0;
      const bool length = dot && ctx.srcCount == 2 && key(ctx.src[0].id) == key(ctx.src[1].id);
      if (plainOnly && !length) {
        for (uint32_t s = 0; s < ctx.srcCount; ++s) {
          mixed |= reads(other, s);
        }
        if (dot || op == DxsoOpcode::Mul || op == DxsoOpcode::Mad) {
          mixed |= reads(normal, 0) & reads(normal, 1);
        }
      }
      // One number in several components is an amount of light, not a direction.
      const auto repeats = [&](uint32_t s) {
        const DxsoRegSwizzle& swizzle = ctx.src[s].swizzle;
        return (written & 0x7u) == 0x7u && swizzle[0] == swizzle[1] && swizzle[1] == swizzle[2];
      };
      const bool amount = length || (dot && std::bitset<32>(written & 0x7u).count() > 1);
      uint32_t result = 0;
      if (carries) {
        for (uint32_t s = 0; s < std::min(ctx.srcCount, 3u); ++s) {
          const DxsoRegister& source = ctx.src[s];
          if (source.id.type == DxsoRegisterType::Const) {
            continue;
          }
          const auto found = normal.find(key(source.id));
          if (found == normal.end() || found->second == 0 || (plainOnly && amount)) {
            continue;
          }
          if (dot || op == DxsoOpcode::M3x3 || op == DxsoOpcode::M4x3 || op == DxsoOpcode::M3x4 || op == DxsoOpcode::Nrm) {
            // The whole vector goes into each written component.
            uint32_t read = 0;
            for (uint32_t c = 0; c < 3; ++c) {
              read |= 1u << source.swizzle[c];
            }
            if ((found->second & read) == read) {
              result |= written;
            }
          } else if (!plainOnly || !repeats(s)) {
            for (uint32_t c = 0; c < 4; ++c) {
              if ((written & (1u << c)) && (found->second & (1u << source.swizzle[c]))) {
                result |= 1u << c;
              }
            }
          }
        }
      }
      result &= ~mixed;
      const uint32_t dst = key(ctx.dst.id);
      if (ctx.dst.id.type == DxsoRegisterType::Output) {
        if (result != 0) {
          if (outputMasks.count(dst) == 0) {
            outputOrder.push_back(dst);
          }
          outputMasks[dst] |= result;
        }
        if (plainOnly && outputMasks.count(dst) != 0) {
          outputMasks[dst] &= ~written | result;
        }
      } else if (ctx.dst.id.type == DxsoRegisterType::Temp) {
        uint32_t& mask = normal[dst];
        mask = (mask & ~written) | result;
        uint32_t& otherMask = other[dst];
        otherMask = (otherMask & ~written) | mixed;
      }
    }

    for (const uint32_t output : outputOrder) {
      const auto semantic = outputs.find(output);
      if (semantic == outputs.end() || semantic->second.usage == DxsoUsage::Color ||
          semantic->second.usage == DxsoUsage::Position || semantic->second.usage == DxsoUsage::PositionT) {
        continue;
      }
      if ((outputMasks[output] & 0x7u) == 0x7u) {
        usage = semantic->second.usage;
        usageIndex = semantic->second.usageIndex;
        return true;
      }
    }
    return false;
  }

  bool dxsoPlacesCopiesFromTable(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    const auto key = [](const DxsoRegisterId& id) { return (uint32_t(id.type) << 16) | id.num; };
    // The components of each register worked out from the vertex's bone indices, and from its other inputs.
    struct Origin {
      uint32_t bones = 0;
      uint32_t vertex = 0;
    };
    std::unordered_map<uint32_t, Origin> origins;
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      const DxsoInstructionContext& ctx = decoder.getInstructionContext();
      const DxsoOpcode op = ctx.instruction.opcode;
      if (op == DxsoOpcode::Dcl) {
        if (ctx.dst.id.type == DxsoRegisterType::Input) {
          const bool bones = ctx.dcl.semantic.usage == DxsoUsage::BlendIndices;
          origins[key(ctx.dst.id)] = { bones ? 0xFu : 0u, bones ? 0u : 0xFu };
        }
        continue;
      }
      if (op == DxsoOpcode::Def || op == DxsoOpcode::DefI || op == DxsoOpcode::DefB) {
        continue;
      }
      const bool byComponent = op == DxsoOpcode::Mov || op == DxsoOpcode::Mova || op == DxsoOpcode::Mul || op == DxsoOpcode::Mad ||
                               op == DxsoOpcode::Add || op == DxsoOpcode::Frc || op == DxsoOpcode::Min || op == DxsoOpcode::Max;
      uint32_t written = 0;
      for (uint32_t c = 0; c < 4; ++c) {
        written |= ctx.dst.mask[c] ? (1u << c) : 0u;
      }
      Origin result;
      for (uint32_t s = 0; s < ctx.srcCount; ++s) {
        const DxsoRegister& source = ctx.src[s];
        if (source.id.type == DxsoRegisterType::Const) {
          if (source.hasRelative) {
            const auto index = origins.find(key(source.relative.id));
            const uint32_t component = 1u << source.relative.swizzle[0];
            if (index != origins.end() && (index->second.vertex & component) && !(index->second.bones & component)) {
              return true;
            }
          }
          continue;
        }
        const auto found = origins.find(key(source.id));
        if (found == origins.end()) {
          continue;
        }
        for (uint32_t c = 0; c < 4; ++c) {
          const uint32_t read = byComponent ? 1u << source.swizzle[c] : 0xFu;
          result.bones |= (found->second.bones & read) ? 1u << c : 0u;
          result.vertex |= (found->second.vertex & read) ? 1u << c : 0u;
        }
      }
      Origin& target = origins[key(ctx.dst.id)];
      target.bones = (target.bones & ~written) | (result.bones & written);
      target.vertex = (target.vertex & ~written) | (result.vertex & written);
    }
    return false;
  }

}
