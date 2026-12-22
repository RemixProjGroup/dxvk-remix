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
// The CPU side of host particle batches (rtx_host_particles.h): the argument checks, the copy into world space and the
// back-to-front order of quads and batches. Also the secondary-rays-only instance rule (secondary_rays): which mode a
// flagged instance takes under which options, its mask, the 32-bit index rule and the PSR step cap.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_host_particles.h"

namespace {
  using namespace dxvk::host_particles;

  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  // A camera-facing quad of half size 1 at (x, y, z), with the given alpha.
  void addQuad(std::vector<remixapi_ParticleVertex>& v, float x, float y, float z, uint32_t alpha = 0xFF) {
    const float corners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    for (const auto& c : corners) {
      remixapi_ParticleVertex p = {};
      p.position[0] = x + c[0];
      p.position[1] = y + c[1];
      p.position[2] = z;
      p.texcoord[0] = 0.5f + 0.5f * c[0];
      p.texcoord[1] = 0.5f + 0.5f * c[1];
      p.color = (alpha << 24) | 0x808080u;
      v.push_back(p);
    }
  }

  remixapi_ParticleBatchInfo makeInfo(const std::vector<remixapi_ParticleVertex>& v) {
    remixapi_ParticleBatchInfo info = {};
    info.sType = REMIXAPI_STRUCT_TYPE_PARTICLE_BATCH_INFO;
    info.vertices = v.data();
    info.quadCount = uint32_t(v.size() / 4);
    return info;
  }

  void testChecks() {
    std::vector<remixapi_ParticleVertex> v;
    addQuad(v, 0, 0, 10);
    remixapi_ParticleBatchInfo info = makeInfo(v);
    expect(checkBatch(info), "a zero-initialized batch with vertices is accepted");

    remixapi_ParticleBatchInfo bad = info;
    bad.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    expect(!checkBatch(bad), "a wrong sType is rejected");
    bad = info;
    bad.vertices = nullptr;
    expect(!checkBatch(bad), "null vertices with quads are rejected");
    bad.quadCount = 0;
    expect(checkBatch(bad), "an empty batch without vertices is accepted");
    bad = info;
    bad.blendMode = 2;
    expect(!checkBatch(bad), "an unknown blend mode is rejected");
    bad = info;
    bad.flags = 0x20;
    expect(!checkBatch(bad), "an unknown flag is rejected");
    bad = info;
    bad.reserved1 = 1;
    expect(!checkBatch(bad), "a nonzero reserved field is rejected");
    bad = info;
    bad.emission[1] = -1.0f;
    expect(!checkBatch(bad), "a negative emission is rejected");
    bad = info;
    bad.softDistance = -1.0f;
    expect(!checkBatch(bad), "a negative soft distance is rejected");
    bad = info;
    bad.blendMode = REMIXAPI_PARTICLE_BLEND_ADDITIVE;
    bad.flags = kKnownFlags;
    expect(checkBatch(bad), "every known flag with additive blending is accepted");
  }

  void testCopy() {
    std::vector<remixapi_ParticleVertex> v;
    addQuad(v, 0, 0, 10);
    addQuad(v, 5, 0, 10, 0);
    addQuad(v, 0, 5, 10);
    remixapi_ParticleBatchInfo info = makeInfo(v);
    std::vector<Vertex> out;
    uint32_t skipped = 0;
    copyQuads(info, out, skipped);
    expect(out.size() == 8, "a quad whose corners all have alpha 0 is left out");
    expect(skipped == 0, "no quad is counted as skipped for alpha 0");
    expect(out[0].position[2] == 10.0f && out[4].position[1] == 4.0f, "a zero transform is the identity");
    expect(out[0].color == v[0].color && out[0].texcoord[0] == 0.0f, "colour and texture coordinates are copied");

    info.transform[0][0] = 2.0f;
    info.transform[1][1] = 1.0f;
    info.transform[2][2] = 1.0f;
    info.transform[2][3] = 100.0f;
    copyQuads(info, out, skipped);
    expect(out[1].position[0] == 2.0f && out[1].position[2] == 110.0f, "the transform's rows map batch space to world");

    v[8].position[0] = std::nanf("");
    info = makeInfo(v);
    copyQuads(info, out, skipped);
    expect(out.size() == 4 && skipped == 1, "a quad with a corner that is not finite is skipped and counted");
  }

  void testOrder() {
    std::vector<remixapi_ParticleVertex> v;
    addQuad(v, 0, 0, 5);
    addQuad(v, 0, 0, 20);
    addQuad(v, 0, 0, 10);
    addQuad(v, 3, 0, 10);
    remixapi_ParticleBatchInfo info = makeInfo(v);
    std::vector<Vertex> quads;
    uint32_t skipped = 0;
    copyQuads(info, quads, skipped);

    const float camera[3] = { 0, 0, 0 };
    const float forward[3] = { 0, 0, 1 };
    std::vector<uint32_t> order;
    std::vector<float> depths;
    const float mean = orderQuads(quads, camera, forward, false, order, depths);
    expect(order.size() == 4, "every quad is ordered");
    expect(order[0] == 1 && order[1] == 2 && order[2] == 3 && order[3] == 0, "quads are drawn farthest first, ties in order");
    expect(mean > 11.24f && mean < 11.26f, "the mean depth is the mean of the quad centres' depths");

    orderQuads(quads, camera, forward, true, order, depths);
    expect(order[0] == 0 && order[1] == 1 && order[2] == 2 && order[3] == 3, "keepOrder leaves the given order");

    const float back[3] = { 0, 0, -1 };
    orderQuads(quads, camera, back, false, order, depths);
    expect(order[0] == 0 && order[3] == 1, "a camera looking the other way reverses the order");

    const std::vector<uint32_t> batches = orderBatches({ 3.0f, 9.0f, 3.0f, 1.0f });
    expect(batches[0] == 1 && batches[1] == 0 && batches[2] == 2 && batches[3] == 3,
           "batches are drawn farthest first, ties in submission order");
  }
}

namespace {
  using namespace dxvk::secondary_rays;

  void testSecondaryRays() {
    static_assert(REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT == 0x4E56100D, "The struct type value is fixed.");
    static_assert(sizeof(remixapi_InstanceInfoRayVisibilityEXT) - offsetof(remixapi_InstanceInfoRayVisibilityEXT, bodySize) == 16,
                  "The body of revision 1 is 16 bytes.");
    static_assert(REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY == 1u, "The flag value is fixed.");

    const Options good;
    HiddenReason reason = HiddenReason::Count;
    expect(chooseMode(false, true, false, good, &reason) == Mode::AllRays && reason == HiddenReason::None,
           "an instance without the flag keeps every ray");
    Options bad = good;
    bad.billboardOrientationCorrection = false;
    expect(chooseMode(false, false, true, bad) == Mode::AllRays, "options never touch an instance without the flag");
    expect(chooseMode(true, true, false, good, &reason) == Mode::SecondaryOnly && reason == HiddenReason::None,
           "a flagged particle with the default options is secondary only");
    expect(chooseMode(true, false, false, good, &reason) == Mode::Hidden && reason == HiddenReason::NotUnordered,
           "a flagged instance outside the unordered resolve is hidden");
    expect(chooseMode(true, true, true, good, &reason) == Mode::Hidden && reason == HiddenReason::PlayerOrViewModel,
           "a flagged player or view model particle is hidden");
    expect(chooseMode(true, true, false, bad, &reason) == Mode::Hidden && reason == HiddenReason::OrientationCorrectionOff,
           "without billboard orientation correction PSR rays use the camera masks: hidden");
    bad = good;
    bad.billboardsOnPrimaryRays = true;
    expect(chooseMode(true, true, false, bad, &reason) == Mode::Hidden && reason == HiddenReason::BillboardsOnPrimaryRays,
           "with billboards on primary rays camera rays use the PSR masks: hidden");
    bad = good;
    bad.separateUnordered = false;
    expect(chooseMode(true, true, false, bad, &reason) == Mode::Hidden && reason == HiddenReason::SeparateUnorderedOff,
           "without separate unordered approximations there are no unordered masks: hidden");

    const uint32_t triangles = OBJECT_MASK_UNORDERED_ALL_BLENDED;  // billboards rejected: both halves
    const uint32_t billboards = OBJECT_MASK_UNORDERED_BLENDED_GEOMETRY;  // billboards accepted: geometry half only
    expect(applyMask(triangles, Mode::SecondaryOnly) == OBJECT_MASK_UNORDERED_BLENDED_INTERSECTION_PRIMITIVE,
           "triangles keep the bits PSR and indirect rays use, and lose the camera-ray bits");
    expect(applyMask(billboards, Mode::SecondaryOnly) == 0u,
           "with billboards the triangle instance ends at mask 0 (no triangle BLAS)");
    expect(applyMask(OBJECT_MASK_UNORDERED_ALL_EMISSIVE, Mode::SecondaryOnly) == OBJECT_MASK_UNORDERED_EMISSIVE_INTERSECTION_PRIMITIVE,
           "emissive particles lose their camera-ray bit too");
    expect(applyMask(triangles, Mode::Hidden) == 0u, "a hidden instance has mask 0");
    expect(applyMask(triangles, Mode::AllRays) == triangles, "an unflagged instance keeps its mask");

    expect(billboardIndicesReadable(true, false, 100000, false), "16-bit indices are always read");
    expect(!billboardIndicesReadable(false, true, 400, false), "32-bit indices stay rejected without the flag");
    expect(billboardIndicesReadable(false, true, 65536, true), "a flagged mesh of at most 65536 vertices reads 32-bit indices");
    expect(!billboardIndicesReadable(false, true, 65537, true), "more vertices than 16 bits can index are rejected");
    expect(!billboardIndicesReadable(false, false, 400, true), "no index buffer is rejected");

    expect(psrMaxSteps(128) == 128 && psrMaxSteps(32) == 32, "the PSR step cap passes 1 to 128 through");
    expect(psrMaxSteps(0) == 1 && psrMaxSteps(-5) == 1 && psrMaxSteps(1000) == 128, "the PSR step cap is clamped to 1 to 128");
  }
}

int main() {
  testChecks();
  testCopy();
  testOrder();
  testSecondaryRays();
  if (g_failures != 0) {
    std::printf("test_host_particles: %d failures\n", g_failures);
    return 1;
  }
  std::printf("test_host_particles: all passed\n");
  return 0;
}
