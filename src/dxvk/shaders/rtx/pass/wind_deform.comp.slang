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
#include "wind_deform_binding_indices.h"
#include "rtx/utility/cpu_gpu_compat.h"
#include "rtx/pass/wind_deform_common.slangh"

// rtx.windDeform: one instance's vertices, in place. The buffer holds the rest pose (cacheVertexDataOnGPU copied it
// from the mesh just before); positions are replaced, normals and colors are only read. The formula is
// remixapi_InstanceInfoWindEXT's (REMIXAPI_WIND_MODEL_FO4_TREE), the game's tree vertex shader in object space.

layout(binding = WIND_DEFORM_BINDING_POSITION_RW)
RWStructuredBuffer<float> position;

layout(binding = WIND_DEFORM_BINDING_NORMAL_RO)
StructuredBuffer<float> normal;

layout(binding = WIND_DEFORM_BINDING_COLOR_RO)
StructuredBuffer<float> color;

layout(push_constant)
ConstantBuffer<WindDeformArgs> cb;

[shader("compute")]
[numthreads(128, 1, 1)]
void main(uint idx : SV_DispatchThreadID)
{
  if (idx >= cb.numVertices) {
    return;
  }

  // The weight: the vertex color's alpha.
  float w = 0.f;
  const uint c = (cb.colorOffset + idx * cb.colorStride) / 4;
  if ((cb.flags & WIND_DEFORM_FLAG_COLOR_UNORM8) != 0) {
    w = float(asuint(color[c]) >> 24) / 255.f;
  } else if ((cb.flags & WIND_DEFORM_FLAG_COLOR_FLOAT4) != 0) {
    w = saturate(color[c + 3]);
  }
  const float amplitude = cb.row0.w;
  w *= amplitude;
  if (w <= 0.f) {
    return;
  }

  const uint pi = (cb.positionOffset + idx * cb.positionStride) / 4;
  const float3 p = float3(position[pi + 0], position[pi + 1], position[pi + 2]);

  const uint ni = (cb.normalOffset + idx * cb.normalStride) / 4;
  float3 n;
  if ((cb.flags & WIND_DEFORM_FLAG_OCTAHEDRAL_NORMALS) != 0) {
    n = decodeNormal(asuint(normal[ni]));
  } else {
    n = float3(normal[ni + 0], normal[ni + 1], normal[ni + 2]);
  }

  const float3 o = windDeformVertex(cb.row0, cb.row1, cb.row2, cb.direction, cb.ampHalf, cb.invHeight, cb.leafScale, w, p, n);
  position[pi + 0] = o.x;
  position[pi + 1] = o.y;
  position[pi + 2] = o.z;
}
