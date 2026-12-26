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

#include "../utility/cpu_gpu_compat.h"

// Shared smooth normals implementation — compiles as both C++ and Slang/HLSL.

#ifdef __cplusplus
namespace dxvk {

#define RWIntBuffer     int32_t*
#define ConstBuffer(T)  const T&

#else // GPU (Slang/HLSL)

#define RWIntBuffer      RWStructuredBuffer<int>
// Use plain struct (not ConstantBuffer<T>) so callers can pass push constants
// or regular constant buffers alike — Slang handles the implicit conversion.
#define ConstBuffer(T)  T

#endif

// Generated normals, per vertex:
// - Each triangle adds its unit face normal, times its angle at the corner with cb.angleWeighted (angle weighting), so
//   a vertex's normal does not depend on how a flat area around it is split into triangles.
// - Vertices at one position are welded: positions are compared bit for bit.
// - Crease: a vertex takes only the faces at its position whose normal lies within the crease angle of the vertex's
//   own faces (the triangles that index it), so a box's corners stay hard while a terrain grid and its duplicated
//   seam vertices smooth. A vertex shared by index across a hard edge still has one normal, the mean of its faces.
//   A crease cosine below -1 (an angle of 180 or more) turns the test off: every face at the position counts.
// - Upright faces, with cb.uprightAxis: where upright faces and others share a vertex by index and lie further apart
//   than the crease angle, the vertex takes the others alone. The strips that hang down at the edges of terrain tiles
//   use the tile's own vertices, and their mean with the ground would tilt the normals along every tile edge.
// With no angle weighting and a crease of 180, as outside world-space capture, the result is the plain sum of unit face
// normals per position.
//
// Scratch layout (ints): cb.hashTableSize entries of SMOOTH_NORMALS_ENTRY_INTS, then 3 per vertex for its own faces,
// then with cb.uprightAxis 3 more per vertex for its own upright faces, which the first sum then leaves out.
// An entry holds a position tag, the number of faces added, an overflow sum, and up to SMOOTH_NORMALS_FACES weighted
// face normals. Faces past that are summed in the overflow, which counts as one face for the crease test.

// Fixed-point scale. A face adds at most pi times the scale per component, so a position takes about 68 000 faces
// before an int32 overflows. The angular precision is about 0.006 degrees.
static const float FIXED_POINT_SCALE = 10000.0f;

static const uint SMOOTH_NORMALS_FACES = 8u;
static const uint SMOOTH_NORMALS_ENTRY_INTS = 5u + 3u * SMOOTH_NORMALS_FACES;

// Max linear-probe distance before giving up.  With a load factor below 0.5 the expected probe length is under 2;
// 128 is extremely generous.
static const uint MAX_PROBES = 128u;

// A face counts as upright when the cosine between its normal and the up axis is below this, within 3 degrees.
static const float SMOOTH_NORMALS_UPRIGHT_COS = 0.05f;

#ifdef __cplusplus
// Host: the crease cosine for an angle in degrees. 180 or more turns the crease test off (-2), so every face at a
// position counts, exactly as without a crease.
inline float smoothNormalsCreaseCos(float degrees)
{
  if (!(degrees < 180.0f)) return -2.0f;
  return std::cos(max(degrees, 0.0f) * 3.14159265358979f / 180.0f);
}
#endif

// ---------------------------------------------------------------------------
// Helper functions
// ---------------------------------------------------------------------------

// Load a vertex position from the position buffer.
float3 smoothNormalsLoadPosition(uint vertexIndex,
                                 ReadBuffer(float) positionData,
                                 ConstBuffer(SmoothNormalsArgs) cb)
{
  uint baseOffset = cb.positionOffset / 4 + vertexIndex * (cb.positionStride / 4);
  return float3(
    positionData[baseOffset + 0],
    positionData[baseOffset + 1],
    positionData[baseOffset + 2]
  );
}

// Load an index from the index buffer.
uint smoothNormalsLoadIndex(uint idx,
                            ReadBuffer(uint) srcIndex,
                            ConstBuffer(SmoothNormalsArgs) cb)
{
  if (cb.useShortIndices != 0) {
    uint wordIndex = idx / 2;
    uint wordOffset = idx % 2;
    uint packed = srcIndex[cb.indexOffset / 4 + wordIndex];
    return (packed >> (wordOffset * 16)) & 0xFFFF;
  } else {
    return srcIndex[cb.indexOffset / 4 + idx];
  }
}

// The bits a position component is welded by: its float bits with -0.0 flushed to +0.0, so that vertices at the same
// spatial position always produce identical bit patterns.
uint weldBits(float v)
{
  if (v == 0.0f) return 0u;
  return asuint(v);
}

// Compute the hash-table slot index from a position.
uint hashPositionSlot(float3 pos, ConstBuffer(SmoothNormalsArgs) cb)
{
  uint hx = weldBits(pos.x);
  uint hy = weldBits(pos.y);
  uint hz = weldBits(pos.z);
  uint h = (hx * 73856093u) ^ (hy * 19349663u) ^ (hz * 83492791u);
  return h & (cb.hashTableSize - 1);
}

// Compute a 32-bit position tag for collision detection.
// Uses different primes from the slot hash. Guaranteed non-zero (0 = empty).
uint computePositionTag(float3 pos)
{
  uint hx = weldBits(pos.x);
  uint hy = weldBits(pos.y);
  uint hz = weldBits(pos.z);
  uint h = hx ^ (hy * 2654435761u) ^ (hz * 2246822519u);
  return (h == 0u) ? 1u : h;
}

// The angle at corner a of a triangle, between its edges to b and c.
float smoothNormalsCornerAngle(float3 a, float3 b, float3 c)
{
  float3 u = b - a;
  float3 v = c - a;
  float lengths = length(u) * length(v);
  if (!(lengths > 0.0f)) return 0.0f;
  return acos(max(-1.0f, min(1.0f, dot(u, v) / lengths)));
}

float3 smoothNormalsReadSum(
#ifdef __cplusplus
                            const int32_t* data,
#else
                            RWIntBuffer data,
#endif
                            uint base)
{
  return float3(float(data[base + 0]), float(data[base + 1]), float(data[base + 2]));
}

// ---------------------------------------------------------------------------
// Accumulation: a corner's weighted face normal goes into its position's entry and into its vertex's own sum.
// The GPU uses atomics, the CPU direct writes.
// ---------------------------------------------------------------------------

#ifdef __cplusplus
// CPU path: single-threaded, no atomics needed
void accumulateCorner(uint vertexIndex, uint ownOffset, float3 pos, float3 weighted, RWIntBuffer data, ConstBuffer(SmoothNormalsArgs) cb)
{
  int ix = int(weighted.x * FIXED_POINT_SCALE);
  int iy = int(weighted.y * FIXED_POINT_SCALE);
  int iz = int(weighted.z * FIXED_POINT_SCALE);

  uint own = ownOffset + vertexIndex * 3;
  data[own + 0] += ix;
  data[own + 1] += iy;
  data[own + 2] += iz;

  uint tag  = computePositionTag(pos);
  uint slot = hashPositionSlot(pos, cb);
  uint probes = min(MAX_PROBES, cb.hashTableSize);
  for (uint p = 0; p < probes; p++) {
    uint base = ((slot + p) & (cb.hashTableSize - 1)) * SMOOTH_NORMALS_ENTRY_INTS;
    if (data[base + 0] == 0) {
      data[base + 0] = int32_t(tag);
    }
    if (uint32_t(data[base + 0]) != tag) {
      continue;
    }
    uint count = uint(data[base + 1]);
    data[base + 1] += 1;
    if (count >= SMOOTH_NORMALS_FACES && ownOffset != cb.ownOffset) {
      return; // an upright face past the list would tilt the overflow sum, which counts as one face
    }
    uint target = count < SMOOTH_NORMALS_FACES ? base + 5 + count * 3 : base + 2;
    data[target + 0] += ix;
    data[target + 1] += iy;
    data[target + 2] += iz;
    return;
  }
}

#else // GPU

void accumulateCorner(uint vertexIndex, uint ownOffset, float3 pos, float3 weighted, RWIntBuffer data, ConstBuffer(SmoothNormalsArgs) cb)
{
  int ix = int(weighted.x * FIXED_POINT_SCALE);
  int iy = int(weighted.y * FIXED_POINT_SCALE);
  int iz = int(weighted.z * FIXED_POINT_SCALE);

  uint own = ownOffset + vertexIndex * 3;
  InterlockedAdd(data[own + 0], ix);
  InterlockedAdd(data[own + 1], iy);
  InterlockedAdd(data[own + 2], iz);

  uint tag  = computePositionTag(pos);
  uint slot = hashPositionSlot(pos, cb);
  uint probes = min(MAX_PROBES, cb.hashTableSize);
  for (uint p = 0; p < probes; p++) {
    uint base = ((slot + p) & (cb.hashTableSize - 1)) * SMOOTH_NORMALS_ENTRY_INTS;

    int oldTag;
    InterlockedCompareExchange(data[base + 0], 0, int(tag), oldTag);
    if (oldTag != 0 && uint(oldTag) != tag) {
      continue;
    }
    // Each face gets its own place in the list; those past it share the overflow sum.
    int count;
    InterlockedAdd(data[base + 1], 1, count);
    if (uint(count) < SMOOTH_NORMALS_FACES) {
      uint target = base + 5 + uint(count) * 3;
      data[target + 0] = ix;
      data[target + 1] = iy;
      data[target + 2] = iz;
    } else if (ownOffset == cb.ownOffset) { // an upright face past the list would tilt the sum
      InterlockedAdd(data[base + 2], ix);
      InterlockedAdd(data[base + 3], iy);
      InterlockedAdd(data[base + 4], iz);
    }
    return;
  }
}

#endif

// ---------------------------------------------------------------------------
// Lookup: the faces at a vertex's position within the crease angle of its own faces' normal.
// ---------------------------------------------------------------------------

float3 lookupSmoothedNormal(float3 pos, float3 own,
#ifdef __cplusplus
                            const int32_t* data,
#else
                            RWIntBuffer data,
#endif
                            ConstBuffer(SmoothNormalsArgs) cb)
{
  uint probes = min(MAX_PROBES, cb.hashTableSize);
  uint tag  = computePositionTag(pos);
  uint slot = hashPositionSlot(pos, cb);

  for (uint p = 0; p < probes; p++) {
    uint base = ((slot + p) & (cb.hashTableSize - 1)) * SMOOTH_NORMALS_ENTRY_INTS;
    int storedTag = data[base + 0];
    if (storedTag == 0) {
      break; // empty slot — not found
    }
    if (uint(storedTag) != tag) {
      continue;
    }
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    uint count = min(uint(data[base + 1]), SMOOTH_NORMALS_FACES);
    for (uint f = 0; f <= count; f++) {
      // The faces in the list, then the overflow sum.
      float3 face = f < count ? smoothNormalsReadSum(data, base + 5 + f * 3) : smoothNormalsReadSum(data, base + 2);
      float faceLength = length(face);
      if (cb.creaseCos < -1.0f || (faceLength > 0.0f && dot(face, own) >= cb.creaseCos * faceLength)) {
        sum += face;
      }
    }
    return sum;
  }
  return float3(0.0f, 0.0f, 0.0f);
}

// ---------------------------------------------------------------------------
// Phase 1: Per-triangle accumulation
// ---------------------------------------------------------------------------

void smoothNormalsAccumulate(uint triIdx,
                             ReadBuffer(float) positionData,
                             ReadBuffer(uint) srcIndex,
                             RWIntBuffer data,
                             ConstBuffer(SmoothNormalsArgs) cb)
{
  uint i0 = smoothNormalsLoadIndex(triIdx * 3 + 0, srcIndex, cb);
  uint i1 = smoothNormalsLoadIndex(triIdx * 3 + 1, srcIndex, cb);
  uint i2 = smoothNormalsLoadIndex(triIdx * 3 + 2, srcIndex, cb);
  if (i0 >= cb.numVertices || i1 >= cb.numVertices || i2 >= cb.numVertices) return;

  float3 p0 = smoothNormalsLoadPosition(i0, positionData, cb);
  float3 p1 = smoothNormalsLoadPosition(i1, positionData, cb);
  float3 p2 = smoothNormalsLoadPosition(i2, positionData, cb);

  float3 faceNormal = cross(p1 - p0, p2 - p0);

  // A degenerate triangle adds nothing. Neither does one with a NaN position, such as a vertex a world-space capture
  // marks as hidden (kHiddenVertexMarker), whose NaN normal would spread into the triangle's real vertices.
  float faceLen = length(faceNormal);
  if (!(faceLen > 1e-20f)) return;
  faceNormal /= faceLen;

  uint ownOffset = cb.ownOffset;
  if (cb.uprightAxis != 0) {
    float along = cb.uprightAxis == 1 ? faceNormal.x : cb.uprightAxis == 2 ? faceNormal.y : faceNormal.z;
    if (abs(along) < SMOOTH_NORMALS_UPRIGHT_COS) {
      ownOffset = cb.uprightOffset;
    }
  }

  if (cb.angleWeighted != 0) {
    accumulateCorner(i0, ownOffset, p0, faceNormal * smoothNormalsCornerAngle(p0, p1, p2), data, cb);
    accumulateCorner(i1, ownOffset, p1, faceNormal * smoothNormalsCornerAngle(p1, p2, p0), data, cb);
    accumulateCorner(i2, ownOffset, p2, faceNormal * smoothNormalsCornerAngle(p2, p0, p1), data, cb);
  } else {
    accumulateCorner(i0, ownOffset, p0, faceNormal, data, cb);
    accumulateCorner(i1, ownOffset, p1, faceNormal, data, cb);
    accumulateCorner(i2, ownOffset, p2, faceNormal, data, cb);
  }
}

// ---------------------------------------------------------------------------
// Phase 2: Per-vertex scatter, normalize, and encode
// ---------------------------------------------------------------------------

// The generated normal of one vertex, unit length; up (0, 1, 0) for a vertex no triangle reaches.
float3 smoothNormalsResolve(uint vertIdx,
                            ReadBuffer(float) positionData,
#ifdef __cplusplus
                            const int32_t* data,
#else
                            RWIntBuffer data,
#endif
                            ConstBuffer(SmoothNormalsArgs) cb)
{
  float3 pos = smoothNormalsLoadPosition(vertIdx, positionData, cb);
  // Without a crease every face at the position counts, whatever the vertex's own faces are.
  if (cb.creaseCos < -1.0f) {
    float3 all = lookupSmoothedNormal(pos, float3(0.0f, 0.0f, 0.0f), data, cb);
    float allLength = length(all);
    return allLength > 1e-7f ? all / allLength : float3(0.0f, 1.0f, 0.0f); // Default up normal for degenerate cases
  }
  float3 own = smoothNormalsReadSum(data, cb.ownOffset + vertIdx * 3);
  if (cb.uprightAxis != 0) {
    float3 upright = smoothNormalsReadSum(data, cb.uprightOffset + vertIdx * 3);
    // Within the crease angle the edge between them is soft, and the vertex keeps all its faces.
    if (!(length(own) > 1e-7f) || dot(own, upright) >= cb.creaseCos * length(own) * length(upright)) {
      own += upright;
    }
  }
  float ownLength = length(own);
  if (!(ownLength > 1e-7f)) {
    return float3(0.0f, 1.0f, 0.0f); // Default up normal for degenerate cases
  }
  own /= ownLength;
  float3 n = lookupSmoothedNormal(pos, own, data, cb);
  float len = length(n);
  return len > 1e-7f ? n / len : own;
}

void smoothNormalsScatter(uint vertIdx,
                          ReadBuffer(float) positionData,
                          WriteBuffer(float) normalData,
#ifdef __cplusplus
                          const int32_t* data,
#else
                          RWIntBuffer data,
#endif
                          ConstBuffer(SmoothNormalsArgs) cb)
{
  float3 n = smoothNormalsResolve(vertIdx, positionData, data, cb);

  // Always output octahedral-encoded normals (single uint32 stored as float).
  // This is more efficient than 3-float normals and matches what the surface
  // interaction shader expects when normalsEncoded is set.
  uint normalBase = cb.normalOffset / 4 + vertIdx * (cb.normalStride / 4);
  uint encoded = encodeNormal(n);
  normalData[normalBase] = asfloat(encoded);
}

#ifdef __cplusplus
#undef RWIntBuffer
#undef ConstBuffer
} // namespace dxvk
#endif

#include "../utility/cpu_gpu_compat_undef.h"
