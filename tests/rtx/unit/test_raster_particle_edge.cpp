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
// The raster particles' scene test helpers (raster_particles_edge.h): where the four depth taps of an output pixel are
// found in the jittered render targets, and how the visibility is steepened across a silhouette.

#include <cmath>
#include <cstdio>

#include "../../../src/dxvk/shaders/rtx/pass/particles/raster_particles_edge.h"

namespace {
  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  bool near(float a, float b) {
    return std::fabs(a - b) < 1e-5f;
  }

  void testRenderCoordinate() {
    // Without jitter at native resolution, an output pixel centre is the same render pixel centre.
    expect(near(rasterParticleRenderCoordinate(10.5f, 1920.0f, 1920.0f, 0.0f), 10.0f), "native, no jitter");
    // Half resolution: output pixels 20 and 21 (centres 20.5, 21.5) straddle render pixel 10's centre.
    expect(near(rasterParticleRenderCoordinate(21.0f, 1920.0f, 960.0f, 0.0f), 10.0f), "half resolution");
    // A scene point at unjittered render coordinate u is traced at u + jitter.
    expect(near(rasterParticleRenderCoordinate(10.5f, 1920.0f, 1920.0f, 0.25f), 10.25f), "positive jitter");
    expect(near(rasterParticleRenderCoordinate(10.5f, 1920.0f, 1920.0f, -0.5f), 9.5f), "negative jitter");
  }

  void testSharpenEdge() {
    // Taps that agree (inside a soft fade) leave the visibility as it is.
    expect(near(rasterParticleSharpenEdge(0.37f, 0.37f, 0.37f), 0.37f), "equal taps unchanged");
    // The middle of a silhouette stays in the middle, and the ends stay at the ends.
    expect(near(rasterParticleSharpenEdge(0.5f, 0.0f, 1.0f), 0.5f), "midpoint kept");
    expect(near(rasterParticleSharpenEdge(0.0f, 0.0f, 1.0f), 0.0f), "low end kept");
    expect(near(rasterParticleSharpenEdge(1.0f, 0.0f, 1.0f), 1.0f), "high end kept");
    // A quarter of the way from a hidden tap is hidden, three quarters visible.
    expect(near(rasterParticleSharpenEdge(0.25f, 0.0f, 1.0f), 0.0f), "quarter hidden");
    expect(near(rasterParticleSharpenEdge(0.75f, 0.0f, 1.0f), 1.0f), "three quarters visible");
    expect(near(rasterParticleSharpenEdge(0.375f, 0.0f, 1.0f), 0.25f), "twice as steep");
    // The result stays between the taps for a partial edge.
    const float v = rasterParticleSharpenEdge(0.45f, 0.2f, 0.6f);
    expect(v >= 0.2f && v <= 0.6f && near(v, 0.5f), "partial edge bounded");
    // Monotonic across the edge.
    float previous = -1.0f;
    bool monotonic = true;
    for (int i = 0; i <= 100; ++i) {
      const float r = rasterParticleSharpenEdge(float(i) / 100.0f, 0.0f, 1.0f);
      monotonic = monotonic && r >= previous;
      previous = r;
    }
    expect(monotonic, "monotonic");
  }
}

int main() {
  testRenderCoordinate();
  testSharpenEdge();
  if (g_failures == 0) {
    std::printf("test_raster_particle_edge: all passed\n");
    return 0;
  }
  std::printf("test_raster_particle_edge: %d failed\n", g_failures);
  return 1;
}
