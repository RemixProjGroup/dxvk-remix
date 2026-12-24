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

#include "rtx/pass/common_binding_indices.h"
#include "rtx/utility/shader_types.h"

// Per-dispatch constants. All batches of a frame live in one batch table and one transform buffer.
// A dispatch covers threads [firstThread, firstThread + threadCount) of the frame's thread list.
struct PointInstancerCullingConstants {
  vec3 cameraPosition;
  float cullingRadius;        // Maximum distance from camera before culling
  uint threadCount;           // Threads covered by this dispatch
  uint firstThread;           // First thread (global) of this dispatch
  float fadeStartRadius;      // Distance at which density starts reducing (0 = no fade)
  uint pad0;
};

// One PointInstancer batch (one RtInstance in one TLAS type).
struct PointInstancerCullingBatch {
  mat4 objectToWorld;         // Column-major object-to-world matrix for this instancer
  mat4 prevObjectToWorld;     // Column-major previous-frame object-to-world (for motion vectors)
  uint baseSurfaceIndex;      // surfaceIndexOfFirstInstance for instanceCustomIndex
  uint instanceCount;         // Number of input transforms
  uint customIndexFlags;      // Upper bits of instanceCustomIndex (material type, view model flag)
  uint instanceMask;          // 8-bit visibility mask for this instance
  uint sbtOffsetAndFlags;     // Packed: instanceShaderBindingTableRecordOffset:24 | flags:8
  uint blasRefLo;             // Lower 32 bits of BLAS device address
  uint blasRefHi;             // Upper 32 bits of BLAS device address
  uint instanceBufferOffset;  // Byte offset of first placeholder in the TLAS instance buffer
  uint firstThread;           // Global thread index of this batch's instance 0
  uint firstTransform;        // Index of this batch's instance 0 in the transform buffer
  uint writeSurfaceData;      // 0 for the SSS twin of a batch: the primary writes the shared surface/material slots
  uint cullable;              // 0: never distance-culled (host instancing with rtx.pointInstancer.cullHostInstancers off)
  uint windFlags;             // 1: the batch's entry in the wind table shears its placements (rtx.windDeform.instanceShear)
  uint flipMirrored;          // 1: a placement that mirrors the mesh flips its facing (USD PointInstancers)
  uint pad1;
  uint pad2;
};

// rtx.windDeform.instanceShear: the wind of one batch (remixapi_InstanceInfoWindEXT, REMIXAPI_WIND_MODEL_FO4_GRASS).
// The wind table has one entry per batch, at the batch's index. See docs/RemixApi.md, "Instance wind (1.15)".
struct PointInstancerWind {
  vec4 weight;                // c, gx, gy, gz: a vertex at p in mesh space moves by direction * amp * (c + g.p)
  vec3 direction;             // Unit wind direction in world space
  float time;                 // Wind timer of this frame, radians
  float timePrev;             // Wind timer of the previous frame
  float speed;
  float ampMin;               // World units
  float ampHalf;              // World units
  float phaseBias;            // (render origin x + y) * phaseScale - the host's phaseOffset
  float phaseScale;           // Game units per render unit / 128
  uint windPad0;
  uint windPad1;
};

#define POINT_INSTANCER_CULLING_BINDING_CONSTANTS         50
#define POINT_INSTANCER_CULLING_BINDING_TRANSFORMS_INPUT  51
#define POINT_INSTANCER_CULLING_BINDING_INSTANCE_BUFFER   52
#define POINT_INSTANCER_CULLING_BINDING_SURFACE_BUFFER    53
#define POINT_INSTANCER_CULLING_BINDING_MATERIAL_BUFFER   54
#define POINT_INSTANCER_CULLING_BINDING_BATCHES           55
#define POINT_INSTANCER_CULLING_BINDING_THREAD_BATCH      56
#define POINT_INSTANCER_CULLING_BINDING_WIND              57

#define POINT_INSTANCER_CULLING_MIN_BINDING  POINT_INSTANCER_CULLING_BINDING_CONSTANTS

#if POINT_INSTANCER_CULLING_MIN_BINDING <= COMMON_MAX_BINDING
#error "Increase the base index of point instancer culling bindings to avoid overlap with common bindings!"
#endif
