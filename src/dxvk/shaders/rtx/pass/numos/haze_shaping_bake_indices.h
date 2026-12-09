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

// Bindings of the haze light shaping bake (haze_shaping_bake.comp.slang), after the common ray tracing bindings.
#define HAZE_SHAPING_BAKE_BINDING_JOBS          230
#define HAZE_SHAPING_BAKE_BINDING_ATLAS_OUTPUT  231

// The atlas's top mip size and its layer count (numos::FrameInputs::lightShapingAtlas).
#define HAZE_SHAPING_ATLAS_SIZE   128
#define HAZE_SHAPING_ATLAS_LAYERS 8

// One light's layer: the light's index in this frame's light buffer, its tangent (the layer's x axis,
// perpendicular to the light's shaping axis) and the tangent of its cone half-angle (the layer's edge).
struct HazeShapingBakeJob
{
  vec3 tangent;
  float tanHalfAngle;
  uint lightIndex;
  uint pad0;
  uint pad1;
  uint pad2;
};

struct HazeShapingBakeArgs
{
  uint size;
  uint jobCount;
  uint pad0;
  uint pad1;
};
