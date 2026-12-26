#pragma once

#include <string>
#include <vector>

#include "dxso_decoder.h"

namespace dxvk {

  // The surface colour of an untextured pixel shader, read from the structure of its colour output. See
  // documentation/WorldSpaceShaderCapture.md, "Untextured surface colour".
  struct DxsoSurfaceColour {
    bool valid = false;
    // The float constant register whose x, y and z are the surface colour.
    int constant = -1;
    // The constant register the result is blended toward by a varying factor, such as fog, or -1.
    int blendedToward = -1;
    // The shader puts no light on the surface: its colour is the constant alone, and only one component of one input,
    // such as the amount of fog, takes it away.
    bool unlit = false;
    // What a shader without light shows: a constant times a texture's colour times an input colour, taken away by fog
    // alone. sampler and input are -1 where the paint has none. input is n for TEXCOORDn and 8 + n for COLORn.
    // constant is -1 for a shader with light. Read also when no surface colour is found.
    struct Paint {
      int constant = -1;
      int sampler = -1;
      int input = -1;
    };
    Paint paint;
    // A texture's colour, times an input colour or not, plus a constant and nothing else, such as rain in the light of the
    // weather. constant is the one that is added, or -1 for every other shader. Read also when no surface colour is found.
    Paint brightened;
    // Constant registers that are only ever added to the colour, each one in its own channel times varying values and
    // never with a texture sample, such as fog's colour. Read also when no surface colour is found.
    std::vector<int> addedConstants;
    // For each product of oC0's r, g and b, the constant components that are factors of it, as register times 4 plus the
    // component. Filled only when every product has one (constantFactors is then true). Read also when no surface colour
    // is found.
    std::vector<std::vector<uint32_t>> factors;
    bool constantFactors = false;
    // A texture whose colour other textures tint: the shader multiplies their texels channel by channel before any light,
    // and every term of oC0's colour with the base's texel has the tints' texels too. tints holds one bit per sampler
    // register, and scale is the number the product is multiplied by before it is lit, as by 2 for a detail texture.
    // A further texture can correct the base before that: the shader then multiplies base + shift * correction + offset,
    // as skin does with a map of each person's tone stored around grey. correction is -1 without one, and tints can be 0
    // with one.
    struct Tint {
      uint32_t base = 0;
      uint32_t tints = 0;
      float scale = 1.f;
      int correction = -1;
      float shift = 0.f;
      float offset = 0.f;
    };
    // Read also when no surface colour is found.
    std::vector<Tint> tints;
    // Why no colour was read, when valid is false.
    std::string reason;
  };

  // Expands oC0.rgb of a pixel shader (2.0 or 3.0) into a sum of products of constants, inputs, texture samples and
  // values the expansion does not follow. The surface colour is the constant register that is a factor, once and in
  // its own channel, of every product but those that are only another constant in its own channel times varying
  // inputs: such a constant is a colour the result is blended toward, such as fog. Failing that, it is the constant that
  // alone is left where the only input the colour reads is zero (unlit).
  DxsoSurfaceColour analyzeSurfaceColour(const DxsoProgramInfo& info, DxsoCodeIter iter);

  // Whether a pixel shader's colour is black for these float constants whatever its textures and inputs hold, as that of
  // a lamp's beam is while its colour constant is black. pConstants holds count registers of four floats.
  // Returns false for a shader that could not be followed.
  bool dxsoColourVanishes(const DxsoSurfaceColour& colour, const float* pConstants, uint32_t count);

  // The textures that tint the one at sampler base, or nullptr. See DxsoSurfaceColour::Tint.
  const DxsoSurfaceColour::Tint* dxsoTintOf(const DxsoSurfaceColour& colour, uint32_t base);

}
