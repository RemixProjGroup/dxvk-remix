/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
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

#include "rtx/utility/shader_types.h"

// Makes one mip of a texture that a material reads from the textures and mapping of a Remix API material
// (remixapi_MaterialInfoMappingEXT). Each output channel is read from one source channel, then scaled and biased.
// The sources' stored values are used: an sRGB-format source is encoded back to gamma after sampling.

#define MATERIAL_TEXTURE_PREP_OUTPUT  0
#define MATERIAL_TEXTURE_PREP_SOURCE0 1
#define MATERIAL_TEXTURE_PREP_SOURCE1 2
#define MATERIAL_TEXTURE_PREP_PALETTE 3

// An output channel's description (MaterialTexturePrepArgs::channel0 to channel3).
// Bits 0-1: where the channel reads from.
#define MATERIAL_TEXTURE_PREP_FROM_ONE     0u
#define MATERIAL_TEXTURE_PREP_FROM_SOURCE0 1u
#define MATERIAL_TEXTURE_PREP_FROM_SOURCE1 2u
#define MATERIAL_TEXTURE_PREP_FROM_MASK    0x3u
// Bits 2-4: the source channel, as REMIXAPI_TEXTURE_CHANNEL_* (4 = luminance).
#define MATERIAL_TEXTURE_PREP_CHANNEL_SHIFT 2u
#define MATERIAL_TEXTURE_PREP_CHANNEL_MASK  0x7u
// The value is 1 - sample, after the linearization below.
#define MATERIAL_TEXTURE_PREP_INVERT       (1u << 5)
// The sample is gamma-encoded and is linearized first.
#define MATERIAL_TEXTURE_PREP_LINEARIZE    (1u << 6)

// MaterialTexturePrepArgs::flags
#define MATERIAL_TEXTURE_PREP_SOURCE0_SRGB (1u << 0)
#define MATERIAL_TEXTURE_PREP_SOURCE1_SRGB (1u << 1)
#define MATERIAL_TEXTURE_PREP_PALETTE_SRGB (1u << 2)
// RGB = palette(luminance(RGB), paletteRow).
#define MATERIAL_TEXTURE_PREP_USE_PALETTE  (1u << 3)
// RGB = max(RGB * tint, floor), after the palette.
#define MATERIAL_TEXTURE_PREP_USE_FLOOR    (1u << 4)

// Scalars only, so the layout is the same in C++ and Slang.
struct MaterialTexturePrepArgs {
  uvec2 extent;      // the output mip's extent
  float lod0;        // the mip of source 0 to read
  float lod1;        // the mip of source 1 to read

  uint channel0;
  uint channel1;
  uint channel2;
  uint channel3;

  float scale0;
  float scale1;
  float scale2;
  float scale3;

  float bias0;
  float bias1;
  float bias2;
  float bias3;

  float tintR;
  float tintG;
  float tintB;
  float paletteRow;

  float floorValue;
  uint flags;
  uint pad0;
  uint pad1;
};
