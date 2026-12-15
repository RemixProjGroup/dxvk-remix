#include "dxso_output_constants.h"

#include <unordered_map>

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
          case DxsoOpcode::Comment: case DxsoOpcode::End:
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
          case DxsoOpcode::Break: case DxsoOpcode::BreakC: case DxsoOpcode::BreakP: {
            // A break decides which iteration's values leave the loop and how far the loop runs. The branches around it
            // inside the loop decide whether it runs, so their conditions count too.
            DxsoConstantMask condition = {};
            for (uint32_t s = 0; s < ctx.srcCount && s < 2; ++s) {
              readAll(ctx.src[s], condition);
            }
            for (auto frame = m_frames.rbegin(); frame != m_frames.rend(); ++frame) {
              addMask(condition, frame->condition);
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

  DxsoOutputConstants analyzeOutputConstants(const DxsoProgramInfo& info, DxsoCodeIter iter) {
    if (info.type() != DxsoProgramType::VertexShader || info.majorVersion() < 2 || info.majorVersion() > 3) {
      return {};
    }
    std::vector<DxsoInstructionContext> code;
    DxsoDecodeContext decoder(info);
    while (decoder.decodeInstruction(iter)) {
      code.push_back(decoder.getInstructionContext());
    }
    return Analysis(info, std::move(code)).run();
  }

}
