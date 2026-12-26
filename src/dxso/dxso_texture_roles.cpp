#include "dxso_texture_roles.h"

#include <algorithm>
#include <functional>
#include <utility>

namespace dxvk {
  namespace {
    using Op = DxsoMathOp;
    using Vector = std::array<uint32_t, 3>;

    constexpr uint32_t kAll = ~0u;
    // A power below this widens or narrows a diffuse light. A highlight's power is higher.
    constexpr float kHighlightPower = 4.f;

    bool single(uint32_t mask) {
      return mask != 0 && (mask & (mask - 1)) == 0;
    }

    uint32_t lowestBit(uint32_t mask) {
      uint32_t bit = 0;
      while (!((mask >> bit) & 1)) {
        ++bit;
      }
      return bit;
    }

    uint32_t operands(Op op) {
      switch (op) {
      case Op::Unknown: case Op::Literal: case Op::Constant: case Op::Input: case Op::Texture: return 0;
      case Op::Add: case Op::Mul: case Op::Min: case Op::Max: case Op::Pow: case Op::Switch: return 2;
      case Op::Select: return 3;
      default: return 1;
      }
    }

    // What is known of one value of the expression. The masks hold one bit per sampler, for the texel's red, green and
    // blue. A light here is a diffuse light: how much a surface receives, before its colour multiplies it.
    struct Facts {
      // The value is 0 whatever the draw holds.
      bool isZero = false;
      // Samplers that make the value 0 when their texel is 0, and the same for the value without its highlights.
      uint32_t zero = 0;
      uint32_t zeroBesideHighlights = 0;
      // Whether a light is in the value, the samplers that multiply every light in it, and those that multiply any.
      bool lit = false;
      uint32_t everyLight = kAll;
      uint32_t anyLight = 0;
      // Samplers that multiply every texture read in it, itself included, outside highlights.
      uint32_t everyTexture = kAll;
      // The value is a highlight and nothing else, or the logarithm of a light.
      bool highlight = false;
      bool lightLog = false;
      // Samplers read in it outside highlights and inside them.
      uint32_t outside = 0;
      uint32_t inside = 0;
      // The channels read outside highlights, three bits per sampler.
      uint64_t channels = 0;
    };

    Facts zeroFacts() {
      Facts facts;
      facts.isZero = true;
      facts.zero = facts.zeroBesideHighlights = kAll;
      return facts;
    }

    class Reader {
    public:
      Reader(const DxsoLayerShader& shader, const DxsoTextureState& state)
        : m_shader(shader), m_math(shader.math), m_state(state)
        , m_notPaint(shader.projected | shader.volume | state.screen)
        , m_facts(shader.math.nodes.size()), m_known(shader.math.nodes.size(), false), m_dots(shader.math.nodes.size(), Dot::Other) {
        findNormals();
      }

      DxsoTextureRoles read() {
        if (!m_math.supported || !m_shader.reach.valid) {
          return unknown(DxsoTextureRule::NotFollowed);
        }
        std::array<Facts, 3> lanes;
        bool lit = true;
        uint32_t everyLight = kAll, anyLight = 0, everyTexture = kAll, zero = kAll, outside = 0, inside = 0;
        for (uint32_t lane = 0; lane < 3; ++lane) {
          const Facts& facts = lanes[lane] = visit(m_math.color[lane]);
          lit &= facts.lit;
          everyLight &= facts.everyLight;
          anyLight |= facts.anyLight;
          everyTexture &= facts.everyTexture;
          zero &= facts.zero;
          outside |= facts.outside;
          inside |= facts.inside;
        }
        const uint32_t bound = m_shader.read & ~m_state.empty & ~m_shader.cube;
        outside &= bound;
        inside &= bound;
        m_shaped = m_shader.reach.scaledColours & inside;
        // The textures whose red, green and blue reach the colour's red, green and blue: only these can be its paint.
        const uint32_t paints = m_shader.reach.scaledColours & outside;
        for (uint32_t sampler = 0; sampler < 16; ++sampler) {
          for (const Facts& facts : lanes) {
            const uint32_t channels = uint32_t(facts.channels >> (3 * sampler)) & 7u;
            m_grey |= channels != 0 && !single(channels) ? 1u << sampler : 0u;
          }
        }
        m_grey &= ~m_shader.reach.scaledColours;

        if (m_state.multiply && outside != 0) {
          return lit && (anyLight & paints) == 0 ? none(DxsoTextureRule::OnlyLightMultiplied) : unknown(DxsoTextureRule::MultipliedDraw);
        }
        if (lit) {
          const uint32_t common = paints & everyLight;
          if (single(common)) {
            return (common & everyTexture) != 0 ? texture(common, DxsoTextureRule::MultipliesLights, false) : unknown(DxsoTextureRule::OtherTexture);
          }
          if (common != 0) {
            return unknown(DxsoTextureRule::SeveralMultiplyLights);
          }
          return outside == 0 ? none(DxsoTextureRule::OnlyLight) : unknown(DxsoTextureRule::NoCommonTexture);
        }
        if (outside == 0) {
          return inside == 0 ? none(DxsoTextureRule::NoTexture)
               : single(m_shaped) && (zero & m_shaped) != 0 ? texture(m_shaped, DxsoTextureRule::MultipliesColour, true)
               : unknown(DxsoTextureRule::OnlyHighlights);
        }
        if (paints == 0) {
          return unknown(DxsoTextureRule::OnlyChannels);
        }
        if (!single(paints)) {
          return unknown(DxsoTextureRule::SeveralTextures);
        }
        if ((paints & everyTexture) == 0) {
          return unknown(DxsoTextureRule::OtherTexture);
        }
        for (const uint32_t root : { m_math.color[0], m_math.color[1], m_math.color[2] }) {
          if ((visit(behindFades(root, paints)).zero & paints) == 0) {
            return unknown(DxsoTextureRule::AddedColour);
          }
        }
        return texture(paints, DxsoTextureRule::MultipliesColour, false);
      }

    private:
      // What a sum of products of two vectors is. A mirrored direction in it makes it a highlight.
      enum class Dot : uint8_t { Other, Light, Highlight };

      const DxsoLayerShader& m_shader;
      const DxsoShaderMath& m_math;
      const DxsoTextureState m_state;
      // Samplers whose texture is no paint of the surface: read by the screen's coordinates, volumes and this frame's targets.
      const uint32_t m_notPaint;
      std::vector<Facts> m_facts;
      std::vector<bool> m_known;
      std::vector<Dot> m_dots;
      // The vectors known to be a surface's normal.
      std::vector<Vector> m_normals;
      // Samplers read at a coordinate the shader works out from light or textures, and those that reach a channel as a grey.
      uint32_t m_madeCoordinate = 0;
      uint32_t m_grey = 0;
      // The possible paints that shape a highlight, and the exponents of highlights that constants give.
      uint32_t m_shaped = 0;
      std::vector<uint32_t> m_powers;

      const DxsoMathNode& node(uint32_t id) const {
        return m_math.nodes[id];
      }

      static DxsoTextureRoles unknown(DxsoTextureRule rule) {
        DxsoTextureRoles roles;
        roles.rule = rule;
        return roles;
      }

      static DxsoTextureRoles none(DxsoTextureRule rule) {
        DxsoTextureRoles roles;
        roles.answer = DxsoTextureRoles::Answer::None;
        roles.rule = rule;
        return roles;
      }

      DxsoTextureRoles texture(uint32_t paint, DxsoTextureRule rule, bool insideHighlights) {
        if (m_state.multiply) {
          return unknown(DxsoTextureRule::MultipliedDraw);
        }
        if (m_grey != 0) {
          return unknown(DxsoTextureRule::GreyTexture);
        }
        if ((paint & (m_notPaint | m_state.data | ~m_shader.twoD)) != 0) {
          return unknown(DxsoTextureRule::NotSurfaceTexture);
        }
        if ((paint & m_madeCoordinate) != 0) {
          return unknown(DxsoTextureRule::MadeCoordinate);
        }
        DxsoTextureRoles roles;
        roles.answer = DxsoTextureRoles::Answer::Texture;
        roles.rule = rule;
        roles.sampler = lowestBit(paint);
        for (uint32_t lane = 0; lane < 3; ++lane) {
          roles.factors[lane] = factors(m_math.color[lane], paint, insideHighlights);
        }
        if ((m_shaped & ~paint) != 0) {
          roles.powers = m_powers;
        }
        return roles;
      }

      // ---- Vectors ----

      // A vector's part without its scale: 2 n, -n and n / |n| have the parts of n.
      uint32_t part(uint32_t id) const {
        while (true) {
          const DxsoMathNode& n = node(id);
          const auto scales = [&](uint32_t arg) { return node(arg).op == Op::Rsq || node(arg).op == Op::Literal; };
          if (n.op == Op::Neg || (n.op == Op::Add && n.args[0] == n.args[1])) {
            id = n.args[0];
          } else if (n.op == Op::Mul && (scales(n.args[0]) || scales(n.args[1]))) {
            id = n.args[scales(n.args[0]) ? 1 : 0];
          } else {
            return id;
          }
        }
      }

      bool uniform(const Vector& v) const {
        return node(v[0]).uniform && node(v[1]).uniform && node(v[2]).uniform;
      }

      // The interpolants (bits 0 to 15) and textures (bits 16 to 31) a value is made of. Texture coordinates do not count.
      uint32_t reads(uint32_t root) const {
        std::vector<bool> seen(m_math.nodes.size(), false);
        std::vector<uint32_t> open = { root };
        uint32_t found = 0;
        while (!open.empty()) {
          const uint32_t id = open.back();
          open.pop_back();
          if (id == 0 || seen[id]) {
            continue;
          }
          seen[id] = true;
          const DxsoMathNode& n = node(id);
          found |= n.op == Op::Input ? 1u << n.reg : n.op == Op::Texture ? 0x10000u << n.reg : 0u;
          open.insert(open.end(), n.args.begin(), n.args.begin() + operands(n.op));
        }
        return found;
      }

      // A value's factors, with every product on the way as well. x + x counts as 2 x.
      std::vector<uint32_t> products(uint32_t root) const {
        std::vector<uint32_t> found = { root };
        for (size_t i = 0; i < found.size() && found.size() < 64; ++i) {
          const DxsoMathNode& n = node(found[i]);
          if (n.op == Op::Neg || (n.op == Op::Add && n.args[0] == n.args[1])) {
            found.push_back(n.args[0]);
          } else if (n.op == Op::Mul) {
            found.push_back(n.args[0]);
            found.push_back(n.args[1]);
          }
        }
        return found;
      }

      // The normal n of a mirrored direction's part, v - 2 n (n . v): a sum of two, one of them a part of n times the
      // dot product n is in.
      const Vector* mirrorNormal(uint32_t id) const {
        const DxsoMathNode& sum = node(part(id));
        if (sum.op != Op::Add) {
          return nullptr;
        }
        for (const uint32_t side : { part(sum.args[0]), part(sum.args[1]) }) {
          if (node(side).op != Op::Mul) {
            continue;
          }
          const std::vector<uint32_t> found = products(side);
          for (const DxsoMathDot& dot : m_math.dots) {
            if (dot.a == dot.b || std::find(found.begin(), found.end(), dot.result) == found.end()) {
              continue;
            }
            for (const uint32_t factor : found) {
              for (const Vector* vector : { &dot.a, &dot.b }) {
                for (const uint32_t component : *vector) {
                  if (part(factor) == part(component)) {
                    return vector;
                  }
                }
              }
            }
          }
        }
        return nullptr;
      }

      // (-x, y, -z): a direction mirrored at a surface that always faces up.
      bool flipped(const Vector& v) const {
        bool minus = false, plus = false;
        for (const uint32_t id : v) {
          const DxsoMathNode& n = node(id);
          float scale = 1.f;
          if (n.op == Op::Neg) {
            scale = -1.f;
          } else if (n.op == Op::Mul && (node(n.args[0]).op == Op::Literal || node(n.args[1]).op == Op::Literal)) {
            scale = node(n.args[node(n.args[1]).op == Op::Literal ? 1 : 0]).value;
          } else if (n.op != Op::Input) {
            return false;
          }
          (scale < 0.f ? minus : plus) = true;
        }
        return minus && plus;
      }

      bool mirrored(const Vector& v) const {
        return mirrorNormal(v[0]) != nullptr || mirrorNormal(v[1]) != nullptr || mirrorNormal(v[2]) != nullptr || flipped(v);
      }

      // Fixed weights that add up to 1, as for the brightness of a colour.
      bool brightnessWeights(const Vector& v) const {
        float sum = 0.f;
        for (const uint32_t id : v) {
          if (node(id).op != Op::Literal || !(node(id).value > 0.f)) {
            return false;
          }
          sum += node(id).value;
        }
        return sum > 0.9f && sum < 1.1f;
      }

      // Whether every part of the vector comes from an interpolant, as a direction at the surface does.
      bool fromSurface(const Vector& v) const {
        return (reads(v[0]) & 0xffffu) != 0 && (reads(v[1]) & 0xffffu) != 0 && (reads(v[2]) & 0xffffu) != 0;
      }

      // A known normal bent by a normal map: each part is a sum with a multiple of the normal's part in it.
      bool bentNormal(const Vector& v) const {
        for (const Vector& normal : m_normals) {
          bool all = true, texel = false;
          for (uint32_t i = 0; i < 3 && all; ++i) {
            bool has = false;
            std::vector<uint32_t> terms = { part(v[i]) };
            for (size_t t = 0; t < terms.size() && terms.size() < 32; ++t) {
              const DxsoMathNode n = node(terms[t]);
              if (n.op == Op::Add) {
                terms.push_back(n.args[0]);
                terms.push_back(n.args[1]);
                continue;
              }
              for (const uint32_t factor : products(terms[t])) {
                has |= part(factor) == part(normal[i]);
              }
            }
            all &= has;
            texel |= (reads(v[i]) >> 16) != 0;
          }
          if (all && texel) {
            return true;
          }
        }
        return false;
      }

      // Which vectors are normals, and which dot products are lights and highlights.
      void findNormals() {
        for (uint32_t reg = 0; m_state.normalSemantic >= 0 && reg < 16; ++reg) {
          if (m_math.inputSemantics[reg] != m_state.normalSemantic) {
            continue;
          }
          Vector normal = {};
          for (uint32_t id = 1; id < m_math.nodes.size(); ++id) {
            if (node(id).op == Op::Input && node(id).reg == reg && node(id).component < 3) {
              normal[node(id).component] = id;
            }
          }
          if (normal[0] != 0 && normal[1] != 0 && normal[2] != 0) {
            m_normals.push_back(normal);
          }
        }
        // What other directions are mirrored at is a normal.
        for (uint32_t id = 1; id < m_math.nodes.size(); ++id) {
          const Vector* normal = node(id).op == Op::Add ? mirrorNormal(id) : nullptr;
          if (normal != nullptr && std::find(m_normals.begin(), m_normals.end(), *normal) == m_normals.end()) {
            m_normals.push_back(*normal);
          }
        }
        for (const DxsoMathDot& dot : m_math.dots) {
          if (dot.result == 0 || dot.a == dot.b) {
            continue;
          }
          if (mirrored(dot.a) || mirrored(dot.b)) {
            m_dots[dot.result] = Dot::Highlight;
            continue;
          }
          const bool fixed = uniform(dot.a);
          const Vector& direction = fixed ? dot.b : dot.a;
          if (fixed == uniform(dot.b) || brightnessWeights(fixed ? dot.a : dot.b) || !fromSurface(direction)) {
            continue;
          }
          m_dots[dot.result] = Dot::Light;
          m_normals.push_back(direction);
        }
        // A bent normal shows where its length is taken.
        for (const DxsoMathDot& dot : m_math.dots) {
          if (dot.result != 0 && dot.a == dot.b && !mirrored(dot.a) && bentNormal(dot.a)) {
            m_normals.push_back(dot.a);
          }
        }
        for (uint32_t id = 1; id < m_math.nodes.size(); ++id) {
          if (m_dots[id] == Dot::Other && node(id).op == Op::Add) {
            m_dots[id] = writtenOutDot(id);
          }
        }
      }

      // n.x a + n.y b, also with n.z c, where a, b and c are constants and n is a known normal or a mirrored direction.
      Dot writtenOutDot(uint32_t root) const {
        std::vector<uint32_t> terms = { root };
        uint32_t varying = 0, mirroredTerms = 0, parts = 0;
        const Vector* normal = nullptr;
        bool other = false;
        for (size_t i = 0; i < terms.size() && terms.size() < 32; ++i) {
          uint32_t id = terms[i];
          if (node(id).op == Op::Add) {
            terms.push_back(node(id).args[0]);
            terms.push_back(node(id).args[1]);
            continue;
          }
          while (node(id).op == Op::Neg) {
            id = node(id).args[0];
          }
          const DxsoMathNode& n = node(id);
          if (n.uniform) {
            continue;
          }
          if (n.op != Op::Mul || node(n.args[0]).uniform == node(n.args[1]).uniform) {
            return Dot::Other;
          }
          const uint32_t component = n.args[node(n.args[0]).uniform ? 1 : 0];
          ++varying;
          if (mirrorNormal(component) != nullptr) {
            ++mirroredTerms;
            continue;
          }
          const Vector* found = nullptr;
          for (size_t v = 0; v < m_normals.size() && found == nullptr; ++v) {
            for (uint32_t lane = 0; lane < 3; ++lane) {
              if (part(m_normals[v][lane]) == part(component)) {
                found = &m_normals[v];
                parts |= 1u << lane;
                break;
              }
            }
          }
          other |= found == nullptr || (normal != nullptr && part((*found)[0]) != part((*normal)[0]));
          normal = found;
        }
        return varying >= 2 && mirroredTerms == varying ? Dot::Highlight
             : !other && mirroredTerms == 0 && parts != 0 && !single(parts) ? Dot::Light : Dot::Other;
      }

      // ---- Facts, from the leaves up ----

      const Facts& visit(uint32_t id) {
        if (!m_known[id]) {
          m_known[id] = true;
          m_facts[id] = derive(id);
        }
        return m_facts[id];
      }

      // A value behind an operation that keeps nothing but what was read: its zeros, lights and highlights are gone.
      Facts readsOnly(const Facts& facts) const {
        Facts out;
        out.outside = facts.outside | facts.inside;
        out.channels = facts.channels;
        out.everyTexture = (out.outside & ~m_notPaint) != 0 ? 0u : kAll;
        return out;
      }

      static Facts sum(const Facts& a, const Facts& b) {
        if (a.isZero || b.isZero) {
          return a.isZero ? b : a;
        }
        Facts out;
        out.zero = a.zero & b.zero;
        out.zeroBesideHighlights = (a.highlight ? kAll : a.zeroBesideHighlights) & (b.highlight ? kAll : b.zeroBesideHighlights);
        out.lit = a.lit || b.lit;
        out.everyLight = a.everyLight & b.everyLight;
        out.anyLight = a.anyLight | b.anyLight;
        out.everyTexture = a.everyTexture & b.everyTexture;
        out.highlight = a.highlight && b.highlight;
        out.outside = a.outside | b.outside;
        out.inside = a.inside | b.inside;
        out.channels = a.channels | b.channels;
        return out;
      }

      Facts product(const Facts& a, const Facts& b) const {
        if (a.isZero || b.isZero) {
          return zeroFacts();
        }
        Facts out;
        out.zero = a.zero | b.zero;
        out.zeroBesideHighlights = a.zeroBesideHighlights | b.zeroBesideHighlights;
        out.highlight = a.highlight || b.highlight;
        if (out.highlight) {
          out.inside = a.outside | a.inside | b.outside | b.inside;
          return out;
        }
        out.lit = a.lit || b.lit;
        out.everyLight = (a.lit ? a.everyLight | b.zeroBesideHighlights : kAll) & (b.lit ? b.everyLight | a.zeroBesideHighlights : kAll);
        out.anyLight = a.anyLight | b.anyLight | (a.lit ? b.zeroBesideHighlights : 0u) | (b.lit ? a.zeroBesideHighlights : 0u);
        out.everyTexture = ((a.outside & ~m_notPaint) != 0 ? a.everyTexture | b.zeroBesideHighlights : kAll) &
                           ((b.outside & ~m_notPaint) != 0 ? b.everyTexture | a.zeroBesideHighlights : kAll);
        out.outside = a.outside | b.outside;
        out.inside = a.inside | b.inside;
        out.channels = a.channels | b.channels;
        return out;
      }

      Facts derive(uint32_t id) {
        const DxsoMathNode n = node(id);
        if (m_dots[id] == Dot::Light) {
          Facts out;
          out.lit = true;
          out.everyLight = 0;
          return out;
        }
        if (m_dots[id] == Dot::Highlight) {
          Facts out;
          out.highlight = true;
          out.inside = (reads(id) >> 16) & ~m_state.empty;
          return out;
        }
        const auto literal = [&](uint32_t arg) { return node(n.args[arg]).op == Op::Literal; };
        const auto value = [&](uint32_t arg) { return node(n.args[arg]).value; };
        switch (n.op) {
        case Op::Literal:
          return n.value == 0.f ? zeroFacts() : Facts();
        case Op::Constant:
        case Op::Input:
        case Op::Unknown:
          return Facts();
        case Op::Texture:
          return texel(n);
        case Op::Neg:
        case Op::Abs:
          return visit(n.args[0]);
        case Op::Add: {
          const Facts a = visit(n.args[0]), b = visit(n.args[1]);
          Facts out = sum(a, b);
          // A highlight less a fixed amount, before it is clamped at 0.
          if ((a.highlight && literal(1) && value(1) < 0.f) || (b.highlight && literal(0) && value(0) < 0.f)) {
            out.highlight = true;
            out.zero = out.zeroBesideHighlights = 0;
          }
          return out;
        }
        case Op::Mul: {
          const Facts a = visit(n.args[0]), b = visit(n.args[1]);
          Facts out = product(a, b);
          if (!out.isZero && (a.lightLog || b.lightLog)) {
            out.lightLog = isHighlightPower(n.args[a.lightLog ? 1 : 0]);
          }
          // A light times itself can be a highlight or a falloff.
          if (n.args[0] == n.args[1] && out.lit) {
            out.lit = false;
            out.everyLight = kAll;
            out.anyLight = 0;
          }
          return out;
        }
        case Op::Min:
        case Op::Max: {
          const Facts a = visit(n.args[0]), b = visit(n.args[1]);
          if (literal(0) || literal(1)) {
            const float bound = value(literal(0) ? 0 : 1);
            Facts out = literal(0) ? b : a;
            const bool keepsZero = n.op == Op::Min ? bound >= 0.f : bound <= 0.f;
            if (out.isZero) {
              return keepsZero ? zeroFacts() : Facts();
            }
            out.lightLog = false;
            if (!keepsZero) {
              out.zero = out.zeroBesideHighlights = 0;
              out.highlight = false;
            }
            return out;
          }
          Facts out = sum(a, b);
          if (a.isZero != b.isZero) {
            out = a.isZero ? b : a;
          }
          return out;
        }
        case Op::Select: {
          const Facts condition = visit(n.args[0]), a = visit(n.args[1]), b = visit(n.args[2]);
          Facts out = sum(a, b);
          if (!out.isZero) {
            const uint32_t read = condition.outside | condition.inside;
            out.everyTexture &= (read & ~m_notPaint) != 0 ? out.zero : kAll;
            out.outside |= read;
            out.channels |= condition.channels;
          }
          return out;
        }
        case Op::Switch:
          return sum(visit(n.args[0]), Facts(visit(n.args[1])));
        case Op::Pow: {
          const Facts a = visit(n.args[0]), b = visit(n.args[1]);
          Facts out = readsOnly(sum(a, b));
          if ((a.lit || a.highlight) && isHighlightPower(n.args[1])) {
            out = Facts();
            out.highlight = true;
            out.inside = a.outside | a.inside | b.outside | b.inside;
          }
          return out;
        }
        case Op::Log: {
          const Facts a = visit(n.args[0]);
          Facts out = readsOnly(a);
          out.lightLog = a.lit || a.highlight;
          return out;
        }
        case Op::Exp: {
          const Facts a = visit(n.args[0]);
          Facts out = readsOnly(a);
          if (a.lightLog) {
            out = Facts();
            out.highlight = true;
            out.inside = a.outside | a.inside;
          }
          return out;
        }
        default:
          return readsOnly(visit(n.args[0]));
        }
      }

      // Whether an exponent makes a light a highlight. One that constants give is checked with each draw's own.
      bool isHighlightPower(uint32_t exponent) {
        if (node(exponent).op == Op::Literal) {
          return node(exponent).value >= kHighlightPower;
        }
        if (node(exponent).uniform) {
          m_powers.push_back(exponent);
        }
        return true;
      }

      Facts texel(const DxsoMathNode& n) {
        const uint32_t bit = 1u << n.reg;
        const bool colour = n.component < 3;
        Facts out;
        if ((m_state.empty & bit) != 0) {
          return colour ? zeroFacts() : out;
        }
        if ((m_shader.cube & bit) != 0) {
          // A light probe is read at the normal, a reflection at a mirrored direction. The expression keeps two of the
          // three parts of the coordinate.
          const Vector at = { n.args[0], n.args[1], n.args[1] };
          if (mirrored(at)) {
            out.highlight = true;
            return out;
          }
          out.lit = node(at[0]).uniform && node(at[1]).uniform;
          for (const Vector& normal : m_normals) {
            out.lit |= part(normal[0]) == part(at[0]) && part(normal[1]) == part(at[1]);
          }
          out.everyLight = out.lit ? 0u : kAll;
          return out;
        }
        out.zero = out.zeroBesideHighlights = colour ? bit : 0u;
        out.outside = bit;
        if ((m_notPaint & bit) == 0) {
          out.everyTexture = out.zero;
          out.channels = colour ? 1ull << (3 * n.reg + n.component) : 0ull;
        }
        m_madeCoordinate |= plainCoordinate(n.args[0], 0) && plainCoordinate(n.args[1], 0) ? 0u : bit;
        return out;
      }

      // Interpolants moved, scaled and turned by constants. A light on a normal has the same form and does not count.
      bool plainCoordinate(uint32_t id, uint32_t depth) const {
        constexpr uint32_t kMaxDepth = 24;
        const DxsoMathNode& n = node(id);
        if (id == 0 || depth > kMaxDepth || m_dots[id] != Dot::Other) {
          return false;
        }
        switch (n.uniform ? Op::Constant : n.op) {
        case Op::Constant:
        case Op::Input:
          return true;
        case Op::Neg:
          return plainCoordinate(n.args[0], depth + 1);
        case Op::Mul:
          if (!node(n.args[0]).uniform && !node(n.args[1]).uniform) {
            return false;
          }
          [[fallthrough]];
        case Op::Add:
          return plainCoordinate(n.args[0], depth + 1) && plainCoordinate(n.args[1], depth + 1);
        default:
          return false;
        }
      }

      // ---- Fades ----

      // A product as its factors in order and whether it is negated, so that a (-b) equals -(a b).
      std::pair<std::vector<uint32_t>, bool> signedProduct(uint32_t root) const {
        std::pair<std::vector<uint32_t>, bool> out = { {}, false };
        std::vector<uint32_t> open = { root };
        while (!open.empty()) {
          const DxsoMathNode& n = node(open.back());
          const uint32_t id = open.back();
          open.pop_back();
          if (n.op == Op::Neg) {
            out.second = !out.second;
            open.push_back(n.args[0]);
          } else if (n.op == Op::Mul && out.first.size() + open.size() < 32) {
            open.push_back(n.args[0]);
            open.push_back(n.args[1]);
          } else {
            out.first.push_back(id);
          }
        }
        std::sort(out.first.begin(), out.first.end());
        return out;
      }

      bool opposite(uint32_t a, uint32_t b) const {
        const auto x = signedProduct(a), y = signedProduct(b);
        return x.first == y.first && x.second != y.second;
      }

      // Whether a is 1 - b.
      bool complement(uint32_t a, uint32_t b) const {
        const DxsoMathNode& n = node(a);
        if (n.op != Op::Add) {
          return false;
        }
        const auto one = [&](uint32_t id) { return node(id).op == Op::Literal && node(id).value == 1.f; };
        return (one(n.args[0]) && opposite(n.args[1], b)) || (one(n.args[1]) && opposite(n.args[0], b));
      }

      // The side of a sum that holds the paint when the sum fades it into another colour, w c + (1 - w) x or
      // w (c - x) + x, or adds a highlight to it. Returns 0 for any other sum.
      uint32_t fadedSide(uint32_t a, uint32_t b, uint32_t paint) {
        const auto painted = [&](uint32_t id) { return (visit(id).outside & paint) != 0; };
        if (visit(a).highlight && painted(b)) {
          return b;
        }
        if (node(a).op != Op::Mul) {
          return 0;
        }
        for (uint32_t i = 0; i < 2; ++i) {
          const uint32_t weight = node(a).args[i], colour = node(a).args[1 - i];
          for (uint32_t k = 0; k < 2 && node(colour).op == Op::Add; ++k) {
            const uint32_t other = node(colour).args[1 - k];
            if (opposite(node(colour).args[k], b) && painted(other) != painted(b)) {
              return painted(b) ? b : other;
            }
          }
          for (uint32_t k = 0; k < 2 && node(b).op == Op::Mul; ++k) {
            const uint32_t rest = node(b).args[k], other = node(b).args[1 - k];
            if ((complement(rest, weight) || complement(weight, rest)) && painted(colour) != painted(other)) {
              return painted(colour) ? colour : other;
            }
          }
        }
        return 0;
      }

      // The painted colour behind the fades around it, such as fog, and behind whatever multiplies the whole.
      uint32_t behindFades(uint32_t id, uint32_t paint) {
        const auto painted = [&](uint32_t arg) { return (visit(arg).outside & paint) != 0; };
        while (true) {
          const DxsoMathNode n = node(id);
          uint32_t next = 0;
          if (n.op == Op::Mul && painted(n.args[0]) != painted(n.args[1])) {
            next = n.args[painted(n.args[0]) ? 0 : 1];
          } else if (n.op == Op::Add) {
            next = fadedSide(n.args[0], n.args[1], paint);
            next = next != 0 ? next : fadedSide(n.args[1], n.args[0], paint);
          }
          if (next == 0) {
            return id;
          }
          id = next;
        }
      }

      // ---- Constants that take the paint out ----

      std::vector<uint32_t> factors(uint32_t root, uint32_t paint, bool insideHighlights) {
        std::vector<std::vector<uint32_t>> memo(m_math.nodes.size());
        std::vector<bool> done(m_math.nodes.size(), false);
        const auto painted = [&](uint32_t id) {
          const Facts& facts = visit(id);
          return ((facts.outside | (insideHighlights ? facts.inside : 0u)) & paint) != 0;
        };
        // A product is 0 exactly when one of its factors is, so only the factors count.
        const auto addUniform = [&](uint32_t id, std::vector<uint32_t>& out) {
          for (const uint32_t factor : products(id)) {
            const Op op = node(factor).op;
            if (node(factor).uniform && op != Op::Literal && op != Op::Mul && op != Op::Neg) {
              out.push_back(factor);
            }
          }
        };
        const std::function<const std::vector<uint32_t>&(uint32_t)> walk = [&](uint32_t id) -> const std::vector<uint32_t>& {
          std::vector<uint32_t>& out = memo[id];
          if (done[id]) {
            return out;
          }
          done[id] = true;
          const DxsoMathNode n = node(id);
          const uint32_t count = operands(n.op);
          // The operands that carry the paint, without a choice's condition and a power's exponent.
          std::vector<uint32_t> carriers;
          for (uint32_t i = n.op == Op::Select ? 1 : 0; i < count; ++i) {
            if (painted(n.args[i])) {
              carriers.push_back(n.args[i]);
            }
          }
          for (size_t i = 0; i < carriers.size(); ++i) {
            const std::vector<uint32_t>& below = walk(carriers[i]);
            if (i == 0) {
              out = below;
            } else if (n.op == Op::Mul) {
              out.insert(out.end(), below.begin(), below.end());
            } else {
              out.erase(std::remove_if(out.begin(), out.end(), [&](uint32_t factor) {
                return std::find(below.begin(), below.end(), factor) == below.end();
              }), out.end());
            }
          }
          for (uint32_t i = 0; n.op == Op::Mul && i < 2; ++i) {
            if (!painted(n.args[i])) {
              addUniform(n.args[i], out);
            }
          }
          std::sort(out.begin(), out.end());
          out.erase(std::unique(out.begin(), out.end()), out.end());
          return out;
        };
        return walk(root);
      }
    };
  }

  const char* dxsoTextureRuleText(DxsoTextureRule rule) {
    switch (rule) {
    case DxsoTextureRule::MultipliesLights: return "it multiplies every light";
    case DxsoTextureRule::MultipliesColour: return "it multiplies the whole colour";
    case DxsoTextureRule::NoTexture: return "no 2D texture reaches the colour";
    case DxsoTextureRule::OnlyLight: return "the colour is light without a texture";
    case DxsoTextureRule::OnlyLightMultiplied: return "the draw multiplies what is behind it by light";
    case DxsoTextureRule::NotFollowed: return "the shader could not be followed";
    case DxsoTextureRule::MissingTexture: return "a missing texture may be the colour";
    case DxsoTextureRule::SeveralMultiplyLights: return "several textures multiply every light";
    case DxsoTextureRule::NoCommonTexture: return "no texture multiplies every light";
    case DxsoTextureRule::OtherTexture: return "another texture lies beside the one that is lit";
    case DxsoTextureRule::GreyTexture: return "another texture gives a grey";
    case DxsoTextureRule::OnlyHighlights: return "textures shape only highlights";
    case DxsoTextureRule::OnlyChannels: return "only single channels of textures reach the colour";
    case DxsoTextureRule::SeveralTextures: return "several textures and no light";
    case DxsoTextureRule::AddedColour: return "a colour is added beside the only texture";
    case DxsoTextureRule::NotSurfaceTexture: return "the texture is of the screen, a volume or signed";
    case DxsoTextureRule::MadeCoordinate: return "the texture is read at a made coordinate";
    case DxsoTextureRule::MultipliedDraw: return "the draw multiplies what is behind it by a texture";
    }
    return "";
  }

  DxsoTextureRoles dxsoTextureRoles(const DxsoLayerShader& shader, const DxsoTextureState& state) {
    DxsoTextureRoles roles = Reader(shader, state).read();
    if (state.empty == 0 || roles.answer == DxsoTextureRoles::Answer::Unknown) {
      return roles;
    }
    // A sampler without a texture can take a layer out of the colour, but also the paint itself or the only light, for
    // instance while a texture loads. The draw then shows black or a texture beside the paint.
    DxsoTextureState bound = state;
    bound.empty = 0;
    const DxsoTextureRoles whole = Reader(shader, bound).read();
    const bool same = whole.answer == roles.answer && whole.sampler == roles.sampler;
    if (!same && (roles.answer == DxsoTextureRoles::Answer::None || whole.answer != DxsoTextureRoles::Answer::Unknown)) {
      roles = DxsoTextureRoles();
      roles.rule = DxsoTextureRule::MissingTexture;
    }
    return roles;
  }

  bool dxsoTextureRolesHold(const DxsoLayerShader& shader, const DxsoTextureRoles& roles, const DxsoShaderMath::Constants& constants,
                            const DxsoShaderMath::Bools& bools) {
    if (roles.answer != DxsoTextureRoles::Answer::Texture) {
      return true;
    }
    // The value of a node made of constants, or 0 when it has none.
    const auto valueOf = [&](uint32_t id) {
      const DxsoMathNode& node = shader.math.nodes[id];
      if (node.op == DxsoMathOp::Constant) {
        return constants(node.reg)[node.component];
      }
      float value = 0.f;
      return shader.math.evaluate(id, constants, value, {}, {}, bools) ? value : 0.f;
    };
    for (const uint32_t power : roles.powers) {
      if (!(valueOf(power) >= kHighlightPower)) {
        return false;
      }
    }
    for (const std::vector<uint32_t>& factors : roles.factors) {
      if (std::all_of(factors.begin(), factors.end(), [&](uint32_t factor) { return valueOf(factor) != 0.f; })) {
        return true;
      }
    }
    return false;
  }
}
