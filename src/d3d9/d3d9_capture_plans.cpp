#include "d3d9_capture_plans.h"

#include "d3d9_rtx.h"

namespace dxvk {

  static_assert(capture_plan::kNamedStages == caps::TextureStageCount);
  static_assert(capture_plan::kFloatRegisters == caps::MaxFloatConstantsVS);

  bool D3D9CapturePlans::refreshOptions() {
    return m_options.refresh(g_rtxSceneOptionResolveGeneration.load(std::memory_order_acquire), readOptions);
  }

  bool D3D9CapturePlans::optionsMoved() const {
    return !m_options.isCurrent(g_rtxSceneOptionResolveGeneration.load(std::memory_order_acquire));
  }

  capture_plan::OptionValues D3D9CapturePlans::readOptions() {
    using Capture = D3D9Rtx::WorldSpaceCapture;
    using capture_plan::NameOption;
    capture_plan::OptionValues values;
    values.autoDetect = Capture::autoDetect();
    values[NameOption::Camera] = Capture::cameraConstants();
    values[NameOption::SharedCamera] = Capture::sharedCameraConstants();
    values[NameOption::Substitute] = Capture::substituteConstants();
    values[NameOption::Unproject] = Capture::unprojectConstants();
    values[NameOption::ObjectToView] = Capture::objectToViewConstants();
    values[NameOption::BoolGated] = Capture::boolGatedConstants();
    values[NameOption::Ignored] = Capture::ignoredConstants();
    values[NameOption::WorldToView] = Capture::worldToViewConstant();
    values[NameOption::ViewToProjection] = Capture::viewToProjectionConstant();
    values[NameOption::WorldToProjection] = Capture::worldToProjectionConstant();
    values[NameOption::ObjectToWorld] = Capture::objectToWorldConstant();
    values[NameOption::LampColor] = D3D9Rtx::LampLights::colorConstant();
    values[NameOption::OpacitySamplers] = Capture::opacitySamplers();
    values[NameOption::NormalSamplers] = Capture::normalSamplers();
    values[NameOption::GlossSamplers] = Capture::glossSamplers();
    values[NameOption::EmissiveSamplers] = Capture::emissiveSamplers();
    values[NameOption::EmissiveColor] = Capture::emissiveColorConstants();
    static_assert(capture_plan::kNameOptions == 17, "A new name option has to be read here.");
    return values;
  }

  capture_plan::VertexShaderView D3D9CapturePlans::viewOf(const D3D9CommonShader& vertexShader) {
    capture_plan::VertexShaderView view { vertexShader.GetCtabConstants(), vertexShader.GetIsgn(), vertexShader.GetOsgn(),
      vertexShader.GetCaptureInfo().analysis.outputConstants, vertexShader.GetConstants() };
    view.takesNormal = vertexShader.GetCapturedNormal(view.normalUsage, view.normalIndex);
    return view;
  }

  template<typename Plan, typename Build>
  const Plan& D3D9CapturePlans::find(Shaders<Plan>& shaders, const D3D9CommonShader* pShader, Build&& build) {
    if (m_options.version() == 0) {
      refreshOptions();
    }
    const uint64_t hash = pShader != nullptr ? pShader->GetBytecodeHash() : 0;
    if (shaders.pLast == nullptr || shaders.lastHash != hash) {
      shaders.pLast = &shaders.entries[hash];
      shaders.lastHash = hash;
    }
    auto& entry = *shaders.pLast;
    if (entry.version != m_options.version()) {
      entry.plan = pShader != nullptr ? build(*pShader) : Plan();
      entry.version = m_options.version();
    }
    return entry.plan;
  }

  const capture_plan::VertexPlan& D3D9CapturePlans::vertex(const D3D9CommonShader* pShader) {
    return find(m_vertexShaders, pShader, [this](const D3D9CommonShader& shader) {
      return capture_plan::buildVertexPlan(viewOf(shader), m_options.names());
    });
  }

  const capture_plan::PixelPlan& D3D9CapturePlans::pixel(const D3D9CommonShader* pShader) {
    return find(m_pixelShaders, pShader, [this](const D3D9CommonShader& shader) {
      return capture_plan::buildPixelPlan(shader.GetCtabConstants(), shader.GetInputReach(), m_options.names());
    });
  }

  D3D9CapturePlans::Pair& D3D9CapturePlans::pair(const D3D9CommonShader& vertexShader, const D3D9CommonShader& pixelShader) {
    return m_pairs[capture_plan::ShaderPair { vertexShader.GetBytecodeHash(), pixelShader.GetBytecodeHash() }];
  }

  const DxsoColourForm& D3D9CapturePlans::colourForm(const D3D9CommonShader& pixelShader) {
    const auto [form, added] = m_colourForms.try_emplace(pixelShader.GetBytecodeHash());
    if (added) {
      form->second = pixelShader.AnalyzeColourForm();
    }
    return form->second;
  }

}
