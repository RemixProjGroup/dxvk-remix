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

struct GlowMaskArgs {
  uint2 extent;      // Output extent, the source texture's top mip.
  float threshold;   // Brightest channel below which a texel does not glow.
  float softness;    // Width of the fade from no glow to full glow above the threshold.
  float exponent;    // Power of the brightness the glow is scaled by, 0 for none.
  float warmth;      // How much the glow favors warm texels over white and blue ones, from 0 to 1.
  uint normalize;    // Divides by the texture's peak brightness, measured on peakLevel.
  uint peakLevel;    // The source mip the peak is measured on.
  uint2 peakExtent;  // The extent of peakLevel.
};

#define GLOW_MASK_OUTPUT 0
#define GLOW_MASK_INPUT  1
