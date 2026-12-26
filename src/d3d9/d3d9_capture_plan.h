#pragma once

// What a world-space captured draw looks up of its shaders by name: camera constants, samplers, registers and signatures.
// The answers depend on the shader and on a few options alone, so they are found once per shader and read by every draw.
// See documentation/WorldSpaceShaderCapture.md, "Capture plans".
// Pure logic without runtime types, so it can be unit tested (tests/rtx/unit/test_capture_plan.cpp).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../dxso/dxso_ctab.h"
#include "../dxso/dxso_input_reach.h"
#include "../dxso/dxso_isgn.h"
#include "../dxso/dxso_output_constants.h"
#include "../util/util_vector.h"

namespace dxvk::capture_plan {

  using Constant = DxsoCtab::Constant;
  using ConstantTable = std::vector<Constant>;

  constexpr uint32_t kBoolRegisterSet = 0;
  constexpr uint32_t kFloatRegisterSet = 2;
  constexpr uint32_t kSamplerRegisterSet = 3;
  constexpr uint32_t kFloatRegisters = 256;
  // Only samplers of the first stages are found by name (caps::TextureStageCount).
  constexpr uint32_t kNamedStages = 8;
  constexpr uint32_t kNoStage = UINT32_MAX;
  constexpr uint32_t kNoRegister = UINT32_MAX;

  // Returns the name without the spaces and tabs around it.
  inline std::string trimName(const std::string& name) {
    const size_t first = name.find_first_not_of(" \t");
    if (first == std::string::npos) {
      return std::string();
    }
    const size_t last = name.find_last_not_of(" \t");
    return name.substr(first, last - first + 1);
  }

  // Returns the trimmed, non-empty entries of a comma-separated list.
  inline std::vector<std::string> splitNameList(const std::string& list) {
    std::vector<std::string> names;
    size_t start = 0;
    while (start <= list.size()) {
      size_t end = list.find(',', start);
      if (end == std::string::npos) {
        end = list.size();
      }
      std::string name = trimName(list.substr(start, end - start));
      if (!name.empty()) {
        names.push_back(std::move(name));
      }
      start = end + 1;
    }
    return names;
  }

  using NamePairs = std::vector<std::pair<std::string, std::string>>;

  // Returns the pairs "a<separator>b" of a comma-separated list. Entries without the separator are left out.
  inline NamePairs splitPairList(const std::string& list, char separator) {
    NamePairs pairs;
    for (const std::string& pair : splitNameList(list)) {
      const size_t position = pair.find(separator);
      if (position != std::string::npos) {
        pairs.emplace_back(trimName(pair.substr(0, position)), trimName(pair.substr(position + 1)));
      }
    }
    return pairs;
  }

  // Returns the texture stage of the first sampler in names that the shader declares.
  // Returns kNoStage when it declares none of them.
  inline uint32_t findSamplerStage(const ConstantTable& ctab, const std::vector<std::string>& names) {
    for (const std::string& name : names) {
      for (const Constant& constant : ctab) {
        if (constant.registerSet == kSamplerRegisterSet && constant.name == name && constant.registerIndex < kNamedStages) {
          return constant.registerIndex;
        }
      }
    }
    return kNoStage;
  }

  // Returns the first constant of that name, whatever its register set.
  // Returns nullptr when the constant table has none.
  inline const Constant* findCtabConstant(const ConstantTable& ctab, const std::string& name) {
    if (name.empty()) {
      return nullptr;
    }
    for (const Constant& constant : ctab) {
      if (constant.name == name && constant.registerCount > 0) {
        return &constant;
      }
    }
    return nullptr;
  }

  // Returns the register of the first of those names that is a float constant of the shader, or kNoRegister.
  inline uint32_t findFloatRegister(const ConstantTable& ctab, const std::vector<std::string>& names) {
    for (const std::string& name : names) {
      const Constant* pConstant = findCtabConstant(ctab, name);
      if (pConstant != nullptr && pConstant->registerSet == kFloatRegisterSet) {
        return pConstant->registerIndex;
      }
    }
    return kNoRegister;
  }

  // A colour a shader mixes in, and how much of it, from 0 to 1.
  struct NamedColour {
    std::array<float, 3> colour = {};
    float share = 0.f;
  };

  // Returns the mean of the constants of those names that the shader has, and the share in shareName, which is a name and a
  // component, such as "Amounts.z". pRegisters holds the count float registers of the draw.
  // Returns nothing when the shader has none of the names or not the share, or when a value is not finite.
  inline std::optional<NamedColour> namedColour(const ConstantTable& ctab, const std::vector<std::string>& names, const std::string& shareName,
                                                const Vector4* pRegisters, uint32_t count) {
    const auto registerOf = [&](const std::string& name) -> const Vector4* {
      const Constant* pConstant = findCtabConstant(ctab, name);
      return pConstant != nullptr && pConstant->registerSet == kFloatRegisterSet && pConstant->registerIndex < count
        ? &pRegisters[pConstant->registerIndex] : nullptr;
    };
    const size_t dot = shareName.rfind('.');
    const size_t component = dot != std::string::npos && dot + 2 == shareName.size() ? std::string("xyzw").find(shareName[dot + 1]) : std::string::npos;
    const Vector4* pShare = component != std::string::npos ? registerOf(shareName.substr(0, dot)) : nullptr;
    if (pShare == nullptr) {
      return std::nullopt;
    }
    NamedColour result;
    result.share = std::clamp((*pShare)[component], 0.f, 1.f);
    uint32_t found = 0;
    for (const std::string& name : names) {
      if (const Vector4* pColour = registerOf(name)) {
        for (uint32_t channel = 0; channel < 3; ++channel) {
          result.colour[channel] += (*pColour)[channel];
        }
        ++found;
      }
    }
    if (found == 0 || !std::isfinite(result.share)) {
      return std::nullopt;
    }
    for (float& channel : result.colour) {
      channel = std::clamp(channel / float(found), 0.f, 1.f);
      if (!std::isfinite(channel)) {
        return std::nullopt;
      }
    }
    return result;
  }

  // Returns nullptr when the first constant of that name is not a matrix.
  inline const Constant* findCtabMatrix(const ConstantTable& ctab, const std::string& name) {
    const Constant* pConstant = findCtabConstant(ctab, name);
    return pConstant != nullptr && pConstant->isMatrix() ? pConstant : nullptr;
  }

  inline void addRegisters(DxsoConstantMask& mask, uint32_t first, uint32_t count) {
    for (uint32_t reg = first; reg < kFloatRegisters && reg - first < count; ++reg) {
      mask[reg / 64] |= uint64_t(1) << (reg % 64);
    }
  }

  inline bool hasRegister(const DxsoConstantMask& mask, uint32_t reg) {
    return reg < kFloatRegisters && ((mask[reg / 64] >> (reg % 64)) & 1u) != 0;
  }

  // The options that hold names plans are built from. A new one also needs its option in D3D9CapturePlans::readOptions.
  enum class NameOption : uint32_t {
    Camera,             // rtx.worldSpaceCapture.cameraConstants
    SharedCamera,       // rtx.worldSpaceCapture.sharedCameraConstants
    Substitute,         // rtx.worldSpaceCapture.substituteConstants
    Unproject,          // rtx.worldSpaceCapture.unprojectConstants
    ObjectToView,       // rtx.worldSpaceCapture.objectToViewConstants
    BoolGated,          // rtx.worldSpaceCapture.boolGatedConstants
    Ignored,            // rtx.worldSpaceCapture.ignoredConstants
    WorldToView,        // rtx.worldSpaceCapture.worldToViewConstant
    ViewToProjection,   // rtx.worldSpaceCapture.viewToProjectionConstant
    WorldToProjection,  // rtx.worldSpaceCapture.worldToProjectionConstant
    ObjectToWorld,      // rtx.worldSpaceCapture.objectToWorldConstant
    LampColor,          // rtx.lampLights.colorConstant
    OpacitySamplers,    // rtx.worldSpaceCapture.opacitySamplers
    NormalSamplers,     // rtx.worldSpaceCapture.normalSamplers
    GlossSamplers,      // rtx.worldSpaceCapture.glossSamplers
    EmissiveSamplers,   // rtx.worldSpaceCapture.emissiveSamplers
    EmissiveColor,      // rtx.worldSpaceCapture.emissiveColorConstants
    Count
  };
  constexpr size_t kNameOptions = size_t(NameOption::Count);

  // Every option value a plan is built from.
  struct OptionValues {
    // rtx.worldSpaceCapture.autoDetect, which decides whether a vertex shader's table lists its traced matrices.
    bool autoDetect = false;
    std::array<std::string, kNameOptions> names;

    const std::string& operator[](NameOption option) const { return names[size_t(option)]; }
    std::string& operator[](NameOption option) { return names[size_t(option)]; }
    bool operator==(const OptionValues& other) const { return autoDetect == other.autoDetect && names == other.names; }
  };

  // The option values with their lists taken apart.
  struct Names {
    std::vector<std::string> camera;
    std::vector<std::string> sharedCamera;
    NamePairs substitutes;
    std::vector<std::string> unproject;
    std::vector<std::string> objectToView;
    NamePairs boolGated;
    std::vector<std::string> ignored;
    std::string worldToView;
    std::string viewToProjection;
    std::string worldToProjection;
    std::string objectToWorld;
    std::string lampColor;
    std::vector<std::string> opacity;
    std::vector<std::string> normal;
    std::vector<std::string> gloss;
    std::vector<std::string> emissive;
    std::vector<std::string> emissiveColor;

    Names() = default;
    explicit Names(const OptionValues& values)
      : camera(splitNameList(values[NameOption::Camera]))
      , sharedCamera(splitNameList(values[NameOption::SharedCamera]))
      , substitutes(splitPairList(values[NameOption::Substitute], '='))
      , unproject(splitNameList(values[NameOption::Unproject]))
      , objectToView(splitNameList(values[NameOption::ObjectToView]))
      , boolGated(splitPairList(values[NameOption::BoolGated], ':'))
      , ignored(splitNameList(values[NameOption::Ignored]))
      , worldToView(values[NameOption::WorldToView])
      , viewToProjection(values[NameOption::ViewToProjection])
      , worldToProjection(values[NameOption::WorldToProjection])
      , objectToWorld(values[NameOption::ObjectToWorld])
      , lampColor(values[NameOption::LampColor])
      , opacity(splitNameList(values[NameOption::OpacitySamplers]))
      , normal(splitNameList(values[NameOption::NormalSamplers]))
      , gloss(splitNameList(values[NameOption::GlossSamplers]))
      , emissive(splitNameList(values[NameOption::EmissiveSamplers]))
      , emissiveColor(splitNameList(values[NameOption::EmissiveColor])) { }
  };

  // Notices when the option values plans are built from change. generation counts the changes of any option, and is read
  // before the values: a change that lands while they are read then shows as another generation the next time.
  class OptionWatch {
  public:
    // read returns the values now, and runs only when the generation changed.
    // Returns true when the values differ from the last ones, which makes every plan stale.
    template<typename Read>
    bool refresh(uint64_t generation, Read&& read) {
      if (m_version != 0 && generation == m_generation) {
        return false;
      }
      m_generation = generation;
      OptionValues values = read();
      if (m_version != 0 && values == m_values) {
        return false;
      }
      m_values = std::move(values);
      m_names = Names(m_values);
      ++m_version;
      return true;
    }

    // Whether no option changed since the last refresh.
    bool isCurrent(uint64_t generation) const { return m_version != 0 && generation == m_generation; }
    const OptionValues& values() const { return m_values; }
    const Names& names() const { return m_names; }
    // Counts the changes of the values. 0 before the first refresh, so a plan with version 0 is never current.
    uint32_t version() const { return m_version; }

  private:
    uint64_t m_generation = 0;
    uint32_t m_version = 0;
    OptionValues m_values;
    Names m_names;
  };

  // What a plan is built from, of a vertex shader.
  struct VertexShaderView {
    const ConstantTable& ctab;
    const DxsoIsgn& inputs;
    const DxsoIsgn& outputs;
    const DxsoOutputConstants& outputConstants;
    const DxsoDefinedConstants& literals;
    // The output the capture takes the normal from (D3D9CommonShader::GetCapturedNormal).
    bool takesNormal = false;
    DxsoUsage normalUsage = DxsoUsage::Normal;
    uint32_t normalIndex = 0;
  };

  // The pointers lead into the shader's constant table, which its shader module keeps unchanged for as long as the device
  // lives (D3D9ShaderModuleSet never drops a module).
  struct VertexPlan {
    // A matrix of rtx.worldSpaceCapture.cameraConstants, with the single constants it is as well.
    struct Camera {
      const Constant* pConstant = nullptr;
      bool worldToProjection = false;
      bool worldToView = false;
      bool viewToProjection = false;
    };
    struct Substitute {
      const Constant* pTarget = nullptr;
      // Null when the shader has the target but not the source.
      const Constant* pSource = nullptr;
      bool sharedTarget = false;
      bool sourceIsObjectToWorld = false;
    };
    // Registers the shader reads only while a bool constant is set. kNoRegister when it has no bool of that name.
    struct Gated {
      DxsoConstantMask registers = {};
      uint32_t boolRegister = kNoRegister;
    };

    // Matrices by the name of their option. Null when the shader has none.
    const Constant* pWorldToProjection = nullptr;
    const Constant* pWorldToView = nullptr;
    const Constant* pViewToProjection = nullptr;
    // Constants by the name of their option, whatever their register set and size.
    const Constant* pObjectToWorld = nullptr;
    const Constant* pLampColor = nullptr;
    // The entries of each list the shader has, in the list's order.
    std::vector<Camera> camera;
    std::vector<const Constant*> sharedCamera;
    std::vector<Substitute> substitutes;
    std::vector<const Constant*> objectToView;
    std::vector<Gated> gated;
    bool unproject = false;
    // Registers the hashes leave out: the ignored constants, and those the shader does not declare, which keep the values of
    // other draws. A shader without a constant table declares nothing, and then every register counts.
    DxsoConstantMask unhashed = {};
    // Registers that hold the shader's own literals.
    DxsoConstantMask literals = {};

    // The registers the position reads. Without the analysis (positionAnalyzed) nothing is known.
    bool positionAnalyzed = false;
    DxsoConstantMask position = {};
    // The four-register float matrices, in the table's order, and those of them the position can read.
    std::vector<const Constant*> matrices;
    std::vector<const Constant*> positionMatrices;
    // The table has entries, and none of them is a matrix.
    bool namesNoMatrix = false;
    // The largest float array of more than four registers, such as bones.
    const Constant* pLargestArray = nullptr;

    // The outputs the shader writes, one bit per usage index below 32.
    uint32_t texcoordOutputs = 0;
    uint32_t colorOutputs = 0;
    bool writesNormal = false;
    // The shader writes the output the capture takes the normal from.
    bool capturesNormal = false;
    DxsoUsage normalUsage = DxsoUsage::Normal;
    uint32_t normalIndex = 0;
    bool readsNormal = false;
    // The shader reads a normal, tangent or binormal of any usage index.
    bool readsFrame = false;

    // The registers the hashes of a draw leave out: unhashed, and the gated registers whose bool is off in the draw.
    // boolConstant returns the draw's value of a bool constant register.
    template<typename BoolConstant>
    DxsoConstantMask unhashedRegisters(BoolConstant&& boolConstant) const {
      DxsoConstantMask registers = unhashed;
      for (const Gated& entry : gated) {
        if (entry.boolRegister != kNoRegister && !boolConstant(entry.boolRegister)) {
          for (size_t i = 0; i < registers.size(); ++i) {
            registers[i] |= entry.registers[i];
          }
        }
      }
      return registers;
    }
  };

  inline bool writesOutput(uint32_t outputs, uint32_t usageIndex) {
    return usageIndex < 32 && ((outputs >> usageIndex) & 1u) != 0;
  }

  inline VertexPlan buildVertexPlan(const VertexShaderView& shader, const Names& names) {
    const ConstantTable& ctab = shader.ctab;
    VertexPlan plan;
    plan.pWorldToProjection = findCtabMatrix(ctab, names.worldToProjection);
    plan.pWorldToView = findCtabMatrix(ctab, names.worldToView);
    plan.pViewToProjection = findCtabMatrix(ctab, names.viewToProjection);
    plan.pObjectToWorld = findCtabConstant(ctab, names.objectToWorld);
    plan.pLampColor = findCtabConstant(ctab, names.lampColor);
    for (const std::string& name : names.camera) {
      if (const Constant* pConstant = findCtabMatrix(ctab, name)) {
        plan.camera.push_back({ pConstant, name == names.worldToProjection, name == names.worldToView, name == names.viewToProjection });
      }
    }
    for (const std::string& name : names.sharedCamera) {
      if (const Constant* pConstant = findCtabMatrix(ctab, name)) {
        plan.sharedCamera.push_back(pConstant);
      }
    }
    for (const auto& [target, source] : names.substitutes) {
      if (const Constant* pTarget = findCtabConstant(ctab, target)) {
        const bool shared = std::find(names.sharedCamera.begin(), names.sharedCamera.end(), target) != names.sharedCamera.end();
        plan.substitutes.push_back({ pTarget, findCtabConstant(ctab, source), shared, source == names.objectToWorld });
      }
    }
    for (const std::string& name : names.objectToView) {
      if (const Constant* pConstant = findCtabMatrix(ctab, name)) {
        plan.objectToView.push_back(pConstant);
      }
    }
    for (const auto& [floats, gate] : names.boolGated) {
      const Constant* pFloats = findCtabConstant(ctab, floats);
      if (pFloats == nullptr) {
        continue;
      }
      VertexPlan::Gated gated;
      addRegisters(gated.registers, pFloats->registerIndex, pFloats->registerCount);
      const auto bit = std::find_if(ctab.begin(), ctab.end(), [&gate = gate](const Constant& constant) {
        return constant.registerSet == kBoolRegisterSet && constant.name == gate;
      });
      gated.boolRegister = bit != ctab.end() ? bit->registerIndex : kNoRegister;
      plan.gated.push_back(gated);
    }
    plan.unproject = std::any_of(names.unproject.begin(), names.unproject.end(),
                                 [&](const std::string& name) { return findCtabConstant(ctab, name) != nullptr; });

    for (const std::string& name : names.ignored) {
      if (const Constant* pConstant = findCtabConstant(ctab, name)) {
        addRegisters(plan.unhashed, pConstant->registerIndex, pConstant->registerCount);
      }
    }
    // A traced matrix is not a declaration: a shader whose table was stripped declares nothing, so every register it may
    // read, such as its bones, is hashed.
    DxsoConstantMask declared = {};
    bool declaresFloats = false;
    for (const Constant& constant : ctab) {
      if (constant.registerSet == kFloatRegisterSet && !constant.traced) {
        declaresFloats = true;
        addRegisters(declared, constant.registerIndex, constant.registerCount);
      }
    }
    for (size_t i = 0; i < declared.size() && declaresFloats; ++i) {
      plan.unhashed[i] |= ~declared[i];
    }
    for (const DxsoDefinedConstant& literal : shader.literals) {
      addRegisters(plan.literals, literal.uboIdx, 1);
    }

    plan.positionAnalyzed = shader.outputConstants.valid && shader.outputConstants.addOutput(DxsoUsage::Position, 0, plan.position);
    for (const Constant& constant : ctab) {
      if (constant.registerSet == kFloatRegisterSet && constant.registerCount > 4 &&
          (plan.pLargestArray == nullptr || constant.registerCount > plan.pLargestArray->registerCount)) {
        plan.pLargestArray = &constant;
      }
      if (!constant.isMatrix() || constant.registerCount != 4 || constant.registerIndex + constant.registerCount > kFloatRegisters) {
        continue;
      }
      plan.matrices.push_back(&constant);
      bool reached = !plan.positionAnalyzed;
      for (uint32_t row = 0; row < constant.registerCount; ++row) {
        reached = reached || hasRegister(plan.position, constant.registerIndex + row);
      }
      if (reached) {
        plan.positionMatrices.push_back(&constant);
      }
    }
    plan.namesNoMatrix = !ctab.empty() && std::none_of(ctab.begin(), ctab.end(), [](const Constant& constant) { return constant.isMatrix(); });

    plan.normalUsage = shader.normalUsage;
    plan.normalIndex = shader.normalIndex;
    for (uint32_t i = 0; i < shader.outputs.elemCount; ++i) {
      const DxsoSemantic& semantic = shader.outputs.elems[i].semantic;
      const uint32_t bit = semantic.usageIndex < 32 ? uint32_t(1) << semantic.usageIndex : 0u;
      plan.texcoordOutputs |= semantic.usage == DxsoUsage::Texcoord ? bit : 0u;
      plan.colorOutputs |= semantic.usage == DxsoUsage::Color ? bit : 0u;
      plan.writesNormal |= semantic.usage == DxsoUsage::Normal && semantic.usageIndex == 0;
      plan.capturesNormal |= shader.takesNormal && semantic.usage == shader.normalUsage && semantic.usageIndex == shader.normalIndex;
    }
    for (uint32_t i = 0; i < shader.inputs.elemCount; ++i) {
      const DxsoSemantic& semantic = shader.inputs.elems[i].semantic;
      plan.readsNormal |= semantic.usage == DxsoUsage::Normal && semantic.usageIndex == 0;
      plan.readsFrame |= semantic.usage == DxsoUsage::Normal || semantic.usage == DxsoUsage::Tangent || semantic.usage == DxsoUsage::Binormal;
    }
    return plan;
  }

  struct PixelPlan {
    // The stages of the samplers named in the opacity, normal, gloss and emissive options, or kNoStage.
    uint32_t opacityStage = kNoStage;
    uint32_t normalStage = kNoStage;
    uint32_t glossStage = kNoStage;
    uint32_t emissiveStage = kNoStage;
    // The register of the constant the shader multiplies its emission map by, or kNoRegister.
    uint32_t emissiveColor = kNoRegister;
    // dxsoCutSamplers, dxsoLeafSamplers and dxsoColouredCutSamplers of the shader.
    uint32_t cutSamplers = 0;
    uint32_t leafSamplers = 0;
    uint32_t colouredCutSamplers = 0;
  };

  inline PixelPlan buildPixelPlan(const ConstantTable& ctab, const DxsoInputReach& reach, const Names& names) {
    PixelPlan plan;
    plan.opacityStage = findSamplerStage(ctab, names.opacity);
    plan.normalStage = findSamplerStage(ctab, names.normal);
    plan.glossStage = findSamplerStage(ctab, names.gloss);
    plan.emissiveStage = findSamplerStage(ctab, names.emissive);
    plan.emissiveColor = findFloatRegister(ctab, names.emissiveColor);
    plan.cutSamplers = dxsoCutSamplers(reach);
    plan.leafSamplers = dxsoLeafSamplers(reach);
    plan.colouredCutSamplers = dxsoColouredCutSamplers(reach);
    return plan;
  }

  // The shaders of a pair, by the hashes of their code.
  struct ShaderPair {
    uint64_t vertexShader = 0;
    uint64_t pixelShader = 0;

    bool operator==(const ShaderPair& other) const {
      return vertexShader == other.vertexShader && pixelShader == other.pixelShader;
    }
  };

  struct ShaderPairHash {
    size_t operator()(const ShaderPair& pair) const {
      // Both are hashes already. The rotation keeps a pair apart from the swapped one.
      return size_t(pair.vertexShader ^ ((pair.pixelShader << 23) | (pair.pixelShader >> 41)));
    }
  };

}
