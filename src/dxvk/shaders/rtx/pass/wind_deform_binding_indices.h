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
#pragma once

#include "rtx/utility/shader_types.h"

// rtx.windDeform (wind_deform.comp.slang): moves an interleaved vertex buffer's positions in place with a wind model.
#define WIND_DEFORM_BINDING_POSITION_RW 0
#define WIND_DEFORM_BINDING_NORMAL_RO   1
#define WIND_DEFORM_BINDING_COLOR_RO    2

// flags
#define WIND_DEFORM_FLAG_OCTAHEDRAL_NORMALS 0x1u
#define WIND_DEFORM_FLAG_COLOR_UNORM8       0x2u  // B8G8R8A8 / R8G8B8A8: alpha in the top byte
#define WIND_DEFORM_FLAG_COLOR_FLOAT4       0x4u  // R32G32B32A32: alpha in the 4th float

// Push constants, 112 bytes. remixapi_InstanceInfoWindEXT, REMIXAPI_WIND_MODEL_FO4_TREE.
struct WindDeformArgs {
  // The linear part of the object-to-world transform, by rows. w: amplitude, leafPhase, bendPhase.
  float4 row0;
  float4 row1;
  float4 row2;
  // xyz: the unit wind direction in world space. w: ampMin.
  float4 direction;
  float ampHalf;
  float invHeight;
  float leafScale;
  uint numVertices;

  uint positionOffset;
  uint positionStride;
  uint normalOffset;
  uint normalStride;

  uint colorOffset;
  uint colorStride;
  uint flags;
  uint pad0;
};

// rtx.wind.batchedDeform (wind_deform_batched.comp.slang): every wind instance of a frame in one dispatch. Each job
// is one instance; its vertices take workgroups firstGroup onward. The positions are read and written through buffer
// device addresses, so no buffer is bound per instance and no copy of the rest pose is made per frame.
#define WIND_DEFORM_BATCH_BINDING_JOBS 0
#define WIND_DEFORM_BATCH_GROUP_SIZE   64

// WindDeformJob::previousMode: what happens to the instance's previous positions.
#define WIND_DEFORM_PREVIOUS_KEEP  0u  // not written (they already hold the last pose, or there are none)
#define WIND_DEFORM_PREVIOUS_COPY  1u  // the current positions become the previous ones, then the new pose is written
#define WIND_DEFORM_PREVIOUS_RESET 2u  // the new pose is written to both: no motion (the instance was not drawn last frame)

// One instance, 176 bytes (scalar layout). The addresses point at vertex 0; args' offsets are not used.
struct WindDeformJob {
  WindDeformArgs args;
  uint64_t restAddress;      // the rest pose: the mesh's own positions, or positionAddress (in place)
  uint64_t positionAddress;  // the current positions, written
  uint64_t previousAddress;  // the previous positions (stride args.positionStride), or 0
  uint64_t normalAddress;
  uint64_t colorAddress;
  uint restStride;
  uint firstGroup;
  uint previousMode;
  uint pad0;
  uint pad1;
  uint pad2;
};

// Push constants.
// Push constants. The workgroups go in rows of groupsPerRow (a dispatch's x count is limited): group = y * groupsPerRow + x.
struct WindDeformBatchArgs {
  uint jobCount;
  uint totalGroups;
  uint groupsPerRow;
  uint pad0;
};
