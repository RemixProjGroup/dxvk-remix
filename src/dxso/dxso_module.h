#pragma once

#include "dxso_reader.h"
#include "dxso_code.h"
#include "dxso_header.h"
#include "dxso_ctab.h"

#include "dxso_isgn.h"
#include "dxso_analysis.h"

#include "../d3d9/d3d9_constant_layout.h"
#include "../d3d9/d3d9_shader_permutations.h"

#include <vector>

namespace dxvk {

  class DxsoCompiler;
  class DxsoCode;
  struct DxsoModuleInfo;

  /**
   * \brief DXSO shader module, a d3d9 shader object.
   */
  class DxsoModule {

  public:

    DxsoModule(DxsoReader& reader);

    const DxsoProgramInfo& info() {
      return m_header.info();
    }

    DxsoAnalysisInfo analyze();

    /**
     * \brief Compiles DXSO shader to SPIR-V module
     * 
     * \param [in] moduleInfo DXSO module info
     * \param [in] fileName File name, will be added to
     *        the compiled SPIR-V for debugging purposes.
     * \returns The compiled shader object
     */
    DxsoPermutations compile(
      const DxsoModuleInfo&     moduleInfo,
      const std::string&        fileName,
      const DxsoAnalysisInfo&   analysis,
      const D3D9ConstantLayout& layout);

    /**
     * \brief Analyzes the shader for the world-space capture
     *
     * Runs the sampler-role, base-color, texture-modulation and shader-math analyses. They are not part of
     * \ref analyze, so that a shader no capture option asks about is never analyzed.
     */
    DxsoCaptureAnalysis analyzeCapture() const;

    // Reads oC0.a with the draw's values for the float constants the shader does not define (dxso_alpha_output.h).
    DxsoAlphaOutput analyzeAlphaOutput(const float* pConstants = nullptr, uint32_t constantCount = 0) const;

    const DxsoIsgn& isgn() {
      return m_isgn;
    }

    // NV-DXVK start: expose shader outputs for vertex capture
    const DxsoIsgn& osgn() {
      return m_osgn;
    }    
    
    const DxsoCtab& ctab() {
      return m_ctab;
    }
    // NV-DXVK end

    const DxsoShaderMetaInfo& meta() { return m_meta; }

    const DxsoDefinedConstants& constants() { return m_constants; }

    uint32_t usedSamplers() { return m_usedSamplers; }

    uint32_t usedRTs() { return m_usedRTs; }

    uint32_t maxDefinedConstant() { return m_maxDefinedConst; }

    /**
     * \brief Finds the matrices on the path of the position output
     *
     * Walks back from the vertex shader's position output through the instructions that compute it, and returns each
     * block of float constants used as a matrix there, named by its first register, such as c4.
     */
    std::vector<DxsoCtab::Constant> tracePositionMatrices() const;

    /**
     * \brief How the whole shader reads each float constant register
     *
     * Bit 1: read by a dot product (dp3, dp4 or a matrix macro), so the register holds a row of the transform.
     * Bit 2: read component-wise (scaled, added or moved). Relative reads are left out.
     */
    std::vector<uint8_t> constantReadKinds() const;

    /**
     * \brief Finds the output that holds the vertex normal
     *
     * Follows the normal input forward and returns the first non-color output whose x, y and z all come from it.
     */
    bool traceNormalOutput(DxsoUsage& usage, uint32_t& usageIndex) const;

    /// The output the vertex capture takes the normal from, after \ref compile. Returns false for none.
    bool capturedNormalOutput(DxsoUsage& usage, uint32_t& usageIndex) const {
      usage = m_capturedNormalUsage;
      usageIndex = m_capturedNormalUsageIndex;
      return m_capturesNormal;
    }

  private:

    void runCompiler(
            DxsoCompiler&       compiler,
            DxsoCodeIter        iter) const;

    void runAnalyzer(
            DxsoAnalyzer&       analyzer,
            DxsoCodeIter        iter,
            DxsoCtab&           ctabInfo) const;

    DxsoHeader      m_header;
    DxsoCode        m_code;

    bool            m_capturesNormal = false;
    DxsoUsage       m_capturedNormalUsage = DxsoUsage::Normal;
    uint32_t        m_capturedNormalUsageIndex = 0;

    DxsoIsgn        m_isgn;
    // NV-DXVK start: expose shader outputs for vertex capture
    DxsoIsgn        m_osgn;
    // NV-DXVK end
    uint32_t        m_usedSamplers;
    uint32_t        m_usedRTs;

    DxsoShaderMetaInfo   m_meta;
    uint32_t             m_maxDefinedConst;
    DxsoDefinedConstants m_constants;
    DxsoCtab             m_ctab;
  };

}