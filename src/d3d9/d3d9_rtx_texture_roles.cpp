// The parts of D3D9Rtx that read a captured draw's colour texture from its pixel shader's instructions
// (rtx.worldSpaceCapture.textureRolesFromShader). See documentation/ShaderTextureRoles.md.

#include "d3d9_device.h"
#include "d3d9_rtx.h"
#include "d3d9_state.h"
#include "d3d9_texture.h"

namespace dxvk {
  namespace {
    std::vector<uint32_t> codeOf(const D3D9CommonShader& shader) {
      const std::vector<uint8_t>& bytes = shader.GetBytecode();
      std::vector<uint32_t> code(bytes.size() / 4 + 1, 0x0000FFFFu);
      std::memcpy(code.data(), bytes.data(), bytes.size() & ~size_t(3));
      return code;
    }

    // The answer in the form the probe gives its own in, so the rest of the draw treats both alike.
    std::shared_ptr<const MaterialProbe::Recipe> recipeOf(const DxsoTextureRoles& roles, bool multiply) {
      if (roles.answer == DxsoTextureRoles::Answer::Unknown) {
        return nullptr;
      }
      using namespace material_probe;
      constexpr uint32_t kAllStages = (1u << caps::MaxTexturesPS) - 1;
      auto pRecipe = std::make_shared<MaterialProbe::Recipe>();
      const bool texture = roles.answer == DxsoTextureRoles::Answer::Texture;
      const uint32_t paint = texture ? 1u << roles.sampler : 0u;
      pRecipe->rung = texture ? Rung::Single : multiply ? Rung::LightPass : Rung::Untextured;
      pRecipe->albedoSlot = texture ? roles.sampler : UINT32_MAX;
      pRecipe->memberSlots = pRecipe->respondedSlots = paint;
      pRecipe->realSlots = pRecipe->notColourSlots = kAllStages & ~paint;
      pRecipe->provisional = false;
      pRecipe->source = MaterialProbe::Recipe::Source::Shader;
      return pRecipe;
    }

    std::string answerText(const MaterialProbe::Recipe& recipe) {
      return recipe.albedoSlot != UINT32_MAX ? str::format("s", recipe.albedoSlot) : std::string("no texture");
    }
  }

  D3D9Rtx::LayerShader& D3D9Rtx::analysedPixelShader(const D3D9CommonShader& shader) {
    std::unique_ptr<LayerShader>& pEntry = m_layerShaders[shader.GetBytecodeHash()];
    if (pEntry == nullptr) {
      pEntry = std::make_unique<LayerShader>();
      const std::vector<uint32_t> code = codeOf(shader);
      pEntry->shader = dxsoAnalyzeLayerShader(code.data(), code.size());
    }
    return *pEntry;
  }

  int D3D9Rtx::normalSemantic(const D3D9CommonShader& vertexShader) {
    const auto [found, added] = m_normalSemantics.try_emplace(vertexShader.GetBytecodeHash(), -1);
    if (added) {
      const std::vector<uint32_t> code = codeOf(vertexShader);
      DxsoUsage usage = DxsoUsage::Normal;
      uint32_t index = 0;
      if (dxsoNormalOutput(vertexShader.GetInfo(), DxsoCodeIter(code.data() + 1), true, usage, index)) {
        found->second = int(dxsoSemanticKey(usage, index));
      }
    }
    return found->second;
  }

  std::shared_ptr<const MaterialProbeJob> D3D9Rtx::noteShownTextures(std::shared_ptr<const MaterialProbeJob> pJob) {
    if (pJob == nullptr || pJob->stage != 1 || pJob->opacityOnly || pJob->emissionOnly) {
      return pJob;
    }
    const MaterialProbeJob& job = *pJob;
    const Direct3DState9& state = d3d9State();
    uint32_t samplers = 0;
    for (uint32_t i = 0; i < job.candidates; ++i) {
      samplers |= (job.highlightMask >> i) & 1 ? 0u : 1u << job.slots[i];
    }
    const uint32_t bools = state.psConsts.bConsts[0];
    const auto constant = [&](uint32_t reg) {
      const Vector4 value = reg < caps::MaxFloatConstantsPS ? state.psConsts.fConsts[reg] : Vector4(0.f);
      return std::array<float, 4> { value.x, value.y, value.z, value.w };
    };
    if (!canShowTexture(analysedPixelShader(*state.pixelShader->GetCommonShader()).shader.math, samplers, constant,
                        [bools](uint32_t reg) { return reg < 32 && ((bools >> reg) & 1u) != 0; })) {
      return pJob;
    }
    auto pNoted = std::make_shared<MaterialProbeJob>(job);
    pNoted->texturesCanShow = true;
    return pNoted;
  }

  void D3D9Rtx::readTextureRoles() {
    MaterialProbe::DrawDesc& desc = m_probeDraw.desc;
    // Without a texture to choose the probe never measures the draw, and the draw keeps its route.
    if (!WorldSpaceCapture::textureRolesFromShader() || desc.candidates == 0) {
      return;
    }
    const Direct3DState9& state = d3d9State();
    const DxsoLayerShader& shader = analysedPixelShader(*state.pixelShader->GetCommonShader()).shader;

    DxsoTextureState textures;
    textures.multiply = desc.blend == material_probe::BlendClass::Multiply;
    for (const uint32_t stage : bit::BitMask(shader.read & ((1u << caps::MaxTexturesPS) - 1))) {
      const uint32_t bit = 1u << stage;
      if (state.textures[stage] == nullptr) {
        textures.empty |= bit;
        continue;
      }
      D3D9CommonTexture* pTexture = GetCommonTexture(state.textures[stage]);
      // A render target written in this or the last frame holds this frame's lighting or screen. One that kept its
      // contents lately, such as a texture the game composes, stays a texture in the frames the game paints it anew.
      constexpr uint32_t kKeptFrames = 60;
      const bool written = pTexture->IsRenderTarget() && pTexture->remixWrittenFrame != UINT32_MAX &&
                           m_d3d9FrameIndex - pTexture->remixWrittenFrame <= 1;
      if (!written) {
        pTexture->remixKeptFrame = m_d3d9FrameIndex;
      }
      const bool kept = pTexture->remixKeptFrame != UINT32_MAX && m_d3d9FrameIndex - pTexture->remixKeptFrame <= kKeptFrames;
      textures.screen |= pTexture->IsDepthStencil() || !kept ? bit : 0u;
      textures.data |= material_probe::isSignedFormat(uint32_t(pTexture->Desc()->Format)) ? bit : 0u;
    }
    const int normal = normalSemantic(*state.vertexShader->GetCommonShader());
    const auto& inputs = shader.math.inputSemantics;
    textures.normalSemantic = std::find(inputs.begin(), inputs.end(), normal) != inputs.end() ? normal : -1;

    std::vector<ReadTextureRoles>& answers = m_textureRoles[desc.pixelShader];
    auto found = std::find_if(answers.begin(), answers.end(), [&](const ReadTextureRoles& answer) { return answer.textures == textures; });
    if (found == answers.end()) {
      constexpr size_t kMaxStates = 256;
      if (answers.size() >= kMaxStates) {
        answers.clear();
      }
      ReadTextureRoles answer;
      answer.textures = textures;
      answer.roles = dxsoTextureRoles(shader, textures);
      answer.pRecipe = recipeOf(answer.roles, textures.multiply);
      found = answers.insert(answers.end(), std::move(answer));
      if (MaterialProbe::logCensus() || WorldSpaceCapture::checkTextureRoles()) {
        Logger::info(str::format("[TextureRoles] ps 0x", std::hex, desc.pixelShader, " at key 0x", desc.key, " with empty 0x", textures.empty,
                                 " screen 0x", textures.screen, " signed 0x", textures.data, std::dec, textures.multiply ? " multiplied" : "",
                                 " normal ", textures.normalSemantic, ": ",
                                 found->pRecipe != nullptr ? answerText(*found->pRecipe) : std::string("cannot tell"), ", ",
                                 dxsoTextureRuleText(found->roles.rule)));
      }
    }

    ++m_textureRoleCensus.rules[uint32_t(found->roles.rule)];
    if (found->pRecipe == nullptr) {
      return;
    }
    const uint32_t bools = state.psConsts.bConsts[0];
    const auto constant = [&](uint32_t reg) {
      notePixelConstant(reg);
      const Vector4 value = reg < caps::MaxFloatConstantsPS ? state.psConsts.fConsts[reg] : Vector4(0.f);
      return std::array<float, 4> { value.x, value.y, value.z, value.w };
    };
    if (!dxsoTextureRolesHold(shader, found->roles, constant, [bools](uint32_t reg) { return reg < 32 && ((bools >> reg) & 1u) != 0; })) {
      ++m_textureRoleCensus.lostToConstants;
      return;
    }
    if (WorldSpaceCapture::checkTextureRoles()) {
      checkTextureRoles(*found);
    }
    m_probeDraw.recipe = found->pRecipe;
    // The check measures the draw all the same.
    desc.colourKnown = !WorldSpaceCapture::checkTextureRoles();
  }

  void D3D9Rtx::checkTextureRoles(const ReadTextureRoles& answer) {
    using namespace material_probe;
    const MaterialProbe::Recipe* pMeasured = m_probeDraw.recipe.get();
    if (pMeasured == nullptr || pMeasured->rung == Rung::Unknown || pMeasured->source == MaterialProbe::Recipe::Source::Unmeasured) {
      ++m_textureRoleCensus.unmeasured;
      return;
    }
    const bool measuredTexture = pMeasured->rung == Rung::Single || pMeasured->rung == Rung::Composite;
    const bool readTexture = answer.roles.answer == DxsoTextureRoles::Answer::Texture;
    if (measuredTexture == readTexture && (!readTexture || pMeasured->albedoSlot == answer.roles.sampler)) {
      ++m_textureRoleCensus.same;
      return;
    }
    ++m_textureRoleCensus.different;
    const MaterialProbe::DrawDesc& desc = m_probeDraw.desc;
    const uint64_t difference[4] = { desc.key, desc.textureSet, uint64_t(pMeasured->rung), pMeasured->albedoSlot };
    constexpr size_t kMaxLogged = 1024;
    if (m_textureRoleDifferences.size() >= kMaxLogged ||
        !m_textureRoleDifferences.insert(XXH3_64bits(difference, sizeof(difference))).second) {
      return;
    }
    Logger::warn(str::format("[TextureRoles] key 0x", std::hex, desc.key, " vs 0x", desc.vertexShader, " ps 0x", desc.pixelShader, std::dec,
                             ": the shader gives ", answerText(*answer.pRecipe), " (", dxsoTextureRuleText(answer.roles.rule),
                             "), measured ", measuredTexture ? str::format("s", pMeasured->albedoSlot) : std::string("no texture"),
                             pMeasured->rung == Rung::Composite ? " of several" : "", pMeasured->provisional ? ", once" : ", confirmed",
                             ", answer ", pMeasured->generation));
  }

  void D3D9Rtx::logTextureRoles() {
    constexpr uint32_t kInterval = 300;
    if (!WorldSpaceCapture::textureRolesFromShader() || m_d3d9FrameIndex % kInterval != 0) {
      return;
    }
    const TextureRoleCensus& census = m_textureRoleCensus;
    if (MaterialProbe::logCensus() || WorldSpaceCapture::checkTextureRoles()) {
      std::string rules;
      for (uint32_t rule = 0; rule < census.rules.size(); ++rule) {
        if (census.rules[rule] != 0) {
          rules += str::format(rules.empty() ? "" : "; ", census.rules[rule], " ", dxsoTextureRuleText(DxsoTextureRule(rule)));
        }
      }
      Logger::info(str::format("[TextureRoles] draws in the last ", kInterval, " frames: ", rules.empty() ? std::string("none") : rules,
                               ". Of the answered ones ", census.lostToConstants, " lost their answer to a constant"));
    }
    if (WorldSpaceCapture::checkTextureRoles()) {
      Logger::info(str::format("[TextureRoles] checked draws in the last ", kInterval, " frames: ", census.same, " as measured, ",
                               census.different, " different, ", census.unmeasured, " not measured yet"));
    }
    m_textureRoleCensus = TextureRoleCensus();
  }

}
