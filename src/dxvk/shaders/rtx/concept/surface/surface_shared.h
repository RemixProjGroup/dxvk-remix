/*
* Copyright (c) 2022-2023, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#pragma once

enum class BlendType : uint8_t {
  kAlpha = 0,
  kAlphaEmissive = 1,
  kReverseAlphaEmissive = 2,
  kColor = 3,
  kColorEmissive = 4,
  kReverseColorEmissive = 5,
  kEmissive = 6,
  kMultiplicative = 7,
  kDoubleMultiplicative = 8,
  kReverseAlpha = 9,
  kReverseColor = 10,

  kMinValue = 0, // kAlpha
  kMaxValue = 10, // kReverseColor
};

static const uint32_t surfaceBlendTypeMask = 0xfu;

// Bits 2-7 of the Surface's buffer flags hold the second texture coordinate set's offset after the first, in dwords.
// 0 means the surface has no second set.
#define SURFACE_TEXCOORD1_DWORD_OFFSET_SHIFT 2
#define SURFACE_TEXCOORD1_DWORD_OFFSET_MAX 0x3F

// A texture cutout (documentation/OpacityCutout.md). Its mask coordinates are the second texture coordinate set.
// Bit 8 of the buffer flags marks a surface with a cutout, and bit 9 negates the mask channel.
// Bits 10-13 hold the cutout terms' offset from the first texture coordinates in dwords, as a signed 4-bit value.
// Bit 14 makes the cutout the surface's only opacity: the draw was opaque, so the albedo alpha is ignored.
#define SURFACE_CUTOUT_FLAG (1u << 8)
#define SURFACE_CUTOUT_NEGATE_FLAG (1u << 9)
#define SURFACE_CUTOUT_OPAQUE_FLAG (1u << 14)
#define SURFACE_CUTOUT_TERMS_OFFSET_SHIFT 10
#define SURFACE_CUTOUT_TERMS_OFFSET_MIN (-8)
#define SURFACE_CUTOUT_TERMS_OFFSET_MAX 7
// Bits 19-20 of the texture flags hold the mask channel. The mask's sampler index takes 11 bits: its low 10 bits are
// texture flags bits 21-30, and its high bit is texture flags bit 16. The mask's texture index is the high 16 bits of
// the record's last dword.
#define SURFACE_CUTOUT_CHANNEL_SHIFT 19
#define SURFACE_CUTOUT_SAMPLER_LOW_SHIFT 21
#define SURFACE_CUTOUT_SAMPLER_HIGH_BIT (1u << 16)
#define SURFACE_CUTOUT_SAMPLER_MAX 0x7FF

// Bit 15 of the buffer flags marks a view-model surface. The buffer flags and the texture flags are full with it.
#define SURFACE_VIEW_MODEL_FLAG (1u << 15)

// The index stride (Surface::data2.z, bits 24 to 31) is 0, 2 or 4, so its top bit holds Surface::isAdditiveBlend.
#define SURFACE_ADDITIVE_BLEND_FLAG 0x80u

// Note: Use caution when changing this enum, must match the values defined on the MDL side of things
// as well as matching Vulkan's alpha compare operations due to conversions from these values at some points
// in the code.
enum class AlphaTestType : uint8_t {
  kNever = 0,
  kLess = 1,
  kEqual = 2,
  kLessOrEqual = 3,
  kGreater = 4,
  kNotEqual = 5,
  kGreaterOrEqual = 6,
  kAlways = 7,

  kMinValue = 0, // kNever
  kMaxValue = 7, // kAlways
};

static const uint32_t alphaTestTypeMask = 0x7u;

enum class RtTextureArgSource : uint8_t {
  None = 0,
  Texture,
  VertexColor0,
  TFactor
};

// Texture stage operation, correspond to D3DTEXTUREOP
enum class DxvkRtTextureOperation : uint8_t {
  Disable = 0,
  SelectArg1,
  SelectArg2,
  Modulate,
  Modulate2x,
  Modulate4x,
  Add,
  Force_Modulate2x,
};

enum class TexGenMode : uint8_t {
  None = 0,
  ViewPositions,
  CascadedViewPositions,
  ViewNormals,

  Count
};

enum class DisplacementMode : uint32_t {
  Off = 0,
  RaymarchPOM = 1,
  QuadtreePOM = 2,
  // Silhouette Curvature-Corrected Cone Relief (pom_sccr.slangh).
  SCCR = 3
};

enum class RussianRouletteMode : uint32_t {
  ThroughputBased = 0,
  SpecularBased = 1
};

