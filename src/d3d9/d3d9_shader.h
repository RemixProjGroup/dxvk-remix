#pragma once

#include "d3d9_resource.h"
#include "../dxso/dxso_module.h"
#include "d3d9_shader_permutations.h"
#include "d3d9_util.h"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>

namespace dxvk {

  /**
   * \brief What the world-space capture reads from a shader
   *
   * Built from the shader's bytecode the first time a capture option asks for it (D3D9CommonShader::GetCaptureInfo),
   * so a game that does not use the capture never runs these analyses.
   */
  struct D3D9ShaderCaptureInfo {
    DxsoCaptureAnalysis analysis;
    // The named constants of the shader's constant table (CTAB), empty when the bytecode has none.
    std::vector<DxsoCtab::Constant> ctab;
    // A vertex shader's table with the matrices on its position's path that the table leaves unnamed added under
    // the name of their first register, and its named matrices oriented the way the instructions read them
    // (rtx.worldSpaceCapture.autoDetect). Empty for a pixel shader.
    std::vector<DxsoCtab::Constant> tracedCtab;
  };


  /**
   * \brief Common shader object
   * 
   * Stores the compiled SPIR-V shader and the SHA-1
   * hash of the original DXBC shader, which can be
   * used to identify the shader.
   */
  class D3D9CommonShader {

  public:

    D3D9CommonShader();

    D3D9CommonShader(
            D3D9DeviceEx*         pDevice,
            VkShaderStageFlagBits ShaderStage,
      const DxvkShaderKey&        Key,
      const DxsoModuleInfo*       pDxbcModuleInfo,
      const void*                 pShaderBytecode,
      const DxsoAnalysisInfo&     AnalysisInfo,
            DxsoModule*           pModule);


    Rc<DxvkShader> GetShader(D3D9ShaderPermutation Permutation) const {
      return m_shaders[Permutation];
    }

    std::string GetName() const {
      return m_shaders[D3D9ShaderPermutations::None]->debugName();
    }

    const std::vector<uint8_t>& GetBytecode() const {
      return m_bytecode;
    }

    // XXH3_64bits of GetBytecode(), computed once at creation (rtx.cacheShaderBytecodeHash).
    uint64_t GetBytecodeHash() const {
      return m_bytecodeHash;
    }

    const DxsoIsgn& GetIsgn() const {
      return m_isgn;
    }

    // NV-DXVK start: expose shader outputs for vertex capture
    const DxsoIsgn& GetOsgn() const {
      return m_osgn;
    }
    // NV-DXVK end

    // The capture's view of the shader, analyzed on the first call. Safe to call from any thread.
    const D3D9ShaderCaptureInfo& GetCaptureInfo() const {
      return m_captureInfo != nullptr && m_captureInfo->ready.load(std::memory_order_acquire) ? m_captureInfo->info : AnalyzeCaptureInfo();
    }

    const DxsoSamplerRoles& GetSamplerRoles() const { return GetCaptureInfo().analysis.samplerRoles; }
    const DxsoShaderMath* GetMath() const { return &GetCaptureInfo().analysis.math; }
    const DxsoBaseColor& GetBaseColor(bool separateLighting = false) const {
      const DxsoCaptureAnalysis& analysis = GetCaptureInfo().analysis;
      return separateLighting && analysis.litBaseColor.valid ? analysis.litBaseColor : analysis.baseColor;
    }

    const DxsoSurfaceColour& GetSurfaceColour() const { return GetCaptureInfo().analysis.surfaceColour; }

    const DxsoInputReach& GetInputReach() const { return GetCaptureInfo().analysis.inputReach; }

    const DxsoSamplerTexcoord& GetSamplerTexcoord(uint32_t sampler) const { return GetCaptureInfo().analysis.samplerTexcoords[sampler]; }

    uint32_t GetTextureModulationScale() const { return GetCaptureInfo().analysis.textureModulationScale; }

    // Reads the pixel shader's texkill cut test on the sampler. Not cached: the caller keeps the result.
    DxsoCutout AnalyzeCutout(uint32_t sampler, const float* pConstants = nullptr, uint32_t constantCount = 0) const;
    // Reads the pixel shader's texkill by a fade without a texture. Not cached: the caller keeps the result.
    DxsoCutout AnalyzeFadeCut() const;
    // What the draw's constants alone decide of the pixel shader's colour (dxso_colour_form.h). Not cached: the caller
    // keeps the result.
    DxsoColourForm AnalyzeColourForm() const;
    // pConstants holds the draw's float constants, 4 floats per register (dxso_cutout.h).
    DxsoAlphaOutput AnalyzeAlphaOutput(const float* pConstants = nullptr, uint32_t constantCount = 0) const;
    // The vertex shader's code for running it on the CPU. Not cached: the caller keeps the result.
    DxsoVertexProgram ExtractVertexProgram() const;
    // The shader as formulas for evaluating it (DxsoModule::analyzeFullMath). Not cached: the caller keeps the result.
    DxsoShaderMath AnalyzeFullMath() const;

    const DxsoShaderMetaInfo& GetMeta() const { return m_meta; }
    const DxsoDefinedConstants& GetConstants() const { return m_constants; }

    D3D9ShaderMasks GetShaderMask() const { return D3D9ShaderMasks{ m_usedSamplers, m_usedRTs }; }

    const DxsoProgramInfo& GetInfo() const { return m_info; }

    uint32_t GetMaxDefinedConstant() const { return m_maxDefinedConst; }

    // The named constants of the shader's constant table (CTAB), empty when the bytecode has none. With
    // rtx.worldSpaceCapture.autoDetect on, a vertex shader's list also has its traced position matrices.
    const std::vector<DxsoCtab::Constant>& GetCtabConstants() const;

    // The output the vertex capture takes the normal from.
    // Returns false when it takes none.
    bool GetCapturedNormal(DxsoUsage& usage, uint32_t& usageIndex) const {
      usage = m_capturedNormalUsage;
      usageIndex = m_capturedNormalUsageIndex;
      return m_capturesNormal;
    }

  private:

    DxsoIsgn              m_isgn;
    // NV-DXVK start: expose shader outputs for vertex capture
    DxsoIsgn              m_osgn;
    // NV-DXVK end
    uint32_t              m_usedSamplers;
    uint32_t              m_usedRTs;

    DxsoProgramInfo       m_info;
    DxsoShaderMetaInfo    m_meta;
    DxsoDefinedConstants  m_constants;
    uint32_t              m_maxDefinedConst;

    DxsoPermutations      m_shaders;

    std::vector<uint8_t>  m_bytecode;
    uint64_t              m_bytecodeHash = 0;
    bool                  m_vertexShader = false;

    // Copies of a shader (D3D9ShaderModuleSet hands them out by value) share one analysis.
    struct LazyCaptureInfo {
      std::once_flag        once;
      // Set once info is complete. A draw reads info dozens of times.
      std::atomic<bool>     ready { false };
      D3D9ShaderCaptureInfo info;
    };
    std::shared_ptr<LazyCaptureInfo> m_captureInfo;
    const D3D9ShaderCaptureInfo& AnalyzeCaptureInfo() const;

    bool m_capturesNormal = false;
    DxsoUsage m_capturedNormalUsage = DxsoUsage::Normal;
    uint32_t m_capturedNormalUsageIndex = 0;

  };

  /**
   * \brief Common shader interface
   * 
   * Implements methods for all D3D11*Shader
   * interfaces and stores the actual shader
   * module object.
   */
  template <typename Base>
  class D3D9Shader : public D3D9DeviceChild<Base> {

  public:

    D3D9Shader(
            D3D9DeviceEx*      pDevice,
      const D3D9CommonShader&  CommonShader)
      : D3D9DeviceChild<Base>( pDevice )
      , m_shader             ( CommonShader ) { }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) {
      if (ppvObject == nullptr)
        return E_POINTER;

      *ppvObject = nullptr;

      if (riid == __uuidof(IUnknown)
       || riid == __uuidof(Base)) {
        *ppvObject = ref(this);
        return S_OK;
      }

      Logger::warn("D3D9Shader::QueryInterface: Unknown interface query");
      Logger::warn(str::format(riid));
      return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE GetFunction(void* pOut, UINT* pSizeOfData) {
      if (pSizeOfData == nullptr)
        return D3DERR_INVALIDCALL;

      const auto& bytecode = m_shader.GetBytecode();

      if (pOut == nullptr) {
        *pSizeOfData = bytecode.size();
        return D3D_OK;
      }

      size_t copyAmount = std::min(size_t(*pSizeOfData), bytecode.size());
      std::memcpy(pOut, bytecode.data(), copyAmount);

      return D3D_OK;
    }

    const D3D9CommonShader* GetCommonShader() const {
      return &m_shader;
    }

  private:

    D3D9CommonShader m_shader;

  };

  // Needs their own classes and not usings for forward decl.

  class D3D9VertexShader final : public D3D9Shader<IDirect3DVertexShader9> {

  public:

    D3D9VertexShader(
            D3D9DeviceEx*      pDevice,
      const D3D9CommonShader&  CommonShader)
      : D3D9Shader<IDirect3DVertexShader9>( pDevice, CommonShader ) { }

  };

  class D3D9PixelShader final : public D3D9Shader<IDirect3DPixelShader9> {

  public:

    D3D9PixelShader(
            D3D9DeviceEx*      pDevice,
      const D3D9CommonShader&  CommonShader)
      : D3D9Shader<IDirect3DPixelShader9>( pDevice, CommonShader ) { }

  };

  /**
   * \brief Shader module set
   * 
   * Some applications may compile the same shader multiple
   * times, so we should cache the resulting shader modules
   * and reuse them rather than creating new ones. This
   * class is thread-safe.
   */
  class D3D9ShaderModuleSet : public RcObject {
    
  public:
    
    void GetShaderModule(
            D3D9DeviceEx*         pDevice,
            D3D9CommonShader*     pShaderModule,
            VkShaderStageFlagBits ShaderStage,
      const DxsoModuleInfo*       pDxbcModuleInfo,
      const void*                 pShaderBytecode);
    
  private:
    
    dxvk::mutex m_mutex;
    
    std::unordered_map<
      DxvkShaderKey,
      D3D9CommonShader,
      DxvkHash, DxvkEq> m_modules;
    
  };

  template<typename T>
  const D3D9CommonShader* GetCommonShader(const T& pShader) {
    return pShader != nullptr ? pShader->GetCommonShader() : nullptr;
  }

}
