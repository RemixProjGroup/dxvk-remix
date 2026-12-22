#pragma once

#include <bitset>

#include "dxso_decoder.h"

namespace dxvk {

  // What a pixel shader writes to oC0.a, the value D3D9's alpha test compares.
  // See documentation/WorldSpaceShaderCapture.md, "Alpha tests".
  struct DxsoAlphaOutput {
    enum class Kind {
      // Anything else, such as a texture times a vertex color.
      Unknown,
      // value, the same for every pixel of the draw.
      Constant,
      // Vertex shader outputs and constants. No texture takes part.
      Interpolated,
      // scale * texture[channel] + offset, with the texture on sampler, and with vertexPart plus a vertex shader output.
      Texture,
    };
    Kind kind = Kind::Unknown;
    float value = 0.f;
    uint32_t sampler = 0;
    uint32_t channel = 0;
    float scale = 0.f;
    float offset = 0.f;
    bool vertexPart = false;
    // The float constant registers oC0.a reads that the shader does not define. Their values come from the draw.
    std::bitset<256> drawConstants;
  };

  // Reads oC0.a of a pixel shader 2.0 or 3.0 without flow control.
  // pConstants holds constantCount float registers of 4 floats each, the draw's values for the registers the shader does
  // not define. Without them an oC0.a that depends on such a register is Unknown, and drawConstants lists the registers.
  DxsoAlphaOutput analyzeAlphaOutput(const DxsoProgramInfo& info, DxsoCodeIter iter, const float* pConstants = nullptr,
                                     uint32_t constantCount = 0);

  // An alpha test on 8-bit values.
  struct DxsoAlphaTest {
    VkCompareOp compareOp = VK_COMPARE_OP_ALWAYS;
    uint8_t reference = 0;
  };

  // Turns the test of oC0.a into the test of the texture channel in it that passes for the same 8-bit values. ALWAYS and
  // NEVER mean that it passes for all of them or for none. With a vertexPart, whose value is not known here, the test
  // keeps the same side and cuts at half.
  // Returns false, and leaves the test, for an Unknown alpha and when no single comparison does that.
  bool translateAlphaTest(const DxsoAlphaOutput& alpha, DxsoAlphaTest& test);

}
