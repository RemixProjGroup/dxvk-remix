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

// The ground ratio bake's resolve pass (ground_ratio_resolve.comp.slang). See documentation/ShaderMaterialProbe.md,
// "Ground composites", and rtx_ground_ratio.h for the same resolve on the CPU.

#include "rtx/utility/shader_types.h"

#define GROUND_RATIO_BINDING_PLAIN 0
#define GROUND_RATIO_BINDING_WHITE 1
#define GROUND_RATIO_BINDING_BLACK 2
#define GROUND_RATIO_BINDING_CASCADE 3
#define GROUND_RATIO_BINDING_DEPTH 4
#define GROUND_RATIO_BINDING_HEIGHT 5

#define GROUND_RATIO_THREADS 16

// Blend factors, as ground_ratio::Factor numbers them.
#define GROUND_RATIO_FACTOR_ZERO 0
#define GROUND_RATIO_FACTOR_ONE 1
#define GROUND_RATIO_FACTOR_SRC_COLOR 2
#define GROUND_RATIO_FACTOR_INV_SRC_COLOR 3
#define GROUND_RATIO_FACTOR_SRC_ALPHA 4
#define GROUND_RATIO_FACTOR_INV_SRC_ALPHA 5
#define GROUND_RATIO_FACTOR_DST_COLOR 6
#define GROUND_RATIO_FACTOR_INV_DST_COLOR 7
#define GROUND_RATIO_FACTOR_DST_ALPHA 8
#define GROUND_RATIO_FACTOR_INV_DST_ALPHA 9

struct GroundRatioArgs {
  // The covered rectangle's first texel in the scratch images and in the cascade image, and its size.
  int2 scratchOrigin;
  int2 cascadeOrigin;
  uint2 extent;
  // 0 without blending, else 1.
  uint blendEnabled;
  uint writeMask;
  uint srcColor;
  uint dstColor;
  uint srcAlpha;
  uint dstAlpha;
  float sentinel;
  float minResponse;
  // rtx.materialProbe.groundDebugOutput: 0 the resolve, else what the cascade gets in its place.
  uint debugOutput;
  // 1 when the draw samples its colour textures with sRGB decode, so the cascade texel is decoded and encoded.
  uint srgb;
  // The draw's depth test, depth write and VkCompareOp, applied to height keys (ground_ratio::resolveDepth).
  uint depthTest;
  uint depthWrite;
  uint depthOp;
  // 1 when the baking projection's depth grows upwards, so the key is 1 - depth.
  uint depthFlip;
  float depthTolerance;
  float maxHeight;
  // GROUND_RATIO_DEBUG_WRITER: the colour of the draw's surface.
  float writerR;
  float writerG;
  float writerB;
  // A plain colour below this in every channel, without a response, got no light (ground_ratio::kDarkPlain).
  float darkPlain;
};

// The gamma the renderer applies to the cascades' colour (ground_ratio::kCascadeGamma).
#define GROUND_RATIO_GAMMA 2.2f

#define GROUND_RATIO_DEBUG_PLAIN 1
#define GROUND_RATIO_DEBUG_WHITE 2
#define GROUND_RATIO_DEBUG_BLACK 3
#define GROUND_RATIO_DEBUG_RESPONSE 4
#define GROUND_RATIO_DEBUG_WRITER 5
