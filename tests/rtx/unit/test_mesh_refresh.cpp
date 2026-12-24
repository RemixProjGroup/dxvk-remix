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
// The decisions behind cheap per-frame geometry refreshes (rtx_mesh_refresh.h): which path a refreshed surface takes
// under rtx.hostImport.refreshGeometryInPlace, when rtx.rebuildParticleBlas rebuilds into the spare BLAS, and when
// rtx.refitMergedBucketsInPlace refits a dirty merged bucket's own BLAS.

#include <cstdint>
#include <cstdio>

#include "../../../src/dxvk/rtx_render/rtx_mesh_refresh.h"

namespace {
  using namespace dxvk::mesh_refresh;

  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  SurfaceInput particleRefresh() {
    SurfaceInput in;
    in.refresh = true;
    in.optionOn = true;
    in.vertexBytes = 64 * 4 * 256;
    in.indexBytes = 4 * 6 * 256;
    return in;
  }

  void testSurfacePath() {
    SurfaceInput in = particleRefresh();
    expect(chooseSurfacePath(in) == SurfacePath::Allocate, "the first refresh of a surface allocates its slot");

    in.haveSlot = true;
    in.slotVertexBytes = in.vertexBytes;
    in.slotIndexBytes = in.indexBytes;
    expect(chooseSurfacePath(in) == SurfacePath::InPlace, "a refresh with the slot's sizes is written in place");

    SurfaceInput grown = in;
    grown.vertexBytes *= 2;
    grown.indexBytes *= 2;
    expect(chooseSurfacePath(grown) == SurfacePath::Allocate, "a refresh with other sizes allocates a new slot");
    SurfaceInput otherIndices = in;
    otherIndices.indexBytes += 12;
    expect(chooseSurfacePath(otherIndices) == SurfacePath::Allocate, "an index size change alone allocates too");

    SurfaceInput off = in;
    off.optionOn = false;
    expect(chooseSurfacePath(off) == SurfacePath::Usual, "with the option off every refresh takes the usual path");
    SurfaceInput create = in;
    create.refresh = false;
    expect(chooseSurfacePath(create) == SurfacePath::Usual, "a plain create takes the usual path");
    SurfaceInput skinned = in;
    skinned.skinned = true;
    expect(chooseSurfacePath(skinned) == SurfacePath::Usual, "skinned surfaces keep their device-memory path");
    SurfaceInput deviceLocal = in;
    deviceLocal.deviceLocalStatic = true;
    expect(chooseSurfacePath(deviceLocal) == SurfacePath::Usual,
           "with device-local static meshes an indexed surface keeps the staged path");
    deviceLocal.indexBytes = 0;
    deviceLocal.slotIndexBytes = 0;
    expect(chooseSurfacePath(deviceLocal) == SurfacePath::InPlace,
           "an unindexed surface stays host-visible with device-local static meshes, so it can be written in place");
    SurfaceInput empty = in;
    empty.vertexBytes = 0;
    empty.slotVertexBytes = 0;
    expect(chooseSurfacePath(empty) == SurfacePath::Usual, "a surface without vertices takes the usual path");
  }

  void testParticleRebuild() {
    expect(rebuildInsteadOfRefit(true, true, true, false), "a particle refit becomes a rebuild");
    expect(!rebuildInsteadOfRefit(false, true, true, false), "not with the option off");
    expect(!rebuildInsteadOfRefit(true, false, true, false), "not for other geometry");
    expect(!rebuildInsteadOfRefit(true, true, false, false), "not when the BLAS is not updated this frame");
    expect(!rebuildInsteadOfRefit(true, true, true, true), "a build that is due anyway is not counted again");
  }

  void testSpare() {
    constexpr uint32_t kInvalid = UINT32_MAX;
    // With the previous TLAS: a spare last in frame N-1's TLAS takes the build at N+1, not at N.
    expect(!spareCanTakeBuild(true, 99, 100, 1, 4096, 4096, false), "the previous frame's TLAS still uses the spare");
    expect(spareCanTakeBuild(true, 99, 101, 1, 4096, 4096, false), "free once that TLAS is no longer traversed");
    expect(spareCanTakeBuild(true, 99, 100, 0, 4096, 4096, false), "without the previous TLAS it is free a frame earlier");
    expect(!spareCanTakeBuild(true, 100, 100, 0, 4096, 4096, false), "never the BLAS touched this frame");
    expect(spareCanTakeBuild(true, 90, 101, 1, 8192, 4096, false), "a larger spare fits");
    expect(!spareCanTakeBuild(true, 90, 101, 1, 2048, 4096, false), "a smaller spare does not");
    expect(!spareCanTakeBuild(true, 90, 101, 1, 4096, 4096, true), "a compacted spare has no room for a build");
    expect(!spareCanTakeBuild(false, 90, 101, 1, 4096, 4096, false), "no spare");
    expect(spareCanTakeBuild(true, kInvalid, 5, 1, 4096, 4096, false), "a BLAS never used is free");

    // Ping-pong: the geometry alternates between two BLASes, each built every other frame.
    uint32_t touched[2] = { 9, kInvalid };  // [0] = current (built at frame 9), [1] = spare
    int creations = 0;
    bool haveSpare = false;
    for (uint32_t frame = 10; frame < 40; ++frame) {
      if (haveSpare && spareCanTakeBuild(true, touched[1], frame, 1, 4096, 4096, false)) {
        const uint32_t t = touched[0];
        touched[0] = touched[1];
        touched[1] = t;
      } else {
        touched[1] = touched[0];
        haveSpare = true;
        ++creations;
      }
      expect(touched[1] + 1 == frame, "the spare is always the BLAS of the previous frame's TLAS");
      touched[0] = frame;
    }
    expect(creations == 1, "after the first rebuild no BLAS is created again");
  }

  BucketRefitInput refittableBucket() {
    BucketRefitInput in;
    in.optionOn = true;
    in.haveBlas = true;
    in.sameTopology = true;
    in.samePrimitiveCounts = true;
    in.updateCompatible = true;
    in.fits = true;
    return in;
  }

  void testBucketRefitInPlace() {
    expect(bucketCanRefitInPlace(refittableBucket()), "a bucket that kept its members refits its own BLAS");
    BucketRefitInput in = refittableBucket();
    in.optionOn = false;
    expect(!bucketCanRefitInPlace(in), "not with the option off");
    in = refittableBucket();
    in.haveBlas = false;
    expect(!bucketCanRefitInPlace(in), "not for a bucket without a BLAS of last frame");
    in = refittableBucket();
    in.touchedThisFrame = true;
    expect(!bucketCanRefitInPlace(in), "not into a BLAS another bucket took this frame (a split bucket)");
    in = refittableBucket();
    in.compacted = true;
    expect(!bucketCanRefitInPlace(in), "a compacted BLAS is never refit");
    in = refittableBucket();
    in.builtWithOmm = true;
    expect(!bucketCanRefitInPlace(in), "a BLAS built with opacity micromaps is never refit");
    in = refittableBucket();
    in.bucketHasOmm = true;
    expect(!bucketCanRefitInPlace(in), "a bucket that binds opacity micromaps is never refit");
    in = refittableBucket();
    in.sameTopology = false;
    expect(!bucketCanRefitInPlace(in), "a bucket whose members changed is rebuilt");
    in = refittableBucket();
    in.samePrimitiveCounts = false;
    expect(!bucketCanRefitInPlace(in), "a bucket whose triangle counts changed is rebuilt");
    in = refittableBucket();
    in.updateCompatible = false;
    expect(!bucketCanRefitInPlace(in), "a BLAS built without refit support (a static cluster) is rebuilt");
    in = refittableBucket();
    in.fits = false;
    expect(!bucketCanRefitInPlace(in), "a BLAS too small for the build is not used");

    // rtx.maxBlasRefitsBeforeRebuild: the refit that is due for a rebuild goes to the pool instead.
    in = refittableBucket();
    in.maxRefits = 30;
    in.refitCount = 29;
    expect(bucketCanRefitInPlace(in), "below the refit limit the bucket refits in place");
    in.refitCount = 30;
    expect(!bucketCanRefitInPlace(in), "at the refit limit the bucket is rebuilt into another BLAS");
    in.maxRefits = 0;
    in.refitCount = 100000;
    expect(bucketCanRefitInPlace(in), "without a refit limit it keeps refitting");

    // Small skinned geometry posed every other frame: the bucket is dirty on even frames only. With the limit of 30
    // it refits 30 times, then is rebuilt, on every 31st dirty frame.
    uint32_t refitCount = 0;
    int rebuilds = 0;
    int refits = 0;
    for (uint32_t frame = 0; frame < 300; frame += 2) {
      BucketRefitInput step = refittableBucket();
      step.maxRefits = 30;
      step.refitCount = refitCount;
      if (bucketCanRefitInPlace(step)) {
        ++refitCount;
        ++refits;
      } else {
        refitCount = 0;
        ++rebuilds;
      }
    }
    expect(refits + rebuilds == 150, "every dirty frame either refits or rebuilds");
    expect(rebuilds == 4, "150 dirty frames with a limit of 30 rebuild 4 times");
  }
}

int main() {
  testSurfacePath();
  testParticleRebuild();
  testSpare();
  testBucketRefitInPlace();
  if (g_failures != 0) {
    std::printf("test_mesh_refresh: %d failures\n", g_failures);
    return 1;
  }
  std::printf("test_mesh_refresh: all passed\n");
  return 0;
}
