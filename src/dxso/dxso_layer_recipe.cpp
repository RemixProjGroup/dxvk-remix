#include "dxso_layer_recipe.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

#include "dxso_decoder.h"

namespace dxvk {
  namespace {
    using Op = DxsoMathOp;
    using Texel = std::array<float, 4>;
    using Registers = std::array<Texel, 16>;

    constexpr float kProofTolerance = 1.f / 1024.f;
    constexpr float kProbeTolerance = 2e-3f;
    constexpr float kReference = 0.5f;
    // Paint texels are probed from this level up. Effects that only act on paints darker than that (a glint added to
    // nearly black texels) are not part of the albedo, as the added light is not.
    constexpr float kDarkestPaint = 0.05f;
    // The two grey levels whose outputs give the added part by extrapolation to a black paint.
    constexpr float kGreyLow = 0.1f;
    constexpr float kGreyHigh = 0.2f;
    constexpr uint32_t kEnvironments = 6;

    constexpr uint64_t kInputLeaf = 1ull << 16;
    constexpr uint64_t kIndexedLeaf = 1ull << 32;

    // A fixed sequence, so that the same shader always gives the same answer.
    struct Random {
      uint64_t state = 0x9e3779b97f4a7c15ull;
      float next() {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return float((state * 0x2545f4914f6cdd1dull) >> 40) / float(1u << 24);
      }
      // Half of the values are small, so that steep shares such as sat(4 x (mask + alpha)) are also met inside 0 to 1.
      float share() {
        return next() < 0.5f ? next() : 0.3f * next();
      }
    };

    // Everything the recipe does not contain: interpolants and the texels of light and other textures.
    struct Environment {
      Registers inputs = {};
      Registers texels = {};
    };

    // The recipe's inputs: paint texels and the mask and detail texels.
    struct Config {
      Registers paint = {};
      Registers other = {};
    };

    uint32_t bitCount(uint32_t mask) {
      uint32_t count = 0;
      for (; mask; mask &= mask - 1) {
        ++count;
      }
      return count;
    }

    std::vector<uint32_t> bits(uint32_t mask) {
      std::vector<uint32_t> result;
      for (uint32_t i = 0; i < 32; ++i) {
        if ((mask >> i) & 1) {
          result.push_back(i);
        }
      }
      return result;
    }

    bool close(float a, float b, float tolerance) {
      return std::fabs(a - b) <= tolerance * std::max(1.f, std::max(std::fabs(a), std::fabs(b)));
    }

    float saturate(float x) {
      return std::min(1.f, std::max(0.f, x));
    }

    int arguments(Op op) {
      switch (op) {
      case Op::Select: return 3;
      case Op::Add: case Op::Mul: case Op::Min: case Op::Max: case Op::Pow: case Op::Switch: return 2;
      case Op::Texture: case Op::Literal: case Op::Constant: case Op::Input: case Op::Unknown: return 0;
      default: return 1;
      }
    }

    // Leaves of a node: one bit per sampler, bits 16 to 31 for the interpolant registers, bit 32 for relative constants
    // and branches. A texture read's coordinates are not followed.
    uint64_t leaves(const DxsoShaderMath& math, uint32_t root, std::vector<int64_t>& memo) {
      if (!root || root >= math.nodes.size()) {
        return 0;
      }
      if (memo[root] >= 0) {
        return uint64_t(memo[root]);
      }
      const DxsoMathNode& n = math.nodes[root];
      uint64_t result = 0;
      switch (n.op) {
      case Op::Texture: result = n.reg < 16 ? 1ull << n.reg : 0ull; break;
      case Op::Input: result = n.reg < 16 ? kInputLeaf << n.reg : 0ull; break;
      case Op::Relative: case Op::Switch: result = kIndexedLeaf; break;
      default: break;
      }
      for (int i = 0; i < arguments(n.op); ++i) {
        result |= leaves(math, n.args[i], memo);
      }
      memo[root] = int64_t(result);
      return result;
    }

    // Runs the shader on the CPU with chosen texels.
    class Probe {
    public:
      Probe(const DxsoLayerShader& shader, const DxsoLayerDraw& draw) : m_shader(shader), m_draw(draw) {
        m_bools = draw.bools ? draw.bools : DxsoShaderMath::Bools([](uint32_t) { return false; });
        // A clamp of a paint's colour at 1 (the game's saturate of colour times light) hides the paint where it acts,
        // so a point where any such clamp cuts at 1 is outside the domain. A clamp at 0 is kept, as the probe's
        // paints never reach the dark end it guards. Clamps of alphas and masks are shares and stay.
        const auto& nodes = shader.math.nodes;
        const auto literal = [&](uint32_t n, float v) { return n < nodes.size() && nodes[n].op == Op::Literal && nodes[n].value == v; };
        std::vector<int8_t> colour(nodes.size(), -1);
        std::function<bool(uint32_t)> readsPaintColour = [&](uint32_t id) -> bool {
          if (!id || id >= nodes.size()) {
            return false;
          }
          if (colour[id] >= 0) {
            return colour[id] != 0;
          }
          const DxsoMathNode& n = nodes[id];
          bool result = n.op == Op::Texture && n.reg < 16 && ((shader.paintCandidates >> n.reg) & 1) && n.component < 3;
          for (int i = 0; i < arguments(n.op) && !result; ++i) {
            result = readsPaintColour(n.args[i]);
          }
          colour[id] = result ? 1 : 0;
          return result;
        };
        std::vector<uint8_t> seen(nodes.size(), 0);
        std::function<void(uint32_t)> findClamps = [&](uint32_t id) {
          if (!id || id >= nodes.size() || seen[id]) {
            return;
          }
          seen[id] = 1;
          const DxsoMathNode& n = nodes[id];
          if (n.op == Op::Min) {
            const uint32_t inner = literal(n.args[0], 1.f) ? n.args[1] : literal(n.args[1], 1.f) ? n.args[0] : 0u;
            if (inner && inner < nodes.size() && nodes[inner].op == Op::Max) {
              const uint32_t x = literal(nodes[inner].args[0], 0.f) ? nodes[inner].args[1] : literal(nodes[inner].args[1], 0.f) ? nodes[inner].args[0] : 0u;
              if (x && readsPaintColour(x)) {
                m_colourClamps.push_back(x);
              }
            }
          }
          for (int i = 0; i < arguments(n.op); ++i) {
            findClamps(n.args[i]);
          }
        };
        for (uint32_t lane = 0; lane < 3; ++lane) {
          findClamps(shader.math.color[lane]);
        }
        std::vector<uint32_t> roots(shader.math.color.begin(), shader.math.color.begin() + (hasAlpha() ? 4 : 3));
        roots.insert(roots.end(), m_colourClamps.begin(), m_colourClamps.end());
        m_rootValues.resize(roots.size());
        m_evaluator = DxsoShaderEvaluator(shader.math, std::move(roots), draw.constants, m_bools, true);
        // Every environment must lie in the shader's domain at the reference of step 3: paint candidates white, the
        // other inputs at the reference, light from the environment.
        m_lights = shader.structuralLights | draw.targets | draw.lightStages;
        paints = shader.paintCandidates & ~m_lights;
        inputs = shader.read & ~paints & ~m_lights & ~shader.cut;
        for (uint32_t i = 0; i < kEnvironments; ++i) {
          Environment e;
          domainEnvironment(e);
          m_environments.push_back(e);
        }
        paints = 0;
        inputs = 0;
      }

      uint32_t paints = 0;
      uint32_t inputs = 0;
      // Why the last evaluation failed, and the highest saturated colour it reached.
      mutable std::string lastFailure;
      mutable float lastClamp = 0.f;
      Random random;

      // A random environment in which the reference evaluates. Where bright light saturates a white paint, the light
      // textures are darkened one at a time.
      bool domainEnvironment(Environment& e) {
        constexpr uint32_t kTries = 64;
        constexpr uint32_t kRounds = 12;
        // The environment must also hold once every input is taken from it, as an input can turn out to be light.
        const auto holds = [&](const Environment& candidate) {
          Texel out;
          if (!evaluate(reference(), candidate, out)) {
            return false;
          }
          const uint32_t kept = inputs;
          inputs = 0;
          const float clamp = lastClamp;
          const bool all = evaluate(reference(), candidate, out);
          inputs = kept;
          lastClamp = all ? clamp : std::max(clamp, lastClamp);
          return all;
        };
        for (uint32_t t = 0; t < kTries; ++t) {
          e = randomEnvironment();
          for (uint32_t round = 0; round < kRounds; ++round) {
            if (holds(e)) {
              return true;
            }
            if (lastClamp <= 1.f) {
              break;
            }
            const float start = lastClamp;
            float best = start;
            Environment darker = e;
            for (uint32_t sampler : bits(m_lights & 0xffffu)) {
              Environment trial = e;
              for (float& x : trial.texels[sampler]) {
                x *= 0.5f;
              }
              if (holds(trial)) {
                e = trial;
                return true;
              }
              if (lastClamp > 1.f && lastClamp < best - 1e-4f) {
                best = lastClamp;
                darker = trial;
              }
            }
            if (best >= start) {
              break;
            }
            e = darker;
          }
        }
        return false;
      }

      Environment randomEnvironment() {
        Environment e;
        for (auto& r : e.inputs) {
          for (float& x : r) {
            x = 0.05f + 0.9f * random.next();
          }
        }
        for (auto& r : e.texels) {
          for (float& x : r) {
            x = 0.05f + 0.9f * random.next();
          }
        }
        return e;
      }

      const std::vector<Environment>& environments() const { return m_environments; }

      bool hasAlpha() const { return m_shader.math.color[3] != 0; }

      bool evaluate(const Config& c, const Environment& e, Texel& out) const {
        DxsoShaderEvaluator::Registers texels;
        for (uint32_t reg = 0; reg < texels.size(); ++reg) {
          texels[reg] = (paints >> reg) & 1 ? c.paint[reg] : (inputs >> reg) & 1 ? c.other[reg] : e.texels[reg];
        }
        const size_t count = hasAlpha() ? 4 : 3;
        std::vector<float>& values = m_rootValues;
        if (!m_evaluator.evaluate(e.inputs, texels, values.data())) {
          lastFailure = "a value is not finite";
          lastClamp = 0.f;
          return false;
        }
        constexpr float kClampMargin = 1e-4f;
        lastClamp = 0.f;
        for (size_t i = count; i < values.size(); ++i) {
          lastClamp = std::max(lastClamp, values[i]);
        }
        for (size_t i = count; i < values.size(); ++i) {
          if (values[i] > 1.f + kClampMargin) {
            char text[96];
            std::snprintf(text, sizeof(text), "a saturated colour reaches %.3f", values[i]);
            lastFailure = text;
            return false;
          }
        }
        out[3] = 1.f;
        for (size_t lane = 0; lane < count; ++lane) {
          out[lane] = values[lane];
        }
        return true;
      }

      // Every paint's colour set to one grey, alphas kept.
      Config grey(const Config& c, float level) const {
        Config g = c;
        for (uint32_t s : bits(paints)) {
          g.paint[s][0] = g.paint[s][1] = g.paint[s][2] = level;
        }
        return g;
      }

      // The output with every paint black, extrapolated from two greys: the part of the colour no paint reaches.
      bool added(const Config& c, const Environment& e, Texel& a) const {
        Texel low, high;
        if (!evaluate(grey(c, kGreyLow), e, low) || !evaluate(grey(c, kGreyHigh), e, high)) {
          return false;
        }
        const float t = kGreyLow / (kGreyHigh - kGreyLow);
        for (uint32_t lane = 0; lane < 4; ++lane) {
          a[lane] = low[lane] - t * (high[lane] - low[lane]);
        }
        return true;
      }

      Config reference() const {
        Config c;
        for (uint32_t s = 0; s < 16; ++s) {
          c.paint[s] = { 1.f, 1.f, 1.f, 1.f };
          c.other[s] = { kReference, kReference, kReference, kReference };
        }
        return c;
      }

      // Random paints. The other inputs are random too, or left at the reference.
      Config randomConfig(bool randomOthers = true) {
        Config c = reference();
        for (uint32_t s : bits(paints)) {
          c.paint[s] = { paint(), paint(), paint(), random.share() };
        }
        if (randomOthers) {
          for (uint32_t s : bits(inputs)) {
            c.other[s] = { random.share(), random.share(), random.share(), random.share() };
          }
        }
        return c;
      }

      float paint() {
        return kDarkestPaint + (1.f - kDarkestPaint) * random.next();
      }

      // The paint side of the colour against the reference, with the added part removed and the light divided out.
      bool normalized(const Config& c, const Environment& e, Texel& n) const {
        Texel lit, add, s;
        if (!evaluate(c, e, lit) || !added(c, e, add) || !scale(e, s)) {
          return false;
        }
        for (uint32_t lane = 0; lane < 3; ++lane) {
          if (std::fabs(s[lane]) < 1e-5f) {
            return false;
          }
          n[lane] = (lit[lane] - add[lane]) / s[lane];
        }
        n[3] = 0.f;
        return true;
      }

      // The paint side of the colour at the reference configuration.
      bool scale(const Environment& e, Texel& s) const {
        // Most samples share their environment with an earlier one.
        for (const Scale& known : m_scales) {
          if (known.paints == paints && known.inputs == inputs && std::memcmp(&known.environment, &e, sizeof(e)) == 0) {
            s = known.value;
            lastClamp = known.clamp;
            return true;
          }
        }
        Texel ref, add;
        const Config r = reference();
        if (!evaluate(r, e, ref) || !added(r, e, add)) {
          return false;
        }
        for (uint32_t lane = 0; lane < 3; ++lane) {
          s[lane] = ref[lane] - add[lane];
        }
        constexpr size_t kScales = 16;
        if (m_scales.size() < kScales) {
          m_scales.emplace_back();
        }
        m_scales[m_nextScale++ % kScales] = { e, paints, inputs, s, lastClamp };
        return true;
      }

      // The weight of one paint in each lane: the paint side's change per unit of that paint's colour.
      bool weight(const Config& c, const Environment& e, uint32_t sampler, Texel& w) const {
        Config high = c, low = c;
        high.paint[sampler][0] = high.paint[sampler][1] = high.paint[sampler][2] = 1.f;
        low.paint[sampler][0] = low.paint[sampler][1] = low.paint[sampler][2] = kGreyHigh;
        Texel a, b;
        if (!normalized(high, e, a) || !normalized(low, e, b)) {
          return false;
        }
        for (uint32_t lane = 0; lane < 3; ++lane) {
          w[lane] = (a[lane] - b[lane]) / (1.f - kGreyHigh);
        }
        return true;
      }

    private:
      const DxsoLayerShader& m_shader;
      const DxsoLayerDraw& m_draw;
      DxsoShaderMath::Bools m_bools;
      std::vector<uint32_t> m_colourClamps;
      // The colour, the alpha when the shader writes one, and the clamps, and their values at the last evaluation.
      mutable DxsoShaderEvaluator m_evaluator;
      mutable std::vector<float> m_rootValues;
      // The results of scale() for the last environments.
      struct Scale {
        Environment environment;
        uint32_t paints = 0;
        uint32_t inputs = 0;
        Texel value = {};
        float clamp = 0.f;
      };
      mutable std::vector<Scale> m_scales;
      mutable size_t m_nextScale = 0;
      uint32_t m_lights = 0;
      std::vector<Environment> m_environments;
    };

    // Whether the paint side divided by the reference is the same under every environment: the light multiplies the mix
    // as a whole. Inputs that are not paints stay at the reference.
    // Random texels can leave the domain the game feeds a shader (a normal map's texel that is not a unit vector), where
    // its maths gives no finite value. Such points are skipped, up to this many per point kept.
    constexpr uint32_t kTriesPerPoint = 8;

    bool invariant(Probe& probe, uint32_t trials) {
      uint32_t kept = 0;
      for (uint32_t t = 0; t < trials * kTriesPerPoint && kept < trials; ++t) {
        const Config c = probe.randomConfig(false);
        std::vector<Texel> n(probe.environments().size());
        bool evaluated = true;
        for (uint32_t i = 0; i < n.size() && evaluated; ++i) {
          evaluated = probe.normalized(c, probe.environments()[i], n[i]);
        }
        if (!evaluated) {
          continue;
        }
        ++kept;
        for (uint32_t i = 1; i < n.size(); ++i) {
          for (uint32_t lane = 0; lane < 3; ++lane) {
            if (!close(n[i][lane], n[0][lane], kProbeTolerance)) {
              return false;
            }
          }
        }
      }
      return kept == trials;
    }

    // Whether each lane of the paint side is a sum over the paints of a weight times the same lane of the paint.
    bool linear(Probe& probe, uint32_t trials) {
      const Environment& e = probe.environments()[0];
      uint32_t kept = 0;
      for (uint32_t t = 0; t < trials * kTriesPerPoint && kept < trials; ++t) {
        const Config c = probe.randomConfig();
        Texel all;
        if (!probe.normalized(c, e, all)) {
          continue;
        }
        Texel sum = { 0, 0, 0, 0 };
        bool evaluated = true;
        for (uint32_t s : bits(probe.paints)) {
          Texel w;
          if (!probe.weight(c, e, s, w)) {
            evaluated = false;
            break;
          }
          for (uint32_t lane = 0; lane < 3; ++lane) {
            sum[lane] += w[lane] * c.paint[s][lane];
          }
        }
        if (!evaluated) {
          continue;
        }
        ++kept;
        for (uint32_t lane = 0; lane < 3; ++lane) {
          if (!close(all[lane], sum[lane], kProbeTolerance)) {
            return false;
          }
        }
      }
      return kept == trials;
    }

    struct Sample {
      Config config;
      std::array<float, 4> weights = {};
    };

    // Least squares over the share's inputs (mask channels, the paint's alpha, one) for samples inside 0 to 1.
    bool solve(std::vector<std::array<double, 7>>& rows, uint32_t columns, std::array<double, 6>& x) {
      double a[6][7] = {};
      for (const auto& r : rows) {
        for (uint32_t i = 0; i < columns; ++i) {
          for (uint32_t j = 0; j < columns; ++j) {
            a[i][j] += r[i] * r[j];
          }
          a[i][columns] += r[i] * r[6];
        }
      }
      for (uint32_t i = 0; i < columns; ++i) {
        a[i][i] += 1e-9;
      }
      for (uint32_t i = 0; i < columns; ++i) {
        uint32_t pivot = i;
        for (uint32_t k = i + 1; k < columns; ++k) {
          if (std::fabs(a[k][i]) > std::fabs(a[pivot][i])) {
            pivot = k;
          }
        }
        if (std::fabs(a[pivot][i]) < 1e-12) {
          return false;
        }
        for (uint32_t j = 0; j <= columns; ++j) {
          std::swap(a[i][j], a[pivot][j]);
        }
        for (uint32_t k = 0; k < columns; ++k) {
          if (k == i) {
            continue;
          }
          const double f = a[k][i] / a[i][i];
          for (uint32_t j = i; j <= columns; ++j) {
            a[k][j] -= f * a[i][j];
          }
        }
      }
      for (uint32_t i = 0; i < columns; ++i) {
        x[i] = a[i][columns] / a[i][i];
      }
      return true;
    }

    float sharePre(const DxsoLayerShare& share, const Texel& mask, float alpha) {
      return share.mask[0] * mask[0] + share.mask[1] * mask[1] + share.mask[2] * mask[2] + share.mask[3] * mask[3] + share.alpha * alpha + share.bias;
    }

    // The recipe's colour and coverage for one configuration, without the detail.
    void mixRecipe(const DxsoLayerRecipe& recipe, const Config& c, Texel& colour, float& coverage) {
      colour = { 0, 0, 0, 0 };
      coverage = 0.f;
      const Texel mask = recipe.mask >= 0 ? c.other[recipe.mask] : Texel { 0, 0, 0, 0 };
      for (uint32_t i = 0; i < recipe.layerCount; ++i) {
        const Texel& paint = c.paint[recipe.paints[i]];
        const float s = saturate(sharePre(recipe.shares[i], mask, paint[3]));
        for (uint32_t lane = 0; lane < 3; ++lane) {
          colour[lane] = recipe.mix == DxsoLayerMix::Over ? colour[lane] * (1.f - s) + paint[lane] * s : colour[lane] + paint[lane] * s;
        }
        coverage = recipe.mix == DxsoLayerMix::Over ? coverage * (1.f - s) + s : coverage + s;
      }
    }

    float gainInputOf(const DxsoLayerDetail& d, const Environment& e) {
      return d.gainInput >= 0 ? e.inputs[d.gainInput / 4][d.gainInput % 4] : 0.f;
    }

    float detailFactor(const DxsoLayerDetail& d, float texel, float g) {
      return (d.scale + d.scaleByInput * g) * texel + d.offset + d.offsetByInput * g;
    }

    // The recipe's paint side against the reference, as Probe::normalized gives it.
    Texel predict(const DxsoLayerRecipe& recipe, const Config& c, const Environment& e) {
      Texel colour;
      float coverage;
      mixRecipe(recipe, c, colour, coverage);
      const float g = gainInputOf(recipe.detailForm, e);
      for (uint32_t lane = 0; lane < 3; ++lane) {
        const float ratio = recipe.detail >= 0
          ? detailFactor(recipe.detailForm, c.other[recipe.detail][recipe.detailChannel[lane]], g) / detailFactor(recipe.detailForm, kReference, g)
          : 1.f;
        colour[lane] *= ratio * recipe.scale;
      }
      colour[3] = coverage;
      return colour;
    }

    // Fits the shares of one ordering. Over: paints bottom first.
    bool fitShares(const std::vector<Sample>& samples, DxsoLayerRecipe& recipe, uint32_t maskChannels, std::string& why) {
      const uint32_t n = recipe.layerCount;
      for (int layer = int(n) - 1; layer >= 0; --layer) {
        std::vector<std::array<double, 7>> inside;
        uint32_t zeros = 0, total = 0;
        std::vector<double> rests;
        const auto shareOf = [&](const Sample& s, float& share, double& visible) {
          double rest = recipe.scale;
          if (recipe.mix == DxsoLayerMix::Over) {
            const Texel mask = recipe.mask >= 0 ? s.config.other[recipe.mask] : Texel { 0, 0, 0, 0 };
            for (uint32_t above = uint32_t(layer) + 1; above < n; ++above) {
              rest *= 1.0 - saturate(sharePre(recipe.shares[above], mask, s.config.paint[recipe.paints[above]][3]));
            }
          }
          if (rest < 0.05) {
            return false;
          }
          share = float(s.weights[layer] / rest);
          visible = rest;
          return true;
        };
        for (const Sample& s : samples) {
          float share;
          double visible;
          if (!shareOf(s, share, visible)) {
            continue;
          }
          ++total;
          if (share > 0.995f) {
            continue;
          }
          if (share < 0.005f) {
            ++zeros;
            continue;
          }
          const Texel mask = recipe.mask >= 0 ? s.config.other[recipe.mask] : Texel { 0, 0, 0, 0 };
          std::array<double, 7> row = {};
          uint32_t k = 0;
          for (uint32_t ch = 0; ch < 4; ++ch) {
            if ((maskChannels >> ch) & 1) {
              row[k++] = mask[ch];
            }
          }
          row[k++] = s.config.paint[recipe.paints[layer]][3];
          row[k++] = 1.0;
          row[6] = share;
          inside.push_back(row);
          rests.push_back(visible);
        }
        DxsoLayerShare& share = recipe.shares[layer];
        share = DxsoLayerShare();
        if (total == 0) {
          why = "a layer is always covered";
          return false;
        }
        if (inside.empty()) {
          if (zeros == 0) {
            continue;
          }
          why = "a layer never shows";
          return false;
        }
        const uint32_t columns = bitCount(maskChannels) + 2;
        if (inside.size() < columns + 2) {
          why = "too few points inside 0 to 1";
          return false;
        }
        // The probe's error is in the weight, which is the share times the visible part, so rows are weighed by it.
        std::vector<std::array<double, 7>> weighed = inside;
        for (size_t i = 0; i < weighed.size(); ++i) {
          for (double& v : weighed[i]) {
            v *= rests[i];
          }
        }
        std::array<double, 6> x = {};
        if (!solve(weighed, columns, x)) {
          why = "the share's inputs are not independent";
          return false;
        }
        uint32_t k = 0;
        for (uint32_t ch = 0; ch < 4; ++ch) {
          share.mask[ch] = (maskChannels >> ch) & 1 ? float(x[k++]) : 0.f;
        }
        share.alpha = float(x[k++]);
        share.bias = float(x[k++]);
        for (float& v : share.mask) {
          v = std::fabs(v) < 1e-5f ? 0.f : v;
        }
        share.alpha = std::fabs(share.alpha) < 1e-5f ? 0.f : share.alpha;
        share.bias = std::fabs(share.bias) < 1e-5f ? 0.f : share.bias;
        for (size_t r = 0; r < inside.size(); ++r) {
          const auto& row = inside[r];
          double fit = 0;
          for (uint32_t i = 0; i < columns; ++i) {
            fit += x[i] * row[i];
          }
          if (std::fabs(fit - row[6]) * rests[r] > kProbeTolerance) {
            char text[160];
            std::snprintf(text, sizeof(text), "a share is not a clamped straight line of the mask and the paint's alpha (layer %d: %.4f for %.4f, %zu points)",
                          layer, fit, row[6], inside.size());
            why = text;
            return false;
          }
        }
      }
      return true;
    }

    // Reads the detail factor's absolute size from the graph: the largest sub-expressions of the colour that read the
    // detail texture and nothing else but literals, constants and the gain's interpolant, evaluated at texels 0 and 1 and
    // gains 0 and 1. All of them must agree.
    bool detailFromGraph(const DxsoLayerShader& shader, const DxsoLayerDraw& draw, uint32_t sampler, int gainInput,
                         DxsoLayerDetail& form, std::string& why) {
      const DxsoShaderMath& math = shader.math;
      std::vector<int64_t> memo(math.nodes.size(), -1);
      const uint64_t allowed = (1ull << sampler) | (gainInput >= 0 ? kInputLeaf << (gainInput / 4) : 0ull);
      std::vector<uint32_t> found;
      std::vector<uint8_t> seen(math.nodes.size(), 0);
      std::function<void(uint32_t)> visit = [&](uint32_t id) {
        if (!id || id >= math.nodes.size() || seen[id]) {
          return;
        }
        seen[id] = 1;
        const uint64_t l = leaves(math, id, memo);
        if (!((l >> sampler) & 1)) {
          return;
        }
        if ((l & ~allowed) == 0) {
          found.push_back(id);
          return;
        }
        const DxsoMathNode& n = math.nodes[id];
        for (int i = 0; i < arguments(n.op); ++i) {
          visit(n.args[i]);
        }
      };
      for (uint32_t lane = 0; lane < 3; ++lane) {
        visit(math.color[lane]);
      }
      if (found.empty()) {
        why = "the detail texture's own part of the colour is not found";
        return false;
      }
      const DxsoShaderMath::Bools bools = draw.bools ? draw.bools : DxsoShaderMath::Bools([](uint32_t) { return false; });
      bool first = true;
      for (uint32_t id : found) {
        float f[2][2];
        for (uint32_t d = 0; d < 2; ++d) {
          for (uint32_t g = 0; g < 2; ++g) {
            const float texel = float(d), gain = float(g);
            const auto tex = [texel](uint32_t, Texel& t) { t = { texel, texel, texel, texel }; return true; };
            const auto in = [gain](uint32_t, Texel& t) { t = { gain, gain, gain, gain }; return true; };
            if (!math.evaluate(id, draw.constants, f[d][g], in, tex, bools)) {
              why = "the detail texture's own part of the colour cannot be evaluated";
              return false;
            }
          }
        }
        DxsoLayerDetail candidate = form;
        candidate.offset = f[0][0];
        candidate.scale = f[1][0] - f[0][0];
        candidate.offsetByInput = f[0][1] - f[0][0];
        candidate.scaleByInput = f[1][1] - f[0][1] - f[1][0] + f[0][0];
        // Bilinear in the texel and the gain: checked at the middle.
        float middle;
        const auto tex = [](uint32_t, Texel& t) { t = { 0.5f, 0.5f, 0.5f, 0.5f }; return true; };
        if (!math.evaluate(id, draw.constants, middle, tex, tex, bools) || !close(middle, detailFactor(candidate, 0.5f, 0.5f), 1e-4f)) {
          why = "the detail factor is not a straight line of its texel";
          return false;
        }
        if (!first && !(close(candidate.scale, form.scale, 1e-4f) && close(candidate.offset, form.offset, 1e-4f) &&
                        close(candidate.scaleByInput, form.scaleByInput, 1e-4f) && close(candidate.offsetByInput, form.offsetByInput, 1e-4f))) {
          why = "the detail factor differs between the colour lanes";
          return false;
        }
        form = candidate;
        first = false;
      }
      return true;
    }

    // Texture node of a sampler in a graph, with coordinates.
    const DxsoMathNode* textureRead(const DxsoShaderMath& math, uint32_t sampler) {
      for (const DxsoMathNode& n : math.nodes) {
        if (n.op == Op::Texture && n.reg == sampler && n.args[0] && n.args[1]) {
          return &n;
        }
      }
      return nullptr;
    }

    // Whether a node reads a constant register, as a coordinate moved by a scrolling offset does.
    bool readsConstant(const DxsoShaderMath& math, uint32_t root, uint32_t depth = 0) {
      if (!root || root >= math.nodes.size() || depth > 64) {
        return false;
      }
      const DxsoMathNode& n = math.nodes[root];
      if (n.op == Op::Constant || n.op == Op::Relative) {
        return true;
      }
      if (n.op == Op::Texture || n.op == Op::Literal || n.op == Op::Input) {
        return false;
      }
      for (int i = 0; i < arguments(n.op); ++i) {
        if (readsConstant(math, n.args[i], depth + 1)) {
          return true;
        }
      }
      return false;
    }

    DxsoLayerRecipe reject(int step, std::string reason) {
      DxsoLayerRecipe r;
      r.step = step;
      r.reason = std::move(reason);
      return r;
    }

    enum class InputKind { Unused, Mask, Detail, Light };

    // What one non-paint input of the colour is, moved alone with every other input at the reference.
    // A mask changes the paints' weights against each other. A lone factor scales every paint alike: it is detail when
    // it does so by the same amount under every environment, or by an amount set by one interpolant lane, and light
    // otherwise.
    InputKind classifyInput(Probe& probe, uint32_t o, bool& failed) {
      bool changes = false, uniform = true, steady = true;
      uint32_t kept = 0;
      for (uint32_t t = 0; t < 16 * kTriesPerPoint && kept < 16; ++t) {
        const Config c1 = probe.randomConfig(false);
        const Config c2 = probe.randomConfig(false);
        const Texel v = { probe.random.share(), probe.random.share(), probe.random.share(), probe.random.share() };
        Config m1 = c1, m2 = c2;
        m1.other[o] = v;
        m2.other[o] = v;
        const size_t count = probe.environments().size();
        std::vector<Texel> as(count), bs(count), cs(count), ds(count);
        bool evaluated = true;
        for (uint32_t i = 0; i < count && evaluated; ++i) {
          const Environment& e = probe.environments()[i];
          evaluated = probe.normalized(c1, e, as[i]) && probe.normalized(m1, e, bs[i]) && probe.normalized(c2, e, cs[i]) &&
                      probe.normalized(m2, e, ds[i]);
        }
        if (!evaluated) {
          continue;
        }
        ++kept;
        Texel firstRatio = {};
        for (uint32_t i = 0; i < count; ++i) {
          const Texel& a = as[i];
          const Texel& b = bs[i];
          const Texel& c = cs[i];
          const Texel& d = ds[i];
          for (uint32_t lane = 0; lane < 3; ++lane) {
            changes |= !close(a[lane], b[lane], kProbeTolerance);
            if (std::fabs(a[lane]) > 0.02f && std::fabs(c[lane]) > 0.02f) {
              uniform &= close(b[lane] / a[lane], d[lane] / c[lane], 5e-3f);
            }
            const float ratio = std::fabs(a[lane]) > 0.02f ? b[lane] / a[lane] : 0.f;
            if (i == 0) {
              firstRatio[lane] = ratio;
            } else if (std::fabs(a[lane]) > 0.02f) {
              steady &= close(ratio, firstRatio[lane], 5e-3f);
            }
          }
        }
      }
      if (kept < 16) {
        failed = true;
        return InputKind::Light;
      }
      if (!changes) {
        return InputKind::Unused;
      }
      if (!uniform) {
        return steady ? InputKind::Mask : InputKind::Light;
      }
      return InputKind::Detail;
    }

    // The detail's channel per lane and its form against the reference: factor / factor(reference) =
    // 1 + k x (texel - reference), with k fixed or a straight line of one interpolant lane.
    bool detailShape(Probe& probe, uint32_t d, DxsoLayerRecipe& recipe, bool& isLight, std::string& why) {
      isLight = false;
      const Environment& e0 = probe.environments()[0];
      for (uint32_t lane = 0; lane < 3; ++lane) {
        int channel = -1;
        for (uint32_t ch = 0; ch < 4; ++ch) {
          Texel a, b;
          bool evaluated = false;
          for (uint32_t t = 0; t < kTriesPerPoint && !evaluated; ++t) {
            Config c = probe.randomConfig(false);
            Config m = c;
            m.other[d][ch] = 0.9f;
            evaluated = probe.normalized(c, e0, a) && probe.normalized(m, e0, b);
          }
          // A colour detail is defined at every texel. A lone factor that leaves the shader's domain is light, such as a
          // normal map.
          if (!evaluated) {
            isLight = true;
            why = "the lone factor leaves the shader's domain";
            return false;
          }
          if (!close(a[lane], b[lane], kProbeTolerance)) {
            if (channel >= 0) {
              isLight = true;
              why = "a colour lane depends on two channels of the lone factor";
              return false;
            }
            channel = int(ch);
          }
        }
        if (channel < 0) {
          why = "a colour lane does not depend on the lone factor";
          return false;
        }
        recipe.detailChannel[lane] = channel;
      }
      // k per environment, from two texel values on both sides of the reference.
      std::vector<float> k;
      for (const Environment& e : probe.environments()) {
        float kLow = 0.f, kHigh = 0.f;
        bool evaluated = false;
        for (uint32_t t = 0; t < kTriesPerPoint && !evaluated; ++t) {
          const Config c = probe.randomConfig(false);
          Config lo = c, hi = c;
          lo.other[d] = { 0.1f, 0.1f, 0.1f, 0.1f };
          hi.other[d] = { 0.9f, 0.9f, 0.9f, 0.9f };
          Texel a, b, h;
          evaluated = probe.normalized(c, e, a) && probe.normalized(lo, e, b) && probe.normalized(hi, e, h) && std::fabs(a[0]) >= 0.02f;
          if (evaluated) {
            kLow = (b[0] / a[0] - 1.f) / (0.1f - kReference);
            kHigh = (h[0] / a[0] - 1.f) / (0.9f - kReference);
          }
        }
        if (!evaluated) {
          isLight = true;
          why = "the lone factor leaves the shader's domain";
          return false;
        }
        if (!close(kLow, kHigh, 5e-3f)) {
          isLight = true;
          why = "the lone factor is not a straight line of its texel";
          return false;
        }
        k.push_back(kHigh);
      }
      bool fixed = true;
      for (float x : k) {
        fixed &= close(x, k[0], 5e-3f);
      }
      DxsoLayerDetail& form = recipe.detailForm;
      form = DxsoLayerDetail();
      if (fixed) {
        // factor = 1 + k x (texel - reference), up to the absolute size the graph gives.
        form.scale = k[0];
        form.offset = 1.f - k[0] * kReference;
        return true;
      }
      // k = k0 + k1 x one interpolant lane, the same lane under every environment.
      const auto& envs = probe.environments();
      for (uint32_t input = 0; input < 64; ++input) {
        const float g0 = envs[0].inputs[input / 4][input % 4], g1 = envs[1].inputs[input / 4][input % 4];
        if (std::fabs(g1 - g0) < 1e-3f) {
          continue;
        }
        const float k1 = (k[1] - k[0]) / (g1 - g0), k0 = k[0] - k1 * g0;
        bool fits = true;
        for (uint32_t i = 2; i < envs.size(); ++i) {
          fits &= close(k0 + k1 * envs[i].inputs[input / 4][input % 4], k[i], 5e-3f);
        }
        if (fits) {
          form.gainInput = int(input);
          form.scale = k0;
          form.scaleByInput = k1;
          form.offset = 1.f - k0 * kReference;
          form.offsetByInput = -k1 * kReference;
          return true;
        }
      }
      isLight = true;
      why = "the lone factor's gain changes with the light";
      return false;
    }

    // Whether a texture outside the mix adds to the colour under the same light as the mix, as a layer blended in by a
    // vertex value does. The recipe drops what lies outside the mix, which is only right for light, such as a specular map
    // under its own light. With the interpolants fixed, the texture's part of the colour divided by the mix's part
    // must change when the light textures change. A shader without light textures is checked across the interpolants.
    bool addedUnderMixLight(Probe& probe, uint32_t sampler, uint32_t lights) {
      const auto& envs = probe.environments();
      const uint32_t lightTextures = lights & 0xffffu & ~(1u << sampler);
      const Config reference = probe.reference();
      // Returns false when the point is outside the shader's domain.
      const auto ratio = [&](const Environment& base, Texel& r, bool& changes) {
        Environment lo = base, hi = base;
        lo.texels[sampler] = { 0.2f, 0.2f, 0.2f, 0.2f };
        hi.texels[sampler] = { 0.8f, 0.8f, 0.8f, 0.8f };
        Texel a, b, s;
        if (!probe.evaluate(reference, lo, a) || !probe.evaluate(reference, hi, b) || !probe.scale(base, s)) {
          return false;
        }
        for (uint32_t lane = 0; lane < 3; ++lane) {
          const float delta = b[lane] - a[lane];
          changes |= std::fabs(delta) > 1e-3f;
          r[lane] = std::fabs(s[lane]) > 1e-4f ? delta / s[lane] : 0.f;
        }
        return true;
      };
      bool changes = false;
      uint32_t compared = 0;
      if (lightTextures) {
        for (uint32_t b = 0; b < envs.size(); ++b) {
          Texel first;
          bool haveFirst = false;
          for (uint32_t j = 0; j < envs.size(); ++j) {
            Environment e = envs[b];
            for (uint32_t t : bits(lightTextures)) {
              e.texels[t] = envs[j].texels[t];
            }
            Texel r;
            if (!ratio(e, r, changes)) {
              continue;
            }
            if (!haveFirst) {
              first = r;
              haveFirst = true;
              continue;
            }
            for (uint32_t lane = 0; lane < 3; ++lane) {
              if (!close(r[lane], first[lane], 5e-3f)) {
                return false;
              }
            }
            ++compared;
          }
        }
      } else {
        Texel first;
        bool haveFirst = false;
        for (const Environment& e : envs) {
          Texel r;
          if (!ratio(e, r, changes)) {
            continue;
          }
          if (!haveFirst) {
            first = r;
            haveFirst = true;
            continue;
          }
          for (uint32_t lane = 0; lane < 3; ++lane) {
            if (!close(r[lane], first[lane], 5e-3f)) {
              return false;
            }
          }
          ++compared;
        }
      }
      return changes && compared > 0;
    }

    // A layer whose share is a fixed number, other than a base of 1 under everything, marks a shader that selects or
    // weighs textures by constants. Such a shader is not a mix of paints.
    bool hasFixedShare(const DxsoLayerRecipe& recipe) {
      for (uint32_t i = 0; i < recipe.layerCount; ++i) {
        const DxsoLayerShare& s = recipe.shares[i];
        const bool fixed = s.alpha == 0.f && s.mask[0] == 0.f && s.mask[1] == 0.f && s.mask[2] == 0.f && s.mask[3] == 0.f;
        const bool base = recipe.mix == DxsoLayerMix::Over && i == 0 && close(s.bias, 1.f, 1e-3f);
        if (fixed && !base) {
          return true;
        }
      }
      return false;
    }
  }

  DxsoLayerShader dxsoAnalyzeLayerShader(const uint32_t* pCode, size_t words) {
    DxsoLayerShader shader;
    if (words < 2 || (pCode[0] >> 16) != 0xFFFFu) {
      shader.reason = "not a pixel shader";
      return shader;
    }
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, pCode[0] & 0xFFu, (pCode[0] >> 8) & 0xFFu };
    // A projected or biased read gives the same texel to the probe, whose texels do not depend on coordinates. The graph
    // follows only plain reads, so the copy reads them plainly and the samplers are remembered as never recipe textures.
    std::vector<uint32_t> code(pCode, pCode + words);
    for (size_t i = 1; i < code.size();) {
      const uint32_t token = code[i];
      if (token == 0x0000FFFFu) {
        break;
      }
      if ((token & 0xFFFFu) == 0xFFFEu) {
        i += 1 + ((token >> 16) & 0x7FFFu);
        continue;
      }
      const uint32_t length = (token >> 24) & 0xFu;
      if ((token & 0xFFFFu) == 66 && length >= 3 && ((token >> 16) & 0xFFu)) {
        shader.projected |= 1u << (code[i + 3] & 0x7FFu & 15u);
        code[i] &= ~(0xFFu << 16);
      }
      i += 1 + length;
    }
    {
      DxsoDecodeContext decoder(info);
      DxsoCodeIter iter(code.data() + 1);
      while (decoder.decodeInstruction(iter)) {
        const DxsoInstructionContext& ctx = decoder.getInstructionContext();
        if (ctx.instruction.opcode == DxsoOpcode::Dcl && ctx.dst.id.type == DxsoRegisterType::Sampler && ctx.dst.id.num < 16) {
          const uint32_t bit = 1u << ctx.dst.id.num;
          shader.twoD |= ctx.dcl.textureType == DxsoTextureType::Texture2D ? bit : 0u;
          shader.cube |= ctx.dcl.textureType == DxsoTextureType::TextureCube ? bit : 0u;
          shader.volume |= ctx.dcl.textureType == DxsoTextureType::Texture3D ? bit : 0u;
        }
        if (ctx.instruction.opcode == DxsoOpcode::End) {
          break;
        }
      }
    }
    shader.math = analyzeShaderMath(info, DxsoCodeIter(code.data() + 1), true);
    shader.reach = analyzeInputReach(info, DxsoCodeIter(pCode + 1));
    if (!shader.math.supported) {
      shader.reason = "the colour is not followed (flow control, an unknown instruction or no colour output)";
      return shader;
    }
    if (!shader.reach.valid) {
      shader.reason = "the inputs are not followed: " + shader.reach.reason;
      return shader;
    }
    std::vector<int64_t> memo(shader.math.nodes.size(), -1);
    for (uint32_t lane = 0; lane < 4; ++lane) {
      const uint64_t l = leaves(shader.math, shader.math.color[lane], memo);
      if (l & kIndexedLeaf) {
        shader.reason = "the colour reads constants by index or branches on a constant";
      }
      shader.read |= uint32_t(l & 0xFFFFu);
    }
    shader.leaf = dxsoLeafSamplers(shader.reach);
    shader.cut = dxsoCutSamplers(shader.reach) & ~shader.leaf;
    const uint32_t lightKinds = shader.cube | shader.volume | shader.projected;
    shader.paintCandidates = shader.reach.scaledColours & shader.read & shader.twoD & ~shader.projected & ~shader.cut;
    shader.structuralLights = lightKinds | dxsoLightMapSamplers(shader.reach, shader.paintCandidates, lightKinds);
    shader.paintCandidates &= ~shader.structuralLights;
    shader.valid = shader.reason.empty();
    return shader;
  }

  DxsoLayerRecipe dxsoLayerRecipe(const DxsoLayerShader& shader, const DxsoLayerDraw& draw) {
    if (!shader.valid) {
      return reject(1, shader.reason);
    }
    if (!draw.constants) {
      return reject(1, "no constants");
    }
    Probe probe(shader, draw);
    const uint32_t lights = shader.structuralLights | draw.targets | draw.lightStages;
    probe.paints = shader.paintCandidates & ~lights;
    probe.inputs = shader.read & ~probe.paints & ~lights & ~shader.cut;
    if ((shader.reach.kill.samplers & shader.read & ~shader.cut & ~(shader.leaf & probe.paints)) != 0) {
      return reject(2, "a texture that reaches the colour also reaches a discard");
    }
    if (!probe.paints) {
      return reject(2, "no texture paints the colour lane by lane");
    }
    if (bitCount(probe.paints) > 4) {
      return reject(2, "more than 4 paints");
    }
    if (bitCount(shader.leaf & probe.paints) > 1) {
      return reject(2, "more than one paint cuts pixels by its alpha");
    }

    // Step 3: the light multiplies the mix as a whole, and the mix is linear in the paints.
    for (const Environment& e : probe.environments()) {
      Texel s;
      if (!probe.scale(e, s)) {
        return reject(3, "the shader cannot be evaluated at the reference: " + probe.lastFailure);
      }
      for (uint32_t lane = 0; lane < 3; ++lane) {
        if (std::fabs(s[lane]) < 1e-4f) {
          return reject(3, "white paints do not reach every colour lane");
        }
      }
    }
    // Returns why the current paints do not settle, or an empty string.
    const auto settle = [&]() -> std::string {
      if (!invariant(probe, 6)) {
        return "the light does not multiply the mix as a whole";
      }
      if (!linear(probe, 6)) {
        return "the mix is not linear in the paints";
      }
      return std::string();
    };
    std::string unsettled = settle();
    bool detailByOrder = false;
    if (!unsettled.empty() && bitCount(probe.paints) >= 2) {
      // A paint candidate that multiplies the others is a lone factor, as a colour times its detail texture is. Of two
      // that multiply each other, the later sampler is taken as the detail.
      const uint32_t paints = probe.paints, inputs = probe.inputs;
      const std::vector<uint32_t> candidates = bits(paints);
      bool settled = false;
      for (auto it = candidates.rbegin(); it != candidates.rend() && !settled; ++it) {
        probe.paints = paints & ~(1u << *it);
        probe.inputs = inputs | (1u << *it);
        settled = settle().empty();
        detailByOrder = settled && bitCount(paints) == 2;
      }
      if (settled) {
        unsettled.clear();
      } else {
        probe.paints = paints;
        probe.inputs = inputs;
      }
    }
    if (!unsettled.empty()) {
      char text[96];
      std::snprintf(text, sizeof(text), " (paints 0x%x, inputs 0x%x, lights 0x%x)", probe.paints, probe.inputs, lights);
      return reject(3, unsettled + text);
    }

    DxsoLayerRecipe recipe;
    recipe.lights = lights;
    recipe.detailByOrder = detailByOrder;
    recipe.cutout = (shader.leaf & probe.paints) ? int(bits(shader.leaf & probe.paints)[0]) : -1;

    // Step 3, last part: each remaining input is unused, the mask, a lone factor or light.
    {
      std::vector<uint32_t> details;
      for (uint32_t o : bits(probe.inputs)) {
        bool failed = false;
        const InputKind kind = classifyInput(probe, o, failed);
        if (failed) {
          return reject(3, "the shader cannot be evaluated while texture " + std::to_string(o) + " moves");
        }
        switch (kind) {
        case InputKind::Unused: recipe.unused |= 1u << o; break;
        case InputKind::Light: recipe.lights |= 1u << o; break;
        case InputKind::Detail: details.push_back(o); break;
        case InputKind::Mask:
          if (recipe.mask >= 0) {
            return reject(4, "more than one texture weighs the paints");
          }
          recipe.mask = int(o);
          break;
        }
      }
      probe.inputs &= ~(recipe.unused | recipe.lights);
      for (uint32_t d : details) {
        DxsoLayerRecipe trial = recipe;
        bool isLight = false;
        std::string why;
        if (!detailShape(probe, d, trial, isLight, why)) {
          if (isLight) {
            recipe.lights |= 1u << d;
            probe.inputs &= ~(1u << d);
            continue;
          }
          return reject(5, why);
        }
        if (recipe.detail >= 0) {
          return reject(5, "more than one texture scales every paint alike");
        }
        trial.detail = int(d);
        recipe = trial;
      }
      // Textures found to be light join the environment: the light must still multiply the mix as a whole.
      if (recipe.lights != lights && !invariant(probe, 6)) {
        return reject(3, "the light does not multiply the mix as a whole once the light textures move");
      }
      for (uint32_t o : bits(recipe.unused)) {
        if (addedUnderMixLight(probe, o, recipe.lights)) {
          return reject(3, "texture " + std::to_string(o) + " adds to the colour under the mix's light, outside the mix");
        }
      }
    }

    // The order only chose the detail if the dropped paint candidate turned out to be the detail.
    recipe.detailByOrder = recipe.detailByOrder && recipe.detail >= 0;

    // Steps 5 and 6 (structural part): the detail is a plain 2D texture at a coordinate that no constant moves, and its
    // absolute size is read from the graph.
    if (recipe.detail >= 0) {
      const uint32_t d = uint32_t(recipe.detail);
      if (!((shader.twoD >> d) & 1)) {
        return reject(6, "the lone factor is not a 2D texture");
      }
      for (const DxsoMathNode& n : shader.math.nodes) {
        if (n.op == Op::Texture && n.reg == d && (readsConstant(shader.math, n.args[0]) || readsConstant(shader.math, n.args[1]))) {
          return reject(6, "the lone factor's coordinate moves with a constant");
        }
      }
      DxsoLayerDetail graph = recipe.detailForm;
      std::string why;
      if (!detailFromGraph(shader, draw, d, recipe.detailForm.gainInput, graph, why)) {
        return reject(5, why);
      }
      // The graph's factor against the reference must be the probe's at the environments' gains.
      for (const Environment& e : probe.environments()) {
        const float g = gainInputOf(recipe.detailForm, e);
        const float atReference = detailFactor(graph, kReference, g);
        if (std::fabs(atReference) < 1e-4f) {
          return reject(5, "the detail factor is 0 at the reference");
        }
        for (const float texel : { 0.1f, 0.9f }) {
          if (!close(detailFactor(graph, texel, g) / atReference, detailFactor(recipe.detailForm, texel, g), 5e-3f)) {
            return reject(5, "the detail factor read from the graph is not the probed one");
          }
        }
      }
      graph.fromGraph = true;
      recipe.detailForm = graph;
    }

    // Step 4: weights, the size of the shares and the mixing order.
    // Shares clamp over much of the range, and a lower layer shows only where every layer above it is thin. Most
    // points therefore squeeze the mask and the paints' alphas towards one end of their range, by mode 1 to 4.
    const auto squeeze = [&](Config& c, uint32_t mode) {
      if (!mode) {
        return;
      }
      const float width = mode <= 2 ? 0.1f : 0.3f;
      const bool low = mode & 1;
      const auto to = [&](float& v) { v = low ? width * probe.random.next() : 1.f - width * probe.random.next(); };
      if (recipe.mask >= 0) {
        for (float& v : c.other[recipe.mask]) {
          to(v);
        }
      }
      for (uint32_t p : bits(probe.paints)) {
        to(c.paint[p][3]);
      }
    };
    uint32_t maskChannels = 0;
    if (recipe.mask >= 0) {
      const Environment& e = probe.environments()[0];
      for (uint32_t ch = 0; ch < 4; ++ch) {
        // A clamped share hides the mask, so a channel is tried at many points before it counts as unused.
        for (uint32_t t = 0; t < 200 && !((maskChannels >> ch) & 1); ++t) {
          Config c = probe.randomConfig();
          squeeze(c, t % 5);
          if (recipe.detail >= 0) {
            c.other[recipe.detail] = { kReference, kReference, kReference, kReference };
          }
          Config m = c;
          m.other[recipe.mask][ch] = (t % 5) & 1 ? 0.1f * probe.random.next() : probe.random.share();
          Texel a, b;
          if (!probe.normalized(c, e, a) || !probe.normalized(m, e, b)) {
            continue;
          }
          for (uint32_t lane = 0; lane < 3; ++lane) {
            maskChannels |= !close(a[lane], b[lane], kProbeTolerance) ? 1u << ch : 0u;
          }
        }
      }
    }
    const std::vector<uint32_t> paints = bits(probe.paints);
    // Returns 1 for weights, 0 for a point outside the shader's domain, -1 for weights that differ between lanes.
    const auto weights = [&](const Config& c, const Environment& e, std::array<float, 4>& w) {
      for (uint32_t i = 0; i < paints.size(); ++i) {
        Texel n;
        if (!probe.weight(c, e, paints[i], n)) {
          return 0;
        }
        if (!close(n[0], n[1], kProbeTolerance) || !close(n[0], n[2], kProbeTolerance)) {
          return -1;
        }
        w[i] = n[0];
      }
      return 1;
    };
    std::vector<Sample> samples;
    for (uint32_t t = 0; t < 600 * kTriesPerPoint && samples.size() < 600; ++t) {
      Sample s;
      s.config = probe.randomConfig();
      squeeze(s.config, t % 5);
      if (recipe.detail >= 0) {
        s.config.other[recipe.detail] = { kReference, kReference, kReference, kReference };
      }
      const int result = weights(s.config, probe.environments()[0], s.weights);
      if (result < 0) {
        return reject(4, "a paint's weight differs between the colour lanes");
      }
      if (result > 0) {
        samples.push_back(s);
      }
    }
    if (samples.size() < 600) {
      return reject(4, "the shader cannot be evaluated at enough points");
    }

    // The absolute size of the shares: from the coverage in alpha, from a coverage that never changes, or from an unlit
    // shader's own output.
    {
      Texel s0, s1;
      probe.scale(probe.environments()[0], s0);
      probe.scale(probe.environments()[1], s1);
      recipe.unlit = close(s0[0], s1[0], 1e-5f) && close(s0[1], s1[1], 1e-5f) && close(s0[2], s1[2], 1e-5f);
    }
    const auto whiteOf = [&](const Config& c) {
      Config white = c;
      for (uint32_t p : paints) {
        white.paint[p][0] = white.paint[p][1] = white.paint[p][2] = 1.f;
      }
      return white;
    };
    float scale = 0.f;
    if (probe.hasAlpha()) {
      bool fromAlpha = true, varies = false;
      float first = -1.f;
      for (uint32_t t = 0; t < 40 && fromAlpha; ++t) {
        const Config white = whiteOf(samples[t].config);
        Texel n, a0, a1;
        if (!probe.normalized(white, probe.environments()[0], n) || !probe.evaluate(white, probe.environments()[0], a0) ||
            !probe.evaluate(white, probe.environments()[1], a1)) {
          continue;
        }
        if (!close(a0[3], a1[3], 1e-5f)) {
          fromAlpha = false;
          break;
        }
        if (first >= 0.f && !close(a0[3], first, 1e-4f)) {
          varies = true;
        }
        if (first < 0.f) {
          first = a0[3];
        }
        if (a0[3] > 0.05f) {
          const float ratio = n[0] / a0[3];
          if (scale == 0.f) {
            scale = ratio;
          } else if (!close(ratio, scale, kProbeTolerance)) {
            fromAlpha = false;
          }
        }
      }
      if (!fromAlpha || !varies) {
        scale = 0.f;
      } else {
        recipe.scaleFrom = "coverage in alpha";
      }
    }
    if (scale == 0.f) {
      float first = -1.f;
      bool constant = true;
      for (uint32_t t = 0; t < 40 && constant; ++t) {
        Texel n;
        if (!probe.normalized(whiteOf(samples[t].config), probe.environments()[0], n)) {
          continue;
        }
        constant = first < 0.f || close(n[0], first, kProbeTolerance);
        first = first < 0.f ? n[0] : first;
      }
      if (constant) {
        scale = first;
        recipe.scaleFrom = "full coverage";
      }
    }
    if (scale == 0.f && recipe.unlit) {
      // The light is 1: the paint side at the reference is the detail factor times the mix.
      Texel s;
      probe.scale(probe.environments()[0], s);
      const float detail = recipe.detail >= 0 ? detailFactor(recipe.detailForm, kReference, 0.f) : 1.f;
      scale = detail / s[0];
      recipe.scaleFrom = "unlit";
    }
    if (!(scale > 1e-4f)) {
      return reject(4, "the size of the shares is not fixed by the shader");
    }
    recipe.scale = scale;

    // Orderings: a sum, or every order of layers laid over each other.
    std::vector<std::pair<DxsoLayerMix, std::vector<uint32_t>>> hypotheses;
    std::vector<uint32_t> order(paints.size());
    for (uint32_t i = 0; i < order.size(); ++i) {
      order[i] = i;
    }
    do {
      hypotheses.push_back({ DxsoLayerMix::Over, order });
    } while (std::next_permutation(order.begin(), order.end()));
    if (paints.size() >= 2) {
      for (uint32_t i = 0; i < order.size(); ++i) {
        order[i] = i;
      }
      hypotheses.push_back({ DxsoLayerMix::Sum, order });
    }
    std::string firstWhy, lastWhy = "no ordering fits";
    for (const auto& [mix, layers] : hypotheses) {
      DxsoLayerRecipe trial = recipe;
      trial.mix = mix;
      trial.layerCount = uint32_t(layers.size());
      std::vector<Sample> ordered = samples;
      for (uint32_t i = 0; i < layers.size(); ++i) {
        trial.paints[i] = paints[layers[i]];
      }
      for (Sample& s : ordered) {
        const std::array<float, 4> w = s.weights;
        for (uint32_t i = 0; i < layers.size(); ++i) {
          s.weights[i] = w[layers[i]];
        }
      }
      std::string why;
      if (!fitShares(ordered, trial, maskChannels, why)) {
        firstWhy = firstWhy.empty() ? why : firstWhy;
        lastWhy = why;
        continue;
      }
      if (hasFixedShare(trial)) {
        why = "a layer's share is a fixed number, so the textures are selected or weighed by constants, not mixed";
        firstWhy = firstWhy.empty() ? why : firstWhy;
        lastWhy = why;
        continue;
      }
      // Step 9.
      why = dxsoProveLayerRecipe(shader, draw, trial, &trial.coverageInAlpha);
      if (!why.empty()) {
        firstWhy = firstWhy.empty() ? why : firstWhy;
        lastWhy = why;
        continue;
      }
      trial.valid = true;
      return trial;
    }
    return reject(9, firstWhy == lastWhy ? lastWhy : "first ordering: " + firstWhy + "; last: " + lastWhy);
  }

  std::string dxsoProveLayerRecipe(const DxsoLayerShader& shader, const DxsoLayerDraw& draw, const DxsoLayerRecipe& recipe,
                                   bool* pCoverageInAlpha) {
    Probe probe(shader, draw);
    for (uint32_t i = 0; i < recipe.layerCount; ++i) {
      probe.paints |= 1u << recipe.paints[i];
    }
    probe.inputs = (recipe.mask >= 0 ? 1u << recipe.mask : 0u) | (recipe.detail >= 0 ? 1u << recipe.detail : 0u);

    // Points: every share below, inside and above 0 to 1, alone and in pairs, then random points.
    const auto preOf = [&](const Config& c, uint32_t layer) {
      const Texel mask = recipe.mask >= 0 ? c.other[recipe.mask] : Texel { 0, 0, 0, 0 };
      return sharePre(recipe.shares[layer], mask, c.paint[recipe.paints[layer]][3]);
    };
    const auto category = [&](float pre) { return pre < -0.02f ? 0 : pre > 1.02f ? 2 : (pre > 0.05f && pre < 0.95f) ? 1 : -1; };
    std::vector<Config> points;
    std::vector<int> single(recipe.layerCount * 3, 0);
    std::vector<int> pairs(recipe.layerCount * recipe.layerCount * 9, 0);
    std::vector<bool> varies(recipe.layerCount, false);
    for (uint32_t i = 0; i < recipe.layerCount; ++i) {
      const DxsoLayerShare& s = recipe.shares[i];
      varies[i] = s.alpha != 0.f || s.mask[0] != 0.f || s.mask[1] != 0.f || s.mask[2] != 0.f || s.mask[3] != 0.f;
    }
    for (uint32_t t = 0; t < 4000; ++t) {
      Config c = probe.randomConfig();
      // Half of the points put the mask and alphas at the ends of their range.
      if (t & 1) {
        for (uint32_t s = 0; s < 16; ++s) {
          for (uint32_t ch = 0; ch < 4; ++ch) {
            const float r = probe.random.next();
            c.other[s][ch] = r < 0.25f ? 0.f : r < 0.5f ? 1.f : c.other[s][ch];
          }
          const float r = probe.random.next();
          c.paint[s][3] = r < 0.25f ? 0.f : r < 0.5f ? 1.f : c.paint[s][3];
        }
      }
      bool keep = false;
      std::vector<int> cat(recipe.layerCount);
      for (uint32_t i = 0; i < recipe.layerCount; ++i) {
        cat[i] = varies[i] ? category(preOf(c, i)) : -1;
        if (cat[i] >= 0 && single[i * 3 + cat[i]] < (cat[i] == 1 ? 3 : 1)) {
          ++single[i * 3 + cat[i]];
          keep = true;
        }
      }
      for (uint32_t i = 0; i < recipe.layerCount; ++i) {
        for (uint32_t j = i + 1; j < recipe.layerCount; ++j) {
          if (cat[i] >= 0 && cat[j] >= 0) {
            int& n = pairs[(i * recipe.layerCount + j) * 9 + cat[i] * 3 + cat[j]];
            if (n == 0) {
              n = 1;
              keep = true;
            }
          }
        }
      }
      if (keep || t < 32) {
        points.push_back(c);
      }
    }
    for (uint32_t i = 0; i < recipe.layerCount; ++i) {
      if (varies[i] && single[i * 3 + 1] == 0) {
        return "a share cannot be brought inside 0 to 1";
      }
    }
    uint32_t index = 0, skipped = 0;
    bool alphaMatches = probe.hasAlpha();
    for (Config c : points) {
      if (recipe.detail >= 0) {
        for (float& v : c.other[recipe.detail]) {
          v = 0.1f + 0.9f * probe.random.next();
        }
      }
      // A random light can leave the shader's domain, so a point tries a few environments before it is skipped.
      Environment e;
      Texel n, raw;
      bool evaluated = false;
      for (uint32_t t = 0; t < kTriesPerPoint && !evaluated; ++t) {
        evaluated = probe.domainEnvironment(e) && probe.normalized(c, e, n) && probe.evaluate(c, e, raw);
      }
      if (!evaluated) {
        ++skipped;
        continue;
      }
      // The recipe's prediction is against its own reference, which the probe divides by.
      Config ref = probe.reference();
      const Texel want = predict(recipe, c, e);
      const Texel atReference = predict(recipe, ref, e);
      for (uint32_t lane = 0; lane < 3; ++lane) {
        if (std::fabs(n[lane] - want[lane] / atReference[lane]) > kProofTolerance) {
          char text[160];
          std::snprintf(text, sizeof(text), "proof point %u, lane %u: the shader gives %.5f, the recipe %.5f", index, lane, n[lane],
                        want[lane] / atReference[lane]);
          return text;
        }
      }
      alphaMatches = alphaMatches && std::fabs(raw[3] - want[3]) <= kProofTolerance;
      ++index;
    }
    if (skipped * 5 > points.size()) {
      return "the shader cannot be evaluated at a fifth of the proof points";
    }
    // The size of the shares: the recipe's own reference must be the probe's reference.
    const Texel atReference = predict(recipe, probe.reference(), probe.environments()[0]);
    if (!close(atReference[0], 1.f, 1e-3f)) {
      return "the recipe's reference colour is not the shader's";
    }
    if (pCoverageInAlpha != nullptr) {
      *pCoverageInAlpha = alphaMatches;
    }
    return std::string();
  }

  namespace {
    // Fits `count` vertex shader values as affine maps of one of the vertex's inputs: a texture coordinate set, the
    // position or the normal. The fit is checked at further points that also move every other input.
    DxsoLayerCoordinate fitVertexValues(const DxsoShaderMath& vertexMath, const DxsoShaderMath::Constants& vertexConstants,
                                        const DxsoShaderMath::Bools& vertexBools, const uint32_t* roots, uint32_t count) {
      DxsoLayerCoordinate result;
      const DxsoShaderMath::Bools bools = vertexBools ? vertexBools : DxsoShaderMath::Bools([](uint32_t) { return false; });
      Random random;
      Registers base = {};
      for (auto& r : base) {
        for (float& x : r) {
          x = random.next();
        }
      }
      const int position = vertexMath.positionInput;
      if (position >= 0) {
        base[position] = { 3.f * random.next() - 1.5f, 3.f * random.next() - 1.5f, 3.f * random.next() - 1.5f, 1.f };
      }
      const auto run = [&](const Registers& in, float* out) {
        const auto inputs = [&](uint32_t reg, Texel& t) {
          if (reg >= 16) {
            return false;
          }
          t = in[reg];
          return true;
        };
        return vertexMath.evaluateMany(roots, count, vertexConstants, out, inputs, {}, bools);
      };
      float origin[2];
      if (!run(base, origin)) {
        result.reason = "the vertex shader's value cannot be evaluated";
        return result;
      }
      const auto tryRegister = [&](uint32_t reg, uint32_t lanes, std::array<std::array<float, 4>, 2>& rows) {
        Registers zero = base;
        for (uint32_t lane = 0; lane < lanes; ++lane) {
          zero[reg][lane] = 0.f;
        }
        float at0[2];
        if (!run(zero, at0)) {
          return false;
        }
        rows = {};
        for (uint32_t lane = 0; lane < lanes; ++lane) {
          Registers step = zero;
          step[reg][lane] = 1.f;
          float at[2];
          if (!run(step, at)) {
            return false;
          }
          for (uint32_t k = 0; k < count; ++k) {
            rows[k][lane] = at[k] - at0[k];
          }
        }
        for (uint32_t k = 0; k < count; ++k) {
          rows[k][3] = at0[k];
        }
        for (uint32_t t = 0; t < 16; ++t) {
          Registers test = base;
          for (uint32_t r = 0; r < 16; ++r) {
            // The position moves too, in a range of positions, so a value that follows it cannot pass for constant.
            if (r == uint32_t(position) && r != reg) {
              test[r] = { 3.f * random.next() - 1.5f, 3.f * random.next() - 1.5f, 3.f * random.next() - 1.5f, 1.f };
              continue;
            }
            for (uint32_t lane = 0; lane < 4; ++lane) {
              test[r][lane] = r == reg && lane < lanes ? 40.f * random.next() - 20.f : r == reg ? test[r][lane] : random.next();
            }
          }
          float at[2];
          if (!run(test, at)) {
            return false;
          }
          for (uint32_t k = 0; k < count; ++k) {
            float want = rows[k][3];
            for (uint32_t lane = 0; lane < lanes; ++lane) {
              want += rows[k][lane] * test[reg][lane];
            }
            if (std::fabs(want - at[k]) > 1e-3f * std::max(1.f, std::fabs(want))) {
              return false;
            }
          }
        }
        return true;
      };
      for (uint32_t r = 0; r < 16; ++r) {
        const int16_t s = vertexMath.inputSemantics[r];
        if (s >= 0 && (uint32_t(s) >> 4) == uint32_t(DxsoUsage::Texcoord) && tryRegister(r, 2, result.rows)) {
          result.source = DxsoLayerCoordinate::Source::Texcoord;
          result.set = uint32_t(s) & 15u;
          return result;
        }
      }
      if (position >= 0 && tryRegister(uint32_t(position), 3, result.rows)) {
        result.source = DxsoLayerCoordinate::Source::Position;
        return result;
      }
      for (uint32_t r = 0; r < 16; ++r) {
        const int16_t s = vertexMath.inputSemantics[r];
        if (s >= 0 && (uint32_t(s) >> 4) == uint32_t(DxsoUsage::Normal) && tryRegister(r, 3, result.rows)) {
          result.source = DxsoLayerCoordinate::Source::Normal;
          result.set = uint32_t(s) & 15u;
          return result;
        }
      }
      result.reason = "neither one texture coordinate set, the position nor the normal gives the value by a fixed map";
      return result;
    }

    // The vertex shader output register that feeds a pixel shader input, by semantic.
    int vertexOutputOf(const DxsoShaderMath& vertexMath, const DxsoShaderMath& pixelMath, uint32_t input) {
      const int16_t semantic = input < 16 ? pixelMath.inputSemantics[input] : int16_t(-1);
      int output = -1;
      for (uint32_t r = 0; r < 16; ++r) {
        if (semantic >= 0 && vertexMath.outputSemantics[r] == semantic) {
          output = int(r);
        }
      }
      return output;
    }

    // A vertex of random inputs: the position in a range of positions, every other input in 0 to 1.
    Registers randomVertex(const DxsoShaderMath& math, Random& random) {
      Registers in = {};
      for (auto& r : in) {
        for (float& x : r) {
          x = random.next();
        }
      }
      if (math.positionInput >= 0) {
        in[math.positionInput] = { 3.f * random.next() - 1.5f, 3.f * random.next() - 1.5f, 3.f * random.next() - 1.5f, 1.f };
      }
      return in;
    }

    using VertexValues = std::function<bool(const Registers&, std::array<double, 3>&)>;

    // Evaluates up to three vertex shader values at one vertex with the given constants. A divisor root, when set,
    // divides every value, as the capture divides the replay's position by its w.
    VertexValues vertexValues(const DxsoShaderMath& math, DxsoShaderMath::Constants constants, DxsoShaderMath::Bools bools,
                              std::vector<uint32_t> roots, int divisor = -1) {
      return [&math, constants, bools, roots, divisor](const Registers& in, std::array<double, 3>& out) {
        const auto inputs = [&in](uint32_t reg, Texel& t) {
          if (reg >= 16) {
            return false;
          }
          t = in[reg];
          return true;
        };
        std::vector<uint32_t> all = roots;
        if (divisor >= 0) {
          all.push_back(uint32_t(divisor));
        }
        float values[4] = {};
        if (!math.evaluateMany(all.data(), all.size(), constants, values, inputs, {}, bools)) {
          return false;
        }
        const double w = divisor >= 0 ? double(values[roots.size()]) : 1.0;
        if (!(std::fabs(w) > 1e-12)) {
          return false;
        }
        for (size_t i = 0; i < roots.size(); ++i) {
          out[i] = double(values[i]) / w;
          if (!std::isfinite(out[i])) {
            return false;
          }
        }
        return true;
      };
    }

    // Fits `count` values as affine functions of `basisCount` basis values over random vertices of the shader. The basis
    // is centred and scaled before the least squares, since world positions can be far from the origin. Every vertex
    // must agree with the fit within a small share of the values' size.
    bool fitOverBasis(const DxsoShaderMath& math, const VertexValues& values, uint32_t count, const VertexValues& basis,
                      uint32_t basisCount, std::array<std::array<float, 4>, 2>& rows, std::string& why) {
      constexpr uint32_t kVertices = 32;
      Random random;
      std::vector<std::array<double, 3>> xs, ys;
      for (uint32_t t = 0; t < kVertices; ++t) {
        const Registers in = randomVertex(math, random);
        std::array<double, 3> x = {}, y = {};
        if (!basis(in, x) || !values(in, y)) {
          why = "the vertex shader cannot be evaluated";
          return false;
        }
        xs.push_back(x);
        ys.push_back(y);
      }
      std::array<double, 3> mean = {}, spread = {};
      for (uint32_t j = 0; j < basisCount; ++j) {
        for (const auto& x : xs) {
          mean[j] += x[j] / kVertices;
        }
        for (const auto& x : xs) {
          spread[j] = std::max(spread[j], std::fabs(x[j] - mean[j]));
        }
        if (!(spread[j] > 1e-9 * std::max(1.0, std::fabs(mean[j])))) {
          why = "the basis does not change over the mesh's vertices";
          return false;
        }
      }
      double size = 1.0;
      for (const auto& y : ys) {
        for (uint32_t k = 0; k < count; ++k) {
          size = std::max(size, std::fabs(y[k]));
        }
      }
      rows = {};
      for (uint32_t k = 0; k < count; ++k) {
        std::vector<std::array<double, 7>> equations;
        for (uint32_t t = 0; t < kVertices; ++t) {
          std::array<double, 7> e = {};
          for (uint32_t j = 0; j < basisCount; ++j) {
            e[j] = (xs[t][j] - mean[j]) / spread[j];
          }
          e[basisCount] = 1.0;
          e[6] = ys[t][k];
          equations.push_back(e);
        }
        std::array<double, 6> c = {};
        if (!solve(equations, basisCount + 1, c)) {
          why = "the fit has no unique solution";
          return false;
        }
        double constant = c[basisCount];
        for (uint32_t j = 0; j < basisCount; ++j) {
          rows[k][j] = float(c[j] / spread[j]);
          constant -= c[j] * mean[j] / spread[j];
        }
        rows[k][3] = float(constant);
        for (uint32_t t = 0; t < kVertices; ++t) {
          double want = constant;
          for (uint32_t j = 0; j < basisCount; ++j) {
            want += c[j] / spread[j] * xs[t][j];
          }
          if (std::fabs(want - ys[t][k]) > 2e-4 * size) {
            why = "the value is not an affine map of the basis";
            return false;
          }
        }
      }
      return true;
    }

    // The world position the capture writes: the replay's clip position divided by its w.
    VertexValues worldPosition(const DxsoLayerVertex& vertex) {
      const auto& p = vertex.pMath->clipPosition;
      return vertexValues(*vertex.pMath, vertex.replayConstants, vertex.bools, { p[0], p[1], p[2] }, int(p[3]));
    }

    // A captured texture coordinate, from the replay, or an empty function when the draw captures none.
    VertexValues capturedTexcoord(const DxsoLayerVertex& vertex, int semantic, uint32_t u, uint32_t v) {
      if (semantic < 0) {
        return {};
      }
      for (uint32_t r = 0; r < 16; ++r) {
        if (vertex.pMath->outputSemantics[r] == semantic) {
          const auto& o = vertex.pMath->outputs[r];
          return vertexValues(*vertex.pMath, vertex.replayConstants, vertex.bools, { o[u & 3], o[v & 3] });
        }
      }
      return {};
    }

    // Rounds a fitted map, so that draws whose fits differ only in the last bits share one record: the coefficients to 20
    // significant bits, the constant to 1/65536. The constant of a map far from the origin keeps its float precision.
    void roundHitMap(DxsoLayerHitMap& map) {
      for (auto& row : map.rows) {
        for (uint32_t c = 0; c < 3; ++c) {
          int exponent = 0;
          const float mantissa = std::frexp(row[c], &exponent);
          row[c] = std::ldexp(std::round(std::ldexp(mantissa, 20)), exponent - 20);
        }
        row[3] = std::round(row[3] * 65536.f) / 65536.f;
      }
    }

    // Fits values over the captured texture coordinate, then over the world position, then over the second coordinate.
    DxsoLayerHitMap fitHitValues(const DxsoLayerVertex& vertex, const std::vector<uint32_t>& roots) {
      DxsoLayerHitMap result;
      const VertexValues values = vertexValues(*vertex.pMath, vertex.constants, vertex.bools, roots);
      std::string why;
      const VertexValues texcoord = capturedTexcoord(vertex, vertex.capturedSemantic, vertex.capturedU, vertex.capturedV);
      if (texcoord && fitOverBasis(*vertex.pMath, values, uint32_t(roots.size()), texcoord, 2, result.rows, why)) {
        // A texture coordinate basis has no z: its fitted rows hold u, v and the constant in columns 0, 1 and 3.
        result.basis = DxsoLayerHitMap::Basis::Texcoord;
        roundHitMap(result);
        return result;
      }
      std::string positionWhy;
      if (fitOverBasis(*vertex.pMath, values, uint32_t(roots.size()), worldPosition(vertex), 3, result.rows, positionWhy)) {
        result.basis = DxsoLayerHitMap::Basis::Position;
        roundHitMap(result);
        return result;
      }
      const VertexValues second = capturedTexcoord(vertex, vertex.secondSemantic, vertex.secondU, vertex.secondV);
      std::string secondWhy;
      if (second && fitOverBasis(*vertex.pMath, values, uint32_t(roots.size()), second, 2, result.rows, secondWhy)) {
        result.basis = DxsoLayerHitMap::Basis::SecondTexcoord;
        roundHitMap(result);
        return result;
      }
      result.rows = {};
      result.reason = "neither the captured texture coordinate (" + (texcoord ? why : std::string("none captured")) +
                      ") nor the world position (" + positionWhy + ") gives the value by a fixed map";
      return result;
    }
  }

  namespace {
    // Runs the colour of a mix by vertex weights with chosen weights and texels under random light.
    class WeightProbe {
    public:
      WeightProbe(const DxsoLayerShader& shader, uint32_t paints, Random& random) : m_paints(paints) {
        std::array<Texel, 256> constants;
        for (Texel& c : constants) {
          c = value(random);
        }
        for (uint32_t i = 0; i < 16; ++i) {
          m_inputs[i] = value(random);
          m_texels[i] = value(random);
        }
        // Normal maps of one direction, so that their mix does not change the light with the weights.
        m_other = value(random);
        const std::vector<uint32_t> roots(shader.math.color.begin(), shader.math.color.begin() + 3);
        m_evaluator = DxsoShaderEvaluator(shader.math, roots, [constants](uint32_t reg) { return constants[reg & 255u]; },
                                          [](uint32_t) { return false; }, true);
      }

      static Texel value(Random& random) {
        return { 0.05f + 0.9f * random.next(), 0.05f + 0.9f * random.next(), 0.05f + 0.9f * random.next(), 0.05f + 0.9f * random.next() };
      }

      float& input(uint32_t channel) { return m_inputs[channel / 4][channel % 4]; }
      Texel& texel(uint32_t sampler) { return m_texels[sampler]; }

      void setTexels(uint32_t samplers, const Texel& t) {
        for (const uint32_t s : bits(samplers)) {
          m_texels[s] = t;
        }
      }
      void alignOthers(uint32_t samplers) { setTexels(samplers, m_other); }

      bool colour(std::array<float, 3>& out) {
        return m_evaluator.evaluate(m_inputs, m_texels, out.data()) && std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
      }

      // The colour with all paints at one grey.
      bool grey(float level, std::array<float, 3>& out) {
        const Registers kept = m_texels;
        for (const uint32_t s : bits(m_paints)) {
          m_texels[s] = { level, level, level, kept[s][3] };
        }
        const bool evaluated = colour(out);
        m_texels = kept;
        return evaluated;
      }

    private:
      uint32_t m_paints = 0;
      Registers m_inputs = {};
      Registers m_texels = {};
      Texel m_other = {};
      DxsoShaderEvaluator m_evaluator;
    };

    bool differs(const std::array<float, 3>& a, const std::array<float, 3>& b) {
      return !close(a[0], b[0], 1e-5f) || !close(a[1], b[1], 1e-5f) || !close(a[2], b[2], 1e-5f);
    }
  }

  DxsoWeightedPaints dxsoWeightedPaintsRecipe(const DxsoLayerShader& shader) {
    DxsoWeightedPaints result;
    const auto refuse = [&](std::string reason) {
      DxsoWeightedPaints none;
      none.reason = std::move(reason);
      return none;
    };
    const uint32_t paints = shader.reach.vertexWeightedPaints;
    if (!shader.valid || paints == 0) {
      return refuse(shader.valid ? "no mix by vertex weights" : shader.reason);
    }
    if ((paints & ~shader.paintCandidates) != 0 || bitCount(paints) > kMaxWeightedPaints) {
      return refuse("a paint is light, or there are too many");
    }
    const uint32_t others = shader.read & ~paints & 0xffffu;
    // The interpolant channels the colour reads.
    std::vector<uint32_t> channels;
    for (const DxsoMathNode& n : shader.math.nodes) {
      const uint32_t channel = n.reg * 4 + n.component;
      if (n.op == Op::Input && n.reg < 16 && std::find(channels.begin(), channels.end(), channel) == channels.end()) {
        channels.push_back(channel);
      }
    }
    Random random;

    // A paint's own weight is the channel that takes that paint alone out of the colour when it is zero.
    constexpr uint32_t kTrials = 6;
    std::array<int, 16> weightOf;
    weightOf.fill(-1);
    for (const uint32_t channel : channels) {
      uint32_t reached = 0;
      uint32_t evaluated = 0;
      for (uint32_t trial = 0; trial < kTrials; ++trial) {
        WeightProbe probe(shader, paints, random);
        probe.input(channel) = 0.f;
        std::array<float, 3> before;
        if (!probe.colour(before)) {
          continue;
        }
        ++evaluated;
        for (const uint32_t paint : bits(paints)) {
          const Texel kept = probe.texel(paint);
          probe.texel(paint) = { 1.f - kept[0], 1.f - kept[1], 1.f - kept[2], kept[3] };
          std::array<float, 3> after;
          if (!probe.colour(after) || differs(before, after)) {
            reached |= 1u << paint;
          }
          probe.texel(paint) = kept;
        }
      }
      const uint32_t gone = paints & ~reached;
      if (evaluated != 0 && bitCount(gone) == 1) {
        const uint32_t paint = bits(gone)[0];
        if (weightOf[paint] >= 0) {
          return refuse("a paint has two weights");
        }
        weightOf[paint] = int(channel);
      }
    }

    std::vector<uint32_t> weights;
    for (const uint32_t paint : bits(paints)) {
      if (weightOf[paint] < 0) {
        return refuse("a paint has no weight of its own");
      }
      const uint32_t channel = uint32_t(weightOf[paint]);
      const int semantic = shader.math.inputSemantics[channel / 4];
      uint32_t source = 0;
      while (source < result.sourceCount && result.sources[source] != semantic) {
        ++source;
      }
      if (semantic < 0 || source >= result.sources.size()) {
        return refuse("the weights come from more than two interpolants");
      }
      result.sources[source] = semantic;
      result.sourceCount = std::max(result.sourceCount, source + 1);
      result.paints[result.count++] = { paint, 0, source, channel % 4 };
      weights.push_back(channel);
    }

    // The proof: with the same light, any weights that add up to one give the light times their sum of the paints.
    uint32_t proven = 0;
    for (uint32_t trial = 0; trial < 64 && proven < 24; ++trial) {
      WeightProbe probe(shader, paints, random);
      probe.alignOthers(others);
      std::array<float, 3> light = {};
      bool usable = true;
      for (uint32_t mix = 0; mix < 3 && usable; ++mix) {
        float sum = 0.f;
        std::vector<float> share(weights.size());
        for (float& w : share) {
          w = random.next() < 0.3f ? 0.f : 0.05f + random.next();
          sum += w;
        }
        if (sum == 0.f) {
          share[0] = sum = 1.f;
        }
        Texel want = {};
        for (size_t i = 0; i < weights.size(); ++i) {
          probe.input(weights[i]) = share[i] / sum;
          const Texel texel = WeightProbe::value(random);
          probe.texel(result.paints[i].sampler) = texel;
          for (uint32_t lane = 0; lane < 3; ++lane) {
            want[lane] += share[i] / sum * texel[lane];
          }
        }
        std::array<float, 3> black, white, got;
        usable = probe.grey(0.f, black) && probe.grey(1.f, white) && probe.colour(got);
        for (uint32_t lane = 0; lane < 3 && usable; ++lane) {
          const float own = white[lane] - black[lane];
          if (mix == 0) {
            light[lane] = own;
            // A light turned away from the surface leaves nothing to compare.
            usable = std::fabs(own) > 1e-3f;
          } else if (!close(own, light[lane], kProbeTolerance)) {
            return refuse("the light changes with the weights");
          }
          if (usable && std::fabs((got[lane] - black[lane]) - own * want[lane]) > kProbeTolerance * std::max(1.f, std::fabs(own))) {
            return refuse("the colour is not the sum of the weighted paints");
          }
        }
      }
      proven += usable ? 1 : 0;
    }
    if (proven < 24) {
      return refuse("the colour cannot be evaluated");
    }

    // Where the paint is read decides what else can lie on it.
    const auto coordinate = [&](uint32_t sampler) {
      const DxsoMathNode* read = textureRead(shader.math, sampler);
      const DxsoMathNode* u = read != nullptr ? &shader.math.nodes[read->args[0]] : nullptr;
      const DxsoMathNode* v = read != nullptr ? &shader.math.nodes[read->args[1]] : nullptr;
      return u != nullptr && u->op == Op::Input && v->op == Op::Input
        ? int((u->reg * 4 + u->component) << 8 | (v->reg * 4 + v->component)) : -1;
    };
    const int first = coordinate(result.paints[0].sampler);
    for (uint32_t i = 0; i < result.count; ++i) {
      if (first < 0 || coordinate(result.paints[i].sampler) != first) {
        return refuse("the paints are read at different coordinates");
      }
    }
    // A companion changes the colour where its paint has all the weight, and nowhere else.
    for (const uint32_t other : bits(others & shader.twoD)) {
      if (coordinate(other) != first) {
        continue;
      }
      uint32_t acts = 0;
      for (uint32_t i = 0; i < result.count; ++i) {
        for (uint32_t trial = 0; trial < 2 * kTrials; ++trial) {
          WeightProbe probe(shader, paints, random);
          for (size_t j = 0; j < weights.size(); ++j) {
            probe.input(weights[j]) = j == i ? 1.f : 0.f;
          }
          std::array<float, 3> before, after;
          const bool evaluated = probe.colour(before);
          probe.texel(other) = WeightProbe::value(random);
          if (evaluated && probe.colour(after) && differs(before, after)) {
            acts |= 1u << i;
          }
        }
      }
      if (bitCount(acts) == 1) {
        result.paints[bits(acts)[0]].companions |= 1u << other;
      }
    }
    result.valid = true;
    return result;
  }

  DxsoLayerCoordinate dxsoLayerCoordinate(const DxsoShaderMath& vertexMath, const DxsoShaderMath::Constants& vertexConstants,
                                          const DxsoShaderMath::Bools& vertexBools, const DxsoShaderMath& pixelMath, uint32_t sampler) {
    DxsoLayerCoordinate result;
    const DxsoMathNode* read = textureRead(pixelMath, sampler);
    if (read == nullptr) {
      result.reason = "the pixel shader's read is not found";
      return result;
    }
    const DxsoMathNode& u = pixelMath.nodes[read->args[0]];
    const DxsoMathNode& v = pixelMath.nodes[read->args[1]];
    if (u.op != Op::Input || v.op != Op::Input || u.reg != v.reg || u.reg >= 16) {
      result.reason = "the pixel shader computes the coordinate";
      return result;
    }
    const int output = vertexOutputOf(vertexMath, pixelMath, u.reg);
    if (output < 0) {
      result.reason = "no vertex shader output has the coordinate's semantic";
      return result;
    }
    const uint32_t roots[2] = { vertexMath.outputs[output][u.component], vertexMath.outputs[output][v.component] };
    return fitVertexValues(vertexMath, vertexConstants, vertexBools, roots, 2);
  }

  DxsoLayerCoordinate dxsoLayerInputSource(const DxsoShaderMath& vertexMath, const DxsoShaderMath::Constants& vertexConstants,
                                           const DxsoShaderMath::Bools& vertexBools, const DxsoShaderMath& pixelMath, uint32_t input) {
    DxsoLayerCoordinate result;
    const int output = vertexOutputOf(vertexMath, pixelMath, input / 4);
    if (output < 0) {
      result.reason = "no vertex shader output has the input's semantic";
      return result;
    }
    const uint32_t root = vertexMath.outputs[output][input % 4];
    return fitVertexValues(vertexMath, vertexConstants, vertexBools, &root, 1);
  }

  DxsoLayerHitMap dxsoLayerHitCoordinate(const DxsoLayerVertex& vertex, const DxsoShaderMath& pixelMath, uint32_t sampler) {
    DxsoLayerHitMap result;
    if (vertex.pMath == nullptr || vertex.pMath->clipPosition[3] == 0) {
      result.reason = "the vertex shader's position cannot be followed";
      return result;
    }
    const DxsoMathNode* read = textureRead(pixelMath, sampler);
    if (read == nullptr) {
      result.reason = "the pixel shader's read is not found";
      return result;
    }
    const DxsoMathNode& u = pixelMath.nodes[read->args[0]];
    const DxsoMathNode& v = pixelMath.nodes[read->args[1]];
    if (u.op != Op::Input || v.op != Op::Input || u.reg != v.reg || u.reg >= 16) {
      result.reason = "the pixel shader computes the coordinate";
      return result;
    }
    const int output = vertexOutputOf(*vertex.pMath, pixelMath, u.reg);
    if (output < 0) {
      result.reason = "no vertex shader output has the coordinate's semantic";
      return result;
    }
    const auto& o = vertex.pMath->outputs[output];
    return fitHitValues(vertex, { o[u.component], o[v.component] });
  }

  bool dxsoLayerSecondCoordinate(DxsoLayerVertex& vertex, const DxsoShaderMath& pixelMath, uint32_t sampler) {
    const DxsoMathNode* read = vertex.pMath != nullptr ? textureRead(pixelMath, sampler) : nullptr;
    if (read == nullptr) {
      return false;
    }
    const DxsoMathNode& u = pixelMath.nodes[read->args[0]];
    const DxsoMathNode& v = pixelMath.nodes[read->args[1]];
    if (u.op != Op::Input || v.op != Op::Input || u.reg != v.reg || u.reg >= 16) {
      return false;
    }
    const int output = vertexOutputOf(*vertex.pMath, pixelMath, u.reg);
    if (output < 0 || DxsoUsage(vertex.pMath->outputSemantics[output] >> 4) != DxsoUsage::Texcoord) {
      return false;
    }
    vertex.secondSemantic = vertex.pMath->outputSemantics[output];
    vertex.secondU = u.component;
    vertex.secondV = v.component;
    return true;
  }

  DxsoNormalStorage dxsoNormalStorage(uint32_t declType) {
    switch (declType) {
      case 4:  // D3DDECLTYPE_D3DCOLOR
      case 8:  // D3DDECLTYPE_UBYTE4N
      case 11: // D3DDECLTYPE_USHORT2N
      case 12: // D3DDECLTYPE_USHORT4N
        return { 0.5f, 0.5f };
      case 5:  // D3DDECLTYPE_UBYTE4, 0 to 255
        return { 127.5f, 127.5f };
      case 13: // D3DDECLTYPE_UDEC3, 0 to 1023
        return { 511.5f, 511.5f };
      case 6:  // D3DDECLTYPE_SHORT2, not normalized
      case 7:  // D3DDECLTYPE_SHORT4
        return { 32767.f, 0.f };
      default: // Floats and the normalized formats with a sign.
        return { 1.f, 0.f };
    }
  }

  DxsoLayerHitMap dxsoLayerHitGain(const DxsoLayerVertex& vertex, const DxsoShaderMath& pixelMath, uint32_t input) {
    DxsoLayerHitMap result;
    if (vertex.pMath == nullptr || vertex.pMath->clipPosition[3] == 0) {
      result.reason = "the vertex shader's position cannot be followed";
      return result;
    }
    const int output = vertexOutputOf(*vertex.pMath, pixelMath, input / 4);
    if (output < 0) {
      result.reason = "no vertex shader output has the input's semantic";
      return result;
    }
    const uint32_t root = vertex.pMath->outputs[output][input % 4];
    result = fitHitValues(vertex, { root });
    if (result.basis != DxsoLayerHitMap::Basis::None) {
      return result;
    }
    // A value of the mesh's own normal follows the world normal through the placement. The normal turns with the inverse
    // transpose of the placement, so g = r . n + c becomes ((W r) / s) . n_world + c, with s the placement's scale.
    // The vertex holds a x n + b (dxsoNormalStorage), so the fit over the vertex's numbers, g = q . (a x n + b) + c, gives
    // r = a x q and adds b x (q.x + q.y + q.z) to c.
    const DxsoLayerCoordinate own = fitVertexValues(*vertex.pMath, vertex.constants, vertex.bools, &root, 1);
    if (own.source != DxsoLayerCoordinate::Source::Normal || vertex.pMath->positionInput < 0) {
      result.reason += "; the mesh's normal does not give it either";
      return result;
    }
    const uint32_t position = uint32_t(vertex.pMath->positionInput);
    const VertexValues inputPosition = [position](const Registers& in, std::array<double, 3>& out) {
      out = { in[position][0], in[position][1], in[position][2] };
      return true;
    };
    std::array<std::array<float, 4>, 2> placementRows = {};
    std::array<std::array<float, 4>, 3> placement = {};
    std::string why;
    for (uint32_t axis = 0; axis < 3; ++axis) {
      const auto& p = vertex.pMath->clipPosition;
      const VertexValues world = vertexValues(*vertex.pMath, vertex.replayConstants, vertex.bools, { p[axis] }, int(p[3]));
      if (!fitOverBasis(*vertex.pMath, world, 1, inputPosition, 3, placementRows, why)) {
        result.reason += "; the world position is not an affine map of the mesh's position (" + why + ")";
        return result;
      }
      placement[axis] = placementRows[0];
    }
    const auto& w = placement;
    const double det = double(w[0][0]) * (double(w[1][1]) * w[2][2] - double(w[1][2]) * w[2][1]) -
                       double(w[0][1]) * (double(w[1][0]) * w[2][2] - double(w[1][2]) * w[2][0]) +
                       double(w[0][2]) * (double(w[1][0]) * w[2][1] - double(w[1][1]) * w[2][0]);
    const double scale = std::cbrt(std::fabs(det));
    if (!(scale > 1e-12)) {
      result.reason += "; the placement is flat";
      return result;
    }
    const DxsoNormalStorage storage = vertex.normalStorage ? vertex.normalStorage(own.set) : DxsoNormalStorage();
    result.rows = {};
    for (uint32_t axis = 0; axis < 3; ++axis) {
      double sum = 0.0;
      for (uint32_t j = 0; j < 3; ++j) {
        sum += double(w[axis][j]) * own.rows[0][j];
      }
      result.rows[0][axis] = float(sum * storage.scale / scale);
    }
    result.rows[0][3] = float(own.rows[0][3] + storage.bias * (double(own.rows[0][0]) + own.rows[0][1] + own.rows[0][2]));
    result.basis = DxsoLayerHitMap::Basis::Normal;
    result.reason.clear();
    roundHitMap(result);
    return result;
  }

  uint64_t dxsoLayerStateKey(uint32_t targets, uint32_t lightStages, uint32_t srgbStages, bool srgbWrite) {
    return uint64_t(targets & 0xFFFFu) | (uint64_t(lightStages & 0xFFFFu) << 16) | (uint64_t(srgbStages & 0xFFFFu) << 32) |
           (uint64_t(srgbWrite ? 1u : 0u) << 48);
  }

  bool dxsoSameLayerRecipe(const DxsoLayerRecipe& a, const DxsoLayerRecipe& b) {
    if (a.valid != b.valid || !a.valid) {
      return a.valid == b.valid;
    }
    if (a.mix != b.mix || a.layerCount != b.layerCount || a.mask != b.mask || a.detail != b.detail || a.cutout != b.cutout ||
        a.detailChannel != b.detailChannel || a.detailForm.gainInput != b.detailForm.gainInput) {
      return false;
    }
    for (uint32_t i = 0; i < a.layerCount; ++i) {
      const DxsoLayerShare& x = a.shares[i];
      const DxsoLayerShare& y = b.shares[i];
      bool same = a.paints[i] == b.paints[i] && close(x.alpha, y.alpha, 1e-3f) && close(x.bias, y.bias, 1e-3f);
      for (uint32_t c = 0; c < 4; ++c) {
        same = same && close(x.mask[c], y.mask[c], 1e-3f);
      }
      if (!same) {
        return false;
      }
    }
    const DxsoLayerDetail& x = a.detailForm;
    const DxsoLayerDetail& y = b.detailForm;
    return a.detail < 0 || (close(x.scale, y.scale, 1e-3f) && close(x.offset, y.offset, 1e-3f) &&
                            close(x.scaleByInput, y.scaleByInput, 1e-3f) && close(x.offsetByInput, y.offsetByInput, 1e-3f));
  }

  bool dxsoSameLayerHitMap(const DxsoLayerHitMap& a, const DxsoLayerHitMap& b) {
    if (a.basis != b.basis) {
      return false;
    }
    for (uint32_t row = 0; row < 2; ++row) {
      for (uint32_t c = 0; c < 4; ++c) {
        if (!close(a.rows[row][c], b.rows[row][c], 1e-3f)) {
          return false;
        }
      }
    }
    return true;
  }

  DxsoLayerKeyConstants dxsoLayerKeyConstants(const DxsoLayerShader& shader, uint32_t varied, uint32_t gainInputs) {
    DxsoLayerKeyConstants result;
    const std::vector<DxsoMathNode>& nodes = shader.math.nodes;
    for (const DxsoMathNode& n : nodes) {
      if (n.op == Op::Relative) {
        result.all = true;
        return result;
      }
    }
    // What each node reads: bit 0 a varied texel or a gain interpolant, bit 1 another interpolant or texel. A texture
    // read's coordinates do not count, as the derivation sets the texels themselves.
    constexpr uint8_t kVaried = 1;
    constexpr uint8_t kOther = 2;
    std::vector<int8_t> reads(nodes.size(), -1);
    std::function<uint8_t(uint32_t)> readsOf = [&](uint32_t id) -> uint8_t {
      if (!id || id >= nodes.size()) {
        return 0;
      }
      if (reads[id] >= 0) {
        return uint8_t(reads[id]);
      }
      const DxsoMathNode& n = nodes[id];
      uint8_t r = 0;
      if (n.op == Op::Texture) {
        r = n.reg < 32 && ((varied >> n.reg) & 1) ? kVaried : kOther;
      } else if (n.op == Op::Input) {
        r = n.reg < 32 && ((gainInputs >> n.reg) & 1) ? kVaried : kOther;
      } else {
        for (int i = 0; i < arguments(n.op); ++i) {
          r |= readsOf(n.args[i]);
        }
      }
      reads[id] = int8_t(r);
      return r;
    };
    // A node that reads a varied value passes it on. Of its other arguments, one that reads an interpolant or a light
    // texel and meets it in a sum or a product is light, camera or fog, as the derivation divides the light out and
    // takes the added part away. Every constant of any other argument counts.
    std::vector<uint8_t> walked(nodes.size(), 0);
    std::vector<bool> kept(4 * 256, false);
    std::function<void(uint32_t, bool)> walk = [&](uint32_t id, bool every) {
      if (!id || id >= nodes.size() || walked[id] >= (every ? 2 : 1)) {
        return;
      }
      walked[id] = every ? 2 : 1;
      const DxsoMathNode& n = nodes[id];
      if (n.op == Op::Constant) {
        if (n.reg < 256) {
          kept[n.reg * 4 + (n.component & 3)] = true;
        }
        return;
      }
      for (int i = 0; i < arguments(n.op); ++i) {
        const uint32_t a = n.args[i];
        const uint8_t r = readsOf(a);
        if (every || (r & kVaried)) {
          walk(a, every);
        } else if (!((r & kOther) && (n.op == Op::Add || n.op == Op::Mul))) {
          walk(a, true);
        }
      }
    };
    for (const uint32_t root : shader.math.color) {
      const uint8_t r = readsOf(root);
      if (r & kVaried) {
        walk(root, false);
      } else if (!(r & kOther)) {
        walk(root, true);
      }
    }
    for (uint32_t c = 0; c < kept.size(); ++c) {
      if (kept[c]) {
        result.components.push_back(c);
      }
    }
    return result;
  }

  void DxsoLayerKeyFamily::start(const DxsoLayerShader& shader, uint32_t targets, uint32_t lightStages) {
    // The derivation's paints and other inputs (dxsoLayerRecipe, step 2).
    const uint32_t lights = shader.structuralLights | targets | lightStages;
    const uint32_t paints = shader.paintCandidates & ~lights;
    varied = paints | (shader.read & ~paints & ~lights & ~shader.cut);
    gains = 0;
    learned = false;
    constants = dxsoLayerKeyConstants(shader, varied, gains);
  }

  bool DxsoLayerKeyFamily::learn(const DxsoLayerShader& shader, const DxsoLayerRecipe& recipe) {
    if (!recipe.valid) {
      return false;
    }
    uint32_t samplers = 0;
    for (uint32_t i = 0; i < recipe.layerCount; ++i) {
      samplers |= 1u << recipe.paints[i];
    }
    samplers |= recipe.mask >= 0 ? 1u << recipe.mask : 0u;
    samplers |= recipe.detail >= 0 ? 1u << recipe.detail : 0u;
    const uint32_t gainInput = recipe.detail >= 0 && recipe.detailForm.gainInput >= 0 ? 1u << (recipe.detailForm.gainInput / 4) : 0u;
    const uint32_t newVaried = learned ? varied | samplers : samplers;
    const uint32_t newGains = gains | gainInput;
    const bool first = !learned;
    learned = true;
    if (!first && newVaried == varied && newGains == gains) {
      return false;
    }
    varied = newVaried;
    gains = newGains;
    DxsoLayerKeyConstants next = dxsoLayerKeyConstants(shader, varied, gains);
    const bool changed = next.all != constants.all || next.components != constants.components;
    constants = std::move(next);
    if (changed) {
      known.clear();
      tried.clear();
    }
    return changed;
  }

  bool DxsoLayerKeyFamily::settle(const DxsoLayerRecipe& recipe, const DxsoShaderMath::Constants& values, const Derive& derive) {
    constexpr size_t kKnown = 32;
    constexpr size_t kTried = 16;
    if (constants.all || constants.components.empty()) {
      return false;
    }
    const auto sameOutcome = [](const DxsoLayerRecipe& a, const DxsoLayerRecipe& b) {
      return a.valid == b.valid && (!a.valid || dxsoSameLayerRecipe(a, b));
    };
    const std::vector<uint32_t>& components = constants.components;
    std::vector<float> now;
    now.reserve(components.size());
    for (const uint32_t c : components) {
      now.push_back(values(c / 4)[c % 4]);
    }
    // The components that differ from the nearest earlier draw of the same outcome.
    std::vector<uint32_t> moved;
    bool found = false;
    for (const Known& other : known) {
      if (!sameOutcome(other.recipe, recipe)) {
        continue;
      }
      std::vector<uint32_t> differs;
      for (size_t i = 0; i < components.size(); ++i) {
        if (std::memcmp(&other.values[i], &now[i], sizeof(float)) != 0 && !std::binary_search(coarse.begin(), coarse.end(), components[i])) {
          differs.push_back(components[i]);
        }
      }
      if (!differs.empty() && (!found || differs.size() < moved.size())) {
        moved = std::move(differs);
        found = true;
      }
    }
    Known entry { std::move(now), recipe };
    if (known.size() < kKnown) {
      known.push_back(std::move(entry));
    } else {
      known[nextKnown++ % kKnown] = std::move(entry);
    }
    if (!found || tried.size() >= kTried || std::find(tried.begin(), tried.end(), moved) != tried.end()) {
      return false;
    }
    tried.push_back(moved);
    for (const float direction : { 1.f, -1.f }) {
      const auto shifted = [&](uint32_t reg) {
        std::array<float, 4> value = values(reg);
        for (uint32_t c = 0; c < 4; ++c) {
          if (std::binary_search(moved.begin(), moved.end(), reg * 4 + c)) {
            value[c] += direction * (0.1f + 0.3f * std::fabs(value[c]));
          }
        }
        return value;
      };
      if (!sameOutcome(derive(shifted), recipe)) {
        return false;
      }
    }
    coarse.insert(coarse.end(), moved.begin(), moved.end());
    std::sort(coarse.begin(), coarse.end());
    return true;
  }

  uint64_t DxsoLayerKeyFamily::key(uint64_t seed, const DxsoShaderMath::Constants& values, uint32_t constantCount) const {
    // FNV-1a over the bits of each value.
    uint64_t h = seed ^ 0xcbf29ce484222325ull;
    const auto mix = [&h](float v, bool inSteps = false) {
      uint32_t bits;
      std::memcpy(&bits, &v, sizeof(bits));
      if (inSteps) {
        // The sign, the power of two and its half: 0.5 to 0.75, 0.75 to 1, 1 to 1.5. Small values are one step.
        constexpr float kSmall = 1.f / 16.f;
        bits = std::fabs(v) < kSmall ? 0u : bits >> 22;
      }
      for (uint32_t b = 0; b < 4; ++b) {
        h = (h ^ ((bits >> (8 * b)) & 0xffu)) * 0x100000001b3ull;
      }
    };
    if (constants.all) {
      for (uint32_t reg = 0; reg < constantCount; ++reg) {
        for (const float v : values(reg)) {
          mix(v);
        }
      }
      return h;
    }
    for (const uint32_t c : constants.components) {
      mix(values(c / 4)[c % 4], std::binary_search(coarse.begin(), coarse.end(), c));
    }
    return h;
  }

  uint32_t dxsoLayerMapInputs(const DxsoLayerShader& shader, const DxsoLayerRecipe& recipe) {
    uint32_t inputs = 0;
    const auto coordinate = [&](int sampler) {
      const DxsoMathNode* read = sampler >= 0 ? textureRead(shader.math, uint32_t(sampler)) : nullptr;
      if (read == nullptr) {
        return;
      }
      for (const uint32_t arg : { read->args[0], read->args[1] }) {
        const DxsoMathNode& n = shader.math.nodes[arg];
        inputs |= n.op == Op::Input && n.reg < 16 ? 1u << n.reg : 0u;
      }
    };
    for (uint32_t i = 0; i < recipe.layerCount; ++i) {
      coordinate(int(recipe.paints[i]));
    }
    coordinate(recipe.mask);
    coordinate(recipe.detail);
    if (recipe.detail >= 0 && recipe.detailForm.gainInput >= 0) {
      inputs |= 1u << ((recipe.detailForm.gainInput / 4) & 15);
    }
    return inputs;
  }

  bool dxsoLayerMapConstants(const DxsoOutputConstants& outputs, const DxsoShaderMath& pixelMath, uint32_t mapInputs,
                             int capturedTexcoord, int secondTexcoord, DxsoKeptConstants& kept) {
    kept = {};
    if (!outputs.valid) {
      return false;
    }
    outputs.addOutput(DxsoUsage::Position, 0, kept);
    for (const int texcoord : { capturedTexcoord, secondTexcoord }) {
      if (texcoord >= 0) {
        outputs.addOutput(DxsoUsage::Texcoord, uint32_t(texcoord), kept);
      }
    }
    for (uint32_t reg : bits(mapInputs & 0xffffu)) {
      const int16_t semantic = pixelMath.inputSemantics[reg];
      if (semantic >= 0) {
        outputs.addOutput(DxsoUsage(semantic >> 4), uint32_t(semantic & 15), kept);
      }
    }
    return true;
  }
}
