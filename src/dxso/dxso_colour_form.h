#pragma once

#include <array>
#include <bitset>
#include <string>
#include <vector>

#include "dxso_input_reach.h"

namespace dxvk {

  // A sum of products of float constants and of alpha channels of textures, such as 1 - opacity.w. An empty sum is zero.
  struct DxsoConstantSum {
    struct Term {
      float factor = 1.f;
      // Sorted constant components, each as register times 4 plus the component.
      std::vector<uint32_t> constants;
      // Sorted samplers whose texel's alpha is a factor.
      std::vector<uint32_t> alphas;
      // How many saturated dot products of two unit vectors of the pixel are factors, such as how far it faces the
      // camera. value and alphaFactor take each as one, the value where the surface faces the camera.
      uint32_t facing = 0;
    };
    std::vector<Term> terms;

    // The value for these constants of the terms without a texture. pConstants holds count registers of four floats.
    // A register past count reads zero.
    float value(const float* pConstants, uint32_t count) const;
    // Whether a term reads a texture.
    bool reads() const;
    // The factor of one texture's alpha, when that is the only texture the sum reads and each term reads it at most once.
    // Returns false otherwise.
    bool alphaFactor(const float* pConstants, uint32_t count, uint32_t& sampler, float& factor) const;
  };

  // The parts of a pixel shader's oC0 that only the draw's constants decide. See documentation/WorldSpaceShaderCapture.md,
  // "Objects mixed with a copy of the scene".
  struct DxsoColourForm {
    bool valid = false;
    // Why the shader was not followed, when valid is false.
    std::string reason;

    // A sampler whose texel reaches oC0.rgb channel by channel, multiplied by nothing but the sum in share.
    struct Scaled {
      uint32_t sampler = 0;
      std::array<DxsoConstantSum, 3> share;
    };
    std::vector<Scaled> scaled;

    // Per channel of oC0, the terms that read neither an input nor a texture's colour.
    std::array<DxsoConstantSum, 4> plain;
    // Per channel of oC0, whether it has any other term that is not one of scaled.
    std::array<bool, 4> rest = { true, true, true, true };

    // The sampler whose texel is the whole of oC0.rgb, channel by channel, at full strength or mixed with constants by a
    // weight (lrp), such as the reflection a mirror shows. -1 for any other colour.
    int pictureSampler = -1;

    // Per sampler, the pixel shader inputs its coordinates are made of, by dxsoSemanticKey, without those that reach them
    // only through another texture. The position register counts as DxsoUsage::PositionT.
    std::array<std::bitset<256>, 16> coordinates;
    // Per sampler, the texels (sampler times 4 plus the channel) whose values reach its coordinates, such as a normal map
    // that bends where a copy of the scene is read.
    std::array<uint64_t, 16> coordinateTexels = {};
    // Per channel of oC0, every texel that reaches it in any way, by sampler times 4 plus the channel.
    std::array<uint64_t, 4> reached = {};
  };

  // Follows oC0 of a pixel shader (2.0 or 3.0) without flow control as a sum: what the constants alone give, what each
  // texel is multiplied by, and whether anything else is added.
  DxsoColourForm analyzeColourForm(const DxsoProgramInfo& info, DxsoCodeIter iter);

  // The samplers whose coordinates come from where the pixel is and not from the mesh's own coordinates, as those of a copy
  // of the scene do: at least one input of them is made from the vertex position and from no texcoord.
  // One bit per sampler register. vs is the reach of the vertex shader. Returns 0 when it could not be followed.
  uint32_t dxsoPositionSamplers(const DxsoColourForm& ps, const DxsoInputReach& vs);

  // The samplers read at the mesh's own coordinates, as a picture painted on a surface is: their coordinates have an input,
  // each of them is made from a texcoord, and no texel bends them. One bit per sampler register. vs is the reach of the
  // vertex shader. Returns 0 when it could not be followed.
  uint32_t dxsoMeshSamplers(const DxsoColourForm& ps, const DxsoInputReach& vs);

  // The sampler a mirror shows: the whole colour is its texel (pictureSampler), and its coordinates are made of an input that
  // comes from the vertex normal and one that comes from the vertex position, as a reflected view direction is. A sky
  // reads its picture without a normal. vs is the reach of the vertex shader. Returns -1 for anything else.
  int dxsoMirrorSampler(const DxsoColourForm& ps, const DxsoInputReach& vs);

  // Whether oC0's alpha is one value over the whole draw for these constants, and that value. How far the surface faces the
  // camera counts as one. pConstants holds count registers of four floats each, the draw's values.
  // Returns false when the alpha reads a texture or an input, or is not a finite number.
  bool dxsoConstantAlpha(const DxsoColourForm& colour, const float* pConstants, uint32_t count, float& alpha);

  // A draw painted in one colour whose outline is the alpha of one texture, such as eyelashes.
  struct DxsoFlatPaint {
    std::array<float, 3> colour = {};
    // The sampler whose alpha times opacity is the output alpha.
    uint32_t sampler = 0;
    float opacity = 1.f;
  };

  // Returns false when no constants make the shader's output a flat paint.
  bool dxsoMayBeFlatPaint(const DxsoColourForm& colour);
  // Returns false when the colour reads a texture or an input, or when the alpha is not one texture's alpha times constants.
  // pConstants holds count registers of four floats each, the draw's values.
  bool dxsoFlatPaint(const DxsoColourForm& colour, const float* pConstants, uint32_t count, DxsoFlatPaint& paint);

  // What a draw lets through of the scene behind it, when its shader mixes a copy of the scene into its own colour.
  struct DxsoSeeThrough {
    enum class Kind {
      // The shader reads no such copy, or by a share that changes from pixel to pixel, such as water's.
      None,
      // The surface's own colour is a constant, so it is tinted glass. tint is what is left of a white background.
      Glass,
      // The surface is painted or lit and the copy shows through it by one share. opacity is the surface's own share.
      Paint,
    };
    Kind kind = Kind::None;
    std::array<float, 3> tint = { 1.f, 1.f, 1.f };
    float opacity = 1.f;
    // Paint: the sampler whose alpha scales opacity, or -1.
    int alphaSampler = -1;
  };

  // targets holds the samplers that read a copy of the scene, one bit per sampler register. pConstants holds count float
  // registers of four floats each, the draw's values. blended is whether the game blends the draw: such a draw shows the
  // scene through its own blend, so the answer is None and the rules for blended draws decide alone.
  DxsoSeeThrough dxsoSeeThrough(const DxsoColourForm& colour, uint32_t targets, bool blended, const float* pConstants, uint32_t count);

  // A water surface: the shader reads a copy of the scene where the pixel is, bent by the texels of another texture (the
  // refraction of a normal map), and that copy reaches oC0.rgb channel by channel by a weight that changes from pixel to
  // pixel. A copy weighed by constants alone is glass or paint (dxsoSeeThrough), bent or not, and a surface with a paint
  // of its own (a texture read at the mesh's coordinates that reaches the colour channel by channel) is a refracting
  // object. See
  // documentation/WorldSpaceShaderCapture.md, "Water".
  struct DxsoWater {
    bool valid = false;
    // The sampler that reads the copy of the scene.
    uint32_t copySampler = 0;
    // The samplers whose texels bend where the copy is read, one bit per sampler register.
    uint32_t bendSamplers = 0;
    // Of bendSamplers, those whose texel's x and y both reach where the copy is read: the normal maps that make the
    // ripples. A texture that bends it by one channel, such as a mask's alpha, is not one.
    uint32_t normalSamplers = 0;
  };

  // targets holds the samplers that read a copy of the scene, one bit per sampler register. blended is whether the game
  // blends the draw by its alpha, such as water that fades out at the shore. A blended draw that shows the copy whole, such
  // as a heat haze, is not water.
  DxsoWater dxsoWater(const DxsoColourForm& colour, uint32_t targets, bool blended);

}
