#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "dxso_layer_recipe.h"

namespace dxvk {

  // Which texture a pixel shader's instructions prove to be the surface's colour. The rules and their limits are in
  // documentation/ShaderTextureRoles.md. A shader the rules do not fit gets no answer, never a likely one.

  // What the answer depends on besides the instructions. One bit per sampler register in the masks.
  struct DxsoTextureState {
    // Samplers without a texture. They read as (0, 0, 0, 1).
    uint32_t empty = 0;
    // Samplers holding a depth texture or a render target written lately: this frame's lighting or screen.
    uint32_t screen = 0;
    // Samplers holding a signed format: normals or other data.
    uint32_t data = 0;
    // The draw multiplies what is behind it.
    bool multiply = false;
    // The semantic (usage << 4 | usage index) in which the vertex shader hands over the mesh's normal, or -1.
    int normalSemantic = -1;

    bool operator==(const DxsoTextureState& other) const {
      return empty == other.empty && screen == other.screen && data == other.data && multiply == other.multiply &&
             normalSemantic == other.normalSemantic;
    }
  };

  enum class DxsoTextureRule : uint8_t {
    // A texture is the colour.
    MultipliesLights, MultipliesColour,
    // No texture is.
    NoTexture, OnlyLight, OnlyLightMultiplied,
    // The instructions do not tell.
    NotFollowed, MissingTexture, SeveralMultiplyLights, NoCommonTexture, OtherTexture, GreyTexture, OnlyHighlights,
    OnlyChannels, SeveralTextures, AddedColour, NotSurfaceTexture, MadeCoordinate, MultipliedDraw
  };
  constexpr uint32_t kDxsoTextureRules = uint32_t(DxsoTextureRule::MultipliedDraw) + 1;
  // The rule in plain words, for the log.
  const char* dxsoTextureRuleText(DxsoTextureRule rule);

  struct DxsoTextureRoles {
    enum class Answer : uint8_t { Unknown, Texture, None };
    Answer answer = Answer::Unknown;
    DxsoTextureRule rule = DxsoTextureRule::NotFollowed;
    // The sampler register of the colour texture, with Answer::Texture.
    uint32_t sampler = 0;
    // For each colour channel, the expression's nodes made of constants alone that multiply every read of the texture.
    std::array<std::vector<uint32_t>, 3> factors;
    // The exponents made of constants that shape highlights holding another possible paint. A low one would make such a
    // highlight a light.
    std::vector<uint32_t> powers;
  };

  DxsoTextureRoles dxsoTextureRoles(const DxsoLayerShader& shader, const DxsoTextureState& state);

  // Whether the answer holds with a draw's constants. A tint or a fade at 0 in all three channels takes the texture out of
  // the colour, and a low power turns a highlight with a texture of its own into a light. Such a draw has no answer.
  bool dxsoTextureRolesHold(const DxsoLayerShader& shader, const DxsoTextureRoles& roles, const DxsoShaderMath::Constants& constants,
                            const DxsoShaderMath::Bools& bools);

}
