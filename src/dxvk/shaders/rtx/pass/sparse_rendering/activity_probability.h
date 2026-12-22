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

// The blue noise half of the sparse rendering activity test, shared by the shaders and the unit test.
// Plain arithmetic only, so it compiles as C++ and Slang alike.

#ifdef __cplusplus
#include <cstdint>

#define ACTIVITY_PROBABILITY_INLINE inline
#else
#define ACTIVITY_PROBABILITY_INLINE
#endif

// Returns the activity threshold of an 8-bit noise value n, read as n / 255.
// The threshold is exactly n / 256, so all 256 values lie in [0, 1) and are evenly spaced.
ACTIVITY_PROBABILITY_INLINE float calculateBlueNoiseActivityThreshold(float noiseValue)
{
  return float(uint32_t(noiseValue * 255.0f + 0.5f)) / 256.0f;
}

// Returns the share of the 256 thresholds that lie below it, for a sampling rate stored as an 8-bit level L and read as L / 255.
// Level L lets L thresholds through. Level 255 has to be active always, so it lets all 256 through.
// Levels below 255 are therefore active 0.39 % less often than their stored rate says.
ACTIVITY_PROBABILITY_INLINE float calculateBlueNoiseActivityProbability(float samplingRate)
{
  const uint32_t level = uint32_t(samplingRate * 255.0f + 0.5f);
  return level >= 255u ? 1.0f : float(level) / 256.0f;
}

#undef ACTIVITY_PROBABILITY_INLINE
