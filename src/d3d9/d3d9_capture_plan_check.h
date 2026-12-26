#pragma once

// Works out what a capture plan holds in the way a draw without a plan does: from the option strings, with a search for
// every answer. A plan that differs was built wrong or is out of date (rtx.worldSpaceCapture.checkCapturePlans).
// Kept apart from d3d9_capture_plan.h, whose code it must not share beyond the searches by name.
// Pure logic without runtime types, so it can be unit tested (tests/rtx/unit/test_capture_plan.cpp).

#include "d3d9_capture_plan.h"

namespace dxvk::capture_plan {

  // Returns the name of the first answer of the plan that differs, or null when all agree.
  inline const char* findDifference(const VertexPlan& plan, const VertexShaderView& shader, const OptionValues& options) {
    const ConstantTable& ctab = shader.ctab;
    if (plan.pWorldToProjection != findCtabMatrix(ctab, options[NameOption::WorldToProjection])) {
      return "worldToProjectionConstant";
    }
    if (plan.pWorldToView != findCtabMatrix(ctab, options[NameOption::WorldToView])) {
      return "worldToViewConstant";
    }
    if (plan.pViewToProjection != findCtabMatrix(ctab, options[NameOption::ViewToProjection])) {
      return "viewToProjectionConstant";
    }
    if (plan.pObjectToWorld != findCtabConstant(ctab, options[NameOption::ObjectToWorld])) {
      return "objectToWorldConstant";
    }
    if (plan.pLampColor != findCtabConstant(ctab, options[NameOption::LampColor])) {
      return "lampLights.colorConstant";
    }

    size_t next = 0;
    for (const std::string& name : splitNameList(options[NameOption::Camera])) {
      const Constant* pConstant = findCtabMatrix(ctab, name);
      if (pConstant == nullptr) {
        continue;
      }
      if (next >= plan.camera.size() || plan.camera[next].pConstant != pConstant ||
          plan.camera[next].worldToProjection != (name == options[NameOption::WorldToProjection]) ||
          plan.camera[next].worldToView != (name == options[NameOption::WorldToView]) ||
          plan.camera[next].viewToProjection != (name == options[NameOption::ViewToProjection])) {
        return "cameraConstants";
      }
      ++next;
    }
    if (next != plan.camera.size()) {
      return "cameraConstants";
    }

    // Compares a list of matrices with the entries of an option the table has.
    const auto matricesDiffer = [&](const std::vector<const Constant*>& matrices, NameOption option) {
      size_t entry = 0;
      for (const std::string& name : splitNameList(options[option])) {
        const Constant* pConstant = findCtabMatrix(ctab, name);
        if (pConstant != nullptr && (entry >= matrices.size() || matrices[entry++] != pConstant)) {
          return true;
        }
      }
      return entry != matrices.size();
    };
    if (matricesDiffer(plan.sharedCamera, NameOption::SharedCamera)) {
      return "sharedCameraConstants";
    }
    if (matricesDiffer(plan.objectToView, NameOption::ObjectToView)) {
      return "objectToViewConstants";
    }

    next = 0;
    const std::vector<std::string> shared = splitNameList(options[NameOption::SharedCamera]);
    for (const auto& [target, source] : splitPairList(options[NameOption::Substitute], '=')) {
      const Constant* pTarget = findCtabConstant(ctab, target);
      if (pTarget == nullptr) {
        continue;
      }
      if (next >= plan.substitutes.size() || plan.substitutes[next].pTarget != pTarget ||
          plan.substitutes[next].pSource != findCtabConstant(ctab, source) ||
          plan.substitutes[next].sharedTarget != (std::find(shared.begin(), shared.end(), target) != shared.end()) ||
          plan.substitutes[next].sourceIsObjectToWorld != (source == options[NameOption::ObjectToWorld])) {
        return "substituteConstants";
      }
      ++next;
    }
    if (next != plan.substitutes.size()) {
      return "substituteConstants";
    }

    bool unproject = false;
    for (const std::string& name : splitNameList(options[NameOption::Unproject])) {
      unproject = unproject || findCtabConstant(ctab, name) != nullptr;
    }
    if (plan.unproject != unproject) {
      return "unprojectConstants";
    }

    // The registers the hashes leave out, once with every gating bool off and once with every one on.
    std::vector<bool> declared;
    for (const Constant& constant : ctab) {
      if (constant.registerSet != 2 || constant.traced) {
        continue;
      }
      declared.resize(256, false);
      for (uint32_t row = 0; row < constant.registerCount && constant.registerIndex + row < 256; ++row) {
        declared[constant.registerIndex + row] = true;
      }
    }
    for (const bool gatesOn : { false, true }) {
      std::vector<bool> left(256, false);
      const auto leaveOut = [&left](const Constant& constant) {
        for (uint32_t row = 0; row < constant.registerCount; ++row) {
          if (constant.registerIndex + row < 256) {
            left[constant.registerIndex + row] = true;
          }
        }
      };
      for (const std::string& name : splitNameList(options[NameOption::Ignored])) {
        if (const Constant* pConstant = findCtabConstant(ctab, name)) {
          leaveOut(*pConstant);
        }
      }
      for (const auto& [floats, gate] : splitPairList(options[NameOption::BoolGated], ':')) {
        const Constant* pFloats = findCtabConstant(ctab, floats);
        if (pFloats == nullptr) {
          continue;
        }
        bool enabled = true;
        for (const Constant& constant : ctab) {
          if (constant.registerSet == 0 && constant.name == gate) {
            enabled = gatesOn;
            break;
          }
        }
        if (!enabled) {
          leaveOut(*pFloats);
        }
      }
      for (uint32_t reg = 0; reg < 256 && !declared.empty(); ++reg) {
        left[reg] = left[reg] || !declared[reg];
      }
      const DxsoConstantMask unhashed = plan.unhashedRegisters([gatesOn](uint32_t) { return gatesOn; });
      for (uint32_t reg = 0; reg < 256; ++reg) {
        if (left[reg] != hasRegister(unhashed, reg)) {
          return "the registers left out of the hashes";
        }
      }
    }
    next = 0;
    for (const auto& [floats, gate] : splitPairList(options[NameOption::BoolGated], ':')) {
      if (findCtabConstant(ctab, floats) == nullptr) {
        continue;
      }
      uint32_t boolRegister = kNoRegister;
      for (size_t i = 0; i < ctab.size() && boolRegister == kNoRegister; ++i) {
        boolRegister = ctab[i].registerSet == 0 && ctab[i].name == gate ? ctab[i].registerIndex : kNoRegister;
      }
      if (next >= plan.gated.size() || plan.gated[next].boolRegister != boolRegister) {
        return "boolGatedConstants";
      }
      ++next;
    }

    for (uint32_t reg = 0; reg < 256; ++reg) {
      const bool literal = std::any_of(shader.literals.begin(), shader.literals.end(),
                                       [reg](const DxsoDefinedConstant& constant) { return constant.uboIdx == reg; });
      if (literal != hasRegister(plan.literals, reg)) {
        return "the shader's literals";
      }
    }

    DxsoConstantMask position = {};
    const bool analyzed = shader.outputConstants.valid && shader.outputConstants.addOutput(DxsoUsage::Position, 0, position);
    if (analyzed != plan.positionAnalyzed || position != plan.position) {
      return "the registers the position reads";
    }
    size_t matrices = 0;
    size_t positionMatrices = 0;
    const Constant* pLargest = nullptr;
    bool anyMatrix = false;
    for (const Constant& constant : ctab) {
      anyMatrix = anyMatrix || constant.isMatrix();
      if (constant.registerSet == 2 && constant.registerCount > 4 &&
          (pLargest == nullptr || constant.registerCount > pLargest->registerCount)) {
        pLargest = &constant;
      }
      if (constant.registerSet != 2 || !constant.isMatrix() || constant.registerCount != 4 || constant.registerIndex + 4 > 256) {
        continue;
      }
      if (matrices >= plan.matrices.size() || plan.matrices[matrices++] != &constant) {
        return "the four-register matrices";
      }
      bool reaches = !analyzed;
      for (uint32_t row = 0; row < 4; ++row) {
        const uint32_t reg = constant.registerIndex + row;
        reaches = reaches || ((position[reg / 64] >> (reg % 64)) & 1u) != 0;
      }
      if (reaches && (positionMatrices >= plan.positionMatrices.size() || plan.positionMatrices[positionMatrices++] != &constant)) {
        return "the matrices that reach the position";
      }
    }
    if (matrices != plan.matrices.size() || positionMatrices != plan.positionMatrices.size() ||
        plan.namesNoMatrix != (!ctab.empty() && !anyMatrix)) {
      return "the four-register matrices";
    }
    if (pLargest != plan.pLargestArray) {
      return "the largest array";
    }

    const auto declares = [](const DxsoIsgn& signature, DxsoUsage usage, uint32_t index) {
      for (uint32_t i = 0; i < signature.elemCount; ++i) {
        if (signature.elems[i].semantic.usage == usage && signature.elems[i].semantic.usageIndex == index) {
          return true;
        }
      }
      return false;
    };
    for (uint32_t index = 0; index < 16; ++index) {
      if (declares(shader.outputs, DxsoUsage::Texcoord, index) != writesOutput(plan.texcoordOutputs, index) ||
          declares(shader.outputs, DxsoUsage::Color, index) != writesOutput(plan.colorOutputs, index)) {
        return "the outputs";
      }
    }
    bool frame = false;
    for (uint32_t i = 0; i < shader.inputs.elemCount; ++i) {
      const DxsoUsage usage = shader.inputs.elems[i].semantic.usage;
      frame = frame || usage == DxsoUsage::Normal || usage == DxsoUsage::Tangent || usage == DxsoUsage::Binormal;
    }
    if (plan.writesNormal != declares(shader.outputs, DxsoUsage::Normal, 0) || plan.readsNormal != declares(shader.inputs, DxsoUsage::Normal, 0) ||
        plan.readsFrame != frame || plan.normalUsage != shader.normalUsage || plan.normalIndex != shader.normalIndex ||
        plan.capturesNormal != (shader.takesNormal && declares(shader.outputs, shader.normalUsage, shader.normalIndex))) {
      return "the normals";
    }
    return nullptr;
  }

  inline const char* findDifference(const PixelPlan& plan, const ConstantTable& ctab, const DxsoInputReach& reach, const OptionValues& options) {
    if (plan.opacityStage != findSamplerStage(ctab, splitNameList(options[NameOption::OpacitySamplers]))) {
      return "opacitySamplers";
    }
    if (plan.normalStage != findSamplerStage(ctab, splitNameList(options[NameOption::NormalSamplers]))) {
      return "normalSamplers";
    }
    if (plan.glossStage != findSamplerStage(ctab, splitNameList(options[NameOption::GlossSamplers]))) {
      return "glossSamplers";
    }
    if (plan.emissiveStage != findSamplerStage(ctab, splitNameList(options[NameOption::EmissiveSamplers]))) {
      return "emissiveSamplers";
    }
    if (plan.emissiveColor != findFloatRegister(ctab, splitNameList(options[NameOption::EmissiveColor]))) {
      return "emissiveColorConstants";
    }
    if (plan.cutSamplers != dxsoCutSamplers(reach) || plan.leafSamplers != dxsoLeafSamplers(reach) ||
        plan.colouredCutSamplers != dxsoColouredCutSamplers(reach)) {
      return "the samplers the cut reads";
    }
    return nullptr;
  }

}
