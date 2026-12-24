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
#include "wind_deform_binding_indices.h"
#include "rtx/utility/cpu_gpu_compat.h"
#include "rtx/pass/wind_deform_common.slangh"

// rtx.wind.batchedDeform: the wind of every instance queued this frame, in one dispatch. A job is one instance; the
// workgroups from its firstGroup on hold its vertices. The rest pose is read where it lies (the mesh's own buffer,
// which never changes), so nothing is copied per frame; normals and colors are read from the instance's current
// buffer, which holds them since its build. With WIND_DEFORM_PREVIOUS_COPY the instance keeps its two buffers: the
// current positions move to the previous buffer before the new pose is written, so motion vectors follow without a
// buffer swap. Written and read through buffer device addresses, so no buffer is bound per instance.

layout(binding = WIND_DEFORM_BATCH_BINDING_JOBS)
StructuredBuffer<WindDeformJob> jobs;

layout(push_constant)
ConstantBuffer<WindDeformBatchArgs> cb;

float3 loadPosition(uint64_t address)
{
  float* v = (float*)address;
  return float3(v[0], v[1], v[2]);
}

void storePosition(uint64_t address, float3 p)
{
  float* v = (float*)address;
  v[0] = p.x;
  v[1] = p.y;
  v[2] = p.z;
}

[shader("compute")]
[numthreads(WIND_DEFORM_BATCH_GROUP_SIZE, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID)
{
  const uint group = groupId.y * cb.groupsPerRow + groupId.x;
  if (cb.jobCount == 0 || group >= cb.totalGroups) {
    return;
  }
  // The job whose groups hold this one: the last with firstGroup <= group (firstGroup rises with the job index).
  uint lo = 0;
  uint hi = cb.jobCount - 1;
  while (lo < hi) {
    const uint mid = (lo + hi + 1) / 2;
    if (jobs[mid].firstGroup <= group) {
      lo = mid;
    } else {
      hi = mid - 1;
    }
  }
  const WindDeformJob job = jobs[lo];
  const uint idx = (group - job.firstGroup) * WIND_DEFORM_BATCH_GROUP_SIZE + threadId.x;
  if (idx >= job.args.numVertices) {
    return;
  }

  const uint64_t positionAddress = job.positionAddress + uint64_t(idx) * job.args.positionStride;
  const float3 p = loadPosition(job.restAddress + uint64_t(idx) * job.restStride);
  if (job.previousMode == WIND_DEFORM_PREVIOUS_COPY) {
    storePosition(job.previousAddress + uint64_t(idx) * job.args.positionStride, loadPosition(positionAddress));
  }

  // The weight: the vertex color's alpha (as wind_deform.comp.slang).
  const uint64_t colorAddress = job.colorAddress + uint64_t(idx) * job.args.colorStride;
  float w = 0.f;
  if ((job.args.flags & WIND_DEFORM_FLAG_COLOR_UNORM8) != 0) {
    w = float(((uint*)colorAddress)[0] >> 24) / 255.f;
  } else if ((job.args.flags & WIND_DEFORM_FLAG_COLOR_FLOAT4) != 0) {
    w = saturate(((float*)colorAddress)[3]);
  }
  w *= job.args.row0.w;

  const uint64_t normalAddress = job.normalAddress + uint64_t(idx) * job.args.normalStride;
  float3 n;
  if ((job.args.flags & WIND_DEFORM_FLAG_OCTAHEDRAL_NORMALS) != 0) {
    n = decodeNormal(((uint*)normalAddress)[0]);
  } else {
    n = loadPosition(normalAddress);
  }

  // Every vertex is written, also one the wind leaves at rest: the buffer holds last frame's pose.
  const float3 o = windDeformVertex(job.args.row0, job.args.row1, job.args.row2, job.args.direction, job.args.ampHalf,
                                    job.args.invHeight, job.args.leafScale, w, p, n);
  storePosition(positionAddress, o);
  if (job.previousMode == WIND_DEFORM_PREVIOUS_RESET) {
    storePosition(job.previousAddress + uint64_t(idx) * job.args.positionStride, o);
  }
}
