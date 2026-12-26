#include "d3d9_shader.h"

#include "d3d9_caps.h"
#include "d3d9_device.h"
#include "d3d9_util.h"
#include "../dxvk/dxvk_scoped_annotation.h"
#include "../util/xxHash/xxhash.h"
#include "d3d9_rtx.h"

#include <algorithm>
#include <atomic>


namespace dxvk {

  D3D9CommonShader::D3D9CommonShader()
    : m_bytecodeHash(XXH3_64bits(nullptr, 0)) {}


  DxsoCutout D3D9CommonShader::AnalyzeCutout(uint32_t sampler, const float* pConstants, uint32_t constantCount) const {
    if (m_bytecode.empty() || m_vertexShader) {
      return DxsoCutout {};
    }
    DxsoReader reader(reinterpret_cast<const char*>(m_bytecode.data()));
    DxsoModule module(reader);
    return module.analyzeCutout(sampler, pConstants, constantCount);
  }

  DxsoCutout D3D9CommonShader::AnalyzeFadeCut() const {
    if (m_bytecode.empty() || m_vertexShader) {
      return DxsoCutout {};
    }
    DxsoReader reader(reinterpret_cast<const char*>(m_bytecode.data()));
    DxsoModule module(reader);
    return module.analyzeFadeCut();
  }

  DxsoColourForm D3D9CommonShader::AnalyzeColourForm() const {
    if (m_bytecode.empty() || m_vertexShader) {
      return DxsoColourForm {};
    }
    DxsoReader reader(reinterpret_cast<const char*>(m_bytecode.data()));
    DxsoModule module(reader);
    return module.analyzeColourForm();
  }

  DxsoAlphaOutput D3D9CommonShader::AnalyzeAlphaOutput(const float* pConstants, uint32_t constantCount) const {
    if (m_bytecode.empty() || m_vertexShader) {
      return DxsoAlphaOutput {};
    }
    DxsoReader reader(reinterpret_cast<const char*>(m_bytecode.data()));
    DxsoModule module(reader);
    return module.analyzeAlphaOutput(pConstants, constantCount);
  }

  DxsoVertexProgram D3D9CommonShader::ExtractVertexProgram() const {
    if (m_bytecode.empty() || !m_vertexShader) {
      DxsoVertexProgram program;
      program.blocker = "no vertex shader code";
      return program;
    }
    DxsoReader reader(reinterpret_cast<const char*>(m_bytecode.data()));
    DxsoModule module(reader);
    return module.extractVertexProgram();
  }

  DxsoShaderMath D3D9CommonShader::AnalyzeFullMath() const {
    if (m_bytecode.empty()) {
      return {};
    }
    DxsoReader reader(reinterpret_cast<const char*>(m_bytecode.data()));
    DxsoModule module(reader);
    return module.analyzeFullMath();
  }

  const D3D9ShaderCaptureInfo& D3D9CommonShader::AnalyzeCaptureInfo() const {
    // A null shader has no bytecode to analyze.
    static const D3D9ShaderCaptureInfo s_empty;
    if (m_captureInfo == nullptr || m_bytecode.empty()) {
      return s_empty;
    }
    std::call_once(m_captureInfo->once, [this] {
      D3D9ShaderCaptureInfo& info = m_captureInfo->info;
      DxsoReader reader(reinterpret_cast<const char*>(m_bytecode.data()));
      DxsoModule module(reader);
      // The constant table is read while the instructions are walked.
      module.analyze();
      info.analysis = module.analyzeCapture();
      info.ctab = module.ctab().m_constantData;
      if (!m_vertexShader) {
        m_captureInfo->ready.store(true, std::memory_order_release);
        return;
      }

      // The table's matrix class does not say how the code multiplies by the registers (see below), so every named
      // matrix the code reads only one way takes its layout from the code: registers read by dot products hold rows,
      // registers scaled component-wise hold columns. This covers matrices off the position's path too, such as a
      // world-to-view matrix a shader applies before a separate projection.
      // A matrix the code reads both ways, as a water shader that projects the position with dp4 and also scales the
      // same registers into a reflection coordinate, takes its layout from the reads on the position's path.
      const std::vector<uint8_t> reads = module.constantReadKinds();
      const std::vector<DxsoCtab::Constant> positionMatrices = module.tracePositionMatrices();
      std::string readOriented;
      for (DxsoCtab::Constant& constant : info.ctab) {
        if (!constant.isMatrix() || constant.registerIndex + constant.registerCount > reads.size()) {
          continue;
        }
        uint8_t kinds = 0;
        bool allRead = true;
        for (uint32_t row = 0; row < constant.registerCount; ++row) {
          kinds |= reads[constant.registerIndex + row];
          allRead &= reads[constant.registerIndex + row] != 0;
        }
        if (!allRead || kinds == 0u) {
          continue;
        }
        if (kinds != 1u && kinds != 2u) {
          const auto onPosition = std::find_if(positionMatrices.begin(), positionMatrices.end(), [&](const DxsoCtab::Constant& matrix) {
            return matrix.registerSet == constant.registerSet && matrix.registerIndex == constant.registerIndex &&
                   constant.registerCount <= matrix.registerCount;
          });
          if (onPosition == positionMatrices.end()) {
            continue;
          }
          kinds = onPosition->transposed ? 1u : 2u;
        }
        const bool rows = kinds == 1u;
        if (constant.transposed != rows) {
          constant.transposed = rows;
          readOriented += str::format(" ", constant.name, rows ? "(dp4)" : "(mad)");
        }
      }
      info.tracedCtab = info.ctab;
      // Matrices on the position's path that the constant table leaves unnamed, as in shaders whose table was
      // stripped, are named by their first register.
      std::string traced;
      for (const DxsoCtab::Constant& matrix : positionMatrices) {
        // A named matrix that starts at the traced block's first register names it, also when the block runs on into the
        // next register, as a three-register affine matrix followed by another constant read the same way does.
        const auto namedMatrix = std::find_if(info.tracedCtab.begin(), info.tracedCtab.end(), [&](const DxsoCtab::Constant& constant) {
          return constant.isMatrix() && constant.registerSet == matrix.registerSet && constant.registerIndex == matrix.registerIndex &&
                 constant.registerCount <= matrix.registerCount;
        });
        const bool named = namedMatrix != info.tracedCtab.end();
        const bool reoriented = named && namedMatrix->transposed != matrix.transposed;
        traced += str::format(" ", matrix.name, matrix.transposed ? "(dp4)" : "(mad)", named ? "" : "+",
                              reoriented ? str::format("[", namedMatrix->name, " reoriented]") : std::string());
        if (reoriented) {
          // The table's matrix class does not say how the code multiplies by the registers: a row-major matrix used
          // with mul(matrix, position) is read with a dp4 per register like a column-major one used the other way.
          // The instructions on the position's path decide, as they do for an unnamed matrix.
          namedMatrix->transposed = matrix.transposed;
        }
        if (!named) {
          info.tracedCtab.push_back(matrix);
        }
      }
      static std::atomic<uint32_t> s_traceLogs { 0 };
      if (D3D9Rtx::WorldSpaceCapture::autoDetect() && s_traceLogs.fetch_add(1) < 64) {
        Logger::info(str::format("[ShaderTrace] ", GetName(), ": position <-", traced.empty() ? std::string(" no matrix found") : traced,
                                 " (+ = named by register)",
                                 readOriented.empty() ? std::string() : str::format("; layout from the code's reads:", readOriented)));
      }
      m_captureInfo->ready.store(true, std::memory_order_release);
    });
    return m_captureInfo->info;
  }


  const std::vector<DxsoCtab::Constant>& D3D9CommonShader::GetCtabConstants() const {
    const D3D9ShaderCaptureInfo& info = GetCaptureInfo();
    return m_vertexShader && D3D9Rtx::WorldSpaceCapture::autoDetect() ? info.tracedCtab : info.ctab;
  }

  D3D9CommonShader::D3D9CommonShader(
            D3D9DeviceEx*         pDevice,
            VkShaderStageFlagBits ShaderStage,
      const DxvkShaderKey&        Key,
      const DxsoModuleInfo*       pDxsoModuleInfo,
      const void*                 pShaderBytecode,
      const DxsoAnalysisInfo&     AnalysisInfo,
            DxsoModule*           pModule) {
    const uint32_t bytecodeLength = AnalysisInfo.bytecodeByteLength;
    m_bytecode.resize(bytecodeLength);
    std::memcpy(m_bytecode.data(), pShaderBytecode, bytecodeLength);
    // Same value D3D9Rtx::computeHash computed per shader-capture draw (rtx.cacheShaderBytecodeHash).
    m_bytecodeHash = XXH3_64bits(m_bytecode.data(), m_bytecode.size());

    const std::string name = Key.toString();
    Logger::debug(str::format("Compiling shader ", name));
    
    // If requested by the user, dump both the raw DXBC
    // shader and the compiled SPIR-V module to a file.
    const std::string dumpPath = env::getEnvVar("DXVK_SHADER_DUMP_PATH");
    
    if (dumpPath.size() != 0) {
      DxsoReader reader(
        reinterpret_cast<const char*>(pShaderBytecode));

      reader.store(std::ofstream(str::tows(str::format(dumpPath, "/", name, ".dxso").c_str()).c_str(),
        std::ios_base::binary | std::ios_base::trunc), bytecodeLength);

      char comment[2048];
      Com<ID3DBlob> blob;
      HRESULT hr = DisassembleShader(
        pShaderBytecode,
        TRUE,
        comment, 
        &blob);
      
      if (SUCCEEDED(hr)) {
        std::ofstream disassembledOut(str::tows(str::format(dumpPath, "/", name, ".dxso.dis").c_str()).c_str(), std::ios_base::binary | std::ios_base::trunc);
        disassembledOut.write(
          reinterpret_cast<const char*>(blob->GetBufferPointer()),
          blob->GetBufferSize());
      }
    }
    
    // Decide whether we need to create a pass-through
    // geometry shader for vertex shader stream output

    const D3D9ConstantLayout& constantLayout = ShaderStage == VK_SHADER_STAGE_VERTEX_BIT
      ? pDevice->GetVertexConstantLayout()
      : pDevice->GetPixelConstantLayout();
    m_shaders      = pModule->compile(*pDxsoModuleInfo, name, AnalysisInfo, constantLayout);
    m_isgn         = pModule->isgn();
    // NV-DXVK start: expose shader outputs for vertex capture
    m_osgn = pModule->osgn();
    // NV-DXVK end
    m_usedSamplers = pModule->usedSamplers();

    // Shift up these sampler bits so we can just
    // do an or per-draw in the device.
    // We shift by 17 because 16 ps samplers + 1 dmap (tess)
    if (ShaderStage == VK_SHADER_STAGE_VERTEX_BIT)
      m_usedSamplers <<= caps::MaxTexturesPS + 1;

    m_usedRTs      = pModule->usedRTs();

    m_info      = pModule->info();
    m_meta      = pModule->meta();
    m_constants = pModule->constants();
    m_maxDefinedConst = pModule->maxDefinedConstant();
    m_capturesNormal = pModule->capturedNormalOutput(m_capturedNormalUsage, m_capturedNormalUsageIndex);
    m_vertexShader = ShaderStage == VK_SHADER_STAGE_VERTEX_BIT;
    m_captureInfo = std::make_shared<LazyCaptureInfo>();

    m_shaders[0]->setShaderKey(Key);

    if (m_shaders[1] != nullptr) {
      // Lets lie about the shader key type for the state cache.
      m_shaders[1]->setShaderKey({ VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, Key.sha1() });
    }
    
    if (dumpPath.size() != 0) {
      std::ofstream dumpStream(
        str::tows(str::format(dumpPath, "/", name, ".spv").c_str()).c_str(),
        std::ios_base::binary | std::ios_base::trunc);
      
      m_shaders[0]->dump(dumpStream);
    }

    pDevice->GetDXVKDevice()->registerShader(m_shaders[0]);

    if (m_shaders[1] != nullptr)
      pDevice->GetDXVKDevice()->registerShader(m_shaders[1]);
  }


  void D3D9ShaderModuleSet::GetShaderModule(
            D3D9DeviceEx*         pDevice,
            D3D9CommonShader*     pShaderModule,
            VkShaderStageFlagBits ShaderStage,
      const DxsoModuleInfo*       pDxbcModuleInfo,
      const void*                 pShaderBytecode) {
    ScopedCpuProfileZone();
    DxsoReader reader(
      reinterpret_cast<const char*>(pShaderBytecode));

    DxsoModule module(reader);

    if (module.info().majorVersion() > pDxbcModuleInfo->options.shaderModel)
      throw DxvkError("GetShaderModule: Out of range of supported shader model");

    if (module.info().shaderStage() != ShaderStage)
      throw DxvkError("GetShaderModule: Bytecode does not match shader stage");

    DxsoAnalysisInfo info = module.analyze();

    DxvkShaderKey lookupKey = DxvkShaderKey(
      ShaderStage,
      Sha1Hash::compute(pShaderBytecode, info.bytecodeByteLength));

    // Use the shader's unique key for the lookup
    { std::unique_lock<dxvk::mutex> lock(m_mutex);
      
      auto entry = m_modules.find(lookupKey);
      if (entry != m_modules.end()) {
        *pShaderModule = entry->second;
        return;
      }
    }
    
    // This shader has not been compiled yet, so we have to create a
    // new module. This takes a while, so we won't lock the structure.
    *pShaderModule = D3D9CommonShader(
      pDevice, ShaderStage, lookupKey,
      pDxbcModuleInfo, pShaderBytecode,
      info, &module);
    
    // Insert the new module into the lookup table. If another thread
    // has compiled the same shader in the meantime, we should return
    // that object instead and discard the newly created module.
    { std::unique_lock<dxvk::mutex> lock(m_mutex);
      
      auto status = m_modules.insert({ lookupKey, *pShaderModule });
      if (!status.second) {
        *pShaderModule = status.first->second;
        return;
      }
    }
  }

}
