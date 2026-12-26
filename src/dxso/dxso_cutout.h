#pragma once

#include <bitset>

#include "dxso_decoder.h"

namespace dxvk {

  // A pixel shader's cut test on one sampler, as analyzeCutout reads it from the shader's texkill.
  // A pixel is cut where both terms are below zero:
  //   mask term: sign * mask[channel] + (biasScale * texcoord[biasTexcoord][biasComponent] + biasConstant) / fade
  //   fade: texcoord[fadeTexcoord][fadeComponent], or 1 when fadeTexcoord is -1
  //   gate term: gateScale * texcoord[gateTexcoord][gateComponent] + gateConstant, only when hasGate
  // A term's texcoord is -1 when the term has no vertex part. Texcoords are texcoord usage indices, and
  // kDxsoCutoutColor + n stands for the vertex color COLORn (v0 and v1 in pixel shader 2.x). The mask's coordinates are
  // always a texcoord. See documentation/WorldSpaceShaderCapture.md, "Texture cutouts".
  constexpr int kDxsoCutoutColor = 8;

  struct DxsoCutout {
    bool valid = false;

    // The mask's coordinates: the texcoord and the components read as u and v.
    int texcoord = -1;
    uint32_t uComponent = 0;
    uint32_t vComponent = 1;

    uint32_t channel = 0;
    bool negate = false;

    int biasTexcoord = -1;
    uint32_t biasComponent = 0;
    float biasScale = 0.f;
    float biasConstant = 0.f;

    bool hasGate = false;
    int gateTexcoord = -1;
    uint32_t gateComponent = 0;
    float gateScale = 0.f;
    float gateConstant = 0.f;

    // The shader scales the mask by this vertex shader output, such as the fade of an object near the camera.
    int fadeTexcoord = -1;
    uint32_t fadeComponent = 0;

    // The cut reads no mask, so the gate term alone decides. texcoord is -1 and the mask term is always below zero.
    bool maskless = false;

    // The float constants the shader's kills read that it does not define, also when the cutout is invalid, each as
    // register times 4 plus the component. Their values come from the draw.
    std::bitset<1024> drawConstants;
  };

  // Reads the cut test of a pixel shader (2.0 or 3.0) that samples the sampler and kills pixels by the result.
  // Only sums of one mask channel times a constant, one texcoord component and constants, and the max of two such sums,
  // are recognised. A scaled mask's term is returned divided by the scale. Other kills that do not read the mask are
  // left out.
  // When no such test is found, a mask channel may also be scaled by one vertex shader output component (fadeTexcoord).
  // pConstants holds constantCount float registers of 4 floats each, the draw's values for the registers the shader does
  // not define. Without them a test that reads such a register is invalid, and drawConstants lists what to supply.
  // Returns an invalid cutout for anything else, such as an alpha test or flow control.
  DxsoCutout analyzeCutout(const DxsoProgramInfo& info, DxsoCodeIter iter, uint32_t sampler,
                           const float* pConstants = nullptr, uint32_t constantCount = 0);

  // Reads the kill of a pixel shader (2.0 or 3.0) that fades an object out without a texture: it tests one vertex shader
  // output component, and that output is also part of oC0.a. A blended draw is then invisible where the kill cuts.
  // Returns an invalid cutout for any other kill, such as a clip plane, and for a shader with a kill that reads a texture.
  DxsoCutout analyzeFadeCut(const DxsoProgramInfo& info, DxsoCodeIter iter);

  struct DxsoAlphaOutput;

  // Turns the cut of an object that a blended draw fades out into the cut of a solid object, and returns true. With a
  // mask, that is a draw whose whole opacity (oC0.a) is the vertex shader output that also scales the mask in its kill.
  // The cut keeps its form, so the holes grow with the fade. A cut without a mask comes from analyzeFadeCut, which has
  // checked its opacity. Where it only leaves out what is invisible, it now cuts where less than half is there.
  // Returns false, and changes nothing, for any other draw.
  bool makeFadeSolid(DxsoCutout& cutout, const DxsoAlphaOutput& alpha);

  // What a pixel shader writes to oC0.a, which the fixed-function alpha test compares.
  struct DxsoAlphaOutput {
    enum class Kind {
      // Anything else, such as a product of a texture with a vertex color.
      Unknown,
      // oC0.a reads no texture but a vertex input, so the alpha test cuts nothing per texel. The input is in the bias
      // fields of cutout.
      TextureFree,
      // oC0.a is value for every pixel of the draw, so the alpha test keeps the whole draw or none of it.
      Constant,
      // oC0.a is scale * (sign * mask[channel] + biasScale * texcoord[biasTexcoord][biasComponent] + biasConstant), in
      // the fields of cutout, with the mask on sampler. The scale is above zero.
      Mask,
    };
    Kind kind = Kind::Unknown;
    uint32_t sampler = 0;
    float scale = 1.f;
    DxsoCutout cutout;
    float value = 0.f;
    // The float constants oC0.a reads that the shader does not define, each as register times 4 plus the component.
    // Their values come from the draw.
    std::bitset<1024> drawConstants;
    // A lrp weight between 0 and 1 picked the operand it weighs more, or an interpolated one the first of two samples of
    // the mask, so the result only approximates oC0.a.
    bool approximate = false;
  };

  // Reads oC0.a of a pixel shader (2.0 or 3.0) with the operations analyzeCutout recognises, plus mad, and lrp and cmp
  // whose weight or condition is a constant.
  // pConstants holds constantCount float registers of 4 floats each, the draw's values for the registers the shader does
  // not define. Without them such a register makes oC0.a Unknown, and drawConstants lists what to supply.
  DxsoAlphaOutput analyzeAlphaOutput(const DxsoProgramInfo& info, DxsoCodeIter iter, const float* pConstants = nullptr,
                                     uint32_t constantCount = 0);

  // Whether oC0.a is the alpha channel of the sampler's texture and nothing else: no second texture, no scale, no offset.
  bool dxsoAlphaIsTextureAlpha(const DxsoAlphaOutput& alpha, uint32_t sampler);

  // One channel of a mask at one set of texture coordinates.
  struct DxsoMaskRead {
    uint32_t sampler = 0;
    uint32_t channel = 0;
    // The texcoord plus 1 in bits 0-3, the component read as u in bits 4-5 and the one read as v in bits 6-7.
    uint32_t coordinates = 0;
  };

  // Whether a cut keeps a surface where its mask is high, with nothing else taking part, and leaves out no more than
  // three quarters of the mask's range. The arguments are the terms of DxsoCutout, with a gate of 0 and -1 for no gate.
  // A blended layer whose opacity is the same mask then shows little more than soft edges around the cut surface.
  bool dxsoCutFollowsMask(bool negate, float biasScale, float biasConstant, float gateScale, float gateConstant);

  // Whether oC0.a is one channel of one texture and nothing else, and sets mask to it. A mix of two samples of that
  // texture counts, such as the two views of a tree card, and gives the coordinates of the sample the alpha reader took.
  bool dxsoOpacityIsMask(const DxsoAlphaOutput& alpha, DxsoMaskRead& mask);

}
