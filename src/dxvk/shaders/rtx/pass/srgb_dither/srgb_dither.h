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

#define SRGB_DITHER_BLUE_NOISE_TEXTURE_INPUT 0
#define SRGB_DITHER_COLOR_INPUT_OUTPUT       1
#define SRGB_DITHER_INVERSE_RAMP_INPUT       2

struct SRGBDitherArgs {
  uint performSRGBConversion;
  uint ditherMode;
  uint frameIndex;
  uint hdrOutput;  // 1 = HDR10 output: gamma encode without the 0..1 clamp or 8-bit dither (the present blit encodes PQ).

  float hdrSceneScale;  // HDR: paper white nits / UI nits, so back buffer 1.0 = UI white and the scene stays at paper white.
  uint undoGammaRamp;   // 1 = store the picture through the inverse of the game's gamma ramp, which the present blit applies.
  uint pad1;
  uint pad2;
};

struct SRGBDitherInverseRamp {
  vec4 entries[256];  // rgb: the value that the gamma ramp turns into index / 255.
};
