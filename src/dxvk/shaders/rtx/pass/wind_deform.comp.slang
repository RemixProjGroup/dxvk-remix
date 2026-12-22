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

static const float kPi = 3.14159265f;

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
  float3 p = float3(position[pi + 0], position[pi + 1], position[pi + 2]);

  const uint ni = (cb.normalOffset + idx * cb.normalStride) / 4;
  float3 n;
  if ((cb.flags & WIND_DEFORM_FLAG_OCTAHEDRAL_NORMALS) != 0) {
    n = decodeNormal(asuint(normal[ni]));
  } else {
    n = float3(normal[ni + 0], normal[ni + 1], normal[ni + 2]);
  }

  const float ampMin = cb.direction.w;
  const float ampHalf = cb.ampHalf;

  // 1. Leaf flutter along the normal.
  const float nl = length(n);
  if (nl > 1e-12f) {
    n /= nl;
    const float L = (sin(cb.row1.w + (n.x + n.y + n.z) * 3.f) * ampHalf + ampMin) * cb.leafScale * w;
    p += n * L;
  }

  // 2. Bend of the whole shape away from its origin, in world orientation, length-preserving.
  const float3x3 M = float3x3(cb.row0.xyz, cb.row1.xyz, cb.row2.xyz);
  const float3 d = mul(M, p);
  const float h = (d.x + d.y + d.z) * cb.invHeight;
  const float s = sin(h * -1.5f + cb.row2.w);
  const float g = sin(s * kPi) * 0.3f + sin(s * 2.f * kPi) + 2.f;
  const float B = h * (g * ampHalf + ampMin) * (1.f / 3.f) * w;
  float3 dd = d + cb.direction.xyz * B;
  const float dl = length(dd);
  if (dl > 1e-12f) {
    dd *= length(d) / dl;
  }

  // Back to object space: M^-1 by cofactors.
  const float3 r0 = cb.row0.xyz, r1 = cb.row1.xyz, r2 = cb.row2.xyz;
  const float3 c0 = cross(r1, r2), c1 = cross(r2, r0), c2 = cross(r0, r1);
  const float det = dot(r0, c0);
  if (abs(det) < 1e-20f) {
    return;
  }
  // The columns of M^-1 are c0, c1, c2 over det.
  const float3 o = (c0 * dd.x + c1 * dd.y + c2 * dd.z) / det;

  position[pi + 0] = o.x;
  position[pi + 1] = o.y;
  position[pi + 2] = o.z;
}
