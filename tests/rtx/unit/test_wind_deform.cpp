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

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

#include "../../test_utils.h"
#include "../../../src/dxvk/shaders/rtx/utility/shader_types.h"
#include "../../../src/dxvk/shaders/rtx/pass/wind_deform_binding_indices.h"
#include "../../../src/dxvk/shaders/rtx/pass/instance_culling/point_instancer_culling_binding_indices.h"
#include "../../../public/include/remix/remix_c.h"

// Covers rtx.windDeform (remixapi_InstanceInfoWindEXT, REMIXAPI_WIND_MODEL_FO4_TREE): a C++ mirror of
// shaders/rtx/pass/wind_deform.comp.slang, fed with the struct fields a host derives from Fallout 4's constants
// (docs/RemixApi.md, "Instance wind (1.15)"), checked against the game's tree vertex shader as the CPU reference
// tools/foliage_wind/wind_ref.py (FO4-Remix) computes it. Vectors: wind_ref.tree_wind, seed 20261204.
// Also covers rtx.windDeform.instanceShear (REMIXAPI_WIND_MODEL_FO4_GRASS): a C++ mirror of the shear in
// shaders/rtx/pass/instance_culling/point_instancer_culling.comp.slang against wind_ref.grass_wind, on meshes whose
// weights (alpha^2 / 2) are exactly affine in the position, fed as FO4-Remix sends them (FoliageWind::MakeGrassWind,
// batched draw, render origin). Vectors: deploy gen_grass_vectors.py, seed 20261215.
namespace dxvk {
  Logger Logger::s_instance("test_wind_deform.log");

  namespace {
    constexpr float kPi = 3.14159265f;

    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    struct Vertex {
      float pos[3];
      float normal[3];
      float weight;
      float world[3];  // wind_ref.tree_wind: the deformed position in world space
    };

    struct Case {
      float world[3][4];  // object to world, rows; translation in column 3
      float wind[4];      // Wind: angle, -, previous time, current time
      float windParams[3];
      float treeParams[4];
      Vertex v[4];
    };

#include "wind_deform_vectors.inc"

    struct GrassVertex {
      float pos[3];   // mesh space, game units
      float cur[3];   // wind_ref.grass_wind: world position this frame
      float prev[3];  // wind_ref.grass_wind: world position with the previous timer
    };

    struct GrassCase {
      float angle;
      float time;
      float timePrev;
      float windParams[3];
      float c;              // alpha^2 / 2 = c + g.p for every vertex
      float g[3];
      float rows[3][3];     // the placement's rotation rows
      float instScale;      // TEXCOORD7.y
      float scaleAxes[3];
      float instPos[3];     // the placement in the grass block
      float block[3];       // the block's translation
      GrassVertex v[4];
    };

#include "grass_wind_vectors.inc"

    struct V3 { float x, y, z; };
    V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
    float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    V3 cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
    float length(V3 a) { return std::sqrt(dot(a, a)); }

    // wind_deform.comp.slang, one vertex (float4 color path).
    V3 deform(const WindDeformArgs& cb, V3 p, V3 n, float alpha) {
      float w = std::clamp(alpha, 0.f, 1.f) * cb.row0.w;
      if (w <= 0.f) {
        return p;
      }
      const float ampMin = cb.direction.w;
      const float ampHalf = cb.ampHalf;
      const float nl = length(n);
      if (nl > 1e-12f) {
        n = n * (1.f / nl);
        const float L = (std::sin(cb.row1.w + (n.x + n.y + n.z) * 3.f) * ampHalf + ampMin) * cb.leafScale * w;
        p = p + n * L;
      }
      const V3 r0 { cb.row0.x, cb.row0.y, cb.row0.z }, r1 { cb.row1.x, cb.row1.y, cb.row1.z },
               r2 { cb.row2.x, cb.row2.y, cb.row2.z };
      const V3 d { dot(r0, p), dot(r1, p), dot(r2, p) };
      const float h = (d.x + d.y + d.z) * cb.invHeight;
      const float s = std::sin(h * -1.5f + cb.row2.w);
      const float g = std::sin(s * kPi) * 0.3f + std::sin(s * 2.f * kPi) + 2.f;
      const float B = h * (g * ampHalf + ampMin) * (1.f / 3.f) * w;
      V3 dd = d + V3 { cb.direction.x, cb.direction.y, cb.direction.z } * B;
      const float dl = length(dd);
      if (dl > 1e-12f) {
        dd = dd * (length(d) / dl);
      }
      const V3 c0 = cross(r1, r2), c1 = cross(r2, r0), c2 = cross(r0, r1);
      const float det = dot(r0, c0);
      if (std::abs(det) < 1e-20f) {
        return p;
      }
      return (c0 * dd.x + c1 * dd.y + c2 * dd.z) * (1.f / det);
    }

    // What a host sends for one Fallout 4 tree (docs/RemixApi.md, "Instance wind (1.15)"): the phases in double,
    // wrapped to one turn. `swapXY`: the host's world swaps x and y relative to the game's, and `scale` is its world
    // unit per game unit (FO4-Remix does both): lengths in world space scale, the object-space leaf length does not.
    remixapi_InstanceInfoWindEXT fromGame(const Case& c, bool swapXY, float scale) {
      const double twoPi = 6.283185307179586;
      const double phase = double(c.world[0][3]) + c.world[1][3] + c.world[2][3];
      const double t = c.wind[3], k = double(c.treeParams[3]) * 20.0, speed = c.windParams[2];
      remixapi_InstanceInfoWindEXT w {};
      w.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT;
      w.bodySize = 64;
      w.revision = 1;
      w.model = REMIXAPI_WIND_MODEL_FO4_TREE;
      w.amplitude = 1.f;
      w.leafPhase = float(std::fmod(t * k * speed * 5.0 + phase, twoPi));
      w.bendPhase = float(std::fmod(phase + t * speed * k, twoPi));
      w.ampMin = c.windParams[0] * scale;
      w.ampHalf = (c.windParams[1] - c.windParams[0]) * 0.5f * scale;
      w.invHeight = 1.f / (c.treeParams[0] * scale);
      w.leafScale = c.treeParams[2] * 0.035f / scale;
      const float dx = std::cos(c.wind[0]), dy = std::sin(c.wind[0]);
      w.direction[0] = swapXY ? dy : dx;
      w.direction[1] = swapXY ? dx : dy;
      w.direction[2] = 0.f;
      return w;
    }

    // rtx_geometry_utils.cpp, dispatchWindDeform.
    WindDeformArgs toArgs(const remixapi_InstanceInfoWindEXT& w, const float (&m)[3][4], bool swapXY, float scale) {
      const int r0 = swapXY ? 1 : 0, r1 = swapXY ? 0 : 1;
      WindDeformArgs a {};
      a.row0.x = m[r0][0] * scale;
      a.row0.y = m[r0][1] * scale;
      a.row0.z = m[r0][2] * scale;
      a.row0.w = w.amplitude;
      a.row1.x = m[r1][0] * scale;
      a.row1.y = m[r1][1] * scale;
      a.row1.z = m[r1][2] * scale;
      a.row1.w = w.leafPhase;
      a.row2.x = m[2][0] * scale;
      a.row2.y = m[2][1] * scale;
      a.row2.z = m[2][2] * scale;
      a.row2.w = w.bendPhase;
      a.direction.x = w.direction[0];
      a.direction.y = w.direction[1];
      a.direction.z = w.direction[2];
      a.direction.w = w.ampMin;
      a.ampHalf = w.ampHalf;
      a.invHeight = w.invHeight;
      a.leafScale = w.leafScale;
      return a;
    }

    void testAgainstReference() {
      float worst = 0.f;
      for (int variant = 0; variant < 3; ++variant) {
        const bool swapXY = variant != 0;
        const float scale = variant == 2 ? 1.f / 70.f : 1.f;
        for (const Case& c : kCases) {
          const WindDeformArgs args = toArgs(fromGame(c, swapXY, scale), c.world, swapXY, scale);
          for (const Vertex& v : c.v) {
            const V3 o = deform(args, { v.pos[0], v.pos[1], v.pos[2] }, { v.normal[0], v.normal[1], v.normal[2] }, v.weight);
            for (int r = 0; r < 3; ++r) {
              // The object-space result placed with the game's own transform.
              const float world = c.world[r][0] * o.x + c.world[r][1] * o.y + c.world[r][2] * o.z + c.world[r][3];
              worst = std::max(worst, std::abs(world - v.world[r]));
            }
          }
        }
      }
      Logger::info(str::format("test_wind_deform: largest error against wind_ref ", worst, " units"));
      require(worst < 0.01f, "The wind deform must match the game's tree shader (wind_ref.py) within 0.01 units.");
    }

    void testRestPose() {
      const Case& c = kCases[0];
      remixapi_InstanceInfoWindEXT w = fromGame(c, false, 1.f);
      w.amplitude = 0.f;
      const WindDeformArgs args = toArgs(w, c.world, false, 1.f);
      const V3 p { 10.f, -20.f, 300.f };
      const V3 o = deform(args, p, { 0.f, 0.f, 1.f }, 1.f);
      require(o.x == p.x && o.y == p.y && o.z == p.z, "Amplitude 0 must leave the rest pose untouched.");
      const V3 o2 = deform(toArgs(fromGame(c, false, 1.f), c.world, false, 1.f), p, { 0.f, 0.f, 1.f }, 0.f);
      require(o2.x == p.x && o2.y == p.y && o2.z == p.z, "A vertex alpha of 0 must leave the vertex untouched.");
    }

    // A 3x4 row-major affine transform, as the shader's float4x4 rows 0 to 2.
    struct Affine {
      float m[3][4];
    };

    Affine mul(const Affine& a, const Affine& b) {
      Affine r {};
      for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
          r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + (j == 3 ? a.m[i][3] : 0.f);
        }
      }
      return r;
    }

    // point_instancer_culling.comp.slang, grassWindAmplitude.
    float grassWindAmplitude(const PointInstancerWind& wind, float time, float placementSum) {
      const float ph = (time - wind.phaseBias - placementSum * wind.phaseScale) * wind.speed;
      const float s = std::sin(ph);
      const float c = std::cos(ph);
      const float f = (std::sin(s * kPi) + std::sin(s * 2.f * kPi)) * 0.3f + std::cos(c * kPi) * 0.2f + 1.f;
      return f * wind.ampHalf + wind.ampMin;
    }

    // point_instancer_culling.comp.slang: the placement's transform, sheared when windFlags is set. The phase reads
    // the unsheared render position.
    Affine placementTransform(const Affine& objectToWorld, const Affine& instanceToObject, uint32_t windFlags,
                              const PointInstancerWind& wind, bool previous) {
      Affine full = mul(objectToWorld, instanceToObject);
      if (windFlags) {
        const float placementSum = full.m[0][3] + full.m[1][3];
        const float amp = grassWindAmplitude(wind, previous ? wind.timePrev : wind.time, placementSum);
        const float shear[4] = { wind.weight.y * amp, wind.weight.z * amp, wind.weight.w * amp, wind.weight.x * amp };
        const float dir[3] = { wind.direction.x, wind.direction.y, wind.direction.z };
        for (int r = 0; r < 3; ++r) {
          for (int k = 0; k < 4; ++k) {
            full.m[r][k] += dir[r] * shear[k];
          }
        }
      }
      return full;
    }

    // FO4-Remix's render space: the game's x and y swapped, times s = 1/70, minus the render origin. Meshes keep the
    // game's object axes and units, and the swap lives in the transforms.
    constexpr float kOutputScale = 1.f / 70.f;
    constexpr double kOrigin[3] = { 123.25, -456.5, 7.75 };

    V3 toRender(const float (&p)[3]) {
      return { float(p[1] * double(kOutputScale) - kOrigin[0]), float(p[0] * double(kOutputScale) - kOrigin[1]),
               float(p[2] * double(kOutputScale) - kOrigin[2]) };
    }

    // What FO4-Remix sends for one grass draw (FoliageWind::MakeGrassWind), read as the API and the dispatch do.
    PointInstancerWind grassWindFromGame(const GrassCase& c) {
      remixapi_InstanceInfoWindEXT api {};
      api.ampMin = c.windParams[0] * kOutputScale;
      api.ampHalf = (c.windParams[1] - c.windParams[0]) * 0.5f * kOutputScale;
      api.direction[0] = std::sin(c.angle);
      api.direction[1] = std::cos(c.angle);
      api.time = c.time;
      api.timePrev = c.timePrev;
      api.speed = c.windParams[2];
      api.weight[0] = c.c;
      api.weight[1] = c.g[0];
      api.weight[2] = c.g[1];
      api.weight[3] = c.g[2];
      api.phaseOffset = float((double(c.block[0]) + c.block[1]) / 128.0);
      api.gameScale = 1.f / kOutputScale;

      // rtx_remix_api.cpp, instanceShearWind.
      PointInstancerWind w {};
      w.weight = vec4(api.weight[0], api.weight[1], api.weight[2], api.weight[3]);
      w.direction = vec3(api.direction[0], api.direction[1], api.direction[2]);
      w.time = api.time;
      w.timePrev = api.timePrev;
      w.speed = api.speed;
      w.ampMin = api.ampMin;
      w.ampHalf = api.ampHalf;
      w.phaseBias = -api.phaseOffset;
      w.phaseScale = api.gameScale / 128.f;
      // rtx_point_instancer_system.cpp, dispatchCulling.
      w.phaseBias = float(double(w.phaseBias) + (kOrigin[0] + kOrigin[1]) * double(w.phaseScale));
      return w;
    }

    // The placement as FO4-Remix sends a batched draw: the draw's transform is the x/y swap P, the instance transform
    // P times the render placement (the game's rotation and scale, then swap and s; the block-plus-placement position
    // in render space).
    Affine grassInstanceToObject(const GrassCase& c) {
      Affine a {};
      for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
          a.m[r][k] = c.rows[r][k] * (1.f + c.instScale * c.scaleAxes[k]) * kOutputScale;
        }
      }
      const float game[3] = { c.block[0] + c.instPos[0], c.block[1] + c.instPos[1], c.block[2] + c.instPos[2] };
      const V3 t = toRender(game);
      a.m[0][3] = t.y;
      a.m[1][3] = t.x;
      a.m[2][3] = t.z;
      return a;
    }

    Affine swapXY() {
      Affine a {};
      a.m[0][1] = a.m[1][0] = a.m[2][2] = 1.f;
      return a;
    }

    V3 apply(const Affine& a, const float (&p)[3]) {
      return { a.m[0][0] * p[0] + a.m[0][1] * p[1] + a.m[0][2] * p[2] + a.m[0][3],
               a.m[1][0] * p[0] + a.m[1][1] * p[1] + a.m[1][2] * p[2] + a.m[1][3],
               a.m[2][0] * p[0] + a.m[2][1] * p[1] + a.m[2][2] * p[2] + a.m[2][3] };
    }

    void testGrassAgainstReference() {
      float worst = 0.f;
      float largestMotion = 0.f;
      for (const GrassCase& c : kGrassCases) {
        const PointInstancerWind wind = grassWindFromGame(c);
        const Affine instanceToObject = grassInstanceToObject(c);
        const Affine objectToWorld = swapXY();
        const Affine cur = placementTransform(objectToWorld, instanceToObject, 1u, wind, false);
        const Affine prev = placementTransform(objectToWorld, instanceToObject, 1u, wind, true);
        for (const GrassVertex& v : c.v) {
          const V3 a = apply(cur, v.pos), b = apply(prev, v.pos);
          const V3 ea = toRender(v.cur), eb = toRender(v.prev);
          worst = std::max({ worst, std::abs(a.x - ea.x), std::abs(a.y - ea.y), std::abs(a.z - ea.z),
                             std::abs(b.x - eb.x), std::abs(b.y - eb.y), std::abs(b.z - eb.z) });
          // The sway itself, so a test that passes because nothing moves would show.
          const V3 rest = apply(mul(objectToWorld, instanceToObject), v.pos);
          largestMotion = std::max({ largestMotion, std::abs(a.x - rest.x), std::abs(a.y - rest.y) });
        }
      }
      Logger::info(str::format("test_wind_deform: grass shear, largest error against wind_ref ", worst,
                               " units, largest lean ", largestMotion, " units"));
      require(largestMotion > 0.01f, "The grass vectors must lean the placements.");
      require(worst < 1e-4f, "The grass shear must match the game's grass shader (wind_ref.py) within 1e-4 units.");
    }

    void testGrassOff() {
      for (const GrassCase& c : kGrassCases) {
        const PointInstancerWind wind = grassWindFromGame(c);
        const Affine instanceToObject = grassInstanceToObject(c);
        const Affine objectToWorld = swapXY();
        const Affine plain = mul(objectToWorld, instanceToObject);
        const Affine off = placementTransform(objectToWorld, instanceToObject, 0u, wind, false);
        const Affine offPrev = placementTransform(objectToWorld, instanceToObject, 0u, wind, true);
        require(std::memcmp(&plain, &off, sizeof(Affine)) == 0 && std::memcmp(&plain, &offPrev, sizeof(Affine)) == 0,
                "windFlags 0 must give the unsheared transform bit for bit.");
      }
    }

    void testLayout() {
      static_assert(sizeof(WindDeformArgs) == 112, "The push constants are 112 bytes.");
      static_assert(offsetof(remixapi_InstanceInfoWindEXT, time) - offsetof(remixapi_InstanceInfoWindEXT, bodySize) == 64,
                    "The body of revision 1 is 64 bytes.");
      static_assert(sizeof(remixapi_InstanceInfoWindEXT) - offsetof(remixapi_InstanceInfoWindEXT, bodySize) == 104,
                    "The body of revision 2 is 104 bytes.");
      static_assert(offsetof(remixapi_InstanceInfoWindEXT, weight) - offsetof(remixapi_InstanceInfoWindEXT, bodySize) == 76 &&
                    offsetof(remixapi_InstanceInfoWindEXT, phaseOffset) - offsetof(remixapi_InstanceInfoWindEXT, bodySize) == 92 &&
                    offsetof(remixapi_InstanceInfoWindEXT, gameScale) - offsetof(remixapi_InstanceInfoWindEXT, bodySize) == 96,
                    "The revision 2 fields sit where docs/RemixApi.md says.");
      static_assert(REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT == 0x4E56100B, "The struct type value is fixed.");
      static_assert(REMIXAPI_WIND_MODEL_FO4_GRASS == 2u, "The grass model value is fixed.");
      static_assert(sizeof(PointInstancerWind) == 64, "The wind table entry matches the shader's layout.");
      static_assert(sizeof(PointInstancerCullingBatch) % 16 == 0, "The batch table entry matches the shader's layout.");
    }
  }
}

int main() {
  try {
    dxvk::testLayout();
    dxvk::testRestPose();
    dxvk::testAgainstReference();
    dxvk::testGrassOff();
    dxvk::testGrassAgainstReference();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
