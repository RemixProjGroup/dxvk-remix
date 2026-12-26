// The parts of D3D9Rtx that answer a captured draw's questions about its shaders from what earlier draws found.

#include "d3d9_capture_plan_check.h"
#include "d3d9_capture_tag.h"
#include "d3d9_device.h"
#include "d3d9_rtx.h"
#include "d3d9_state.h"

namespace dxvk {

  const capture_plan::VertexPlan& D3D9Rtx::vertexPlan() const {
    const auto& pShader = d3d9State().vertexShader;
    return m_capturePlans.vertex(pShader != nullptr ? pShader->GetCommonShader() : nullptr);
  }

  const capture_plan::PixelPlan& D3D9Rtx::pixelPlan() const {
    const auto& pShader = d3d9State().pixelShader;
    return m_capturePlans.pixel(pShader != nullptr ? pShader->GetCommonShader() : nullptr);
  }

  D3D9CapturePlans::Pair& D3D9Rtx::shaderPairPlan() const {
    return m_capturePlans.pair(*d3d9State().vertexShader->GetCommonShader(), *d3d9State().pixelShader->GetCommonShader());
  }

  void D3D9Rtx::refreshCapturePlans() {
    if (!m_capturePlans.refreshOptions()) {
      return;
    }
    // The stored cutouts hold the stage of the named opacity sampler.
    const std::string& opacitySamplers = m_capturePlans.options()[capture_plan::NameOption::OpacitySamplers];
    if (m_cutoutOpacitySamplers != opacitySamplers) {
      m_cutoutOpacitySamplers = opacitySamplers;
      m_cutoutShaders.clear();
    }
  }

  void D3D9Rtx::reportCapturePlanDifference(const char* pAnswer) {
    ++m_capturePlanCheck.differences;
    constexpr uint32_t kMaxWarnings = 64;
    if (m_capturePlanWarnings < kMaxWarnings) {
      ++m_capturePlanWarnings;
      const auto hash = [](const auto& pShader) { return pShader != nullptr ? pShader->GetCommonShader()->GetBytecodeHash() : 0; };
      Logger::warn(str::format("[CapturePlan] VS 0x", std::hex, hash(d3d9State().vertexShader), " with PS 0x", hash(d3d9State().pixelShader),
                               std::dec, ": the plan differs from the shaders and options in ", pAnswer));
    }
  }

  void D3D9Rtx::checkCapturePlan() {
    // An option that changed since the draw began reaches the plans with the next draw.
    if (!WorldSpaceCapture::checkCapturePlans() || !worldSpaceCaptureEnabled() || m_capturePlans.optionsMoved()) {
      return;
    }
    ++m_capturePlanCheck.draws;
    const capture_plan::OptionValues options = D3D9CapturePlans::readOptions();
    if (!(options == m_capturePlans.options())) {
      reportCapturePlanDifference("the options it was built with");
    }
    const D3D9CommonShader* pVertexShader = d3d9State().vertexShader != nullptr ? d3d9State().vertexShader->GetCommonShader() : nullptr;
    const D3D9CommonShader* pPixelShader = d3d9State().pixelShader != nullptr ? d3d9State().pixelShader->GetCommonShader() : nullptr;
    if (pVertexShader != nullptr) {
      if (const char* pAnswer = findDifference(vertexPlan(), D3D9CapturePlans::viewOf(*pVertexShader), options)) {
        reportCapturePlanDifference(pAnswer);
      }
    }
    if (pPixelShader == nullptr) {
      return;
    }
    if (const char* pAnswer = findDifference(pixelPlan(), pPixelShader->GetCtabConstants(), pPixelShader->GetInputReach(), options)) {
      reportCapturePlanDifference(pAnswer);
    }
    if (pVertexShader == nullptr) {
      return;
    }
    const D3D9CapturePlans::Pair& plan = shaderPairPlan();
    if (plan.distanceFog.has_value() &&
        *plan.distanceFog != dxsoDistanceFogBreak(pVertexShader->GetInputReach(), pPixelShader->GetInputReach()).empty()) {
      reportCapturePlanDifference("whether it is distance fog");
    }
    if (!plan.mirrorSampler.has_value() && !plan.positionSamplers.has_value()) {
      return;
    }
    const DxsoColourForm form = pPixelShader->AnalyzeColourForm();
    if (plan.mirrorSampler.has_value() && *plan.mirrorSampler != dxsoMirrorSampler(form, pVertexShader->GetInputReach())) {
      reportCapturePlanDifference("the mirror's sampler");
    }
    if (plan.positionSamplers.has_value() && *plan.positionSamplers != dxsoPositionSamplers(form, pVertexShader->GetInputReach())) {
      reportCapturePlanDifference("the samplers read at the pixel's place");
    }
  }

  void D3D9Rtx::logCapturePlanCheck() {
    constexpr uint32_t kInterval = 300;
    if (!WorldSpaceCapture::checkCapturePlans() || m_d3d9FrameIndex % kInterval != 0) {
      return;
    }
    const CapturePlanCheck& check = m_capturePlanCheck;
    Logger::info(str::format("[CapturePlan] checks in the last ", kInterval, " frames: ", check.draws, " draws, ", check.differences,
                             " differences. Hidden sets: ", check.hiddenSets, " remembered answers, ", check.hiddenSetDifferences,
                             " differences."));
    m_capturePlanCheck = CapturePlanCheck();
  }

  void D3D9Rtx::resolveHiddenSet(const capture_plan::VertexPlan& plan, bool unprojected) {
    const bool positionAnalyzed = plan.positionAnalyzed;
    const DxsoConstantMask& positionMask = plan.position;
    const D3D9CommonShader* pShader = d3d9State().vertexShader->GetCommonShader();
    WorldSpaceCaptureDraw& draw = m_worldSpaceDraw;
    CaptureRegisterMask replaced = {};
    for (const auto& patch : draw.patches) {
      if (patch.first < caps::MaxFloatConstantsVS) {
        replaced[patch.first / 64] |= uint64_t(1) << (patch.first % 64);
      }
    }
    bool tagReplaced = draw.tagCount != 0 && !draw.tagConflict;
    bool tagReachesPosition = !positionAnalyzed;
    for (uint32_t reg = draw.tagFirst; reg < draw.tagFirst + draw.tagCount && tagReplaced; ++reg) {
      const uint64_t bit = uint64_t(1) << (reg % 64);
      tagReplaced = reg < caps::MaxFloatConstantsVS && (replaced[reg / 64] & bit);
      tagReachesPosition = tagReachesPosition || (tagReplaced && (positionMask[reg / 64] & bit));
    }
    draw.hiddenTag = !unprojected && tagReplaced && tagReachesPosition &&
      hiddenTagWanted(positionAnalyzed, CaptureRegisterMask { positionMask[0], positionMask[1], positionMask[2], positionMask[3] }, replaced);
    if (!draw.hiddenTag) {
      return;
    }

    // The replay's values for the registers it patches, before the tag scale, and the game's for the others.
    const auto constant = [&](uint32_t reg) -> std::array<float, 4> {
      const bool patchable = reg >= caps::MaxFloatConstantsVS || ((replaced[reg / 64] >> (reg % 64)) & 1u) != 0;
      for (const auto& [patched, value] : draw.patches) {
        if (!patchable) {
          break;
        }
        if (patched == reg) {
          return { value.x, value.y, value.z, value.w };
        }
      }
      if (reg >= caps::MaxFloatConstantsSoftware) {
        return { 0.5f, 0.5f, 0.5f, 0.5f };
      }
      const Vector4& value = d3d9State().vsConsts.fConsts[reg];
      return { value.x, value.y, value.z, value.w };
    };
    const auto boolConstant = [&](uint32_t reg) {
      return reg < caps::MaxOtherConstantsSoftware && ((d3d9State().vsConsts.bConsts[reg / 32] >> (reg % 32)) & 1u) != 0;
    };

    const DxsoPositionW& positionW = pShader->GetCaptureInfo().analysis.positionW;
    HiddenSetShader& shader = m_hiddenSetShaders[pShader->GetBytecodeHash()];
    if (!shader.memo.has_value()) {
      shader.memo.emplace(positionW);
    }
    // The evaluation costs many times what the memo does. Its reason is only for the log, and a shader that changed once
    // stays changing whatever it says.
    constexpr size_t kMaxLoggedShaders = 512;
    const bool logDone = shader.logged || m_hiddenSetShaders.size() >= kMaxLoggedShaders;
    const bool known = logDone && (shader.changing || shader.memo->knows(constant, boolConstant));
    bool mayChange = shader.changing;
    if (!known) {
      const DxsoPositionWValue w = evaluatePositionW(positionW, constant, boolConstant);
      std::string reason = w.reason;
      mayChange = !w.fixed;
      if (!mayChange && shader.changing) {
        mayChange = true;
        reason = "an earlier draw of the shader may change its hidden set";
      } else if (!mayChange && shader.hasSignature && shader.signature != w.signature) {
        mayChange = true;
        reason = "the constants that keep the position's w fixed are 0 or 1 in a different pattern than in an earlier draw";
      }
      if (!mayChange) {
        shader.hasSignature = true;
        shader.signature = w.signature;
        // The memo has the draw's pattern only after it was asked for it.
        if (!shader.memo->knows(constant, boolConstant)) {
          shader.memo->remember();
        }
      }
      const bool turned = mayChange && !shader.changing && shader.logged;
      shader.changing = shader.changing || mayChange;
      if ((!shader.logged || turned) && m_hiddenSetShaders.size() < kMaxLoggedShaders) {
        shader.logged = true;
        Logger::info(str::format("[WorldSpaceCapture] vertex shader ", std::hex, pShader->GetBytecodeHash(), std::dec,
                                 ": the replay scales c", draw.tagFirst, "x", draw.tagCount, " by ", kHiddenTagScale,
                                 ", and vertices whose clip w differs are hidden by the shader and left out with their triangles",
                                 positionAnalyzed ? "" : " (position inputs not analysed)",
                                 ". Hidden set ", mayChange ? "may change (rebuilt, never refit)" : "fixed (refit)",
                                 ": ", reason, "."));
      }
    }
    draw.hiddenSetMayChange = mayChange;
    draw.hiddenSetInputs = 0;
    const bool hasInputs = mayChange && shader.memo->inputs(constant, boolConstant, m_positionWInputs);
    if (hasInputs) {
      draw.hiddenSetInputs = XXH3_64bits(m_positionWInputs.data(), m_positionWInputs.size() * sizeof(uint32_t)) | 1;
    }
    if (known && WorldSpaceCapture::checkCapturePlans()) {
      ++m_capturePlanCheck.hiddenSets;
      const DxsoPositionWValue w = evaluatePositionW(positionW, constant, boolConstant);
      std::vector<uint32_t> inputs;
      const bool readsInputs = mayChange && positionWInputs(positionW, constant, boolConstant, inputs);
      if ((!mayChange && (!w.fixed || w.signature != shader.signature)) || readsInputs != hasInputs ||
          (hasInputs && inputs != m_positionWInputs)) {
        ++m_capturePlanCheck.hiddenSetDifferences;
        reportCapturePlanDifference("whether its hidden vertices can change");
      }
    }
  }

}
