#include "dxso_module.h"

#include "dxso_code.h"
#include "dxso_compiler.h"
#include "../d3d9/d3d9_caps.h"

#include <memory>
#include <algorithm>
#include <unordered_map>

namespace dxvk {

  DxsoModule::DxsoModule(DxsoReader& reader)
    : m_header( reader )
    , m_code  ( reader ) { }

  DxsoAnalysisInfo DxsoModule::analyze() {
    DxsoAnalysisInfo info;

    DxsoAnalyzer analyzer(info);

    // NV-DXVK start: expose CTAB data
    this->runAnalyzer(analyzer, m_code.iter(), m_ctab);
    // NV-DXVK end

    return info;
  }

  DxsoCaptureAnalysis DxsoModule::analyzeCapture() const {
    DxsoCaptureAnalysis capture;
    capture.textureModulationScale = analyzeTextureModulation(m_header.info(), m_code.iter());
    capture.samplerRoles = analyzeSamplerRoles(m_header.info(), m_code.iter());
    capture.baseColor = analyzeBaseColor(m_header.info(), m_code.iter(), false, &capture.samplerTexcoords);
    capture.litBaseColor = analyzeBaseColor(m_header.info(), m_code.iter(), true);
    capture.math = analyzeShaderMath(m_header.info(), m_code.iter());
    if (m_header.info().type() == DxsoProgramType::VertexShader) {
      capture.outputConstants = analyzeOutputConstants(m_header.info(), m_code.iter());
    } else {
      capture.alphaOutput = analyzeAlphaOutput();
    }
    return capture;
  }

  DxsoAlphaOutput DxsoModule::analyzeAlphaOutput(const float* pConstants, uint32_t constantCount) const {
    return dxvk::analyzeAlphaOutput(m_header.info(), m_code.iter(), pConstants, constantCount);
  }

  DxsoPermutations DxsoModule::compile(
    const DxsoModuleInfo&     moduleInfo,
    const std::string&        fileName,
    const DxsoAnalysisInfo&   sharedAnalysis,
    const D3D9ConstantLayout& layout) {
    // rtx.shaderLights.vertexShaderLights: the compiler takes the unlit color input from the shader's math, which
    // only such a compile needs.
    const DxsoAnalysisInfo* pAnalysis = &sharedAnalysis;
    DxsoAnalysisInfo analysisWithMath;
    if (m_header.info().type() == DxsoProgramType::VertexShader && moduleInfo.options.removeVertexLighting) {
      analysisWithMath = sharedAnalysis;
      analysisWithMath.math = std::make_shared<DxsoShaderMath>(analyzeShaderMath(m_header.info(), m_code.iter()));
      pAnalysis = &analysisWithMath;
    }
    const DxsoAnalysisInfo& analysis = *pAnalysis;

    // A vertex shader whose normal output is traced captures it as rtx.worldSpaceCapture.normalOutput would.
    DxsoModuleInfo info = moduleInfo;
    if (m_header.info().type() == DxsoProgramType::VertexShader && info.options.autoOutputNormal && !info.options.captureOutputNormal) {
      info.options.captureOutputNormal = traceNormalOutput(info.options.outputNormalUsage, info.options.outputNormalUsageIndex);
    }
    m_capturesNormal = m_header.info().type() == DxsoProgramType::VertexShader && info.options.captureOutputNormal;
    m_capturedNormalUsage = info.options.outputNormalUsage;
    m_capturedNormalUsageIndex = info.options.outputNormalUsageIndex;

    auto compiler = std::make_unique<DxsoCompiler>(
      fileName, info,
      m_header.info(), analysis,
      layout);

    this->runCompiler(*compiler, m_code.iter());
    m_isgn = compiler->isgn();
    // NV-DXVK start: expose shader outputs for vertex capture
    m_osgn = compiler->osgn();
    // NV-DXVK end

    m_meta            = compiler->meta();
    m_constants       = compiler->constants();
    m_maxDefinedConst = compiler->maxDefinedConstant();
    m_usedSamplers    = compiler->usedSamplers();

    compiler->finalize();

    // SM 1 doesn't have explicit output registers and uses R0 instead.
    // The shader compiler emits the C0 write in finalize, so we have to get the rt mask
    // after that.
    m_usedRTs = compiler->usedRTs();

    return compiler->compile();
  }

  // NV-DXVK start: expose CTAB data
  std::vector<DxsoCtab::Constant> DxsoModule::tracePositionMatrices() const {
    std::vector<DxsoInstructionContext> code;
    {
      DxsoDecodeContext decoder(m_header.info());
      DxsoCodeIter iter = m_code.iter();
      while (decoder.decodeInstruction(iter)) {
        code.push_back(decoder.getInstructionContext());
      }
    }

    DxsoRegisterId position = { DxsoRegisterType::RasterizerOut, 0 };
    std::vector<bool> literal(caps::MaxFloatConstantsVS, false);
    for (const DxsoInstructionContext& ctx : code) {
      if (ctx.instruction.opcode == DxsoOpcode::Dcl && ctx.dst.id.type == DxsoRegisterType::Output &&
          ctx.dcl.semantic.usage == DxsoUsage::Position && ctx.dcl.semantic.usageIndex == 0) {
        position = ctx.dst.id;
      }
      if (ctx.instruction.opcode == DxsoOpcode::Def && ctx.dst.id.num < literal.size()) {
        literal[ctx.dst.id.num] = true;
      }
    }

    const auto sourceCount = [](DxsoOpcode op) {
      switch (op) {
      case DxsoOpcode::Mov: case DxsoOpcode::Nrm: case DxsoOpcode::Rcp: case DxsoOpcode::Rsq: case DxsoOpcode::Frc:
      case DxsoOpcode::Exp: case DxsoOpcode::Log: case DxsoOpcode::Abs: case DxsoOpcode::Mova:
        return 1u;
      case DxsoOpcode::Mad: case DxsoOpcode::Lrp: case DxsoOpcode::Cmp: case DxsoOpcode::Dp2Add:
        return 3u;
      case DxsoOpcode::Dcl: case DxsoOpcode::Def: case DxsoOpcode::DefI: case DxsoOpcode::DefB:
        return 0u;
      default:
        return 2u;
      }
    };
    const auto isDot = [](DxsoOpcode op) {
      return op == DxsoOpcode::Dp3 || op == DxsoOpcode::Dp4 || op == DxsoOpcode::M4x4 || op == DxsoOpcode::M4x3 ||
             op == DxsoOpcode::M3x4 || op == DxsoOpcode::M3x3;
    };
    const auto key = [](const DxsoRegisterId& id) { return (uint32_t(id.type) << 16) | id.num; };

    // A backward slice of the position output, by register component: an instruction belongs to it when it writes a
    // component that a later instruction of the slice reads.
    std::unordered_map<uint32_t, uint32_t> needed = { { key(position), 0xFu } };
    // Each float constant the slice reads: 1 when read by a dot product, 2 when scaled or added.
    std::vector<uint32_t> usage(caps::MaxFloatConstantsVS, 0);
    for (size_t i = code.size(); i-- > 0;) {
      const DxsoInstructionContext& ctx = code[i];
      const DxsoOpcode op = ctx.instruction.opcode;
      const uint32_t sources = std::min(sourceCount(op), ctx.srcCount);
      if (sources == 0) {
        continue;
      }
      const auto found = needed.find(key(ctx.dst.id));
      if (found == needed.end()) {
        continue;
      }
      uint32_t written = 0;
      for (uint32_t c = 0; c < 4; ++c) {
        written |= ctx.dst.mask[c] ? (1u << c) : 0u;
      }
      const uint32_t used = found->second & written;
      if (used == 0) {
        continue;
      }
      found->second &= ~used;

      for (uint32_t s = 0; s < sources; ++s) {
        const DxsoRegister& source = ctx.src[s];
        uint32_t components = 0;
        if (isDot(op)) {
          const uint32_t count = op == DxsoOpcode::Dp3 || op == DxsoOpcode::M3x4 || op == DxsoOpcode::M3x3 ? 3u : 4u;
          for (uint32_t c = 0; c < count; ++c) {
            components |= 1u << source.swizzle[c];
          }
        } else {
          for (uint32_t c = 0; c < 4; ++c) {
            if (used & (1u << c)) {
              components |= 1u << source.swizzle[c];
            }
          }
        }
        if (source.id.type == DxsoRegisterType::Const) {
          if (source.hasRelative || source.id.num >= usage.size()) {
            continue;
          }
          const bool macroMatrix = isDot(op) && op != DxsoOpcode::Dp3 && op != DxsoOpcode::Dp4 && s == 1;
          const uint32_t rows = op == DxsoOpcode::M4x4 || op == DxsoOpcode::M3x4 ? 4u : 3u;
          for (uint32_t r = 0; r < (macroMatrix ? rows : 1u) && source.id.num + r < usage.size(); ++r) {
            usage[source.id.num + r] |= isDot(op) ? 1u : 2u;
          }
        } else if (source.id.type == DxsoRegisterType::Temp || source.id.type == DxsoRegisterType::Addr) {
          needed[key(source.id)] |= components;
        }
      }
    }

    // Consecutive constants read the same way form a matrix: three or four registers, split into fours.
    std::vector<DxsoCtab::Constant> matrices;
    uint32_t reg = 0;
    while (reg < usage.size()) {
      const uint32_t kind = usage[reg] & 1u ? 1u : usage[reg];
      if (kind == 0 || literal[reg]) {
        ++reg;
        continue;
      }
      uint32_t run = 1;
      while (reg + run < usage.size() && run < 4 && !literal[reg + run] && usage[reg + run] != 0 &&
             (usage[reg + run] & 1u ? 1u : usage[reg + run]) == kind) {
        ++run;
      }
      if (run >= 3) {
        DxsoCtab::Constant matrix;
        matrix.name = str::format("c", reg);
        matrix.registerSet = 2;
        matrix.registerIndex = reg;
        matrix.registerCount = run;
        matrix.transposed = kind == 1u;
        matrix.traced = true;
        matrices.push_back(matrix);
      }
      reg += run;
    }
    return matrices;
  }

  std::vector<uint8_t> DxsoModule::constantReadKinds() const {
    std::vector<uint8_t> kinds(caps::MaxFloatConstantsVS, 0);
    DxsoDecodeContext decoder(m_header.info());
    DxsoCodeIter iter = m_code.iter();
    while (decoder.decodeInstruction(iter)) {
      const DxsoInstructionContext& ctx = decoder.getInstructionContext();
      const DxsoOpcode op = ctx.instruction.opcode;
      if (op == DxsoOpcode::Dcl || op == DxsoOpcode::Def || op == DxsoOpcode::DefI || op == DxsoOpcode::DefB) {
        continue;
      }
      const bool dot = op == DxsoOpcode::Dp3 || op == DxsoOpcode::Dp4 || op == DxsoOpcode::M4x4 || op == DxsoOpcode::M4x3 ||
                       op == DxsoOpcode::M3x4 || op == DxsoOpcode::M3x3 || op == DxsoOpcode::M3x2;
      const bool macro = dot && op != DxsoOpcode::Dp3 && op != DxsoOpcode::Dp4;
      const uint32_t rows = op == DxsoOpcode::M4x4 || op == DxsoOpcode::M3x4 ? 4u : op == DxsoOpcode::M3x2 ? 2u : 3u;
      for (uint32_t s = 0; s < std::min<uint32_t>(ctx.srcCount, uint32_t(ctx.src.size())); ++s) {
        const DxsoRegister& source = ctx.src[s];
        if (source.id.type != DxsoRegisterType::Const || source.hasRelative) {
          continue;
        }
        for (uint32_t r = 0; r < (macro && s == 1 ? rows : 1u); ++r) {
          if (source.id.num + r < kinds.size()) {
            kinds[source.id.num + r] |= dot ? 1u : 2u;
          }
        }
      }
    }
    return kinds;
  }

  bool DxsoModule::traceNormalOutput(DxsoUsage& usage, uint32_t& usageIndex) const {
    std::vector<DxsoInstructionContext> code;
    {
      DxsoDecodeContext decoder(m_header.info());
      DxsoCodeIter iter = m_code.iter();
      while (decoder.decodeInstruction(iter)) {
        code.push_back(decoder.getInstructionContext());
      }
    }
    const auto key = [](const DxsoRegisterId& id) { return (uint32_t(id.type) << 16) | id.num; };

    // The normal input, and the semantic of each output register.
    std::unordered_map<uint32_t, uint32_t> normal;
    std::unordered_map<uint32_t, DxsoSemantic> outputs;
    for (const DxsoInstructionContext& ctx : code) {
      if (ctx.instruction.opcode != DxsoOpcode::Dcl) {
        continue;
      }
      if (ctx.dst.id.type == DxsoRegisterType::Input && ctx.dcl.semantic.usage == DxsoUsage::Normal && ctx.dcl.semantic.usageIndex == 0) {
        normal[key(ctx.dst.id)] = 0xFu;
      }
      if (ctx.dst.id.type == DxsoRegisterType::Output) {
        outputs[key(ctx.dst.id)] = ctx.dcl.semantic;
      }
    }
    if (normal.empty()) {
      return false;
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
      uint32_t result = 0;
      if (carries) {
        for (uint32_t s = 0; s < std::min(ctx.srcCount, 3u); ++s) {
          const DxsoRegister& source = ctx.src[s];
          if (source.id.type == DxsoRegisterType::Const) {
            continue;
          }
          const auto found = normal.find(key(source.id));
          if (found == normal.end() || found->second == 0) {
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
          } else {
            for (uint32_t c = 0; c < 4; ++c) {
              if ((written & (1u << c)) && (found->second & (1u << source.swizzle[c]))) {
                result |= 1u << c;
              }
            }
          }
        }
      }
      const uint32_t dst = key(ctx.dst.id);
      if (ctx.dst.id.type == DxsoRegisterType::Output) {
        if (result != 0) {
          if (outputMasks.count(dst) == 0) {
            outputOrder.push_back(dst);
          }
          outputMasks[dst] |= result;
        }
      } else if (ctx.dst.id.type == DxsoRegisterType::Temp) {
        uint32_t& mask = normal[dst];
        mask = (mask & ~written) | result;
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

  void DxsoModule::runAnalyzer(
          DxsoAnalyzer&       analyzer,
          DxsoCodeIter        iter,
          DxsoCtab&           ctabInfo) const {
  // NV-DXVK end
    DxsoCodeIter start = iter;

    DxsoDecodeContext decoder(m_header.info());

    while (decoder.decodeInstruction(iter))
      analyzer.processInstruction(
        decoder.getInstructionContext());

    size_t tokenCount = size_t(iter.ptrAt(0) - start.ptrAt(0));

    // We need to account for the header token in the bytecode size...

    // At this point, start is offset by the header due to us this being
    // a *code* iterator, and not the general reader class.
    // [start token] ^(start caret)^ [frog rendering code] [end token] ^(end caret)^
    // where the tokenCount above is inbetween the start and end carets.

    // We need to account for this otherwise it will show up as us not
    // accounting for the *end* token in GetFunction due to the total size being
    // offset by -1.
    // [start token] [frog rendering code] (end of tokenCount) [end token]
    tokenCount += 1;

    analyzer.finalize(tokenCount);

    // NV-DXVK start: expose CTAB data
    ctabInfo = decoder.getCtabInfo();
    // NV-DXVK end
  }

  void DxsoModule::runCompiler(
          DxsoCompiler&       compiler,
          DxsoCodeIter        iter) const {
    DxsoDecodeContext decoder(m_header.info());

    while (decoder.decodeInstruction(iter))
      compiler.processInstruction(
        decoder.getInstructionContext());
  }

}
