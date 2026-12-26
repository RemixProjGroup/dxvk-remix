#include "dxso_output_constants.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace dxvk {

  namespace {
    constexpr uint32_t kFloatRegisters = 256;
    constexpr uint32_t kMaxPasses = 16;

    void addMask(DxsoConstantMask& to, const DxsoConstantMask& from) {
      for (uint32_t i = 0; i < to.size(); ++i) {
        to[i] |= from[i];
      }
    }

    void addRegister(DxsoConstantMask& mask, uint32_t reg) {
      if (reg < kFloatRegisters) {
        mask[reg / 64] |= 1ull << (reg % 64);
      }
    }

    // Registers from first up to the last float register: what a relative read c[a0 + first] can reach.
    void addFrom(DxsoConstantMask& mask, uint32_t first) {
      for (uint32_t reg = first; reg < kFloatRegisters; ++reg) {
        addRegister(mask, reg);
      }
    }

    uint32_t registerKey(const DxsoRegisterId& id) {
      return (uint32_t(id.type) << 16) | id.num;
    }

    // Instructions whose every written component reads every component of their sources.
    bool mixesComponents(DxsoOpcode op) {
      switch (op) {
      case DxsoOpcode::Dp3: case DxsoOpcode::Dp4: case DxsoOpcode::Dp2Add: case DxsoOpcode::Nrm: case DxsoOpcode::Crs:
      case DxsoOpcode::Lit: case DxsoOpcode::Dst: case DxsoOpcode::TexLdl: case DxsoOpcode::TexLdd:
        return true;
      default:
        return false;
      }
    }

    // The number of consecutive registers a matrix instruction reads from its second source.
    uint32_t matrixRows(DxsoOpcode op) {
      switch (op) {
      case DxsoOpcode::M4x4: case DxsoOpcode::M3x4: return 4;
      case DxsoOpcode::M4x3: case DxsoOpcode::M3x3: return 3;
      case DxsoOpcode::M3x2: return 2;
      default: return 0;
      }
    }

    // The output semantic of an SM2 output register.
    bool sm2Semantic(const DxsoRegisterId& id, DxsoSemantic& semantic) {
      switch (id.type) {
      case DxsoRegisterType::RasterizerOut:
        semantic = { id.num == 0 ? DxsoUsage::Position : id.num == 1 ? DxsoUsage::Fog : DxsoUsage::PointSize, 0 };
        return id.num <= 2;
      case DxsoRegisterType::AttributeOut:
        semantic = { DxsoUsage::Color, id.num };
        return true;
      case DxsoRegisterType::TexcoordOut:
        semantic = { DxsoUsage::Texcoord, id.num };
        return true;
      default:
        return false;
      }
    }

    struct Taint {
      std::array<DxsoConstantMask, 4> components = {};

      bool operator==(const Taint& other) const { return components == other.components; }
    };

    class Analysis {
    public:
      Analysis(const DxsoProgramInfo& info, std::vector<DxsoInstructionContext> code)
        : m_sm3(info.majorVersion() == 3), m_code(std::move(code)) { }

      DxsoOutputConstants run() {
        DxsoOutputConstants result;
        for (const DxsoInstructionContext& ctx : m_code) {
          if (ctx.instruction.opcode == DxsoOpcode::Def && ctx.dst.id.type == DxsoRegisterType::Const && ctx.dst.id.num < kFloatRegisters) {
            m_literal[ctx.dst.id.num] = true;
          }
          if (ctx.instruction.opcode == DxsoOpcode::Dcl && ctx.dst.id.type == DxsoRegisterType::Output) {
            for (uint32_t c = 0; c < 4; ++c) {
              if (ctx.dst.mask[c]) {
                m_semantics[(ctx.dst.id.num << 2) | c] = ctx.dcl.semantic;
              }
            }
          }
        }

        // A loop carries values from the end of its body to its start, so the walk repeats until the registers stop
        // gaining constants. Repeating the whole shader also carries the end of the shader to its start, which can only
        // add registers.
        bool loops = false;
        for (const DxsoInstructionContext& ctx : m_code) {
          loops |= ctx.instruction.opcode == DxsoOpcode::Loop || ctx.instruction.opcode == DxsoOpcode::Rep;
        }
        bool converged = false;
        for (uint32_t pass = 0; pass < kMaxPasses && !converged; ++pass) {
          const auto taintBefore = m_taint;
          const auto conditionsBefore = m_loopConditions;
          if (!walk()) {
            return result;
          }
          converged = !loops || (m_taint == taintBefore && m_loopConditions == conditionsBefore);
        }
        if (!converged) {
          return result;
        }

        std::unordered_map<uint64_t, size_t> outputOf;
        for (const auto& [key, taint] : m_taint) {
          const DxsoRegisterId id = { DxsoRegisterType(key >> 16), key & 0xffffu };
          for (uint32_t c = 0; c < 4; ++c) {
            DxsoSemantic semantic;
            if (m_sm3) {
              if (id.type != DxsoRegisterType::Output) {
                continue;
              }
              const auto found = m_semantics.find((id.num << 2) | c);
              if (found == m_semantics.end()) {
                continue;
              }
              semantic = found->second;
            } else if (!sm2Semantic(id, semantic)) {
              continue;
            }
            const uint64_t semanticKey = (uint64_t(semantic.usage) << 32) | semantic.usageIndex;
            auto [slot, added] = outputOf.try_emplace(semanticKey, result.outputs.size());
            if (added) {
              result.outputs.push_back({ semantic, {} });
            }
            addMask(result.outputs[slot->second].registers, taint.components[c]);
          }
        }
        result.valid = true;
        return result;
      }

    private:
      struct Frame {
        size_t start;
        bool loop;
        DxsoConstantMask condition;
      };

      // Adds what source component k of a source can depend on to mask.
      void readSource(const DxsoRegister& source, uint32_t k, DxsoConstantMask& mask) const {
        const uint32_t component = source.swizzle[k];
        if (source.hasRelative) {
          const auto found = m_taint.find(registerKey(source.relative.id));
          if (found != m_taint.end()) {
            for (uint32_t c = 0; c < 4; ++c) {
              addMask(mask, found->second.components[source.relative.swizzle[c]]);
            }
          }
        }
        switch (source.id.type) {
        case DxsoRegisterType::Const:
          if (source.hasRelative) {
            addFrom(mask, source.id.num);
          } else if (source.id.num < kFloatRegisters && !m_literal[source.id.num]) {
            addRegister(mask, source.id.num);
          }
          return;
        case DxsoRegisterType::Temp: case DxsoRegisterType::Addr: case DxsoRegisterType::Predicate:
        case DxsoRegisterType::Loop: {
          const auto found = m_taint.find(registerKey(source.id));
          if (found != m_taint.end()) {
            addMask(mask, found->second.components[component]);
          }
          return;
        }
        default:
          // Inputs, samplers, and integer and bool constants carry no float constant.
          return;
        }
      }

      void readAll(const DxsoRegister& source, DxsoConstantMask& mask) const {
        for (uint32_t k = 0; k < 4; ++k) {
          readSource(source, k, mask);
        }
      }

      DxsoConstantMask conditions() const {
        DxsoConstantMask mask = {};
        for (const Frame& frame : m_frames) {
          addMask(mask, frame.condition);
        }
        return mask;
      }

      void write(const DxsoInstructionContext& ctx, const std::array<DxsoConstantMask, 4>& values, bool replace) {
        Taint& taint = m_taint[registerKey(ctx.dst.id)];
        for (uint32_t c = 0; c < 4; ++c) {
          if (!ctx.dst.mask[c]) {
            continue;
          }
          if (replace) {
            taint.components[c] = values[c];
          } else {
            addMask(taint.components[c], values[c]);
          }
        }
      }

      // Returns false for code this analysis does not follow.
      bool walk() {
        m_frames.clear();
        for (size_t index = 0; index < m_code.size(); ++index) {
          const DxsoInstructionContext& ctx = m_code[index];
          const DxsoOpcode op = ctx.instruction.opcode;
          switch (op) {
          case DxsoOpcode::Nop: case DxsoOpcode::Dcl: case DxsoOpcode::Def: case DxsoOpcode::DefI: case DxsoOpcode::DefB:
          case DxsoOpcode::Comment: case DxsoOpcode::End: case DxsoOpcode::Break:
            continue;
          case DxsoOpcode::Call: case DxsoOpcode::CallNz: case DxsoOpcode::Label: case DxsoOpcode::Ret:
          case DxsoOpcode::Phase:
            return false;
          case DxsoOpcode::If: case DxsoOpcode::Ifc: {
            Frame frame = { index, false, {} };
            for (uint32_t s = 0; s < ctx.srcCount && s < 2; ++s) {
              readAll(ctx.src[s], frame.condition);
            }
            m_frames.push_back(frame);
            continue;
          }
          case DxsoOpcode::Else:
            continue;
          case DxsoOpcode::Loop: case DxsoOpcode::Rep:
            m_frames.push_back({ index, true, m_loopConditions[index] });
            continue;
          case DxsoOpcode::EndIf: case DxsoOpcode::EndLoop: case DxsoOpcode::EndRep:
            if (m_frames.empty()) {
              return false;
            }
            m_frames.pop_back();
            continue;
          case DxsoOpcode::BreakC: case DxsoOpcode::BreakP: {
            // A conditional break decides which iteration's values leave the loop and how far the loop runs.
            DxsoConstantMask condition = {};
            for (uint32_t s = 0; s < ctx.srcCount && s < 2; ++s) {
              readAll(ctx.src[s], condition);
            }
            for (auto frame = m_frames.rbegin(); frame != m_frames.rend(); ++frame) {
              if (frame->loop) {
                addMask(m_loopConditions[frame->start], condition);
                addMask(frame->condition, condition);
                break;
              }
            }
            continue;
          }
          default:
            break;
          }

          const DxsoRegisterType dstType = ctx.dst.id.type;
          const bool writesRegister = dstType == DxsoRegisterType::Temp || dstType == DxsoRegisterType::Addr ||
                                      dstType == DxsoRegisterType::Predicate || dstType == DxsoRegisterType::Output ||
                                      dstType == DxsoRegisterType::RasterizerOut || dstType == DxsoRegisterType::AttributeOut;
          if (!writesRegister || ctx.srcCount == 0) {
            continue;
          }
          if (ctx.dst.hasRelative) {
            // An output written through an index register can be any output.
            return false;
          }

          DxsoConstantMask shared = conditions();
          if (ctx.instruction.predicated) {
            readAll(ctx.pred, shared);
          }
          std::array<DxsoConstantMask, 4> values = {};
          const uint32_t rows = matrixRows(op);
          if (rows != 0 || mixesComponents(op)) {
            DxsoConstantMask all = shared;
            readAll(ctx.src[0], all);
            for (uint32_t s = 1; s < ctx.srcCount; ++s) {
              if (rows != 0 && s == 1) {
                DxsoRegister row = ctx.src[1];
                for (uint32_t r = 0; r < rows; ++r) {
                  readAll(row, all);
                  row.id.num++;
                }
              } else {
                readAll(ctx.src[s], all);
              }
            }
            values.fill(all);
          } else {
            for (uint32_t c = 0; c < 4; ++c) {
              values[c] = shared;
              if (!ctx.dst.mask[c]) {
                continue;
              }
              for (uint32_t s = 0; s < ctx.srcCount; ++s) {
                readSource(ctx.src[s], c, values[c]);
              }
            }
          }
          // Inside a branch or loop, or under a predicate, the old value can survive the write.
          write(ctx, values, m_frames.empty() && !ctx.instruction.predicated);
        }
        return m_frames.empty();
      }

      bool m_sm3;
      std::vector<DxsoInstructionContext> m_code;
      std::array<bool, kFloatRegisters> m_literal = {};
      std::unordered_map<uint32_t, DxsoSemantic> m_semantics;
      std::unordered_map<uint32_t, Taint> m_taint;
      std::unordered_map<size_t, DxsoConstantMask> m_loopConditions;
      std::vector<Frame> m_frames;
    };
  }

  bool DxsoOutputConstants::addOutput(DxsoUsage usage, uint32_t usageIndex, DxsoConstantMask& mask) const {
    for (const Output& output : outputs) {
      if (output.semantic.usage == usage && output.semantic.usageIndex == usageIndex) {
        addMask(mask, output.registers);
        return true;
      }
    }
    return false;
  }

  bool DxsoOutputConstants::addOutput(DxsoUsage usage, uint32_t usageIndex, DxsoKeptConstants& kept) const {
    for (const Output& output : outputs) {
      if (output.semantic.usage == usage && output.semantic.usageIndex == usageIndex) {
        for (uint32_t i = 0; i < kept.components.size(); ++i) {
          kept.components[i] |= output.kept.components[i];
        }
        kept.folds |= output.kept.folds;
        return true;
      }
    }
    return false;
  }

  float DxsoOutputConstants::evaluate(uint32_t index, const float* registers, uint32_t count) const {
    const Node& node = nodes[index];
    switch (node.kind) {
    case Node::Kind::Component: return node.component / 4 < count ? registers[node.component] : 0.f;
    case Node::Kind::Literal: return node.literal;
    case Node::Kind::Negate: return -evaluate(node.a, registers, count);
    case Node::Kind::Absolute: return std::abs(evaluate(node.a, registers, count));
    case Node::Kind::Add: return evaluate(node.a, registers, count) + evaluate(node.b, registers, count);
    case Node::Kind::Multiply: return evaluate(node.a, registers, count) * evaluate(node.b, registers, count);
    }
    return 0.f;
  }

  DxsoOutputConstants::FoldedValues DxsoOutputConstants::keepConstants(const DxsoKeptConstants& kept, const DxsoConstantMask& replaced,
                                                                      float* registers, uint32_t count) const {
    DxsoComponentMask components = kept.components;
    FoldedValues values = {};
    for (uint32_t i = 0; i < folds.size(); ++i) {
      if ((kept.folds & (1ull << i)) == 0) {
        continue;
      }
      bool usable = true;
      for (uint32_t word = 0; word < folds[i].components.size(); ++word) {
        // Each word covers 16 registers.
        for (uint32_t r = 0; r < 16 && folds[i].components[word] != 0; ++r) {
          const uint32_t reg = word * 16 + r;
          const bool read = ((folds[i].components[word] >> (r * 4)) & 0xF) != 0;
          usable &= !read || (replaced[reg / 64] & (1ull << (reg % 64))) == 0;
        }
      }
      const float value = usable ? evaluate(folds[i].node, registers, count) : 0.f;
      // The GPU's 0 × infinity differs from the CPU's, so a value that is not finite proves nothing.
      uint32_t bits = 0;
      std::memcpy(&bits, &value, sizeof(bits));
      if (!usable || (bits & 0x7f800000u) == 0x7f800000u) {
        for (uint32_t word = 0; word < components.size(); ++word) {
          components[word] |= folds[i].components[word];
        }
      } else if ((bits & 0x7fffffffu) != 0) {
        // Both zeros stay +0, since a product with a factor of 0 changes sign with its other factor.
        values[i] = value;
      }
    }
    // Each word covers 16 registers, which are mostly kept or cleared as a whole.
    for (uint32_t first = 0; first < count; first += 16) {
      const uint64_t word = components[first / 16];
      const uint32_t registerCount = std::min(count - first, 16u);
      float* const pFirst = registers + size_t(first) * 4;
      if (word == 0) {
        std::memset(pFirst, 0, registerCount * 4 * sizeof(float));
      } else if (word != ~0ull) {
        for (uint32_t i = 0; i < registerCount; ++i) {
          const uint32_t keptComponents = uint32_t(word >> (i * 4));
          uint32_t bits[4];
          std::memcpy(bits, pFirst + size_t(i) * 4, sizeof(bits));
          for (uint32_t c = 0; c < 4; ++c) {
            bits[c] &= 0u - ((keptComponents >> c) & 1u);
          }
          std::memcpy(pFirst + size_t(i) * 4, bits, sizeof(bits));
        }
      }
    }
    return values;
  }

  namespace {
    bool isFlowControl(DxsoOpcode op) {
      switch (op) {
      case DxsoOpcode::If: case DxsoOpcode::Ifc: case DxsoOpcode::Else: case DxsoOpcode::EndIf: case DxsoOpcode::Loop:
      case DxsoOpcode::EndLoop: case DxsoOpcode::Rep: case DxsoOpcode::EndRep: case DxsoOpcode::Break: case DxsoOpcode::BreakC:
      case DxsoOpcode::BreakP: case DxsoOpcode::Call: case DxsoOpcode::CallNz: case DxsoOpcode::Label: case DxsoOpcode::Ret:
        return true;
      default:
        return false;
      }
    }

    // Instructions whose written components each read the same component of their sources, or a scalar operation's
    // one replicated component.
    bool followsComponents(DxsoOpcode op) {
      switch (op) {
      case DxsoOpcode::Mov: case DxsoOpcode::Mova: case DxsoOpcode::Add: case DxsoOpcode::Sub: case DxsoOpcode::Mad:
      case DxsoOpcode::Mul: case DxsoOpcode::Rcp: case DxsoOpcode::Rsq: case DxsoOpcode::Min: case DxsoOpcode::Max:
      case DxsoOpcode::Slt: case DxsoOpcode::Sge: case DxsoOpcode::Exp: case DxsoOpcode::Log: case DxsoOpcode::ExpP:
      case DxsoOpcode::LogP: case DxsoOpcode::Lrp: case DxsoOpcode::Frc: case DxsoOpcode::Pow: case DxsoOpcode::Sgn:
      case DxsoOpcode::Abs: case DxsoOpcode::SinCos: case DxsoOpcode::Cmp: case DxsoOpcode::Cnd: case DxsoOpcode::SetP:
        return true;
      default:
        return false;
      }
    }

    // The registers and components of a matrix instruction's dot products: rows read from the second source, each of
    // dims components.
    bool matrixShape(DxsoOpcode op, uint32_t& rows, uint32_t& dims) {
      switch (op) {
      case DxsoOpcode::M4x4: rows = 4; dims = 4; return true;
      case DxsoOpcode::M4x3: rows = 3; dims = 4; return true;
      case DxsoOpcode::M3x4: rows = 4; dims = 3; return true;
      case DxsoOpcode::M3x3: rows = 3; dims = 3; return true;
      case DxsoOpcode::M3x2: rows = 2; dims = 3; return true;
      default: return false;
      }
    }

    bool writesValue(DxsoRegisterType type) {
      switch (type) {
      case DxsoRegisterType::Temp: case DxsoRegisterType::Addr: case DxsoRegisterType::Predicate: case DxsoRegisterType::Output:
      case DxsoRegisterType::RasterizerOut: case DxsoRegisterType::AttributeOut:
        return true;
      default:
        return false;
      }
    }

    bool isComputed(DxsoRegisterType type) {
      return writesValue(type);
    }

    // Finds the values through which constants enter the vertex data of straight-line code: single components, or
    // expressions of constants alone. An expression stands for its constants, so UV + speed × time depends on
    // speed × time and not on time.
    class Folding {
    public:
      explicit Folding(DxsoOutputConstants& result) : m_result(result) { }

      void run(const std::vector<DxsoInstructionContext>& code, bool sm3) {
        for (const DxsoInstructionContext& ctx : code) {
          if (isFlowControl(ctx.instruction.opcode) || ctx.instruction.predicated || ctx.dst.hasRelative) {
            return;
          }
          for (uint32_t s = 0; s < ctx.srcCount; ++s) {
            if (ctx.src[s].hasRelative) {
              return;
            }
          }
          if (ctx.instruction.opcode == DxsoOpcode::Def && ctx.dst.id.type == DxsoRegisterType::Const) {
            m_literals[ctx.dst.id.num] = { ctx.def.float32[0], ctx.def.float32[1], ctx.def.float32[2], ctx.def.float32[3] };
          }
        }
        for (const DxsoInstructionContext& ctx : code) {
          if (ctx.srcCount != 0 && writesValue(ctx.dst.id.type)) {
            follow(ctx);
          }
        }

        std::unordered_map<uint32_t, DxsoSemantic> semantics;
        for (const DxsoInstructionContext& ctx : code) {
          for (uint32_t c = 0; c < 4; ++c) {
            if (ctx.instruction.opcode == DxsoOpcode::Dcl && ctx.dst.id.type == DxsoRegisterType::Output && ctx.dst.mask[c]) {
              semantics[(ctx.dst.id.num << 2) | c] = ctx.dcl.semantic;
            }
          }
        }
        for (DxsoOutputConstants::Output& output : m_result.outputs) {
          output.kept = {};
        }
        for (const auto& [key, components] : m_registers) {
          const DxsoRegisterId id = { DxsoRegisterType(key >> 16), key & 0xffffu };
          for (uint32_t c = 0; c < 4; ++c) {
            DxsoSemantic semantic;
            if (sm3) {
              const auto found = semantics.find((id.num << 2) | c);
              if (id.type != DxsoRegisterType::Output || found == semantics.end()) {
                continue;
              }
              semantic = found->second;
            } else if (!sm2Semantic(id, semantic)) {
              continue;
            }
            for (DxsoOutputConstants::Output& output : m_result.outputs) {
              if (output.semantic == semantic) {
                keep(components[c], output.kept);
              }
            }
          }
        }
      }

    private:
      using Node = DxsoOutputConstants::Node;
      static constexpr uint32_t kNoNode = ~0u;
      // Larger expressions are not folded, which bounds what one draw evaluates.
      static constexpr uint32_t kMaxNodeSize = 32;

      struct Value {
        // The expression, for a value made of constants alone.
        uint32_t node = kNoNode;
        // The components and expressions any other value can depend on.
        DxsoComponentMask components = {};
        std::set<uint32_t> expressions;
      };

      uint32_t addNode(Node node) {
        m_result.nodes.push_back(node);
        return uint32_t(m_result.nodes.size() - 1);
      }

      uint32_t combine(Node::Kind kind, uint32_t a, uint32_t b) {
        if (a == kNoNode || b == kNoNode) {
          return kNoNode;
        }
        Node node;
        node.kind = kind;
        node.a = a;
        node.b = b;
        node.size = 1 + m_result.nodes[a].size + m_result.nodes[b].size;
        return node.size <= kMaxNodeSize ? addNode(node) : kNoNode;
      }

      uint32_t unary(Node::Kind kind, uint32_t a) {
        Node node;
        node.kind = kind;
        node.a = a;
        node.size = 1 + m_result.nodes[a].size;
        return node.size <= kMaxNodeSize ? addNode(node) : kNoNode;
      }

      void collect(uint32_t index, DxsoComponentMask& components) const {
        const Node node = m_result.nodes[index];
        switch (node.kind) {
        case Node::Kind::Component: components[node.component / 64] |= 1ull << (node.component % 64); break;
        case Node::Kind::Literal: break;
        case Node::Kind::Negate: case Node::Kind::Absolute: collect(node.a, components); break;
        case Node::Kind::Add: case Node::Kind::Multiply: collect(node.a, components); collect(node.b, components); break;
        }
      }

      static uint32_t countComponents(const DxsoComponentMask& components) {
        uint32_t count = 0;
        for (uint64_t word : components) {
          for (; word != 0; word &= word - 1) {
            ++count;
          }
        }
        return count;
      }

      void depend(Value& to, const Value& from) const {
        for (uint32_t i = 0; i < to.components.size(); ++i) {
          to.components[i] |= from.components[i];
        }
        to.expressions.insert(from.expressions.begin(), from.expressions.end());
        if (from.node != kNoNode) {
          DxsoComponentMask components = {};
          collect(from.node, components);
          if (countComponents(components) > 1) {
            to.expressions.insert(from.node);
          } else {
            for (uint32_t i = 0; i < to.components.size(); ++i) {
              to.components[i] |= components[i];
            }
          }
        }
      }

      Value read(const DxsoRegister& source, uint32_t k) {
        const uint32_t c = source.swizzle[k];
        Value value;
        if (source.id.type == DxsoRegisterType::Const && source.id.num < kFloatRegisters) {
          Node node;
          const auto literal = m_literals.find(source.id.num);
          if (literal != m_literals.end()) {
            node.literal = literal->second[c];
          } else {
            node.kind = Node::Kind::Component;
            node.component = source.id.num * 4 + c;
          }
          value.node = addNode(node);
        } else {
          const auto found = m_registers.find(registerKey(source.id));
          if (found == m_registers.end()) {
            return value;
          }
          value = found->second[c];
        }
        if (value.node == kNoNode || source.modifier == DxsoRegModifier::None) {
          return value;
        }
        uint32_t node = kNoNode;
        if (source.modifier == DxsoRegModifier::Neg) {
          node = unary(Node::Kind::Negate, value.node);
        } else if (source.modifier == DxsoRegModifier::Abs) {
          node = unary(Node::Kind::Absolute, value.node);
        }
        if (node != kNoNode) {
          value.node = node;
          return value;
        }
        Value dependent;
        depend(dependent, value);
        return dependent;
      }

      void follow(const DxsoInstructionContext& ctx) {
        const DxsoOpcode op = ctx.instruction.opcode;
        std::array<Value, 4> written;
        const uint32_t rows = matrixRows(op);
        if (rows != 0 || !followsComponents(op)) {
          Value all;
          for (uint32_t s = 0; s < ctx.srcCount; ++s) {
            DxsoRegister source = ctx.src[s];
            for (uint32_t r = 0; r < (s == 1 && rows != 0 ? rows : 1); ++r, ++source.id.num) {
              for (uint32_t k = 0; k < 4; ++k) {
                depend(all, read(source, k));
              }
            }
          }
          written.fill(all);
        } else {
          for (uint32_t c = 0; c < 4; ++c) {
            if (ctx.dst.mask[c]) {
              written[c] = compute(ctx, c);
            }
          }
        }
        std::array<Value, 4>& components = m_registers[registerKey(ctx.dst.id)];
        for (uint32_t c = 0; c < 4; ++c) {
          if (ctx.dst.mask[c]) {
            components[c] = std::move(written[c]);
          }
        }
      }

      Value compute(const DxsoInstructionContext& ctx, uint32_t c) {
        std::array<Value, 4> sources;
        const uint32_t count = std::min<uint32_t>(ctx.srcCount, uint32_t(sources.size()));
        for (uint32_t s = 0; s < count; ++s) {
          sources[s] = read(ctx.src[s], c);
        }
        Value result;
        if (!ctx.dst.saturate && ctx.dst.shift == 0) {
          switch (ctx.instruction.opcode) {
          case DxsoOpcode::Mov: result.node = sources[0].node; break;
          case DxsoOpcode::Add: result.node = combine(Node::Kind::Add, sources[0].node, sources[1].node); break;
          case DxsoOpcode::Mul: result.node = combine(Node::Kind::Multiply, sources[0].node, sources[1].node); break;
          case DxsoOpcode::Mad: {
            const uint32_t product = combine(Node::Kind::Multiply, sources[0].node, sources[1].node);
            result.node = combine(Node::Kind::Add, product, sources[2].node);
            if (result.node == kNoNode && product != kNoNode) {
              Value factor;
              factor.node = product;
              depend(result, factor);
              depend(result, sources[2]);
              return result;
            }
            break;
          }
          default: break;
          }
        }
        if (result.node == kNoNode) {
          for (uint32_t s = 0; s < count; ++s) {
            depend(result, sources[s]);
          }
        }
        return result;
      }

      void keep(const Value& value, DxsoKeptConstants& kept) {
        Value dependent;
        depend(dependent, value);
        for (uint32_t i = 0; i < kept.components.size(); ++i) {
          kept.components[i] |= dependent.components[i];
        }
        for (const uint32_t node : dependent.expressions) {
          auto found = m_foldOf.find(node);
          if (found == m_foldOf.end() && m_result.folds.size() < DxsoOutputConstants::kMaxFolds) {
            DxsoOutputConstants::Fold fold;
            fold.node = node;
            collect(node, fold.components);
            found = m_foldOf.emplace(node, uint32_t(m_result.folds.size())).first;
            m_result.folds.push_back(fold);
          }
          if (found != m_foldOf.end()) {
            kept.folds |= 1ull << found->second;
          } else {
            collect(node, kept.components);
          }
        }
      }

      DxsoOutputConstants& m_result;
      std::unordered_map<uint32_t, std::array<float, 4>> m_literals;
      // Ordered, so the folds of a shader have the same indices, and its draws the same hashes, in every session.
      std::map<uint32_t, std::array<Value, 4>> m_registers;
      std::unordered_map<uint32_t, uint32_t> m_foldOf;
    };

    struct Read {
      uint32_t src;
      uint32_t row;
      uint32_t component;
    };

    // The source components written component c reads, for any instruction the evaluation knows.
    void componentReads(const DxsoPositionW::Instruction& in, uint32_t c, std::vector<Read>& reads) {
      uint32_t rows = 0;
      uint32_t dims = 0;
      if (matrixShape(in.op, rows, dims)) {
        for (uint32_t i = 0; i < dims; ++i) {
          reads.push_back({ 0, 0, i });
          reads.push_back({ 1, c, i });
        }
        return;
      }
      for (uint32_t s = 0; s < in.srcCount; ++s) {
        if (followsComponents(in.op)) {
          reads.push_back({ s, 0, c });
        } else {
          for (uint32_t i = 0; i < 4; ++i) {
            reads.push_back({ s, 0, i });
          }
        }
      }
    }

    std::string componentName(uint32_t reg, uint32_t component) {
      std::ostringstream name;
      name << "c" << reg << "." << "xyzw"[component & 3];
      return name.str();
    }

    enum class Kind { Zero, One, Fixed, Variable };

    struct Value {
      Kind kind = Kind::Fixed;
      std::vector<uint32_t> signature;
      std::string reason;
    };

    Kind kindOf(float value) {
      return value == 0.f ? Kind::Zero : value == 1.f ? Kind::One : Kind::Fixed;
    }

    void addSignature(Value& to, const Value& from) {
      to.signature.insert(to.signature.end(), from.signature.begin(), from.signature.end());
    }

    Value variable(std::string reason) {
      Value value;
      value.kind = Kind::Variable;
      value.reason = std::move(reason);
      return value;
    }

    // A value made from others whose exact value is not followed: variable when any of them is.
    void join(Value& to, const Value& from) {
      if (to.kind != Kind::Variable && from.kind == Kind::Variable) {
        to.kind = Kind::Variable;
        to.reason = from.reason;
      } else if (to.kind != Kind::Variable) {
        to.kind = Kind::Fixed;
      }
      addSignature(to, from);
    }

    Value sum(Value a, const Value& b) {
      if (a.kind == Kind::Zero) {
        Value result = b;
        addSignature(result, a);
        return result;
      }
      if (b.kind == Kind::Zero) {
        addSignature(a, b);
        return a;
      }
      join(a, b);
      return a;
    }

    template<typename A, typename B>
    Value product(A&& factorA, B&& factorB) {
      Value a = factorA();
      if (a.kind == Kind::Zero) {
        return a;
      }
      Value b = factorB();
      if (b.kind == Kind::Zero) {
        return b;
      }
      if (a.kind == Kind::One) {
        addSignature(b, a);
        return b;
      }
      if (b.kind == Kind::One) {
        addSignature(a, b);
        return a;
      }
      join(a, b);
      return a;
    }

    Value applyModifier(Value value, DxsoRegModifier modifier) {
      switch (modifier) {
      case DxsoRegModifier::None:
        return value;
      case DxsoRegModifier::Neg: case DxsoRegModifier::AbsNeg:
        if (value.kind == Kind::One) {
          value.kind = Kind::Fixed;
        }
        return value;
      case DxsoRegModifier::Abs:
        return value;
      default:
        if (value.kind == Kind::Zero || value.kind == Kind::One) {
          value.kind = Kind::Fixed;
        }
        return value;
      }
    }

    class Evaluator {
    public:
      Evaluator(const DxsoPositionW& w, const std::vector<DxsoPositionW::Instruction>& code,
                const std::function<std::array<float, 4>(uint32_t)>& constant)
        : m_code(code), m_constant(constant) {
        for (const auto& [reg, value] : w.literals) {
          m_literals[reg] = value;
        }
      }

      // Returns component c of register key as it is before instruction end.
      Value component(uint32_t key, uint32_t c, size_t end) {
        for (size_t j = end; j-- > 0;) {
          const DxsoPositionW::Instruction& in = m_code[j];
          if (registerKey(in.dst.id) == key && in.dst.mask[c]) {
            return written(j, c);
          }
        }
        // A register the shader has not written reads as a value that is the same in every draw.
        return Value();
      }

    private:
      Value source(size_t j, uint32_t s, uint32_t k, uint32_t row = 0) {
        const DxsoRegister& reg = m_code[j].src[s];
        const uint32_t c = reg.swizzle[k];
        if (reg.hasRelative) {
          return variable("the position's w reads a constant through an index register");
        }
        Value value;
        switch (reg.id.type) {
        case DxsoRegisterType::Const: {
          const uint32_t num = reg.id.num + row;
          const auto literal = m_literals.find(num);
          if (literal != m_literals.end()) {
            value.kind = kindOf(literal->second[c]);
            break;
          }
          const float constant = this->constant(num)[c];
          value.kind = kindOf(constant);
          if (value.kind == Kind::Fixed) {
            std::ostringstream reason;
            reason << "the position's w depends on " << componentName(num, c) << ", which is " << constant;
            return variable(reason.str());
          }
          value.signature.push_back(num * 8 + c * 2 + (value.kind == Kind::One ? 1 : 0));
          break;
        }
        case DxsoRegisterType::Input:
          break;
        case DxsoRegisterType::ConstInt:
          return variable("the position's w reads an integer constant");
        case DxsoRegisterType::ConstBool:
          return variable("the position's w reads a bool constant");
        case DxsoRegisterType::Loop:
          return variable("the position's w reads the loop counter");
        case DxsoRegisterType::Sampler:
          return variable("the position's w reads a texture");
        default:
          if (!isComputed(reg.id.type)) {
            return variable("the position's w reads a register the analysis does not follow");
          }
          value = component(registerKey(reg.id), c, j);
          break;
        }
        return applyModifier(std::move(value), reg.modifier);
      }

      Value dot(size_t j, uint32_t dims, uint32_t row) {
        Value total;
        total.kind = Kind::Zero;
        for (uint32_t i = 0; i < dims; ++i) {
          total = sum(std::move(total), product([&] { return source(j, 0, i); }, [&] { return source(j, 1, i, row); }));
        }
        return total;
      }

      Value written(size_t j, uint32_t c) {
        const uint32_t memoKey = uint32_t(j) * 4 + c;
        const auto memo = m_memo.find(memoKey);
        if (memo != m_memo.end()) {
          return memo->second;
        }
        Value value = compute(j, c);
        m_memo[memoKey] = value;
        return value;
      }

      Value compute(size_t j, uint32_t c) {
        const DxsoPositionW::Instruction& in = m_code[j];
        if (in.predicated) {
          return variable("the position's w comes from a predicated write");
        }
        uint32_t rows = 0;
        uint32_t dims = 0;
        Value value;
        switch (in.op) {
        case DxsoOpcode::Mov: case DxsoOpcode::Mova:
          value = source(j, 0, c);
          break;
        case DxsoOpcode::Add:
          value = sum(source(j, 0, c), source(j, 1, c));
          break;
        case DxsoOpcode::Sub:
          value = sum(source(j, 0, c), applyModifier(source(j, 1, c), DxsoRegModifier::Neg));
          break;
        case DxsoOpcode::Mul:
          value = product([&] { return source(j, 0, c); }, [&] { return source(j, 1, c); });
          break;
        case DxsoOpcode::Mad:
          value = sum(product([&] { return source(j, 0, c); }, [&] { return source(j, 1, c); }), source(j, 2, c));
          break;
        case DxsoOpcode::Dp3:
          value = dot(j, 3, 0);
          break;
        case DxsoOpcode::Dp4:
          value = dot(j, 4, 0);
          break;
        default:
          if (matrixShape(in.op, rows, dims)) {
            value = dot(j, dims, c);
          } else if (followsComponents(in.op) || in.op == DxsoOpcode::Dp2Add || in.op == DxsoOpcode::Nrm ||
                     in.op == DxsoOpcode::Crs || in.op == DxsoOpcode::Lit || in.op == DxsoOpcode::Dst) {
            std::vector<Read> reads;
            componentReads(in, c, reads);
            for (const Read& read : reads) {
              join(value, source(j, read.src, read.component, read.row));
            }
          } else {
            std::ostringstream reason;
            reason << "the position's w comes from an instruction the analysis does not follow (" << in.op << ")";
            return variable(reason.str());
          }
          break;
        }
        // Saturating keeps 0 and 1.
        return value;
      }

      const std::array<float, 4>& constant(uint32_t reg) {
        auto found = m_constants.find(reg);
        if (found == m_constants.end()) {
          found = m_constants.emplace(reg, m_constant(reg)).first;
        }
        return found->second;
      }

      const std::vector<DxsoPositionW::Instruction>& m_code;
      const std::function<std::array<float, 4>(uint32_t)>& m_constant;
      std::unordered_map<uint32_t, std::array<float, 4>> m_literals;
      std::unordered_map<uint32_t, std::array<float, 4>> m_constants;
      std::unordered_map<uint32_t, Value> m_memo;
    };
  }

  DxsoPositionW extractPositionW(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    DxsoPositionW result;
    if (info.type() != DxsoProgramType::VertexShader || info.majorVersion() < 1 || info.majorVersion() > 3) {
      result.blocker = "the shader model is not analysed";
      return result;
    }
    std::vector<DxsoInstructionContext> code;
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      code.push_back(decoder.getInstructionContext());
    }

    // The register that holds the position: oPos before shader model 3, the output declared as position after.
    const bool sm3 = info.majorVersion() == 3;
    std::unordered_set<uint32_t> positionKeys;
    if (!sm3) {
      positionKeys.insert(registerKey({ DxsoRegisterType::RasterizerOut, 0 }));
    }
    for (const DxsoInstructionContext& ctx : code) {
      const DxsoOpcode op = ctx.instruction.opcode;
      if (op == DxsoOpcode::Def && ctx.dst.id.type == DxsoRegisterType::Const) {
        result.literals.push_back({ ctx.dst.id.num, { ctx.def.float32[0], ctx.def.float32[1], ctx.def.float32[2], ctx.def.float32[3] } });
      }
      if (op == DxsoOpcode::DefB && ctx.dst.id.type == DxsoRegisterType::ConstBool) {
        result.boolLiterals.push_back({ ctx.dst.id.num, ctx.def.int32[0] != 0 });
      }
      if (sm3 && op == DxsoOpcode::Dcl && ctx.dst.id.type == DxsoRegisterType::Output && ctx.dst.mask[3] &&
          ctx.dcl.semantic.usage == DxsoUsage::Position && ctx.dcl.semantic.usageIndex == 0) {
        positionKeys.insert(registerKey(ctx.dst.id));
      }
    }

    size_t last = code.size();
    uint32_t positionKey = 0;
    for (size_t j = code.size(); j-- > 0 && last == code.size();) {
      const DxsoInstructionContext& ctx = code[j];
      if (positionKeys.count(registerKey(ctx.dst.id)) && ctx.dst.mask[3] && writesValue(ctx.dst.id.type) && ctx.srcCount != 0 &&
          !isFlowControl(ctx.instruction.opcode)) {
        last = j;
        positionKey = registerKey(ctx.dst.id);
      }
    }
    if (last == code.size()) {
      result.blocker = "the analysis found no write of the position's w";
      return result;
    }
    result.written = true;
    result.positionKey = positionKey;
    for (size_t j = 0; j <= last; ++j) {
      const DxsoInstructionContext& ctx = code[j];
      const DxsoOpcode op = ctx.instruction.opcode;
      // An if on a bool constant, its else and its endif, take the same branch for every vertex of a draw.
      const bool staticIf = op == DxsoOpcode::If && ctx.srcCount == 1 && ctx.src[0].id.type == DxsoRegisterType::ConstBool &&
                            !ctx.src[0].hasRelative;
      if (staticIf || op == DxsoOpcode::Else || op == DxsoOpcode::EndIf) {
        result.staticBranches = true;
        continue;
      }
      if (isFlowControl(op) || ctx.dst.hasRelative) {
        std::ostringstream reason;
        reason << "the position's w is written after " << op;
        if (op == DxsoOpcode::If) {
          reason << " on the predicate register, which differs per vertex";
        } else if (op == DxsoOpcode::Ifc || op == DxsoOpcode::BreakC || op == DxsoOpcode::BreakP) {
          reason << ", a comparison that differs per vertex";
        } else if (isFlowControl(op)) {
          reason << ", which is flow control the analysis does not follow";
        } else {
          reason << " with an indexed destination";
        }
        result.blocker = reason.str();
        return result;
      }
    }

    const auto copy = [](const DxsoInstructionContext& ctx) {
      DxsoPositionW::Instruction in;
      in.op = ctx.srcCount > 3 ? DxsoOpcode::Reserved0 : ctx.instruction.opcode;
      in.predicated = ctx.instruction.predicated;
      in.dst = ctx.dst;
      in.srcCount = std::min<uint32_t>(ctx.srcCount, 3);
      for (uint32_t s = 0; s < in.srcCount; ++s) {
        in.src[s] = ctx.src[s];
      }
      return in;
    };

    // With branches, which writes reach the position depends on the draw, so every value instruction is kept.
    if (result.staticBranches) {
      for (size_t j = 0; j <= last; ++j) {
        const DxsoInstructionContext& ctx = code[j];
        const DxsoOpcode op = ctx.instruction.opcode;
        if (op == DxsoOpcode::If || op == DxsoOpcode::Else || op == DxsoOpcode::EndIf ||
            (writesValue(ctx.dst.id.type) && ctx.srcCount != 0)) {
          result.code.push_back(copy(ctx));
        }
      }
      return result;
    }

    // Walks back from the position's last write and keeps the instructions whose written components are read.
    std::unordered_set<uint32_t> needed = { positionKey * 4 + 3 };
    std::vector<DxsoPositionW::Instruction> kept;
    for (size_t j = last + 1; j-- > 0;) {
      const DxsoInstructionContext& ctx = code[j];
      if (!writesValue(ctx.dst.id.type) || ctx.srcCount == 0) {
        continue;
      }
      const DxsoPositionW::Instruction in = copy(ctx);
      const uint32_t key = registerKey(ctx.dst.id);
      bool keep = false;
      std::vector<Read> reads;
      for (uint32_t c = 0; c < 4; ++c) {
        if (!ctx.dst.mask[c] || !needed.count(key * 4 + c)) {
          continue;
        }
        keep = true;
        if (!in.predicated) {
          needed.erase(key * 4 + c);
        }
        componentReads(in, c, reads);
      }
      if (!keep) {
        continue;
      }
      for (const Read& read : reads) {
        const DxsoRegister& reg = in.src[read.src];
        if (isComputed(reg.id.type)) {
          needed.insert(registerKey(reg.id) * 4 + reg.swizzle[read.component]);
        }
      }
      kept.push_back(in);
    }
    std::reverse(kept.begin(), kept.end());
    result.code = std::move(kept);
    return result;
  }

  DxsoPositionWValue evaluatePositionW(const DxsoPositionW& w, const std::function<std::array<float, 4>(uint32_t)>& constant,
                                       const std::function<bool(uint32_t)>& boolConstant) {
    DxsoPositionWValue result;
    if (!w.blocker.empty()) {
      result.reason = w.blocker;
      return result;
    }
    if (w.code.empty()) {
      result.reason = "the analysis found no write of the position's w";
      return result;
    }
    // The instructions the draw runs: each if on a bool constant takes the branch the draw's value selects.
    std::vector<DxsoPositionW::Instruction> taken;
    std::vector<uint32_t> branches;
    if (w.staticBranches) {
      std::vector<std::pair<bool, bool>> frames;
      bool running = true;
      for (const DxsoPositionW::Instruction& in : w.code) {
        if (in.op == DxsoOpcode::If) {
          const uint32_t reg = in.src[0].id.num;
          const auto literal = std::find_if(w.boolLiterals.begin(), w.boolLiterals.end(), [&](const auto& entry) { return entry.first == reg; });
          bool condition = literal != w.boolLiterals.end() ? literal->second : boolConstant(reg);
          if (in.src[0].modifier == DxsoRegModifier::Not) {
            condition = !condition;
          }
          if (running) {
            branches.push_back(kDxsoBoolSignature + reg * 2 + (condition ? 1 : 0));
          }
          frames.push_back({ running, condition });
          running = running && condition;
        } else if (in.op == DxsoOpcode::Else) {
          if (frames.empty()) {
            result.reason = "the shader's else has no if";
            return result;
          }
          running = frames.back().first && !frames.back().second;
        } else if (in.op == DxsoOpcode::EndIf) {
          if (frames.empty()) {
            result.reason = "the shader's endif has no if";
            return result;
          }
          running = frames.back().first;
          frames.pop_back();
        } else if (running) {
          taken.push_back(in);
        }
      }
    }
    const std::vector<DxsoPositionW::Instruction>& code = w.staticBranches ? taken : w.code;
    Evaluator evaluator(w, code, constant);
    Value value = evaluator.component(w.positionKey, 3, code.size());
    value.signature.insert(value.signature.end(), branches.begin(), branches.end());
    if (value.kind == Kind::Variable) {
      result.reason = value.reason;
      return result;
    }
    std::sort(value.signature.begin(), value.signature.end());
    value.signature.erase(std::unique(value.signature.begin(), value.signature.end()), value.signature.end());
    result.fixed = true;
    result.reason = "the position's w depends only on vertex inputs, literals and constants that are exactly 0 or 1";
    result.signature = std::move(value.signature);
    return result;
  }

  namespace {
    // Sorts a list of registers and leaves out repeated ones.
    void sortUnique(std::vector<uint32_t>& registers) {
      std::sort(registers.begin(), registers.end());
      registers.erase(std::unique(registers.begin(), registers.end()), registers.end());
    }

    DxsoPositionWInputList listPositionWInputs(const DxsoPositionW& w) {
      DxsoPositionWInputList list;
      if (!w.blocker.empty() || w.code.empty()) {
        return list;
      }
      for (const DxsoPositionW::Instruction& in : w.code) {
        if (in.predicated) {
          return list;
        }
        for (uint32_t i = 0; i < in.srcCount && i < in.src.size(); ++i) {
          const DxsoRegister& reg = in.src[i];
          if (reg.hasRelative) {
            return list;
          }
          switch (reg.id.type) {
          case DxsoRegisterType::Const: {
            const bool literal = std::any_of(w.literals.begin(), w.literals.end(), [&](const auto& entry) { return entry.first == reg.id.num; });
            if (!literal) {
              list.floats.push_back(reg.id.num);
            }
            break;
          }
          case DxsoRegisterType::ConstBool: {
            const bool literal = std::any_of(w.boolLiterals.begin(), w.boolLiterals.end(), [&](const auto& entry) { return entry.first == reg.id.num; });
            if (!literal) {
              list.bools.push_back(reg.id.num);
            }
            break;
          }
          case DxsoRegisterType::ConstInt:
          case DxsoRegisterType::Loop:
          case DxsoRegisterType::Sampler:
            return list;
          default:
            break;
          }
        }
      }
      sortUnique(list.floats);
      sortUnique(list.bools);
      list.listed = true;
      return list;
    }
  }

  bool positionWInputs(const DxsoPositionW& w, const std::function<std::array<float, 4>(uint32_t)>& constant,
                       const std::function<bool(uint32_t)>& boolConstant, std::vector<uint32_t>& out) {
    out.clear();
    const DxsoPositionWInputList list = listPositionWInputs(w);
    if (!list.listed) {
      return false;
    }
    appendPositionWInputs(list, constant, boolConstant, out);
    return true;
  }

  DxsoPositionWReads listPositionWReads(const DxsoPositionW& w) {
    DxsoPositionWReads reads;
    for (const DxsoPositionW::Instruction& in : w.code) {
      const uint32_t reg = in.src[0].id.num;
      if (in.op == DxsoOpcode::If &&
          std::none_of(w.boolLiterals.begin(), w.boolLiterals.end(), [&](const auto& entry) { return entry.first == reg; })) {
        reads.branches.push_back(reg);
      }
    }
    sortUnique(reads.branches);

    // Follows the position's w back through every write that can reach it, whichever branches a draw takes.
    std::unordered_set<uint32_t> needed = { w.positionKey * 4 + 3 };
    std::map<uint32_t, uint32_t> registers;
    for (size_t before = 0; before != needed.size();) {
      before = needed.size();
      for (size_t j = w.code.size(); j-- > 0;) {
        const DxsoPositionW::Instruction& in = w.code[j];
        if (in.op == DxsoOpcode::If || in.op == DxsoOpcode::Else || in.op == DxsoOpcode::EndIf) {
          continue;
        }
        std::vector<Read> sources;
        for (uint32_t c = 0; c < 4; ++c) {
          if (in.dst.mask[c] && needed.count(registerKey(in.dst.id) * 4 + c)) {
            componentReads(in, c, sources);
          }
        }
        for (const Read& read : sources) {
          const DxsoRegister& reg = in.src[read.src];
          const uint32_t component = reg.swizzle[read.component];
          if (isComputed(reg.id.type)) {
            needed.insert(registerKey(reg.id) * 4 + component);
          } else if (reg.id.type == DxsoRegisterType::Const && !reg.hasRelative) {
            registers[reg.id.num + read.row] |= 1u << component;
          }
        }
      }
    }
    for (const auto& [index, components] : registers) {
      const uint32_t reg = index;
      if (std::none_of(w.literals.begin(), w.literals.end(), [&](const auto& entry) { return entry.first == reg; })) {
        reads.registers.push_back({ index, components });
      }
    }
    reads.inputs = listPositionWInputs(w);
    return reads;
  }

  DxsoOutputConstants analyzeOutputConstants(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    if (info.type() != DxsoProgramType::VertexShader || info.majorVersion() < 1 || info.majorVersion() > 3) {
      return {};
    }
    std::vector<DxsoInstructionContext> code;
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      code.push_back(decoder.getInstructionContext());
    }
    DxsoOutputConstants result = Analysis(info, code).run();
    if (!result.valid) {
      return result;
    }
    for (DxsoOutputConstants::Output& output : result.outputs) {
      for (uint32_t reg = 0; reg < kFloatRegisters; ++reg) {
        if ((output.registers[reg / 64] & (1ull << (reg % 64))) != 0) {
          output.kept.components[reg / 16] |= 0xFull << ((reg % 16) * 4);
        }
      }
    }
    Folding(result).run(code, info.majorVersion() == 3);
    return result;
  }

  namespace {
    // Model 2 writes the address register with mova, model 1 with mov.
    bool writesAddress(const DxsoInstructionContext& ctx) {
      return ctx.instruction.opcode == DxsoOpcode::Mova ||
             (ctx.instruction.opcode == DxsoOpcode::Mov && ctx.dst.id.type == DxsoRegisterType::Addr);
    }

    // In model 1, expp and logp return partial results. A scalar instruction may also name a source without repeating
    // one component, and it then reads another component than in model 2.
    bool differsInModel1(const DxsoInstructionContext& ctx) {
      switch (ctx.instruction.opcode) {
      case DxsoOpcode::ExpP: case DxsoOpcode::LogP:
        return true;
      case DxsoOpcode::Rcp: case DxsoOpcode::Rsq: case DxsoOpcode::Exp: case DxsoOpcode::Log: {
        const auto& swizzle = ctx.src[0].swizzle;
        return swizzle[0] != swizzle[1] || swizzle[0] != swizzle[2] || swizzle[0] != swizzle[3];
      }
      default:
        return false;
      }
    }

    // The places of a source's swizzle that VertexMachine reads to write component i of the result, as bits. An
    // instruction not listed reads all four, which can only add dependencies.
    uint32_t componentsRead(DxsoOpcode op, uint32_t i) {
      switch (op) {
      case DxsoOpcode::Mov: case DxsoOpcode::Mova: case DxsoOpcode::Add: case DxsoOpcode::Sub: case DxsoOpcode::Mul:
      case DxsoOpcode::Mad: case DxsoOpcode::Min: case DxsoOpcode::Max: case DxsoOpcode::Slt: case DxsoOpcode::Sge:
      case DxsoOpcode::Lrp: case DxsoOpcode::Frc: case DxsoOpcode::Abs: case DxsoOpcode::Sgn:
        return 1u << i;
      case DxsoOpcode::Rcp: case DxsoOpcode::Rsq: case DxsoOpcode::Exp: case DxsoOpcode::ExpP: case DxsoOpcode::Log:
      case DxsoOpcode::LogP: case DxsoOpcode::Pow: case DxsoOpcode::SinCos:
        return 0x8;
      case DxsoOpcode::Dp3: case DxsoOpcode::Crs:
        return 0x7;
      default:
        return 0xF;
      }
    }

    // The components of the register that src reads for component i of the result, as bits.
    uint32_t registerComponents(const DxsoRegister& src, DxsoOpcode op, uint32_t i) {
      uint32_t bits = 0;
      for (uint32_t place = 0; place < 4; ++place) {
        if ((componentsRead(op, i) >> place) & 1u) {
          bits |= 1u << src.swizzle[place];
        }
      }
      return bits;
    }

    uint32_t sourceCount(const DxsoInstructionContext& ctx) {
      return std::min<uint32_t>(ctx.srcCount, uint32_t(ctx.src.size()));
    }

    // How many operands VertexMachine reads, or 0 for an instruction it does not know. A matrix macro's rows are left out.
    uint32_t operandCount(DxsoOpcode op) {
      switch (op) {
      case DxsoOpcode::Mov: case DxsoOpcode::Mova: case DxsoOpcode::Frc: case DxsoOpcode::Abs: case DxsoOpcode::Sgn:
      case DxsoOpcode::Rcp: case DxsoOpcode::Rsq: case DxsoOpcode::Exp: case DxsoOpcode::ExpP: case DxsoOpcode::Log:
      case DxsoOpcode::LogP: case DxsoOpcode::SinCos: case DxsoOpcode::Nrm: case DxsoOpcode::Lit:
        return 1;
      case DxsoOpcode::Add: case DxsoOpcode::Sub: case DxsoOpcode::Mul: case DxsoOpcode::Min: case DxsoOpcode::Max:
      case DxsoOpcode::Slt: case DxsoOpcode::Sge: case DxsoOpcode::Dp3: case DxsoOpcode::Dp4: case DxsoOpcode::Pow:
      case DxsoOpcode::Crs: case DxsoOpcode::Dst:
        return 2;
      case DxsoOpcode::Mad: case DxsoOpcode::Lrp:
        return 3;
      default:
        return 0;
      }
    }

    // The components an instruction writes, as bits.
    uint32_t writtenComponents(const DxsoInstructionContext& ctx) {
      uint32_t written = 0;
      for (uint32_t i = 0; i < 4; ++i) {
        written |= ctx.dst.mask[i] ? 1u << i : 0u;
      }
      return written;
    }

    // The float constants the shader defines itself. Values the application sets for them are never read.
    std::array<bool, 256> literalRegisters(const DxsoVertexProgram& program) {
      std::array<bool, 256> literal {};
      for (const auto& [reg, value] : program.literals) {
        if (reg < literal.size()) {
          literal[reg] = true;
        }
      }
      return literal;
    }

    // The output slot (DxsoVertexProgram::kOutputs) a register is, or -1.
    int32_t outputSlotOf(const DxsoRegisterId& id) {
      switch (id.type) {
      case DxsoRegisterType::RasterizerOut: return id.num < 3 ? int32_t(id.num) : -1;
      case DxsoRegisterType::AttributeOut: return id.num < 2 ? int32_t(3 + id.num) : -1;
      case DxsoRegisterType::Output: return id.num < 12 ? int32_t(5 + id.num) : -1;
      default: return -1;
      }
    }

    // Fills addressSlice and addressFromConstants. Each component of a temporary is followed on its own, and only up to
    // the instruction that overwrites it: shaders reuse a register for an index that held a constant's value before.
    // The code is straight-line and without predicates, so every write takes place.
    void traceAddresses(DxsoVertexProgram& program) {
      const std::array<bool, 256> literal = literalRegisters(program);

      // Forward: the components of each temporary that hold a value made from a constant.
      std::array<uint32_t, 32> fromConstant {};
      for (const DxsoInstructionContext& ctx : program.code) {
        const DxsoOpcode op = ctx.instruction.opcode;
        uint32_t constant = 0;
        for (uint32_t i = 0; i < 4; ++i) {
          if (!ctx.dst.mask[i]) {
            continue;
          }
          bool made = false;
          for (uint32_t s = 0; s < sourceCount(ctx); ++s) {
            const DxsoRegister& src = ctx.src[s];
            if (src.id.type == DxsoRegisterType::Const) {
              made = made || src.hasRelative;
              for (uint32_t row = 0; row < (s == 1 ? std::max<uint32_t>(1, matrixRows(op)) : 1u); ++row) {
                made = made || src.id.num + row >= literal.size() || !literal[src.id.num + row];
              }
            } else if (src.id.type == DxsoRegisterType::Temp && src.id.num < fromConstant.size()) {
              made = made || (fromConstant[src.id.num] & registerComponents(src, op, i)) != 0;
            } else if (src.id.type == DxsoRegisterType::Addr) {
              made = made || program.addressFromConstants;
            }
          }
          constant |= made ? 1u << i : 0u;
        }
        if (writesAddress(ctx)) {
          program.addressFromConstants = program.addressFromConstants || constant != 0;
        } else if (ctx.dst.id.type == DxsoRegisterType::Temp && ctx.dst.id.num < fromConstant.size()) {
          for (uint32_t i = 0; i < 4; ++i) {
            if (ctx.dst.mask[i]) {
              fromConstant[ctx.dst.id.num] = (fromConstant[ctx.dst.id.num] & ~(1u << i)) | (constant & (1u << i));
            }
          }
        }
      }

      // Backward: every write of the address register, and every instruction that writes a component a slice instruction reads later.
      program.addressSlice.assign(program.code.size(), false);
      std::array<uint32_t, 32> needed {};
      for (size_t index = program.code.size(); index-- > 0;) {
        const DxsoInstructionContext& ctx = program.code[index];
        const DxsoOpcode op = ctx.instruction.opcode;
        uint32_t written = writtenComponents(ctx);
        if (!writesAddress(ctx)) {
          if (ctx.dst.id.type != DxsoRegisterType::Temp || ctx.dst.id.num >= needed.size() || (needed[ctx.dst.id.num] & written) == 0) {
            continue;
          }
          const uint32_t wanted = needed[ctx.dst.id.num] & written;
          needed[ctx.dst.id.num] &= ~written;
          written = wanted;
        }
        program.addressSlice[index] = true;
        for (uint32_t s = 0; s < sourceCount(ctx); ++s) {
          const DxsoRegister& src = ctx.src[s];
          if (src.id.type != DxsoRegisterType::Temp || src.id.num >= needed.size()) {
            continue;
          }
          for (uint32_t i = 0; i < 4; ++i) {
            if ((written >> i) & 1u) {
              needed[src.id.num] |= registerComponents(src, op, i);
            }
          }
        }
      }
    }

    // Fills namedReads, inputReads and relativeReads: each output's components are followed back through the code to the
    // constants and inputs they are made from. An address register adds none: a caller asks only for programs whose
    // addresses come from the vertex (addressFromConstants).
    void traceOutputs(DxsoVertexProgram& program) {
      const std::array<bool, 256> literal = literalRegisters(program);
      std::map<std::pair<uint32_t, uint32_t>, uint32_t> relative; // slots by instruction and source
      for (uint32_t slot = 0; slot < DxsoVertexProgram::kOutputs; ++slot) {
        uint32_t neededOutput = 0xF;
        std::array<uint32_t, 32> needed {};
        for (size_t index = program.code.size(); index-- > 0;) {
          const DxsoInstructionContext& ctx = program.code[index];
          const DxsoOpcode op = ctx.instruction.opcode;
          const bool temporary = ctx.dst.id.type == DxsoRegisterType::Temp && ctx.dst.id.num < needed.size();
          if (!temporary && outputSlotOf(ctx.dst.id) != int32_t(slot)) {
            continue;
          }
          uint32_t& wanted = temporary ? needed[ctx.dst.id.num] : neededOutput;
          const uint32_t made = wanted & writtenComponents(ctx);
          wanted &= ~made;
          for (uint32_t s = 0; made != 0 && s < sourceCount(ctx); ++s) {
            const DxsoRegister& src = ctx.src[s];
            uint32_t read = 0;
            for (uint32_t i = 0; i < 4; ++i) {
              read |= (made >> i) & 1u ? registerComponents(src, op, i) : 0u;
            }
            if (src.id.type == DxsoRegisterType::Temp && src.id.num < needed.size()) {
              needed[src.id.num] |= read;
            } else if (src.id.type == DxsoRegisterType::Input && src.id.num < DxsoVertexProgram::kInputs) {
              program.inputReads[slot] |= uint64_t(read) << (src.id.num * 4);
            } else if (src.id.type == DxsoRegisterType::Const && src.hasRelative) {
              relative[{ uint32_t(index), s }] |= 1u << slot;
            } else if (src.id.type == DxsoRegisterType::Const) {
              for (uint32_t row = 0; row < (s == 1 ? std::max<uint32_t>(1, matrixRows(op)) : 1u); ++row) {
                const uint32_t reg = src.id.num + row;
                if (reg < literal.size() && !literal[reg]) {
                  program.namedReads[slot][reg / 16] |= uint64_t(read) << ((reg % 16) * 4);
                }
              }
            }
          }
        }
      }
      for (const auto& [place, slots] : relative) {
        program.relativeReads.push_back({ place.first, place.second, slots });
      }
    }
  }

  DxsoVertexProgram extractVertexProgram(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    DxsoVertexProgram program;
    if (info.type() != DxsoProgramType::VertexShader || info.majorVersion() < 1 || info.majorVersion() > 3) {
      program.blocker = "not a vertex shader of model 1 to 3";
      return program;
    }
    program.majorVersion = info.majorVersion();
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      const DxsoInstructionContext& ctx = decoder.getInstructionContext();
      const DxsoOpcode op = ctx.instruction.opcode;
      if (op == DxsoOpcode::Comment || op == DxsoOpcode::Nop || op == DxsoOpcode::Phase) {
        continue;
      }
      if (op == DxsoOpcode::End) {
        break;
      }
      if (op == DxsoOpcode::Dcl) {
        if (ctx.dst.id.type == DxsoRegisterType::Input) {
          program.inputs.emplace_back(ctx.dst.id.num, ctx.dcl.semantic);
        } else if (ctx.dst.id.type == DxsoRegisterType::Output && ctx.dcl.semantic.usage == DxsoUsage::Position &&
                   ctx.dcl.semantic.usageIndex == 0) {
          program.positionSlot = 5 + ctx.dst.id.num;
        }
        if (ctx.dst.id.type == DxsoRegisterType::Output) {
          program.outputs.emplace_back(ctx.dst.id.num, ctx.dcl.semantic);
        }
        continue;
      }
      if (op == DxsoOpcode::Def) {
        program.literals.push_back({ ctx.dst.id.num, { ctx.def.float32[0], ctx.def.float32[1], ctx.def.float32[2], ctx.def.float32[3] } });
        continue;
      }
      if (op == DxsoOpcode::DefI || op == DxsoOpcode::DefB) {
        continue;
      }
      if (ctx.instruction.predicated) {
        program.blocker = "predicated instructions";
        return program;
      }
      if (info.majorVersion() == 1 && differsInModel1(ctx)) {
        program.blocker = "instruction " + std::to_string(uint32_t(op)) + ", which model 1 computes differently";
        return program;
      }
      switch (op) {
      case DxsoOpcode::Mov: case DxsoOpcode::Add: case DxsoOpcode::Sub: case DxsoOpcode::Mad: case DxsoOpcode::Mul:
      case DxsoOpcode::Rcp: case DxsoOpcode::Rsq: case DxsoOpcode::Dp3: case DxsoOpcode::Dp4: case DxsoOpcode::Min:
      case DxsoOpcode::Max: case DxsoOpcode::Slt: case DxsoOpcode::Sge: case DxsoOpcode::Exp: case DxsoOpcode::Log:
      case DxsoOpcode::ExpP: case DxsoOpcode::LogP: case DxsoOpcode::Lrp: case DxsoOpcode::Frc: case DxsoOpcode::M4x4:
      case DxsoOpcode::M4x3: case DxsoOpcode::M3x4: case DxsoOpcode::M3x3: case DxsoOpcode::M3x2: case DxsoOpcode::Pow:
      case DxsoOpcode::Crs: case DxsoOpcode::Sgn: case DxsoOpcode::Abs: case DxsoOpcode::Nrm: case DxsoOpcode::SinCos:
      case DxsoOpcode::Mova: case DxsoOpcode::Lit: case DxsoOpcode::Dst:
        program.lighting = program.lighting || op == DxsoOpcode::Lit || op == DxsoOpcode::Dst;
        program.code.push_back(ctx);
        for (uint32_t s = 0; s < ctx.srcCount && s < ctx.src.size(); ++s) {
          if (ctx.src[s].hasRelative && ctx.src[s].id.type == DxsoRegisterType::Const) {
            program.relativeFirst = std::min(program.relativeFirst, ctx.src[s].id.num);
          }
        }
        break;
      default:
        program.blocker = "instruction " + std::to_string(uint32_t(op)) + " (flow control, texture reads or one the evaluator does not know)";
        return program;
      }
    }
    traceAddresses(program);
    traceOutputs(program);
    return program;
  }

  int32_t DxsoVertexProgram::outputSlot(DxsoUsage usage, uint32_t usageIndex) const {
    if (usage == DxsoUsage::Position && usageIndex == 0) {
      return int32_t(positionSlot);
    }
    if (majorVersion >= 3) {
      for (const auto& [reg, semantic] : outputs) {
        if (semantic.usage == usage && semantic.usageIndex == usageIndex && 5 + reg < kOutputs) {
          return int32_t(5 + reg);
        }
      }
      return -1;
    }
    // Model 2 names its outputs by register: oD0 and oD1 are the colours, oT0 to oT7 the texture coordinates.
    if (usage == DxsoUsage::Color && usageIndex < 2) {
      return int32_t(3 + usageIndex);
    }
    if (usage == DxsoUsage::Texcoord && usageIndex < 8) {
      return int32_t(5 + usageIndex);
    }
    return -1;
  }

  namespace {
    using Lane4 = std::array<float, 4>;

    struct VertexMachine {
      const DxsoVertexProgram& program;
      const Lane4* constants;
      const std::array<Lane4, DxsoVertexProgram::kInputs>& inputs;
      std::array<Lane4, DxsoVertexProgram::kOutputs>& outputs;
      std::array<Lane4, 32> temps {};
      // Set only where literal is.
      std::array<Lane4, 256> literalConstants;
      std::array<bool, 256> literal {};
      std::array<int32_t, 4> address {};
      bool failed = false;
      // With pReached, the registers that program.relativeReads take are recorded, and only the instructions in
      // addressSlice run.
      DxsoOutputReach* pReached = nullptr;

      // Returns the register before its swizzle and modifier.
      Lane4 read(const DxsoRegister& reg) {
        uint32_t num = reg.id.num;
        if (reg.hasRelative) {
          num = uint32_t(int32_t(num) + address[reg.relative.swizzle[0]]);
        }
        switch (reg.id.type) {
        case DxsoRegisterType::Temp:
          if (num < temps.size()) {
            return temps[num];
          }
          break;
        case DxsoRegisterType::Input:
          if (num < inputs.size()) {
            return inputs[num];
          }
          break;
        case DxsoRegisterType::Const:
          if (num < 256) {
            return literal[num] ? literalConstants[num] : constants[num];
          }
          break;
        case DxsoRegisterType::Addr:
          return { float(address[0]), float(address[1]), float(address[2]), float(address[3]) };
        default:
          break;
        }
        failed = true;
        return {};
      }

      Lane4 source(const DxsoRegister& reg) {
        const Lane4 raw = read(reg);
        Lane4 value;
        for (uint32_t i = 0; i < 4; ++i) {
          float x = raw[reg.swizzle[i]];
          switch (reg.modifier) {
          case DxsoRegModifier::None: break;
          case DxsoRegModifier::Neg: x = -x; break;
          case DxsoRegModifier::Bias: x = x - 0.5f; break;
          case DxsoRegModifier::BiasNeg: x = -(x - 0.5f); break;
          case DxsoRegModifier::Sign: x = 2.f * x - 1.f; break;
          case DxsoRegModifier::SignNeg: x = -(2.f * x - 1.f); break;
          case DxsoRegModifier::Comp: x = 1.f - x; break;
          case DxsoRegModifier::X2: x = 2.f * x; break;
          case DxsoRegModifier::X2Neg: x = -2.f * x; break;
          case DxsoRegModifier::Abs: x = std::abs(x); break;
          case DxsoRegModifier::AbsNeg: x = -std::abs(x); break;
          default: failed = true; break;
          }
          value[i] = x;
        }
        return value;
      }

      // The constant register num rows after the source, for the matrix macros.
      Lane4 row(const DxsoRegister& reg, uint32_t offset) {
        DxsoRegister next = reg;
        next.id.num += offset;
        return source(next);
      }

      void write(const DxsoRegister& dst, const Lane4& value) {
        Lane4* pTarget = nullptr;
        const uint32_t num = dst.id.num;
        switch (dst.id.type) {
        case DxsoRegisterType::Temp: pTarget = num < temps.size() ? &temps[num] : nullptr; break;
        case DxsoRegisterType::RasterizerOut: pTarget = num < 3 ? &outputs[num] : nullptr; break;
        case DxsoRegisterType::AttributeOut: pTarget = num < 2 ? &outputs[3 + num] : nullptr; break;
        case DxsoRegisterType::Output: pTarget = num < 12 ? &outputs[5 + num] : nullptr; break;
        default: break;
        }
        if (pTarget == nullptr) {
          failed = true;
          return;
        }
        const float scale = dst.shift != 0 ? std::ldexp(1.f, dst.shift) : 1.f;
        for (uint32_t i = 0; i < 4; ++i) {
          if (dst.mask[i]) {
            float x = value[i] * scale;
            if (dst.saturate) {
              x = std::clamp(x, 0.f, 1.f);
            }
            (*pTarget)[i] = x;
          }
        }
      }

      static float safeRcp(float x) { return x == 0.f ? FLT_MAX : 1.f / x; }
      static float dot3(const Lane4& a, const Lane4& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
      static float dot4(const Lane4& a, const Lane4& b) { return dot3(a, b) + a[3] * b[3]; }
      static Lane4 splat(float x) { return { x, x, x, x }; }

      // Marks the registers a relative constant read takes. A matrix macro reads its rows from there on.
      void record(const DxsoVertexProgram::RelativeRead& relative) {
        const DxsoInstructionContext& ctx = program.code[relative.instruction];
        const DxsoRegister& reg = ctx.src[relative.source];
        const uint32_t rows = relative.source == 1 ? std::max<uint32_t>(1, matrixRows(ctx.instruction.opcode)) : 1;
        for (uint32_t row = 0; row < rows; ++row) {
          const int64_t num = int64_t(reg.id.num) + address[reg.relative.swizzle[0]] + row;
          if (num < 0 || num >= 256) {
            failed = true;
            return;
          }
          if (literal[size_t(num)]) {
            continue;
          }
          for (uint32_t slot = 0; slot < DxsoVertexProgram::kOutputs; ++slot) {
            if ((relative.slots >> slot) & 1u) {
              (*pReached)[slot][size_t(num) / 64] |= uint64_t(1) << (num % 64);
            }
          }
        }
      }

      void run() {
        for (const auto& [reg, value] : program.literals) {
          if (reg < 256) {
            literal[reg] = true;
            literalConstants[reg] = value;
          }
        }
        size_t relative = 0;
        for (size_t index = 0; index < program.code.size(); ++index) {
          const DxsoInstructionContext& ctx = program.code[index];
          if (pReached != nullptr) {
            for (; relative < program.relativeReads.size() && program.relativeReads[relative].instruction == index; ++relative) {
              record(program.relativeReads[relative]);
            }
            if (failed) {
              return;
            }
            if (index >= program.addressSlice.size() || !program.addressSlice[index]) {
              continue;
            }
          }
          const auto src = [&](uint32_t i) { return source(ctx.src[i]); };
          if (writesAddress(ctx)) {
            // mova rounds to the nearest whole number, and mov rounds down.
            const float offset = ctx.instruction.opcode == DxsoOpcode::Mova ? 0.5f : 0.f;
            const Lane4 a = src(0);
            for (uint32_t i = 0; i < 4; ++i) {
              if (ctx.dst.mask[i]) {
                address[i] = int32_t(std::floor(a[i] + offset));
              }
            }
            continue;
          }
          Lane4 result {};
          switch (ctx.instruction.opcode) {
          case DxsoOpcode::Mov: result = src(0); break;
          case DxsoOpcode::Add: { const Lane4 a = src(0), b = src(1); for (uint32_t i = 0; i < 4; ++i) { result[i] = a[i] + b[i]; } break; }
          case DxsoOpcode::Sub: { const Lane4 a = src(0), b = src(1); for (uint32_t i = 0; i < 4; ++i) { result[i] = a[i] - b[i]; } break; }
          case DxsoOpcode::Mul: { const Lane4 a = src(0), b = src(1); for (uint32_t i = 0; i < 4; ++i) { result[i] = a[i] * b[i]; } break; }
          case DxsoOpcode::Mad: { const Lane4 a = src(0), b = src(1), c = src(2); for (uint32_t i = 0; i < 4; ++i) { result[i] = a[i] * b[i] + c[i]; } break; }
          case DxsoOpcode::Min: { const Lane4 a = src(0), b = src(1); for (uint32_t i = 0; i < 4; ++i) { result[i] = (std::min)(a[i], b[i]); } break; }
          case DxsoOpcode::Max: { const Lane4 a = src(0), b = src(1); for (uint32_t i = 0; i < 4; ++i) { result[i] = (std::max)(a[i], b[i]); } break; }
          case DxsoOpcode::Slt: { const Lane4 a = src(0), b = src(1); for (uint32_t i = 0; i < 4; ++i) { result[i] = a[i] < b[i] ? 1.f : 0.f; } break; }
          case DxsoOpcode::Sge: { const Lane4 a = src(0), b = src(1); for (uint32_t i = 0; i < 4; ++i) { result[i] = a[i] >= b[i] ? 1.f : 0.f; } break; }
          case DxsoOpcode::Lrp: { const Lane4 a = src(0), b = src(1), c = src(2); for (uint32_t i = 0; i < 4; ++i) { result[i] = a[i] * (b[i] - c[i]) + c[i]; } break; }
          case DxsoOpcode::Frc: { const Lane4 a = src(0); for (uint32_t i = 0; i < 4; ++i) { result[i] = a[i] - std::floor(a[i]); } break; }
          case DxsoOpcode::Abs: { const Lane4 a = src(0); for (uint32_t i = 0; i < 4; ++i) { result[i] = std::abs(a[i]); } break; }
          case DxsoOpcode::Sgn: { const Lane4 a = src(0); for (uint32_t i = 0; i < 4; ++i) { result[i] = float((a[i] > 0.f) - (a[i] < 0.f)); } break; }
          case DxsoOpcode::Dp3: result = splat(dot3(src(0), src(1))); break;
          case DxsoOpcode::Dp4: result = splat(dot4(src(0), src(1))); break;
          // Scalar instructions read the source's replicated component, the last of its swizzle.
          case DxsoOpcode::Rcp: result = splat(safeRcp(src(0)[3])); break;
          case DxsoOpcode::Rsq: { const float x = std::abs(src(0)[3]); result = splat(x == 0.f ? FLT_MAX : 1.f / std::sqrt(x)); break; }
          case DxsoOpcode::Exp: case DxsoOpcode::ExpP: result = splat(std::exp2(src(0)[3])); break;
          case DxsoOpcode::Log: case DxsoOpcode::LogP: { const float x = std::abs(src(0)[3]); result = splat(x == 0.f ? -FLT_MAX : std::log2(x)); break; }
          case DxsoOpcode::Pow: result = splat(std::pow(std::abs(src(0)[3]), src(1)[3])); break;
          case DxsoOpcode::SinCos: { const float x = src(0)[3]; result = { std::cos(x), std::sin(x), 0.f, 0.f }; break; }
          case DxsoOpcode::Crs: {
            const Lane4 a = src(0), b = src(1);
            result = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0], 0.f };
            break;
          }
          case DxsoOpcode::Nrm: {
            const Lane4 a = src(0);
            const float length = std::sqrt(dot3(a, a));
            const float scale = length == 0.f ? FLT_MAX : 1.f / length;
            result = { a[0] * scale, a[1] * scale, a[2] * scale, a[3] * scale };
            break;
          }
          case DxsoOpcode::M4x4: case DxsoOpcode::M4x3: case DxsoOpcode::M3x4: case DxsoOpcode::M3x3: case DxsoOpcode::M3x2: {
            const DxsoOpcode op = ctx.instruction.opcode;
            const bool four = op == DxsoOpcode::M4x4 || op == DxsoOpcode::M4x3;
            const uint32_t rows = op == DxsoOpcode::M4x4 || op == DxsoOpcode::M3x4 ? 4 : op == DxsoOpcode::M3x2 ? 2 : 3;
            const Lane4 a = src(0);
            for (uint32_t i = 0; i < rows; ++i) {
              const Lane4 r = row(ctx.src[1], i);
              result[i] = four ? dot4(a, r) : dot3(a, r);
            }
            break;
          }
          case DxsoOpcode::Lit: {
            // D3D9's lit: the power is clamped to about +-128, and z is nonzero only where both x and y are above 0.
            const Lane4 a = src(0);
            constexpr float kMaxPower = 127.9961f;
            const float power = std::clamp(a[3], -kMaxPower, kMaxPower);
            result = { 1.f, (std::max)(a[0], 0.f), a[0] > 0.f && a[1] > 0.f ? std::pow(a[1], power) : 0.f, 1.f };
            break;
          }
          case DxsoOpcode::Dst: {
            const Lane4 a = src(0), b = src(1);
            result = { 1.f, a[1] * b[1], a[2], b[3] };
            break;
          }
          default:
            failed = true;
            break;
          }
          if (failed) {
            return;
          }
          write(ctx.dst, result);
          if (failed) {
            return;
          }
        }
      }
    };
  }

  bool runVertexProgram(const DxsoVertexProgram& program, const std::array<float, 4>* constants,
                        const std::array<std::array<float, 4>, DxsoVertexProgram::kInputs>& inputs,
                        std::array<std::array<float, 4>, DxsoVertexProgram::kOutputs>& outputs, bool withLighting) {
    if (!program.valid() || (program.lighting && !withLighting)) {
      return false;
    }
    outputs = {};
    VertexMachine machine { program, constants, inputs, outputs };
    machine.run();
    return !machine.failed;
  }

  DxsoVertexBatch::DxsoVertexBatch(const DxsoVertexProgram& program, uint32_t slots)
    : m_slots(slots & ((1u << DxsoVertexProgram::kOutputs) - 1u)) {
    if (!program.valid()) {
      return;
    }
    m_literalOf.fill(-1);
    for (const auto& [reg, value] : program.literals) {
      if (reg < m_literalOf.size()) {
        m_literalOf[reg] = int16_t(m_literals.size());
        m_literals.push_back(value);
      }
    }
    // Backward, each component is followed up to the instruction that writes it, as traceOutputs does.
    std::array<uint32_t, 32> neededTemps {};
    std::array<uint32_t, DxsoVertexProgram::kOutputs> neededOutputs {};
    uint32_t neededAddress = 0;
    for (uint32_t slot = 0; slot < neededOutputs.size(); ++slot) {
      neededOutputs[slot] = (m_slots >> slot) & 1u ? 0xFu : 0u;
    }
    for (size_t index = program.code.size(); index-- > 0;) {
      const DxsoInstructionContext& ctx = program.code[index];
      const DxsoOpcode op = ctx.instruction.opcode;
      Step step;
      step.opcode = op;
      uint32_t* pNeeded = nullptr;
      if (writesAddress(ctx)) {
        step.target = DxsoRegisterType::Addr;
        pNeeded = &neededAddress;
      } else if (ctx.dst.id.type == DxsoRegisterType::Temp && ctx.dst.id.num < neededTemps.size()) {
        step.target = DxsoRegisterType::Temp;
        step.num = ctx.dst.id.num;
        pNeeded = &neededTemps[step.num];
      } else if (const int32_t slot = outputSlotOf(ctx.dst.id); slot >= 0) {
        step.target = DxsoRegisterType::Output;
        step.num = uint32_t(slot);
        pNeeded = &neededOutputs[step.num];
      }
      step.mask = pNeeded != nullptr ? *pNeeded & writtenComponents(ctx) : 0u;
      if (step.mask == 0) {
        continue;
      }
      *pNeeded &= ~step.mask;
      step.saturate = ctx.dst.saturate;
      step.scale = std::ldexp(1.f, ctx.dst.shift);
      step.firstSource = uint32_t(m_sources.size());

      const uint32_t rows = matrixRows(op);
      const uint32_t operands = rows != 0 ? 2 : operandCount(op);
      if (operands == 0 || operands > ctx.src.size()) {
        return;
      }
      for (uint32_t s = 0; s < operands; ++s) {
        const DxsoRegister& reg = ctx.src[s];
        uint32_t components = 0;
        for (uint32_t i = 0; i < 4; ++i) {
          components |= (step.mask >> i) & 1u ? registerComponents(reg, op, i) : 0u;
        }
        for (uint32_t row = 0; row < (s == 1 ? std::max(1u, rows) : 1u); ++row) {
          Source source;
          source.type = reg.id.type;
          source.modifier = reg.modifier;
          source.num = reg.id.num + row;
          for (uint32_t i = 0; i < 4; ++i) {
            source.swizzle[i] = uint8_t(reg.swizzle[i]);
          }
          if (reg.hasRelative && reg.id.type != DxsoRegisterType::Addr) {
            source.relative = int8_t(reg.relative.swizzle[0]);
            neededAddress |= 1u << source.relative;
          }
          switch (reg.id.type) {
          case DxsoRegisterType::Temp:
            if (source.num >= neededTemps.size() || source.relative >= 0) {
              return;
            }
            neededTemps[source.num] |= components;
            m_temps = std::max(m_temps, source.num + 1);
            break;
          case DxsoRegisterType::Input:
            if (source.num >= DxsoVertexProgram::kInputs) {
              return;
            }
            m_inputs |= source.relative >= 0 ? (1u << DxsoVertexProgram::kInputs) - 1u : 1u << source.num;
            break;
          case DxsoRegisterType::Const:
            if (source.num >= m_literalOf.size()) {
              return;
            }
            if (source.relative < 0 && m_literalOf[source.num] >= 0) {
              source.literal = true;
              source.value = m_literals[size_t(m_literalOf[source.num])];
            }
            break;
          case DxsoRegisterType::Addr:
            neededAddress |= components;
            break;
          default:
            return;
          }
          if (source.modifier > DxsoRegModifier::AbsNeg || source.modifier == DxsoRegModifier::Dz || source.modifier == DxsoRegModifier::Dw) {
            return;
          }
          m_sources.push_back(source);
        }
      }
      step.sources = uint32_t(m_sources.size()) - step.firstSource;
      if (step.target == DxsoRegisterType::Temp) {
        m_temps = std::max(m_temps, step.num + 1);
      }
      m_steps.push_back(step);
    }
    std::reverse(m_steps.begin(), m_steps.end());
    m_valid = true;
  }

  bool DxsoVertexBatch::read(const Source& source, uint32_t place, const std::array<float, 4>* constants, const Inputs& inputs,
                             const std::array<Lanes, 32>& temps, const std::array<std::array<int32_t, kVertices>, 4>& address,
                             std::array<float, kVertices>& value) const {
    const uint32_t component = source.swizzle[place];
    if (source.relative >= 0) {
      const std::array<int32_t, kVertices>& offsets = address[size_t(source.relative)];
      const uint32_t registers = source.type == DxsoRegisterType::Input ? DxsoVertexProgram::kInputs : 256u;
      for (uint32_t v = 0; v < kVertices; ++v) {
        const uint32_t num = uint32_t(int32_t(source.num) + offsets[v]);
        if (num >= registers) {
          return false;
        }
        value[v] = source.type == DxsoRegisterType::Input ? inputs[num][component][v]
                 : m_literalOf[num] >= 0 ? m_literals[size_t(m_literalOf[num])][component] : constants[num][component];
      }
    } else if (source.type == DxsoRegisterType::Temp) {
      value = temps[source.num][component];
    } else if (source.type == DxsoRegisterType::Input) {
      value = inputs[source.num][component];
    } else if (source.type == DxsoRegisterType::Addr) {
      for (uint32_t v = 0; v < kVertices; ++v) {
        value[v] = float(address[component][v]);
      }
    } else {
      value.fill(source.literal ? source.value[component] : constants[source.num][component]);
    }
    if (source.modifier == DxsoRegModifier::None) {
      return true;
    }
    if (source.modifier == DxsoRegModifier::Neg) {
      for (float& x : value) {
        x = -x;
      }
      return true;
    }
    for (float& x : value) {
      switch (source.modifier) {
      case DxsoRegModifier::Bias: x = x - 0.5f; break;
      case DxsoRegModifier::BiasNeg: x = -(x - 0.5f); break;
      case DxsoRegModifier::Sign: x = 2.f * x - 1.f; break;
      case DxsoRegModifier::SignNeg: x = -(2.f * x - 1.f); break;
      case DxsoRegModifier::Comp: x = 1.f - x; break;
      case DxsoRegModifier::X2: x = 2.f * x; break;
      case DxsoRegModifier::X2Neg: x = -2.f * x; break;
      case DxsoRegModifier::Abs: x = std::abs(x); break;
      default: x = -std::abs(x); break;
      }
    }
    return true;
  }

  bool DxsoVertexBatch::run(const std::array<float, 4>* constants, const Inputs& inputs, Outputs& outputs) const {
    using Lane = std::array<float, kVertices>;
    if (!m_valid) {
      return false;
    }
    std::array<Lanes, 32> temps;
    for (uint32_t i = 0; i < m_temps; ++i) {
      temps[i] = {};
    }
    for (uint32_t slot = 0; slot < outputs.size(); ++slot) {
      if ((m_slots >> slot) & 1u) {
        outputs[slot] = {};
      }
    }
    std::array<std::array<int32_t, kVertices>, 4> address {};
    Lanes result {};
    Lane a[4] = {};
    Lane b[4] = {};
    Lane c {};
    for (const Step& step : m_steps) {
      const Source* pSources = &m_sources[step.firstSource];
      const auto load = [&](uint32_t source, uint32_t place, Lane& value) {
        return read(pSources[source], place, constants, inputs, temps, address, value);
      };
      const auto loadPlaces = [&](uint32_t source, uint32_t places, Lane (&values)[4]) {
        bool loaded = true;
        for (uint32_t i = 0; i < places; ++i) {
          loaded = loaded && load(source, i, values[i]);
        }
        return loaded;
      };
      const auto wants = [&](uint32_t component) { return ((step.mask >> component) & 1u) != 0; };
      // The component-wise instructions. compute gives one component of one vertex from its operands.
      const auto eachComponent = [&](auto&& compute) {
        for (uint32_t i = 0; i < 4; ++i) {
          if (!wants(i)) {
            continue;
          }
          if (!load(0, i, a[0]) || (step.sources > 1 && !load(1, i, b[0])) || (step.sources > 2 && !load(2, i, c))) {
            return false;
          }
          for (uint32_t v = 0; v < kVertices; ++v) {
            result[i][v] = compute(v);
          }
        }
        return true;
      };
      // The instructions that write one value to every component.
      const auto splat = [&](auto&& compute) {
        Lane value;
        for (uint32_t v = 0; v < kVertices; ++v) {
          value[v] = compute(v);
        }
        for (uint32_t i = 0; i < 4; ++i) {
          if (wants(i)) {
            result[i] = value;
          }
        }
      };
      const auto dot3 = [](const Lane (&x)[4], const Lane (&y)[4], uint32_t v) {
        return x[0][v] * y[0][v] + x[1][v] * y[1][v] + x[2][v] * y[2][v];
      };
      const auto dot4 = [&](const Lane (&x)[4], const Lane (&y)[4], uint32_t v) {
        return dot3(x, y, v) + x[3][v] * y[3][v];
      };

      if (step.target == DxsoRegisterType::Addr) {
        // mova rounds to the nearest whole number, and mov rounds down.
        const float offset = step.opcode == DxsoOpcode::Mova ? 0.5f : 0.f;
        std::array<std::array<int32_t, kVertices>, 4> next = address;
        for (uint32_t i = 0; i < 4; ++i) {
          if (!wants(i)) {
            continue;
          }
          if (!load(0, i, a[0])) {
            return false;
          }
          for (uint32_t v = 0; v < kVertices; ++v) {
            next[i][v] = int32_t(std::floor(a[0][v] + offset));
          }
        }
        address = next;
        continue;
      }

      bool loaded = true;
      switch (step.opcode) {
      case DxsoOpcode::Mov: loaded = eachComponent([&](uint32_t v) { return a[0][v]; }); break;
      case DxsoOpcode::Add: loaded = eachComponent([&](uint32_t v) { return a[0][v] + b[0][v]; }); break;
      case DxsoOpcode::Sub: loaded = eachComponent([&](uint32_t v) { return a[0][v] - b[0][v]; }); break;
      case DxsoOpcode::Mul: loaded = eachComponent([&](uint32_t v) { return a[0][v] * b[0][v]; }); break;
      case DxsoOpcode::Mad: loaded = eachComponent([&](uint32_t v) { return a[0][v] * b[0][v] + c[v]; }); break;
      case DxsoOpcode::Min: loaded = eachComponent([&](uint32_t v) { return (std::min)(a[0][v], b[0][v]); }); break;
      case DxsoOpcode::Max: loaded = eachComponent([&](uint32_t v) { return (std::max)(a[0][v], b[0][v]); }); break;
      case DxsoOpcode::Slt: loaded = eachComponent([&](uint32_t v) { return a[0][v] < b[0][v] ? 1.f : 0.f; }); break;
      case DxsoOpcode::Sge: loaded = eachComponent([&](uint32_t v) { return a[0][v] >= b[0][v] ? 1.f : 0.f; }); break;
      case DxsoOpcode::Lrp: loaded = eachComponent([&](uint32_t v) { return a[0][v] * (b[0][v] - c[v]) + c[v]; }); break;
      case DxsoOpcode::Frc: loaded = eachComponent([&](uint32_t v) { return a[0][v] - std::floor(a[0][v]); }); break;
      case DxsoOpcode::Abs: loaded = eachComponent([&](uint32_t v) { return std::abs(a[0][v]); }); break;
      case DxsoOpcode::Sgn: loaded = eachComponent([&](uint32_t v) { return float((a[0][v] > 0.f) - (a[0][v] < 0.f)); }); break;
      case DxsoOpcode::Dp3:
        loaded = loadPlaces(0, 3, a) && loadPlaces(1, 3, b);
        splat([&](uint32_t v) { return dot3(a, b, v); });
        break;
      case DxsoOpcode::Dp4:
        loaded = loadPlaces(0, 4, a) && loadPlaces(1, 4, b);
        splat([&](uint32_t v) { return dot4(a, b, v); });
        break;
      // Scalar instructions read the source's replicated component, the last of its swizzle.
      case DxsoOpcode::Rcp:
        loaded = load(0, 3, a[0]);
        splat([&](uint32_t v) { return a[0][v] == 0.f ? FLT_MAX : 1.f / a[0][v]; });
        break;
      case DxsoOpcode::Rsq:
        loaded = load(0, 3, a[0]);
        splat([&](uint32_t v) { const float x = std::abs(a[0][v]); return x == 0.f ? FLT_MAX : 1.f / std::sqrt(x); });
        break;
      case DxsoOpcode::Exp: case DxsoOpcode::ExpP:
        loaded = load(0, 3, a[0]);
        splat([&](uint32_t v) { return std::exp2(a[0][v]); });
        break;
      case DxsoOpcode::Log: case DxsoOpcode::LogP:
        loaded = load(0, 3, a[0]);
        splat([&](uint32_t v) { const float x = std::abs(a[0][v]); return x == 0.f ? -FLT_MAX : std::log2(x); });
        break;
      case DxsoOpcode::Pow:
        loaded = load(0, 3, a[0]) && load(1, 3, b[0]);
        splat([&](uint32_t v) { return std::pow(std::abs(a[0][v]), b[0][v]); });
        break;
      case DxsoOpcode::SinCos:
        loaded = load(0, 3, a[0]);
        for (uint32_t v = 0; v < kVertices; ++v) {
          result[0][v] = std::cos(a[0][v]);
          result[1][v] = std::sin(a[0][v]);
        }
        result[2] = {};
        result[3] = {};
        break;
      case DxsoOpcode::Crs:
        loaded = loadPlaces(0, 3, a) && loadPlaces(1, 3, b);
        for (uint32_t v = 0; v < kVertices; ++v) {
          result[0][v] = a[1][v] * b[2][v] - a[2][v] * b[1][v];
          result[1][v] = a[2][v] * b[0][v] - a[0][v] * b[2][v];
          result[2][v] = a[0][v] * b[1][v] - a[1][v] * b[0][v];
        }
        result[3] = {};
        break;
      case DxsoOpcode::Nrm:
        loaded = loadPlaces(0, 4, a);
        for (uint32_t v = 0; v < kVertices; ++v) {
          const float length = std::sqrt(dot3(a, a, v));
          b[0][v] = length == 0.f ? FLT_MAX : 1.f / length;
        }
        for (uint32_t i = 0; i < 4; ++i) {
          for (uint32_t v = 0; v < kVertices; ++v) {
            result[i][v] = a[i][v] * b[0][v];
          }
        }
        break;
      case DxsoOpcode::M4x4: case DxsoOpcode::M4x3: case DxsoOpcode::M3x4: case DxsoOpcode::M3x3: case DxsoOpcode::M3x2: {
        const bool four = step.opcode == DxsoOpcode::M4x4 || step.opcode == DxsoOpcode::M4x3;
        loaded = loadPlaces(0, four ? 4 : 3, a);
        // A component without a row is zero.
        result = {};
        for (uint32_t i = 0; loaded && i + 1 < step.sources; ++i) {
          if (!wants(i)) {
            continue;
          }
          loaded = loadPlaces(1 + i, four ? 4 : 3, b);
          for (uint32_t v = 0; v < kVertices; ++v) {
            result[i][v] = four ? dot4(a, b, v) : dot3(a, b, v);
          }
        }
        break;
      }
      case DxsoOpcode::Lit:
        loaded = loadPlaces(0, 4, a);
        for (uint32_t v = 0; v < kVertices; ++v) {
          // D3D9's lit: the power is clamped to about +-128, and z is nonzero only where both x and y are above 0.
          constexpr float kMaxPower = 127.9961f;
          const float power = std::clamp(a[3][v], -kMaxPower, kMaxPower);
          result[0][v] = 1.f;
          result[1][v] = (std::max)(a[0][v], 0.f);
          result[2][v] = a[0][v] > 0.f && a[1][v] > 0.f ? std::pow(a[1][v], power) : 0.f;
          result[3][v] = 1.f;
        }
        break;
      case DxsoOpcode::Dst:
        loaded = loadPlaces(0, 4, a) && loadPlaces(1, 4, b);
        for (uint32_t v = 0; v < kVertices; ++v) {
          result[0][v] = 1.f;
          result[1][v] = a[1][v] * b[1][v];
          result[2][v] = a[2][v];
          result[3][v] = b[3][v];
        }
        break;
      default:
        return false;
      }
      if (!loaded) {
        return false;
      }
      Lanes& target = step.target == DxsoRegisterType::Temp ? temps[step.num] : outputs[step.num];
      for (uint32_t i = 0; i < 4; ++i) {
        if (!wants(i)) {
          continue;
        }
        if (step.scale != 1.f || step.saturate) {
          for (float& x : result[i]) {
            x *= step.scale;
            x = step.saturate ? std::clamp(x, 0.f, 1.f) : x;
          }
        }
        target[i] = result[i];
      }
    }
    return true;
  }

  bool vertexProgramReach(const DxsoVertexProgram& program, const std::array<std::array<float, 4>, DxsoVertexProgram::kInputs>& inputs,
                          DxsoOutputReach& reached) {
    if (!program.valid() || program.addressFromConstants || program.addressSlice.size() != program.code.size()) {
      return false;
    }
    // The slice reads no float constant, so no register values are needed. Literals are set by run().
    static const std::array<Lane4, 256> kNoConstants {};
    std::array<Lane4, DxsoVertexProgram::kOutputs> outputs {};
    VertexMachine machine { program, kNoConstants.data(), inputs, outputs };
    machine.pReached = &reached;
    machine.run();
    return !machine.failed;
  }

  void addOutputReads(const DxsoVertexProgram& program, uint32_t slot, const DxsoOutputReach& reached, DxsoKeptConstants& kept) {
    if (slot >= DxsoVertexProgram::kOutputs) {
      return;
    }
    for (size_t i = 0; i < kept.components.size(); ++i) {
      kept.components[i] |= program.namedReads[slot][i];
    }
    for (uint32_t word = 0; word < kept.components.size(); ++word) {
      // The 16 registers whose components the word holds. Most words hold none that is reached.
      const uint32_t registers = uint32_t(reached[slot][word / 4] >> ((word % 4) * 16)) & 0xFFFFu;
      for (uint32_t r = 0; r < 16 && (registers >> r) != 0; ++r) {
        kept.components[word] |= (registers >> r) & 1u ? 0xFull << (r * 4) : 0ull;
      }
    }
  }

  bool vertexProgramAtFarPlane(const DxsoVertexProgram& program) {
    if (!program.valid()) {
      return false;
    }
    // A fixed sequence of values between 1 and 2, so no two terms cancel by chance and no product vanishes.
    uint32_t state = 1u;
    const auto next = [&] {
      state = state * 1664525u + 1013904223u;
      return 1.f + float(state >> 9) / float(1u << 23);
    };
    // Some games keep a hair of distance to the far plane, with a z that is a fixed share of w.
    constexpr float kLeastDepth = 0.999f;
    constexpr float kRounding = 1e-5f;
    float firstW = 0.f;
    float firstDepth = 0.f;
    bool wChanges = false;
    constexpr uint32_t kRuns = 4;
    for (uint32_t run = 0; run < kRuns; ++run) {
      std::array<std::array<float, 4>, 256> constants;
      std::array<std::array<float, 4>, DxsoVertexProgram::kInputs> inputs;
      std::array<std::array<float, 4>, DxsoVertexProgram::kOutputs> outputs;
      for (auto& value : constants) {
        value = { next(), next(), next(), next() };
      }
      for (auto& value : inputs) {
        value = { next(), next(), next(), 1.f };
      }
      if (!runVertexProgram(program, constants.data(), inputs, outputs)) {
        return false;
      }
      const float z = outputs[program.positionSlot][2];
      const float w = outputs[program.positionSlot][3];
      if (!std::isfinite(z) || !std::isfinite(w) || w == 0.f) {
        return false;
      }
      const float depth = z / w;
      firstW = run == 0 ? w : firstW;
      firstDepth = run == 0 ? depth : firstDepth;
      if (depth < kLeastDepth || depth > 1.f + kRounding || std::abs(depth - firstDepth) > kRounding) {
        return false;
      }
      wChanges = wChanges || w != firstW;
    }
    // A w that is the same for every run is a screen-space pass.
    return wChanges;
  }

}
