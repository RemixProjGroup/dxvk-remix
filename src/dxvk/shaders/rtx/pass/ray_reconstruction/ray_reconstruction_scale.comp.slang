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

// Multiplies a radiance image by a constant. DLSS-RR takes no pre-exposure, so its input is moved to a scale that does
// not jump when the pre-exposure steps, and its output is moved back (DxvkRayReconstruction::updateInputScale).

#include "rtx/pass/ray_reconstruction/ray_reconstruction_scale.h"

layout(rgba16f, binding = RAY_RECONSTRUCTION_SCALE_COLOR_INPUT_OUTPUT)
RWTexture2D<float4> Color;

layout(push_constant)
ConstantBuffer<RayReconstructionScaleArgs> cb;

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
  if (any(pixel >= cb.extent))
  {
    return;
  }

  const float4 color = Color[pixel];
  Color[pixel] = float4(min(color.rgb * cb.scale, 65504.0f), color.a);
}
