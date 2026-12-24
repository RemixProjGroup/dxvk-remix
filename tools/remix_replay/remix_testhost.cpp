// remix_testhost: a tiny Remix API host for verifying the recorder and replayer.
// Draws a textured ground, cubes (per-frame, GPU-instanced and retained), a sphere
// and a distant light under an orbiting camera, for a fixed number of frames.
//
//   remix_testhost --runtime <dir> [--frames N] [--d3d11] [--show] [--origin-shift [--camera-events] [--instanced]]
//                  [--skinned N [--reorder] [--skinned-dense]] [--particles] [--usd-mod [--mod-edit-frame F]] [--light-updates N]
//                  [--asset-key] [--clusters N [--stream K [--create-first]]] [--bad-values [--clean]] [--lifecycle] [--config-layers] [--material-update] [--texture-update] [--event-frame F]
//                  [--caller-threads T] [--light-resend] [--light-recreate K] [--vram-budget M]
//                  [--far-world X Y Z [--origin-door gamevalue|retained|event|both] [--origin-grid G] [--origin-step K]] [--fly]
//                  [--mesh-buffers [--mesh-buffers-reference]] [--mesh-deform [--mesh-deform-reference]]
//                  [--mesh-skin [--mesh-skin-reference]] [--instance-ids [--instance-ids-reference]]
//                  [--instance-streams [--instance-streams-reference]] [--conventions [--conventions-reference]]
//                  [--d3d9-buffers [--d3d9-buffers-reference]] [--material-mapping [--material-mapping-reference]]
//                  [--instance-tint [--instance-tint-reference]] [--bc-textures [--bc-textures-reference]]
//   remix_testhost --runtime <dir> --d3d9 <scenario> [--frames N] [--event-frame F] [--hidden-frames N] [--overlay] [--overlay-first] [--precombined]
//   remix_testhost --d3d9-hashes
//
// --d3d9 <scenario>: instead of the Remix API, a D3D9 device made by the runtime's d3d9.dll draws one of the D3D9 v2
// test scenarios (remix_testhost_d3d9.cpp). --d3d9-hashes prints the texture hashes their rtx.conf tags need.
//
// --clusters N: instead of the default scene, N small cubes with N distinct meshes (so every one is a merged-BLAS
// candidate) as retained instances on a grid (1.5 units apart, centred on the origin) under a fixed camera. With
// --stream K, K of them (round robin) are destroyed and created again every frame from frame 40 until 60 frames
// before the end, like cell streaming. With --create-first each one's new mesh and instance are created before the
// old ones are destroyed, as a host that rebuilds a mesh in place does; every cube must stay visible throughout.
// Prints the host's per-frame CPU time (steady / streaming / after); pair with
// rtx.mergedBucketCellSize and rtx.accelMemoryLogIntervalFrames to see bucket counts and rebuilt primitives.
// With --movers M, M of them (evenly spread) move in bursts like doors or pushed props: each moves for 3 frames every
// --mover-period P frames (default 150, staggered), in the same window as --stream (mover back-off).
// With --alpha-cutout the cubes are alpha-tested (greater than 127) with a cutout texture laid out so every cube has
// 6 opaque, 4 transparent and 2 mixed triangles (rtx.alphaBake.census should report 50 / 33 / 17 %).
//
// --asset-key: one more cube mesh (hash 0x8000000000000010) with remixapi_AssetKeyEXT {key 0x0A55E70000000001,
// alias 0x8000000000000002} and a retained instance of it; with --usd-mod the mod (authored
// for 0x8000000000000002) reaches it through the alias. --mod-edit-frame F rewrites the mod at frame F (brighter
// light, taller pyramid) for a hot reload.
//
// --light-updates N: 1000 small sphere lights in a grid above the ground (created once, persistent), and N of them
// (round robin) moved slightly with UpdateLightDefinition every frame; the rest never change. With --light-resend the
// host also sends every other grid light again each frame with an unchanged definition, as hosts that rebuild their
// light list every frame do. With --light-recreate K, K grid lights (round robin) are destroyed and created again each
// frame, as a host does for lights it creates from scratch every frame. Pair with rtx.profile.detailedLogging: the
// [PerfCpu] lines' lightSlotsUploadedPerFrame counts the light slots written to the GPU.
//
// --vram-budget M: a mid-range card's memory budget of M MiB (rtx.vramBudget.budgetOverrideMB) with slack inside the
// allocator's chunks. The host creates 4 MiB textures until the runtime's demand (remixapi_GetMemoryPressure usageBytes,
// driver usage minus the free space inside chunks) reaches 93% of M, then destroys three of every four. The chunks they
// shared stay allocated, so driver usage stays near the budget while demand falls, and the pressure level must fall to 0.
// Then it creates textures again until demand reaches 96% of M, and the level must rise. Each check reads the level from
// remixapi_GetMemoryPressure and from the runtime log's last [VramBudget] line. Prints PASS or FAIL per check and exits
// with 1 on a failure.
//
// --usd-mod: writes <runtime>/rtx-remix/mods/testhost_usd/mod.usda before startup, replacing the cube mesh (hash
// 0x8000000000000002) with a pyramid plus a sphere light prim, and removes it at exit. Retained cube 0 moves every
// frame, so the replacement's prims and light must follow it. The GPU-instanced row of three and one more per-frame
// DrawInstance at (0, 0.5, 3.5) draw the same mesh, so they show pyramids with lights too.
//
// --particles: two more retained cubes, one with remixapi_InstanceInfoParticleSystemEXT (spawning, emitter hidden),
// one with the PARTICLE_EMITTER category (global particle settings), and one with the VIEW_MODEL category.
//
// --skinned N: the default scene plus N skinned cubes drawn with DrawInstance every frame (two bones, the top bending
// over time; a ring around the scene). --reorder rotates their draw order every frame, so frame-to-frame matching
// cannot rely on the order. --skinned-dense subdivides each face of the skinned cube into 16 x 16 quads (1734 vertices,
// 3072 triangles), so each one gets a BLAS of its own (rtx.minPrimsInDynamicBLAS) and is skinned on the GPU, as game
// characters are. With rtx.scene.selfCheckFrames set, the runtime checks every frame that each skinned BLAS holds the
// pose of its last draw ([SceneCheck] lines).
//
// --origin-shift: instead of the default scene, a 40x40 grid of static retained cubes near x = 3 * 16384
// and a camera flying along +x. The scene origin follows the camera on a 16384-unit grid
// (DrawRetainedInstances(origin), camera in render space), so it moves once, at the frame printed as
// "origin shift". Prints the host's per-frame CPU time around that frame. With --camera-events the shift frame's
// SetupCamera also carries remixapi_CameraInfoFrameEventsEXT (ORIGIN_SHIFT), so the camera history moves with it.
// With --instanced the field is 40 GPU-instanced retained instances (one per row of 40 cubes) instead of 1600.
// With --distinct-meshes every cube of the field has its own mesh, so the field goes into merged BLASes (a shared
// mesh gets one BLAS of its own); the runtime log's [AccelMem] lines then show what the shift rebuilds.
//
// --far-world X Y Z: the scene the host sends is moved by (X, Y, Z), as a game far from its world origin sends it. It
// works with the default scene and --skinned, --particles, --light-updates, --clusters, --stream and --usd-mod (the
// instance, camera and light positions move; instance streams do not). Without --origin-door every position goes out as
// an absolute float, which is how the precision loss far from the origin shows. With --origin-door the host keeps a
// render origin on a grid of --origin-grid G units (default 4096) near the camera, re-homed when the camera is more than
// one step away on any axis, and sends everything relative to it through one of the runtime's origin doors:
//   gamevalue: the __mcrtx.world_origin.x/y/z game values (%.17g) before SetupCamera (sets rtx.worldOrigin.enable).
//   retained: DrawRetainedInstances(origin), with absolute retained transforms.
//   event: remixapi_CameraInfoFrameEventsEXT ORIGIN_SHIFT on the frame the origin moves.
//   both: the game values and DrawRetainedInstances(origin) with absolute retained transforms, as a host that sends
//     the same origin through two doors does.
// Each origin move prints "far-world: origin (x, y, z) at frame F", to compare with the runtime's [RenderOrigin] lines.
// Run the same arguments with X Y Z = 0 0 0 for the reference: with an offset that is a multiple of G, every render
// position matches the reference bit for bit, so screenshots must match at the replay floor.
// --origin-step K: nothing in the default scene moves, the camera neither, and every K frames the origin goes one grid
// step along +x or back. Every frame must look like the same frame of a run with --origin-step K and without
// --origin-door, whose origin stays: a change of the lighting after a move is history or a cache left behind.
// --fly: the camera of the default scene and of --clusters travels along +x through the scene instead of orbiting, so a
// small --origin-grid (8, or 5.85143 for a grid that is not a power of two) moves the origin a few times in one run.
//
// --bad-values: the default scene, plus broken values through the Remix API at --event-frame F (default 400) and the
// nine frames after it, from the bad-values case of docs/frontend-conformance.md. --clean sends the same calls with
// valid values, so the two runs' good objects can be compared. --lifecycle: the default scene, plus the lifecycle case's
// calls in unexpected orders (destroy unknown, destroy twice, update after destroy, a mesh hash reused). Both print
// "<case>: N calls, M unexpected results" with the return codes that differed from the case's table.
//
// --config-layers: the default scene, plus a .conf loaded as a host config layer and faded from --event-frame on, with
// each step read back through remixapi_GetConfigValue (the config-layers case of docs/frontend-conformance.md).
//
// --material-update: the default scene held still, plus cubes whose materials change through remixapi_UpdateMaterial,
// one of them while it has no user (the material-update case of docs/frontend-conformance.md). Needs at least 900 frames.
//
// --texture-update: the default scene, plus a cube whose texture gets a rectangle written every frame through
// remixapi_UpdateTexture (the texture-update case of docs/frontend-conformance.md).
//
// --caller-threads T: the default scene, plus 32 small cubes drawn with DrawInstance every frame and two meshes made
// at --event-frame (one with CreateMeshBatched, one with CreateMesh) and drawn from then on, the calls split over T
// threads (the caller-threads case). T = 1 is the reference run.
//
// --mesh-buffers: the default scene, plus four retained cubes in a row at z = -4 (x = -3, -1, 1, 3), from the same
// cube data: a CreateMesh mesh, a CreateMeshFromBuffers mesh in the remixapi_HardcodedVertex layout with 32-bit indices,
// a CreateMeshFromBuffers mesh in a compact layout (half-float positions, SNORM8 normals, BGRA-swizzled colors,
// UNORM16 texture coordinates in a second stream, 16-bit indices, two submeshes with baseVertex, all in one buffer at
// offsets), and with --d3d11 the compact mesh again from an IMMUTABLE D3D11 buffer through ImportD3D11Buffer (the
// fourth cube is the CreateMesh mesh otherwise). The buffers are released once the meshes exist. It also sends the
// rejections of the case (live hash, unknown buffer, ranges, formats, strict chain) and prints
// "mesh-buffers: N calls, M unexpected results". --mesh-buffers-reference makes the same calls but draws the CreateMesh
// mesh in all four places, so the two runs' screenshots must match.
//
// --mesh-deform: the default scene, plus four cubes in a row at z = 4.5 whose top corners rise and fall each frame:
// CreateMesh re-created with RefreshGeometryEXT every frame (the reference), an UPDATABLE buffer mesh with two
// submeshes from a CreateHostBuffer buffer updated with BufferWritten and UpdateMeshFromBuffers, a DEFORMING buffer
// mesh from a host buffer, and a DEFORMING mesh drawn with DrawInstance (from a DYNAMIC D3D11 buffer mapped with
// DISCARD each frame with --d3d11, from a host buffer otherwise). It also sends the case's rejections and prints
// "mesh-deform: N calls, M unexpected results". --mesh-deform-reference makes the same calls but draws the reference
// mesh in all four places.
//
// --mesh-skin: the default scene, plus four two-bone cubes in a row at z = -6.5 whose top half turns and shifts:
// CreateMesh with skinning and InstanceInfoBoneTransformsEXT (the reference), and three buffer meshes with the
// engine's blend formats and InstanceInfoBonePaletteEXT in three matrix layouts (float2 weights and UINT8 indices as
// TRANSFORM_3X4, a compact half and UINT16 layout with the implied last weight as ROW_VECTOR_4X3, and a D3D9-style
// float weight with BGRA-ordered indices as COLUMN_MAJOR_4X4 on a retained instance). It prints
// "mesh-skin: N calls, M unexpected results". --mesh-skin-reference draws the reference mesh with
// InstanceInfoBoneTransformsEXT in all four places.
//
// --instance-ids: the default scene, plus six cubes in a row at z = 7 described by id with ObjectIdentityEXT, each
// changed in place by UpdateInstances (transform, visibility, material, texture transform, categories) or given new
// generations, with and without inherited history. It prints "instance-ids: N calls, M unexpected results".
// --instance-ids-reference describes each change again in full instead, so the two runs' screenshots must match and so
// must the "instances made" counts of their [SceneRetained] lines (every 600 frames, so run 610 frames or more).
//
// --instance-streams: the default scene, plus two grids of 16 small cubes at y = 2.4, each one instance by id with
// InstanceStreamEXT (a static POS_ROT_SCALE stream and a MATRIX stream rewritten each frame). It prints
// "instance-streams: N calls, M unexpected results". --instance-streams-reference draws the 32 cubes as individual
// retained instances with transforms made on the CPU.
//
// --conventions: the default scene on a runtime set to meters, plus three cubes at z = -3 made in a Z-up, left-handed,
// centimeter world with row-vector matrices, bottom-left texture coordinates and counter-clockwise front faces, which
// SetSceneConventions declares at frame 5. It prints "conventions: N calls, M unexpected results".
// --conventions-reference converts on the CPU instead. It cannot be combined with the other v-next cases.
//
// --d3d9-buffers: instead of Startup, the host makes its D3D9 device with dxvk_CreateD3D9 and registers it, as a
// plugin on the D3D9 host path does, and adds four cubes in a row at z = -8.5 from that device's own buffers and
// texture (the 1.5 imports): a CreateMesh cube (the reference), a mesh from a MANAGED vertex buffer that is written
// after its import and a MANAGED 32-bit index buffer (ImportD3D9Buffer), a mesh from a DEFAULT write-only vertex
// buffer, and an UPDATABLE mesh from the MANAGED buffers read again with UpdateMeshFromBuffers after the buffer is
// written again. The host's references on the buffers go once the meshes exist. All four use a material on a MANAGED
// texture imported with ImportD3D9TextureVNext under the runtime's hash, which must equal dxvk_GetTextureHash. It
// also sends the case's rejections and prints "d3d9-buffers: N calls, M unexpected results".
// --d3d9-buffers-reference makes the same calls but draws the reference mesh in all four places, and imports the
// texture under a hash of its own, so the two runs' screenshots must match. It cannot be combined with --d3d11 or
// --conventions.
//
// --material-mapping, --instance-tint and --bc-textures: the default scene, plus cubes whose materials read the
// engine's textures as they are through the 1.6 material descriptions, instance tints and block-compressed uploads (see
// the cases below for what each cube shows). Each prints "<case>: N calls, M unexpected results". Their -reference
// modes draw the same cubes with materials whose textures the host converted on the CPU, so the two runs' screenshots
// must match. --instance-tint cannot be combined with --conventions.
//
// --d3d11 registers a D3D11 device made by the runtime's d3d11.dll (as a D3D11 host
// plugin does), imports the cube texture with Prepare/ImportD3D11TextureEx and
// presents through RenderD3D11 + the DXGI swapchain. Without it, the host uses
// Startup/Present and CreateTexture.

#define NOMINMAX
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <dxgi.h>

#include <remix/remix_c.h>

#include "remix_testhost_d3d9.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {
  remixapi_Interface g_remix {};

  remixapi_HardcodedVertex vertex(float x, float y, float z, float nx, float ny, float nz, float u, float v) {
    remixapi_HardcodedVertex out {};
    out.position[0] = x; out.position[1] = y; out.position[2] = z;
    out.normal[0] = nx; out.normal[1] = ny; out.normal[2] = nz;
    out.texcoord[0] = u; out.texcoord[1] = v;
    out.color = 0xFFFFFFFF;
    return out;
  }

  // A unit cube centred on the origin with each face split into n x n quads.
  void denseCube(std::vector<remixapi_HardcodedVertex>& v, std::vector<uint32_t>& idx, int n) {
    const float normals[6][3] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };
    for (int f = 0; f < 6; ++f) {
      const float* N = normals[f];
      const float a[3] = { N[1], N[2], N[0] };
      const float b[3] = { N[1] * a[2] - N[2] * a[1], N[2] * a[0] - N[0] * a[2], N[0] * a[1] - N[1] * a[0] };
      const uint32_t base = uint32_t(v.size());
      for (int j = 0; j <= n; ++j) {
        for (int i = 0; i <= n; ++i) {
          const float s = 2.f * float(i) / float(n) - 1.f;
          const float t = 2.f * float(j) / float(n) - 1.f;
          v.push_back(vertex(0.5f * (N[0] + s * a[0] + t * b[0]), 0.5f * (N[1] + s * a[1] + t * b[1]),
                             0.5f * (N[2] + s * a[2] + t * b[2]), N[0], N[1], N[2], (s + 1) * 0.5f, (t + 1) * 0.5f));
        }
      }
      for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) {
          const uint32_t c = base + uint32_t(j * (n + 1) + i);
          const uint32_t q[6] = { c, c + 1, c + uint32_t(n) + 2, c, c + uint32_t(n) + 2, c + uint32_t(n) + 1 };
          for (uint32_t k : q) {
            idx.push_back(k);
          }
        }
      }
    }
  }

  void cube(std::vector<remixapi_HardcodedVertex>& v, std::vector<uint32_t>& idx) {
    const float n[6][3] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };
    for (int f = 0; f < 6; ++f) {
      const float* N = n[f];
      // two tangent axes
      float a[3] = { N[1], N[2], N[0] };
      float b[3] = { N[1] * a[2] - N[2] * a[1], N[2] * a[0] - N[0] * a[2], N[0] * a[1] - N[1] * a[0] };
      const uint32_t base = uint32_t(v.size());
      const float s[4][2] = { {-1,-1}, {1,-1}, {1,1}, {-1,1} };
      for (int c = 0; c < 4; ++c) {
        const float x = 0.5f * (N[0] + s[c][0] * a[0] + s[c][1] * b[0]);
        const float y = 0.5f * (N[1] + s[c][0] * a[1] + s[c][1] * b[1]);
        const float z = 0.5f * (N[2] + s[c][0] * a[2] + s[c][1] * b[2]);
        v.push_back(vertex(x, y, z, N[0], N[1], N[2], (s[c][0] + 1) * 0.5f, (s[c][1] + 1) * 0.5f));
      }
      const uint32_t q[6] = { 0, 1, 2, 0, 2, 3 };
      for (uint32_t i : q) {
        idx.push_back(base + i);
      }
    }
  }

  // --alpha-cutout: a cube whose triangles sample separate regions of the cutout texture (below), so each
  // triangle's opacity class is known: on every face triangle A is opaque; triangle B is transparent on
  // faces 0-3 and mixed (checker) on faces 4-5. Per cube: 6 opaque, 4 transparent, 2 mixed triangles.
  void cutoutCube(std::vector<remixapi_HardcodedVertex>& v, std::vector<uint32_t>& idx) {
    const float n[6][3] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };
    // UV regions (u0, v0, u1, v1), inset so a micro-triangle's texel footprint stays inside.
    const float opaqueRegion[4] = { 0.03f, 0.05f, 0.30f, 0.95f };
    const float transparentRegion[4] = { 0.37f, 0.05f, 0.63f, 0.95f };
    const float mixedRegion[4] = { 0.70f, 0.05f, 0.97f, 0.95f };
    for (int f = 0; f < 6; ++f) {
      const float* N = n[f];
      float a[3] = { N[1], N[2], N[0] };
      float b[3] = { N[1] * a[2] - N[2] * a[1], N[2] * a[0] - N[0] * a[2], N[0] * a[1] - N[1] * a[0] };
      const float s[4][2] = { {-1,-1}, {1,-1}, {1,1}, {-1,1} };
      const int tris[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
      for (int t = 0; t < 2; ++t) {
        const float* r = t == 0 ? opaqueRegion : (f < 4 ? transparentRegion : mixedRegion);
        for (int k = 0; k < 3; ++k) {
          const int c = tris[t][k];
          const float x = 0.5f * (N[0] + s[c][0] * a[0] + s[c][1] * b[0]);
          const float y = 0.5f * (N[1] + s[c][0] * a[1] + s[c][1] * b[1]);
          const float z = 0.5f * (N[2] + s[c][0] * a[2] + s[c][1] * b[2]);
          const float u = r[0] + (s[c][0] + 1) * 0.5f * (r[2] - r[0]);
          const float w = r[1] + (s[c][1] + 1) * 0.5f * (r[3] - r[1]);
          idx.push_back(uint32_t(v.size()));
          v.push_back(vertex(x, y, z, N[0], N[1], N[2], u, w));
        }
      }
    }
  }

  // --alpha-cutout texture (RGBA8, 128x128, one mip), in thirds along u: alpha 255 (texels 0-42), 0 (43-85),
  // and an 8x8-texel checker of 0 / 255 (86-127). Constant along v, so a flipped v changes nothing.
  std::vector<uint8_t> cutoutTexture(uint32_t size) {
    std::vector<uint8_t> out;
    for (uint32_t y = 0; y < size; ++y) {
      for (uint32_t x = 0; x < size; ++x) {
        uint8_t alpha;
        if (x * 3 < size) {
          alpha = 255;
        } else if (x * 3 < 2 * size) {
          alpha = 0;
        } else {
          alpha = (((x / 8) + (y / 8)) & 1) ? 255 : 0;
        }
        out.push_back(80); out.push_back(170); out.push_back(60); out.push_back(alpha);
      }
    }
    return out;
  }

  // RGBA8 checker with a full mip chain, mips sequential.
  std::vector<uint8_t> checker(uint32_t size, uint32_t& mips, uint8_t r0, uint8_t g0, uint8_t b0, uint8_t r1, uint8_t g1, uint8_t b1) {
    std::vector<uint8_t> out;
    mips = 0;
    for (uint32_t s = size; s >= 1; s /= 2) {
      for (uint32_t y = 0; y < s; ++y) {
        for (uint32_t x = 0; x < s; ++x) {
          const bool odd = (((x * 8) / std::max(1u, s)) + ((y * 8) / std::max(1u, s))) & 1;
          out.push_back(odd ? r1 : r0);
          out.push_back(odd ? g1 : g0);
          out.push_back(odd ? b1 : b0);
          out.push_back(255);
        }
      }
      ++mips;
      if (s == 1) {
        break;
      }
    }
    return out;
  }

  // Converts a float to a half-float, rounding to nearest. Values too small for a normal half become 0.
  uint16_t toHalf(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof(x));
    const uint32_t sign = (x >> 16) & 0x8000u;
    const int32_t exponent = int32_t((x >> 23) & 0xFFu) - 127 + 15;
    const uint32_t mantissa = x & 0x7FFFFFu;
    if (exponent <= 0) {
      return uint16_t(sign);
    }
    if (exponent >= 31) {
      return uint16_t(sign | 0x7C00u);
    }
    // The rounding carry may run into the exponent, which is the correctly rounded result.
    return uint16_t((sign | (uint32_t(exponent) << 10)) + ((mantissa + 0x1000u) >> 13));
  }

  remixapi_Transform translate(float x, float y, float z, float scale = 1.f) {
    remixapi_Transform t {};
    t.matrix[0][0] = scale; t.matrix[1][1] = scale; t.matrix[2][2] = scale;
    t.matrix[0][3] = x; t.matrix[1][3] = y; t.matrix[2][3] = z;
    return t;
  }

  std::wstring hashPath(uint64_t hash) {
    wchar_t buf[32];
    swprintf(buf, 32, L"0x%llX", static_cast<unsigned long long>(hash));
    return buf;
  }

  void check(remixapi_ErrorCode r, const char* what) {
    if (r != REMIXAPI_ERROR_CODE_SUCCESS) {
      std::printf("FAILED: %s (%d)\n", what, int(r));
      std::exit(1);
    }
  }

  // The calls of a conformance case whose return codes are part of the case.
  struct CaseCalls {
    const char* name;
    int calls = 0;
    int unexpected = 0;

    void expect(remixapi_ErrorCode r, remixapi_ErrorCode expected, const char* what) {
      ++calls;
      if (r != expected) {
        ++unexpected;
        std::printf("%s: %s returned %d, expected %d\n", name, what, int(r), int(expected));
      }
    }
  };

  constexpr remixapi_ErrorCode kOk = REMIXAPI_ERROR_CODE_SUCCESS;
  constexpr remixapi_ErrorCode kInvalid = REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;

  LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
  }

  // --far-world: wrappers around the API calls that carry positions. They move each position from the host's scene
  // coordinates to absolute (+ offset) or render coordinates (+ offset - origin) in place, make the call, and put the
  // host's values back.
  namespace far_world {
    enum class Door { None, GameValue, Retained, Event, Both };

    struct State {
      double offset[3] = { 0.0, 0.0, 0.0 };
      double grid = 4096.0;
      // --origin-step: the frames between two moves, 0 to follow the camera instead.
      int step = 0;
      Door door = Door::None;
      double origin[3] = { 0.0, 0.0, 0.0 };
      // The origin the runtime was last told about through the door.
      double published[3] = { 0.0, 0.0, 0.0 };
      bool publishedValid = false;
      int frame = 0;
    };
    State g;

    PFN_remixapi_SetupCamera realSetupCamera = nullptr;
    PFN_remixapi_DrawInstance realDrawInstance = nullptr;
    PFN_remixapi_CreateLight realCreateLight = nullptr;
    PFN_remixapi_CreateLightBatched realCreateLightBatched = nullptr;
    PFN_remixapi_UpdateLightDefinition realUpdateLight = nullptr;
    PFN_remixapi_CreateRetainedInstance realCreateRetained = nullptr;
    PFN_remixapi_UpdateRetainedInstance realUpdateRetained = nullptr;
    PFN_remixapi_UpdateRetainedInstances realUpdateRetainedMany = nullptr;
    PFN_remixapi_DrawRetainedInstances realDrawRetained = nullptr;

    struct ChainHeader {
      remixapi_StructType sType;
      void* pNext;
    };

    struct Saved {
      float* value;
      float original;
    };
    std::vector<Saved> g_saved;

    void set(const float& value, float to) {
      float& target = const_cast<float&>(value);
      g_saved.push_back(Saved { &target, target });
      target = to;
    }

    void restore() {
      for (auto it = g_saved.rbegin(); it != g_saved.rend(); ++it) {
        *it->value = it->original;
      }
      g_saved.clear();
    }

    float toAbsolute(float local, int axis) {
      return float(double(local) + g.offset[axis]);
    }

    float toRender(float local, int axis) {
      return float(double(local) + g.offset[axis] - g.origin[axis]);
    }

    // Retained transforms are absolute when the host passes its origin to DrawRetainedInstances.
    bool retainedAbsolute() {
      return g.door == Door::Retained || g.door == Door::Both;
    }

    void placePoint(const remixapi_Float3D& p, bool absolute) {
      set(p.x, absolute ? toAbsolute(p.x, 0) : toRender(p.x, 0));
      set(p.y, absolute ? toAbsolute(p.y, 1) : toRender(p.y, 1));
      set(p.z, absolute ? toAbsolute(p.z, 2) : toRender(p.z, 2));
    }

    // A GPU-instanced draw's copies are placed by the instance transform, so moving it moves them all.
    void placeTransform(const remixapi_Transform& transform, bool absolute) {
      for (int axis = 0; axis < 3; ++axis) {
        const float local = transform.matrix[axis][3];
        set(transform.matrix[axis][3], absolute ? toAbsolute(local, axis) : toRender(local, axis));
      }
    }

    void placeLight(const remixapi_LightInfo* info) {
      for (auto* c = static_cast<const ChainHeader*>(info->pNext); c != nullptr; c = static_cast<const ChainHeader*>(c->pNext)) {
        switch (c->sType) {
        case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT:
          placePoint(reinterpret_cast<const remixapi_LightInfoSphereEXT*>(c)->position, false);
          break;
        case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT:
          placePoint(reinterpret_cast<const remixapi_LightInfoRectEXT*>(c)->position, false);
          break;
        case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT:
          placePoint(reinterpret_cast<const remixapi_LightInfoDiskEXT*>(c)->position, false);
          break;
        case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_CYLINDER_EXT:
          placePoint(reinterpret_cast<const remixapi_LightInfoCylinderEXT*>(c)->position, false);
          break;
        default:
          break;
        }
      }
    }

    bool sameOrigin(const double a[3], const double b[3]) {
      return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
    }

    // The origin moves to the grid point nearest the camera once the camera is more than one step away on any axis.
    // It is rounded to float, so the float DrawRetainedInstances carries the same value as the double game values.
    // It stays for the first 10 frames, since the lights and retained instances made at startup were sent relative to
    // it and the runtime must have taken it as its first origin (rtx.worldOrigin.enable, which the host sets, applies
    // a frame later).
    void rehome(const double camera[3]) {
      if (g.door == Door::None || !g.publishedValid || g.frame < 10) {
        return;
      }
      if (g.step > 0) {
        if (g.frame % g.step != 0) {
          return;
        }
        const double steps = (g.frame / g.step) % 2 != 0 ? 1.0 : 0.0;
        g.origin[0] = double(float((std::round(g.offset[0] / g.grid) + steps) * g.grid));
      } else {
        bool moves = false;
        for (int axis = 0; axis < 3; ++axis) {
          moves = moves || std::abs(camera[axis] - g.origin[axis]) > g.grid;
        }
        if (!moves) {
          return;
        }
        for (int axis = 0; axis < 3; ++axis) {
          g.origin[axis] = double(float(std::round(camera[axis] / g.grid) * g.grid));
        }
      }
      std::printf("far-world: origin (%.17g, %.17g, %.17g) at frame %d\n", g.origin[0], g.origin[1], g.origin[2], g.frame);
    }

    remixapi_ErrorCode REMIXAPI_CALL setupCamera(const remixapi_CameraInfo* info) {
      remixapi_CameraInfoParameterizedEXT* camera = nullptr;
      for (auto* c = static_cast<ChainHeader*>(info->pNext); c != nullptr; c = static_cast<ChainHeader*>(c->pNext)) {
        if (c->sType == REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT) {
          camera = reinterpret_cast<remixapi_CameraInfoParameterizedEXT*>(c);
        }
      }
      if (camera == nullptr) {
        static bool s_warned = false;
        if (!s_warned) {
          s_warned = true;
          std::printf("far-world: a camera without CameraInfoParameterizedEXT is sent unchanged\n");
        }
        return realSetupCamera(info);
      }
      const double absolute[3] = { double(camera->position.x) + g.offset[0], double(camera->position.y) + g.offset[1],
                                   double(camera->position.z) + g.offset[2] };
      rehome(absolute);
      placePoint(camera->position, false);

      remixapi_CameraInfo chained = *info;
      remixapi_CameraInfoFrameEventsEXT events {};
      if (g.door == Door::GameValue || g.door == Door::Both) {
        static const char* const kKeys[3] = { "__mcrtx.world_origin.x", "__mcrtx.world_origin.y", "__mcrtx.world_origin.z" };
        for (int axis = 0; axis < 3; ++axis) {
          char value[48];
          std::snprintf(value, sizeof(value), "%.17g", g.origin[axis]);
          g_remix.SetGameValue(kKeys[axis], value);
        }
      } else if (g.door == Door::Event && g.publishedValid && !sameOrigin(g.origin, g.published)) {
        // New render position = old render position + shift.
        events.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT;
        events.pNext = info->pNext;
        events.flags = REMIXAPI_CAMERA_FRAME_EVENT_ORIGIN_SHIFT;
        events.originShift = { float(g.published[0] - g.origin[0]), float(g.published[1] - g.origin[1]),
                               float(g.published[2] - g.origin[2]) };
        chained.pNext = &events;
      }
      if (g.door != Door::Retained) {
        std::memcpy(g.published, g.origin, sizeof(g.origin));
        g.publishedValid = true;
      }
      const remixapi_ErrorCode result = realSetupCamera(&chained);
      restore();
      return result;
    }

    remixapi_ErrorCode REMIXAPI_CALL drawInstance(const remixapi_InstanceInfo* info) {
      placeTransform(info->transform, false);
      const remixapi_ErrorCode result = realDrawInstance(info);
      restore();
      return result;
    }

    remixapi_ErrorCode REMIXAPI_CALL createLight(const remixapi_LightInfo* info, remixapi_LightHandle* out) {
      placeLight(info);
      const remixapi_ErrorCode result = realCreateLight(info, out);
      restore();
      return result;
    }

    remixapi_ErrorCode REMIXAPI_CALL createLightBatched(const remixapi_LightInfo* info, remixapi_LightHandle* out) {
      placeLight(info);
      const remixapi_ErrorCode result = realCreateLightBatched(info, out);
      restore();
      return result;
    }

    remixapi_ErrorCode REMIXAPI_CALL updateLight(remixapi_LightHandle handle, const remixapi_LightInfo* info) {
      placeLight(info);
      const remixapi_ErrorCode result = realUpdateLight(handle, info);
      restore();
      return result;
    }

    remixapi_ErrorCode REMIXAPI_CALL createRetained(const remixapi_InstanceInfo* info, uint64_t* out) {
      placeTransform(info->transform, retainedAbsolute());
      const remixapi_ErrorCode result = realCreateRetained(info, out);
      restore();
      return result;
    }

    remixapi_ErrorCode REMIXAPI_CALL updateRetained(uint64_t handle, const remixapi_InstanceInfo* info) {
      placeTransform(info->transform, retainedAbsolute());
      const remixapi_ErrorCode result = realUpdateRetained(handle, info);
      restore();
      return result;
    }

    remixapi_ErrorCode REMIXAPI_CALL updateRetainedMany(const remixapi_RetainedInstanceUpdate* updates, uint32_t count) {
      for (uint32_t i = 0; i < count; ++i) {
        if (updates[i].flags & REMIXAPI_RETAINED_UPDATE_TRANSFORM) {
          placeTransform(updates[i].transform, retainedAbsolute());
        }
      }
      const remixapi_ErrorCode result = realUpdateRetainedMany(updates, count);
      restore();
      return result;
    }

    remixapi_ErrorCode REMIXAPI_CALL drawRetained(const float* sceneOrigin) {
      ++g.frame;
      if (!retainedAbsolute()) {
        return realDrawRetained(sceneOrigin);
      }
      const float origin[3] = { float(g.origin[0]), float(g.origin[1]), float(g.origin[2]) };
      std::memcpy(g.published, g.origin, sizeof(g.origin));
      g.publishedValid = true;
      return realDrawRetained(origin);
    }

    // Replaces the calls in g_remix and the retained exports the host looked up.
    template<typename CreateRetained, typename UpdateRetained, typename UpdateRetainedMany, typename DrawRetained>
    void install(CreateRetained& createRetainedFn, UpdateRetained& updateRetainedFn, UpdateRetainedMany& updateRetainedManyFn,
                 DrawRetained& drawRetainedFn) {
      for (int axis = 0; axis < 3; ++axis) {
        g.origin[axis] = g.door == Door::None ? 0.0 : double(float(std::round(g.offset[axis] / g.grid) * g.grid));
      }
      realSetupCamera = g_remix.SetupCamera;
      realDrawInstance = g_remix.DrawInstance;
      realCreateLight = g_remix.CreateLight;
      realCreateLightBatched = g_remix.CreateLightBatched;
      realUpdateLight = g_remix.UpdateLightDefinition;
      realCreateRetained = createRetainedFn;
      realUpdateRetained = updateRetainedFn;
      realUpdateRetainedMany = updateRetainedManyFn;
      realDrawRetained = drawRetainedFn;
      g_remix.SetupCamera = setupCamera;
      g_remix.DrawInstance = drawInstance;
      g_remix.CreateLight = createLight;
      if (realCreateLightBatched != nullptr) {
        g_remix.CreateLightBatched = createLightBatched;
      }
      if (realUpdateLight != nullptr) {
        g_remix.UpdateLightDefinition = updateLight;
      }
      createRetainedFn = createRetained;
      updateRetainedFn = updateRetained;
      updateRetainedManyFn = updateRetainedMany;
      drawRetainedFn = drawRetained;
      if (g.door == Door::GameValue || g.door == Door::Both) {
        g_remix.SetConfigVariable("rtx.worldOrigin.enable", "True");
      }
      std::printf("far-world: offset (%.17g, %.17g, %.17g), grid %.17g, origin (%.17g, %.17g, %.17g)\n", g.offset[0],
                  g.offset[1], g.offset[2], g.grid, g.origin[0], g.origin[1], g.origin[2]);
    }
  } // namespace far_world

  // --fly: the camera's x along a straight path through the scene, from -span to +span over the moving frames.
  float flyX(int t, int frames, float span) {
    const int moving = std::max(1, frames - 30);
    return -span + 2.f * span * float(std::min(t, moving)) / float(moving);
  }
}

int wmain(int argc, wchar_t** argv) {
  fs::path runtime;
  int frames = 60;
  bool d3d11 = false;
  bool show = false;
  bool originShift = false;
  bool cameraEvents = false;
  bool instanced = false;
  int skinnedCount = 0;
  bool reorder = false;
  bool skinnedDense = false;
  bool particles = false;
  bool usdMod = false;
  int lightUpdates = -1;
  bool lightResend = false;
  int lightRecreate = 0;
  int vramBudgetMB = 0;
  bool assetKey = false;
  int modEditFrame = -1;
  int clustersCount = 0;
  bool distinctMeshes = false;
  int streamPerFrame = 0;
  bool createFirst = false;
  int moversCount = 0;
  int moverPeriod = 150;
  bool alphaCutout = false;
  bool badValues = false;
  bool clean = false;
  bool lifecycle = false;
  bool configLayers = false;
  bool materialUpdate = false;
  bool textureUpdate = false;
  bool meshBuffers = false;
  bool meshBuffersReference = false;
  bool meshDeform = false;
  bool meshDeformReference = false;
  bool meshSkin = false;
  bool meshSkinReference = false;
  bool instanceIds = false;
  bool instanceIdsReference = false;
  bool instanceStreams = false;
  bool instanceStreamsReference = false;
  bool conventions = false;
  bool conventionsReference = false;
  bool d3d9Buffers = false;
  bool d3d9BuffersReference = false;
  bool materialMapping = false;
  bool materialMappingReference = false;
  bool instanceTint = false;
  bool instanceTintReference = false;
  bool bcTextures = false;
  bool bcTexturesReference = false;
  int caseFrame = 400;
  int callerThreads = 0;
  bool farWorld = false;
  bool fly = false;
  std::wstring d3d9Scenario;
  D3D9ScenarioArgs d3d9Args;
  bool framesGiven = false;
  for (int i = 1; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--runtime" && i + 1 < argc) {
      runtime = argv[++i];
    } else if (a == L"--frames" && i + 1 < argc) {
      frames = _wtoi(argv[++i]);
      framesGiven = true;
    } else if (a == L"--d3d11") {
      d3d11 = true;
    } else if (a == L"--show") {
      show = true;
    } else if (a == L"--origin-shift") {
      originShift = true;
    } else if (a == L"--camera-events") {
      cameraEvents = true;
    } else if (a == L"--instanced") {
      instanced = true;
    } else if (a == L"--skinned" && i + 1 < argc) {
      skinnedCount = _wtoi(argv[++i]);
    } else if (a == L"--reorder") {
      reorder = true;
    } else if (a == L"--skinned-dense") {
      skinnedDense = true;
    } else if (a == L"--particles") {
      particles = true;
    } else if (a == L"--usd-mod") {
      usdMod = true;
    } else if (a == L"--light-updates" && i + 1 < argc) {
      lightUpdates = _wtoi(argv[++i]);
    } else if (a == L"--light-resend") {
      lightResend = true;
    } else if (a == L"--light-recreate" && i + 1 < argc) {
      lightRecreate = std::max(_wtoi(argv[++i]), 0);
    } else if (a == L"--vram-budget" && i + 1 < argc) {
      vramBudgetMB = std::max(_wtoi(argv[++i]), 0);
    } else if (a == L"--asset-key") {
      assetKey = true;
    } else if (a == L"--mod-edit-frame" && i + 1 < argc) {
      modEditFrame = _wtoi(argv[++i]);
    } else if (a == L"--distinct-meshes") {
      distinctMeshes = true;
    } else if (a == L"--clusters" && i + 1 < argc) {
      clustersCount = _wtoi(argv[++i]);
    } else if (a == L"--stream" && i + 1 < argc) {
      streamPerFrame = _wtoi(argv[++i]);
    } else if (a == L"--create-first") {
      createFirst = true;
    } else if (a == L"--alpha-cutout") {
      alphaCutout = true;
    } else if (a == L"--movers" && i + 1 < argc) {
      moversCount = _wtoi(argv[++i]);
    } else if (a == L"--mover-period" && i + 1 < argc) {
      moverPeriod = std::max(_wtoi(argv[++i]), 4);
    } else if (a == L"--d3d9" && i + 1 < argc) {
      d3d9Scenario = argv[++i];
    } else if (a == L"--d3d9-hashes") {
      printD3D9Hashes();
      return 0;
    } else if (a == L"--bad-values") {
      badValues = true;
    } else if (a == L"--clean") {
      clean = true;
      d3d9Args.clean = true;
    } else if (a == L"--lifecycle") {
      lifecycle = true;
    } else if (a == L"--config-layers") {
      configLayers = true;
    } else if (a == L"--material-update") {
      materialUpdate = true;
    } else if (a == L"--texture-update") {
      textureUpdate = true;
    } else if (a == L"--mesh-buffers") {
      meshBuffers = true;
    } else if (a == L"--mesh-buffers-reference") {
      meshBuffers = true;
      meshBuffersReference = true;
    } else if (a == L"--mesh-deform") {
      meshDeform = true;
    } else if (a == L"--mesh-deform-reference") {
      meshDeform = true;
      meshDeformReference = true;
    } else if (a == L"--mesh-skin") {
      meshSkin = true;
    } else if (a == L"--mesh-skin-reference") {
      meshSkin = true;
      meshSkinReference = true;
    } else if (a == L"--instance-ids") {
      instanceIds = true;
    } else if (a == L"--instance-ids-reference") {
      instanceIds = true;
      instanceIdsReference = true;
    } else if (a == L"--instance-streams") {
      instanceStreams = true;
    } else if (a == L"--instance-streams-reference") {
      instanceStreams = true;
      instanceStreamsReference = true;
    } else if (a == L"--conventions") {
      conventions = true;
    } else if (a == L"--conventions-reference") {
      conventions = true;
      conventionsReference = true;
    } else if (a == L"--d3d9-buffers") {
      d3d9Buffers = true;
    } else if (a == L"--d3d9-buffers-reference") {
      d3d9Buffers = true;
      d3d9BuffersReference = true;
    } else if (a == L"--material-mapping") {
      materialMapping = true;
    } else if (a == L"--material-mapping-reference") {
      materialMapping = true;
      materialMappingReference = true;
    } else if (a == L"--instance-tint") {
      instanceTint = true;
    } else if (a == L"--instance-tint-reference") {
      instanceTint = true;
      instanceTintReference = true;
    } else if (a == L"--bc-textures") {
      bcTextures = true;
    } else if (a == L"--bc-textures-reference") {
      bcTextures = true;
      bcTexturesReference = true;
    } else if (a == L"--far-world" && i + 3 < argc) {
      farWorld = true;
      for (int axis = 0; axis < 3; ++axis) {
        far_world::g.offset[axis] = _wtof(argv[++i]);
      }
    } else if (a == L"--origin-door" && i + 1 < argc) {
      const std::wstring door = argv[++i];
      far_world::g.door = door == L"gamevalue" ? far_world::Door::GameValue
                        : door == L"retained" ? far_world::Door::Retained
                        : door == L"event" ? far_world::Door::Event
                        : door == L"both" ? far_world::Door::Both
                        : far_world::Door::None;
      if (far_world::g.door == far_world::Door::None) {
        std::printf("--origin-door takes gamevalue, retained, event or both\n");
        return 2;
      }
    } else if (a == L"--origin-grid" && i + 1 < argc) {
      far_world::g.grid = _wtof(argv[++i]);
      if (!(far_world::g.grid > 0.0)) {
        std::printf("--origin-grid takes a positive size\n");
        return 2;
      }
    } else if (a == L"--origin-step" && i + 1 < argc) {
      far_world::g.step = std::max(_wtoi(argv[++i]), 0);
    } else if (a == L"--fly") {
      fly = true;
    } else if (a == L"--caller-threads" && i + 1 < argc) {
      callerThreads = std::max(_wtoi(argv[++i]), 1);
    } else if (a == L"--event-frame" && i + 1 < argc) {
      d3d9Args.eventFrame = _wtoi(argv[++i]);
      caseFrame = d3d9Args.eventFrame;
    } else if (a == L"--hidden-frames" && i + 1 < argc) {
      d3d9Args.hiddenFrames = std::max(_wtoi(argv[++i]), 1);
    } else if (a == L"--precombined") {
      d3d9Args.precombined = true;
    } else if (a == L"--overlay") {
      d3d9Args.overlay = true;
    } else if (a == L"--overlay-first") {
      d3d9Args.overlay = true;
      d3d9Args.overlayFirst = true;
    }
  }
  if (runtime.empty()) {
    std::printf("usage: remix_testhost --runtime <dir> [--frames N] [--d3d11] [--show]\n");
    return 2;
  }
  if (conventions && (meshBuffers || meshDeform || meshSkin || instanceIds || instanceStreams || d3d9Buffers || instanceTint)) {
    std::printf("--conventions changes the content of the other v-next cases, so it runs on its own\n");
    return 2;
  }
  if (d3d9Buffers && d3d11) {
    std::printf("--d3d9-buffers needs the D3D9 device, so it cannot run with --d3d11\n");
    return 2;
  }
  runtime = fs::absolute(runtime);
  const fs::path usdModDir = runtime / "rtx-remix" / "mods" / "testhost_usd";
  const auto writeUsdMod = [&](float intensity, float apex) {
    fs::create_directories(usdModDir);
    FILE* f = _wfopen((usdModDir / "mod.usda").wstring().c_str(), L"wb");
    if (f) {
      const std::string text = std::string(
        "#usda 1.0\n(\n    upAxis = \"Y\"\n)\n\n"
        "def Xform \"RootNode\"\n{\n    def Xform \"meshes\"\n    {\n        def Xform \"mesh_8000000000000002\"\n        {\n"
        "            def Mesh \"pyramid\"\n            {\n"
        "                int[] faceVertexCounts = [3, 3, 3, 3, 3, 3]\n"
        "                int[] faceVertexIndices = [0, 2, 1, 0, 3, 2, 0, 4, 3, 0, 1, 4, 1, 2, 3, 1, 3, 4]\n"
        "                point3f[] points = [(0, " + std::to_string(apex) + ", 0), (-0.5, -0.5, -0.5), (0.5, -0.5, -0.5), (0.5, -0.5, 0.5), (-0.5, -0.5, 0.5)]\n"
        "                normal3f[] normals = [(0, 1, 0), (-0.577, -0.577, -0.577), (0.577, -0.577, -0.577), (0.577, -0.577, 0.577), (-0.577, -0.577, 0.577)] (\n"
        "                    interpolation = \"vertex\"\n                )\n"
        "                texCoord2f[] primvars:st = [(0.5, 1), (0, 0), (1, 0), (1, 1), (0, 1)] (\n"
        "                    interpolation = \"vertex\"\n                )\n"
        "                uniform token subdivisionScheme = \"none\"\n"
        "            }\n\n"
        "            def SphereLight \"light\"\n            {\n"
        "                color3f inputs:color = (1, 0.6, 0.2)\n"
        "                float inputs:intensity = " + std::to_string(intensity) + "\n"
        "                float inputs:radius = 0.1\n"
        "                double3 xformOp:translate = (0, 1.2, 0)\n"
        "                uniform token[] xformOpOrder = [\"xformOp:translate\"]\n"
        "            }\n        }\n    }\n}\n");
      std::fputs(text.c_str(), f);
      std::fclose(f);
    }
  };
  if (usdMod) {
    writeUsdMod(200.f, 0.8f);
  }
  SetCurrentDirectoryW(runtime.wstring().c_str());
  SetDllDirectoryW(runtime.wstring().c_str());

  const uint32_t width = 1280, height = 720;
  WNDCLASSEXW wc {};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = windowProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"RemixTestHost";
  RegisterClassExW(&wc);
  RECT rect { 0, 0, LONG(width), LONG(height) };
  AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
  HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Remix Test Host", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                              rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, wc.hInstance, nullptr);
  if (show) {
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  }

  if (!d3d9Scenario.empty()) {
    if (framesGiven) {
      d3d9Args.frames = frames;
    }
    return runD3D9Scenario(d3d9Scenario, runtime, hwnd, width, height, d3d9Args);
  }

  // D3D11 device from the runtime's own d3d11.dll (it forwards into d3d9.dll).
  ID3D11Device* device = nullptr;
  ID3D11DeviceContext* context = nullptr;
  IDXGISwapChain* swapchain = nullptr;
  if (d3d11) {
    HMODULE d3d11Dll = LoadLibraryExW((runtime / "d3d11.dll").wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    auto create = d3d11Dll ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(d3d11Dll, "D3D11CreateDeviceAndSwapChain")) : nullptr;
    if (!create) {
      std::printf("FAILED: no D3D11CreateDeviceAndSwapChain in %s\n", (runtime / "d3d11.dll").string().c_str());
      return 1;
    }
    DXGI_SWAP_CHAIN_DESC sd {};
    sd.BufferDesc.Width = width;
    sd.BufferDesc.Height = height;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.OutputWindow = hwnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &sd, &swapchain, &device, nullptr, &context);
    if (FAILED(hr)) {
      std::printf("FAILED: D3D11CreateDeviceAndSwapChain 0x%08lx\n", hr);
      return 1;
    }
  }

  HMODULE dll = LoadLibraryExW((runtime / "d3d9.dll").wstring().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  auto initialize = dll ? reinterpret_cast<PFN_remixapi_InitializeLibrary>(GetProcAddress(dll, "remixapi_InitializeLibrary")) : nullptr;
  if (!initialize) {
    std::printf("FAILED: cannot load the runtime\n");
    return 1;
  }
  remixapi_InitializeLibraryInfo initInfo {};
  initInfo.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
  initInfo.version = REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH);
  check(initialize(&initInfo, &g_remix), "InitializeLibrary");

  auto proc = [&](const char* name) { return GetProcAddress(dll, name); };
  auto createRetained = reinterpret_cast<PFN_remixapi_CreateRetainedInstance>(proc("remixapi_CreateRetainedInstance"));
  auto updateRetained = reinterpret_cast<PFN_remixapi_UpdateRetainedInstance>(proc("remixapi_UpdateRetainedInstance"));
  auto updateRetainedMany = reinterpret_cast<PFN_remixapi_UpdateRetainedInstances>(proc("remixapi_UpdateRetainedInstances"));
  auto destroyRetained = reinterpret_cast<PFN_remixapi_DestroyRetainedInstances>(proc("remixapi_DestroyRetainedInstances"));
  auto drawRetained = reinterpret_cast<PFN_remixapi_DrawRetainedInstances>(proc("remixapi_DrawRetainedInstances"));
  auto updateTexture = reinterpret_cast<PFN_remixapi_UpdateTexture>(GetProcAddress(dll, "remixapi_UpdateTexture"));
  auto updateMaterial = reinterpret_cast<PFN_remixapi_UpdateMaterial>(GetProcAddress(dll, "remixapi_UpdateMaterial"));
  auto createConfigLayer = reinterpret_cast<PFN_remixapi_CreateConfigLayer>(GetProcAddress(dll, "remixapi_CreateConfigLayer"));
  auto setConfigLayerBlends = reinterpret_cast<PFN_remixapi_SetConfigLayerBlends>(GetProcAddress(dll, "remixapi_SetConfigLayerBlends"));
  auto destroyConfigLayer = reinterpret_cast<PFN_remixapi_DestroyConfigLayer>(GetProcAddress(dll, "remixapi_DestroyConfigLayer"));
  auto getConfigValue = reinterpret_cast<PFN_remixapi_GetConfigValue>(GetProcAddress(dll, "remixapi_GetConfigValue"));
  auto registerD3D11 = reinterpret_cast<PFN_remixapi_RegisterD3D11Device>(proc("remixapi_RegisterD3D11Device"));
  auto renderD3D11 = reinterpret_cast<PFN_remixapi_RenderD3D11>(proc("remixapi_RenderD3D11"));
  auto prepareEx = reinterpret_cast<PFN_remixapi_PrepareD3D11TextureEx>(proc("remixapi_PrepareD3D11TextureEx"));
  auto importEx = reinterpret_cast<PFN_remixapi_ImportD3D11TextureEx>(proc("remixapi_ImportD3D11TextureEx"));
  auto release = reinterpret_cast<PFN_remixapi_ReleaseD3D11Texture>(proc("remixapi_ReleaseD3D11Texture"));
  if (!createRetained || !updateRetained || !updateRetainedMany || !destroyRetained || !drawRetained) {
    std::printf("FAILED: retained-instance exports missing\n");
    return 1;
  }

  // --d3d9-buffers: the host's own D3D9 device, made and registered as Startup does it, so the case can create buffers
  // and textures on it.
  IDirect3DDevice9Ex* d3d9Device = nullptr;
  if (d3d11) {
    check(registerD3D11 ? registerD3D11(device) : REMIXAPI_ERROR_CODE_GET_PROC_ADDRESS_FAILURE, "RegisterD3D11Device");
  } else if (d3d9Buffers) {
    if (!g_remix.dxvk_CreateD3D9 || !g_remix.dxvk_RegisterD3D9Device) {
      std::printf("FAILED: the runtime has no D3D9 device slots\n");
      return 1;
    }
    IDirect3D9Ex* d3d9 = nullptr;
    check(g_remix.dxvk_CreateD3D9(0, &d3d9), "dxvk_CreateD3D9");
    D3DPRESENT_PARAMETERS pp {};
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = hwnd;
    pp.Windowed = TRUE;
    if (!d3d9 || FAILED(d3d9->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp,
                                             nullptr, &d3d9Device)) || !d3d9Device) {
      std::printf("FAILED: CreateDeviceEx\n");
      return 1;
    }
    check(g_remix.dxvk_RegisterD3D9Device(d3d9Device), "dxvk_RegisterD3D9Device");
  } else {
    remixapi_StartupInfo startup {};
    startup.sType = REMIXAPI_STRUCT_TYPE_STARTUP_INFO;
    startup.hwnd = hwnd;
    check(g_remix.Startup(&startup), "Startup");
  }
  g_remix.SetConfigVariable("rtx.fallbackLightMode", "0");
  g_remix.SetConfigVariable("rtx.hostImport.enableInPlaceTextureReplace", "True");
  if (farWorld) {
    far_world::install(createRetained, updateRetained, updateRetainedMany, drawRetained);
  } else if (far_world::g.door != far_world::Door::None || far_world::g.step > 0) {
    std::printf("--origin-door and --origin-step need --far-world (0 0 0 leaves the scene where it is)\n");
    return 2;
  }

  // --vram-budget: the budget, a short relax time so the case does not wait 600 frames per level, and a log line
  // every 60 frames.
  auto getPressure = reinterpret_cast<PFN_remixapi_GetMemoryPressure>(proc("remixapi_GetMemoryPressure"));
  struct VramCase {
    int phase = 0;
    int phaseStart = 0;
    uint64_t budget = 0;
    uint64_t nextHash = 0x7000000000000000ull;
    std::vector<remixapi_TextureHandle> textures;
    std::vector<uint8_t> pixels;
    uint32_t maxLevel = 0;
    bool failed = false;
    bool done = false;
  } vram;
  // The runtime's own pressure level, from the last [VramBudget] line of its log, or -1 without one.
  const auto loggedVramLevel = [&]() {
    FILE* f = _wfopen((runtime / "rtx-remix" / "logs" / "remix-dxvk.log").wstring().c_str(), L"rb");
    if (!f) {
      return -1;
    }
    std::string text;
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
      text.append(buf, n);
    }
    std::fclose(f);
    const size_t line = text.rfind("[VramBudget] frame ");
    const size_t level = line == std::string::npos ? line : text.find(" level ", line);
    return level == std::string::npos ? -1 : std::atoi(text.c_str() + level + 7);
  };
  if (vramBudgetMB > 0) {
    if (!getPressure) {
      std::printf("FAILED: no remixapi_GetMemoryPressure export\n");
      return 1;
    }
    g_remix.SetConfigVariable("rtx.vramBudget.budgetOverrideMB", std::to_string(vramBudgetMB).c_str());
    g_remix.SetConfigVariable("rtx.vramBudget.relaxFrames", "60");
    g_remix.SetConfigVariable("rtx.vramBudget.logIntervalFrames", "60");
    vram.budget = uint64_t(vramBudgetMB) << 20;
    vram.pixels.assign(size_t(1024) * 1024 * 4, 0x80);
  }

  // D3D11 import of one 2D texture with a full mip chain (data: mips sequential, tightly packed).
  auto importD3D11 = [&](DXGI_FORMAT format, uint32_t size, uint32_t blockBytes, const std::vector<uint8_t>& data, D3D11_USAGE usage,
                         uint32_t maxDimension, uint64_t hash, remixapi_TextureHandle replaceHandle) {
    const bool bc = blockBytes != 0;
    std::vector<D3D11_SUBRESOURCE_DATA> init;
    size_t offset = 0;
    uint32_t mips = 0;
    for (uint32_t s = size; ; s = std::max(1u, s / 2)) {
      const uint32_t pitch = bc ? std::max(1u, (s + 3) / 4) * blockBytes : s * 4;
      const uint32_t rows = bc ? std::max(1u, (s + 3) / 4) : s;
      init.push_back({ data.data() + offset, pitch, 0 });
      offset += size_t(pitch) * rows;
      ++mips;
      if (s == 1) {
        break;
      }
    }
    D3D11_TEXTURE2D_DESC td {};
    td.Width = size; td.Height = size; td.MipLevels = mips; td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = usage;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(device->CreateTexture2D(&td, init.data(), &tex))) {
      std::printf("FAILED: CreateTexture2D format %d\n", int(format));
      std::exit(1);
    }
    remixapi_D3D11TextureToken token = nullptr;
    check(prepareEx(tex, uint32_t(format), maxDimension, &token), "PrepareD3D11TextureEx");
    if (replaceHandle) {
      auto replace = reinterpret_cast<PFN_remixapi_ReplaceD3D11TextureEx>(GetProcAddress(dll, "remixapi_ReplaceD3D11TextureEx"));
      check(replace(token, replaceHandle, REMIXAPI_TEXTURE_ENCODING_NONE), "ReplaceD3D11TextureEx");
    } else {
      remixapi_TextureHandle h;
      check(importEx(token, hash, REMIXAPI_TEXTURE_ENCODING_NONE, &h), "ImportD3D11TextureEx");
    }
    release(token);
    tex->Release();
  };
  // Deterministic bytes for block-compressed textures (any bytes decode to something).
  auto blocks = [](uint32_t size, uint32_t blockBytes, uint32_t seed) {
    std::vector<uint8_t> out;
    for (uint32_t s = size; ; s = std::max(1u, s / 2)) {
      const size_t n = size_t(std::max(1u, (s + 3) / 4)) * std::max(1u, (s + 3) / 4) * blockBytes;
      for (size_t i = 0; i < n; ++i) {
        seed = seed * 1664525u + 1013904223u;
        out.push_back(uint8_t(seed >> 24));
      }
      if (s == 1) {
        break;
      }
    }
    return out;
  };
  const uint64_t bc7TexHash = 0x6000000000000003ull, bc1TexHash = 0x6000000000000004ull;
  if (d3d11) {
    importD3D11(DXGI_FORMAT_BC7_UNORM, 128, 16, blocks(128, 16, 7), D3D11_USAGE_IMMUTABLE, 0, bc7TexHash, nullptr);
    importD3D11(DXGI_FORMAT_BC1_UNORM_SRGB, 64, 8, blocks(64, 8, 1), D3D11_USAGE_DEFAULT, 0, bc1TexHash, nullptr);
  }

  // Textures: ground via CreateTexture; cube via D3D11 import (or CreateTexture).
  const uint64_t groundTexHash = 0x6000000000000001ull, cubeTexHash = 0x6000000000000002ull;
  {
    uint32_t mips;
    std::vector<uint8_t> px = checker(256, mips, 200, 200, 200, 40, 40, 40);
    remixapi_TextureInfo ti {};
    ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
    ti.hash = groundTexHash;
    ti.width = 256; ti.height = 256; ti.depth = 1; ti.mipLevels = mips;
    ti.format = REMIXAPI_FORMAT_R8G8B8A8_UNORM;
    ti.data = px.data();
    ti.dataSize = px.size();
    remixapi_TextureHandle h;
    check(g_remix.CreateTexture(&ti, &h), "CreateTexture ground");
  }
  {
    uint32_t mips;
    std::vector<uint8_t> px = checker(128, mips, 220, 60, 30, 240, 200, 40);
    if (d3d11) {
      std::vector<D3D11_SUBRESOURCE_DATA> init(mips);
      size_t offset = 0;
      for (uint32_t m = 0, s = 128; m < mips; ++m, s = std::max(1u, s / 2)) {
        init[m].pSysMem = px.data() + offset;
        init[m].SysMemPitch = s * 4;
        offset += size_t(s) * s * 4;
      }
      D3D11_TEXTURE2D_DESC td {};
      td.Width = 128; td.Height = 128; td.MipLevels = mips; td.ArraySize = 1;
      td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      td.SampleDesc.Count = 1;
      td.Usage = D3D11_USAGE_IMMUTABLE;
      td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      ID3D11Texture2D* tex = nullptr;
      if (FAILED(device->CreateTexture2D(&td, init.data(), &tex))) {
        std::printf("FAILED: CreateTexture2D\n");
        return 1;
      }
      remixapi_D3D11TextureToken token = nullptr;
      check(prepareEx(tex, DXGI_FORMAT_R8G8B8A8_UNORM, 64, &token), "PrepareD3D11TextureEx");
      remixapi_TextureHandle h;
      check(importEx(token, cubeTexHash, REMIXAPI_TEXTURE_ENCODING_NONE, &h), "ImportD3D11TextureEx");
      release(token);
      tex->Release();
    } else {
      remixapi_TextureInfo ti {};
      ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
      ti.hash = cubeTexHash;
      ti.width = 128; ti.height = 128; ti.depth = 1; ti.mipLevels = mips;
      ti.format = REMIXAPI_FORMAT_R8G8B8A8_UNORM;
      ti.data = px.data();
      ti.dataSize = px.size();
      remixapi_TextureHandle h;
      check(g_remix.CreateTexture(&ti, &h), "CreateTexture cube");
    }
  }

  // Materials.
  const std::wstring groundPath = hashPath(groundTexHash), cubePath = hashPath(cubeTexHash);
  remixapi_MaterialHandle groundMat = nullptr, cubeMat = nullptr, blueMat = nullptr;
  {
    remixapi_MaterialInfoOpaqueEXT opaque {};
    opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
    opaque.albedoConstant = { 1, 1, 1 };
    opaque.opacityConstant = 1;
    opaque.alphaTestType = 7;  // always pass (0 = never: invisible)
    opaque.useDrawCallAlphaState = 1;
    opaque.roughnessConstant = 0.6f;
    opaque.metallicConstant = 0;
    opaque.enableDlssControlMask = 1;
    opaque.dlssControlMaskIntensity = 1;
    opaque.dlssControlMaskToneStrength = 1;
    opaque.dlssControlMaskStructuralStrength = 1;
    remixapi_MaterialInfo mi {};
    mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
    mi.pNext = &opaque;
    mi.hash = 0x7000000000000001ull;
    mi.albedoTexture = groundPath.c_str();
    mi.emissiveColorConstant = { 0, 0, 0 };
    mi.filterMode = 1;
    mi.wrapModeU = 1;
    mi.wrapModeV = 1;
    check(g_remix.CreateMaterial(&mi, &groundMat), "CreateMaterial ground");
    mi.hash = 0x7000000000000002ull;
    mi.albedoTexture = cubePath.c_str();
    opaque.roughnessConstant = 0.3f;
    check(g_remix.CreateMaterial(&mi, &cubeMat), "CreateMaterial cube");
    mi.hash = 0x7000000000000003ull;
    mi.albedoTexture = nullptr;
    opaque.albedoConstant = { 0.1f, 0.3f, 0.9f };
    opaque.metallicConstant = 0.8f;
    check(g_remix.CreateMaterial(&mi, &blueMat), "CreateMaterial blue");
  }
  remixapi_MaterialHandle bc7Mat = nullptr, bc1Mat = nullptr;
  const std::wstring bc7Path = hashPath(bc7TexHash), bc1Path = hashPath(bc1TexHash);
  if (d3d11) {
    remixapi_MaterialInfoOpaqueEXT opaque {};
    opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
    opaque.albedoConstant = { 1, 1, 1 };
    opaque.opacityConstant = 1;
    opaque.alphaTestType = 7;  // always pass (0 = never: invisible)
    opaque.useDrawCallAlphaState = 1;
    opaque.roughnessConstant = 0.5f;
    opaque.enableDlssControlMask = 1;
    opaque.dlssControlMaskIntensity = 1;
    opaque.dlssControlMaskToneStrength = 1;
    opaque.dlssControlMaskStructuralStrength = 1;
    remixapi_MaterialInfo mi {};
    mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
    mi.pNext = &opaque;
    mi.hash = 0x7000000000000004ull;
    mi.albedoTexture = bc7Path.c_str();
    mi.filterMode = 1;
    mi.wrapModeU = 1;
    mi.wrapModeV = 1;
    check(g_remix.CreateMaterial(&mi, &bc7Mat), "CreateMaterial bc7");
    mi.hash = 0x7000000000000005ull;
    mi.albedoTexture = bc1Path.c_str();
    check(g_remix.CreateMaterial(&mi, &bc1Mat), "CreateMaterial bc1");
  }

  // Meshes.
  remixapi_MeshHandle groundMesh = nullptr, cubeMesh = nullptr, skinnedMesh = nullptr;
  {
    remixapi_HardcodedVertex gv[4] = {
      vertex(-10, 0, -10, 0, 1, 0, 0, 0), vertex(10, 0, -10, 0, 1, 0, 4, 0),
      vertex(10, 0, 10, 0, 1, 0, 4, 4), vertex(-10, 0, 10, 0, 1, 0, 0, 4) };
    uint32_t gi[6] = { 0, 2, 1, 0, 3, 2 };
    remixapi_MeshInfoSurfaceTriangles s {};
    s.vertices_values = gv; s.vertices_count = 4;
    s.indices_values = gi; s.indices_count = 6;
    s.material = groundMat;
    remixapi_MeshInfo mi {};
    mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
    mi.hash = 0x8000000000000001ull;
    mi.surfaces_values = &s;
    mi.surfaces_count = 1;
    check(g_remix.CreateMesh(&mi, &groundMesh), "CreateMesh ground");

    std::vector<remixapi_HardcodedVertex> cv;
    std::vector<uint32_t> ci;
    cube(cv, ci);
    s.vertices_values = cv.data(); s.vertices_count = cv.size();
    s.indices_values = ci.data(); s.indices_count = ci.size();
    s.material = cubeMat;
    mi.hash = 0x8000000000000002ull;
    check(g_remix.CreateMesh(&mi, &cubeMesh), "CreateMesh cube");

    if (skinnedCount > 0) {
      std::vector<remixapi_HardcodedVertex> sv = cv;
      std::vector<uint32_t> si = ci;
      if (skinnedDense) {
        sv.clear();
        si.clear();
        denseCube(sv, si, 16);
      }
      s.vertices_values = sv.data(); s.vertices_count = sv.size();
      s.indices_values = si.data(); s.indices_count = si.size();
      // Bone 0 holds the bottom half, bone 1 the top half.
      std::vector<float> weights(sv.size(), 1.f);
      std::vector<uint32_t> bones(sv.size());
      for (size_t v = 0; v < sv.size(); ++v) {
        bones[v] = sv[v].position[1] > 0.f ? 1u : 0u;
      }
      s.skinning_hasvalue = 1;
      s.skinning_value.bonesPerVertex = 1;
      s.skinning_value.blendWeights_values = weights.data();
      s.skinning_value.blendWeights_count = uint32_t(weights.size());
      s.skinning_value.blendIndices_values = bones.data();
      s.skinning_value.blendIndices_count = uint32_t(bones.size());
      mi.hash = 0x8000000000000003ull;
      check(g_remix.CreateMesh(&mi, &skinnedMesh), "CreateMesh skinned cube");
      s.skinning_hasvalue = 0;
    }
  }

  // Lights.
  remixapi_LightHandle sphereLight = nullptr, sunLight = nullptr;
  {
    remixapi_LightInfoSphereEXT sphere {};
    sphere.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT;
    sphere.position = { 2, 4, -2 };
    sphere.radius = 0.3f;
    sphere.volumetricRadianceScale = 1;
    remixapi_LightInfo li {};
    li.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
    li.pNext = &sphere;
    li.hash = 0x9000000000000001ull;
    li.radiance = { 400, 350, 300 };
    check(g_remix.CreateLight(&li, &sphereLight), "CreateLight sphere");
    remixapi_LightInfoDistantEXT sun {};
    sun.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT;
    sun.direction = { -0.4f, -0.8f, 0.45f };
    sun.angularDiameterDegrees = 0.5f;
    sun.volumetricRadianceScale = 1;
    li.pNext = &sun;
    li.hash = 0x9000000000000002ull;
    li.radiance = { 4, 4, 3.6f };
    check(g_remix.CreateLight(&li, &sunLight), "CreateLight sun");
  }

  // --light-updates: a grid of persistent sphere lights.
  constexpr int kGridLights = 1000;
  std::vector<remixapi_LightHandle> gridLights;
  const auto gridLightInfo = [](int k, float wobble, remixapi_LightInfoSphereEXT& sphere, remixapi_LightInfo& li) {
    sphere = {};
    sphere.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT;
    sphere.position = { -9.5f + 0.6f * float(k % 32) + wobble, 0.3f + 0.2f * float((k / 32) % 4), -9.5f + 0.6f * float(k / 128) };
    sphere.radius = 0.03f;
    sphere.volumetricRadianceScale = 1;
    li = {};
    li.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO;
    li.pNext = &sphere;
    li.hash = 0x9100000000000000ull + uint64_t(k);
    li.radiance = { 20.f + float(k % 7) * 5.f, 15.f, 10.f + float(k % 5) * 5.f };
  };
  if (lightUpdates >= 0) {
    gridLights.resize(kGridLights);
    for (int k = 0; k < kGridLights; ++k) {
      remixapi_LightInfoSphereEXT sphere;
      remixapi_LightInfo li;
      gridLightInfo(k, 0.f, sphere, li);
      check(g_remix.CreateLight(&li, &gridLights[k]), "CreateLight grid");
    }
  }

  if (clustersCount > 0) {
    std::vector<remixapi_HardcodedVertex> cv;
    std::vector<uint32_t> ci;
    remixapi_MaterialHandle clusterMat = cubeMat;
    if (alphaCutout) {
      // Alpha-tested cubes with known per-triangle opacity classes (rtx.alphaBake.census).
      cutoutCube(cv, ci);
      constexpr uint64_t kCutoutTexHash = 0x6000000000000010ull;
      std::vector<uint8_t> px = cutoutTexture(128);
      remixapi_TextureInfo ti {};
      ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
      ti.hash = kCutoutTexHash;
      ti.width = 128; ti.height = 128; ti.depth = 1; ti.mipLevels = 1;
      ti.format = REMIXAPI_FORMAT_R8G8B8A8_UNORM;
      ti.data = px.data();
      ti.dataSize = px.size();
      remixapi_TextureHandle th;
      check(g_remix.CreateTexture(&ti, &th), "CreateTexture cutout");
      const std::wstring cutoutPath = hashPath(kCutoutTexHash);
      remixapi_MaterialInfoOpaqueEXT opaque {};
      opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
      opaque.albedoConstant = { 1, 1, 1 };
      opaque.opacityConstant = 1;
      opaque.alphaTestType = 4;          // greater
      opaque.alphaReferenceValue = 127;
      opaque.useDrawCallAlphaState = 0;
      opaque.roughnessConstant = 0.6f;
      remixapi_MaterialInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
      mi.pNext = &opaque;
      mi.hash = 0x7000000000000010ull;
      mi.albedoTexture = cutoutPath.c_str();
      mi.filterMode = 0;
      mi.wrapModeU = 1;
      mi.wrapModeV = 1;
      check(g_remix.CreateMaterial(&mi, &clusterMat), "CreateMaterial cutout");
    } else {
      cube(cv, ci);
    }
    const int n = clustersCount;
    const int side = int(std::ceil(std::sqrt(double(n))));
    std::vector<remixapi_MeshHandle> meshes(n);
    std::vector<uint64_t> field(n);
    std::vector<remixapi_Transform> transforms(n);
    std::vector<uint32_t> generation(n, 0);
    // A streamed-in object is a new mesh (new hash) at the same place, as when a cell reloads.
    const auto createMesh = [&](int i) {
      remixapi_MeshInfoSurfaceTriangles s {};
      s.vertices_values = cv.data(); s.vertices_count = cv.size();
      s.indices_values = ci.data(); s.indices_count = ci.size();
      s.material = clusterMat;
      remixapi_MeshInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
      mi.hash = 0x9000000000000000ull + (uint64_t(generation[i]) << 32) + uint64_t(i);
      mi.surfaces_values = &s;
      mi.surfaces_count = 1;
      check(g_remix.CreateMesh(&mi, &meshes[i]), "CreateMesh cluster cube");
    };
    for (int i = 0; i < n; ++i) {
      remixapi_MeshInfoSurfaceTriangles s {};
      s.vertices_values = cv.data(); s.vertices_count = cv.size();
      s.indices_values = ci.data(); s.indices_count = ci.size();
      s.material = clusterMat;
      remixapi_MeshInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
      mi.hash = 0x9000000000000000ull + uint64_t(i);
      mi.surfaces_values = &s;
      mi.surfaces_count = 1;
      check(g_remix.CreateMesh(&mi, &meshes[i]), "CreateMesh cluster cube");
      const float x = 1.5f * float(i % side) - 0.75f * float(side);
      const float z = 1.5f * float(i / side) - 0.75f * float(side);
      transforms[i] = translate(x, 0.5f, z, 0.8f);
    }
    const auto createOne = [&](int i) {
      remixapi_InstanceInfo ii {};
      ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      ii.mesh = meshes[i];
      ii.transform = transforms[i];
      check(createRetained(&ii, &field[i]), "CreateRetainedInstance cluster cube");
    };
    // --alpha-cutout cubes are drawn with DrawInstance every frame: the OMM manager only bakes for
    // instances it sees updated, and retained direct-lane instances never get an OMM.
    for (int i = 0; i < n && !alphaCutout; ++i) {
      createOne(i);
    }
    const int streamStart = 40, streamEnd = std::max(streamStart, frames - 60);
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    std::vector<double> ms(frames, 0.0);
    int next = 0;
    for (int frame = 0; frame < frames; ++frame) {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      QueryPerformanceCounter(&t0);
      if (streamPerFrame > 0 && frame >= streamStart && frame < streamEnd) {
        for (int k = 0; k < streamPerFrame; ++k) {
          const int i = next;
          next = (next + 1) % n;
          if (createFirst) {
            const remixapi_MeshHandle oldMesh = meshes[i];
            uint64_t oldInstance = field[i];
            ++generation[i];
            createMesh(i);
            createOne(i);
            destroyRetained(&oldInstance, 1);
            g_remix.DestroyMesh(oldMesh);
            continue;
          }
          destroyRetained(&field[i], 1);
          g_remix.DestroyMesh(meshes[i]);
          ++generation[i];
          createMesh(i);
          createOne(i);
        }
      }
      if (moversCount > 0 && frame >= streamStart && frame < streamEnd) {
        // Mover m (cube m * n / M) moves on frames phase..phase+2 of each period, then rests.
        std::vector<remixapi_RetainedInstanceUpdate> ups;
        const int m = std::min(moversCount, n);
        for (int k = 0; k < m; ++k) {
          const int i = int((int64_t(k) * n) / m);
          const int phase = (k * 7) % moverPeriod;
          const int t = (frame - streamStart + moverPeriod - phase) % moverPeriod;
          if (t >= 3) {
            continue;
          }
          remixapi_RetainedInstanceUpdate up {};
          up.handle = field[i];
          up.flags = REMIXAPI_RETAINED_UPDATE_TRANSFORM;
          // Alternate bursts slide the cube up and back down, so it stays near its grid spot.
          const int burst = (frame - streamStart + moverPeriod - phase) / moverPeriod;
          const float lift = 0.05f * float((burst & 1) ? 3 - t - 1 : t + 1);
          transforms[i].matrix[1][3] = 0.5f + lift;
          up.transform = transforms[i];
          ups.push_back(up);
        }
        if (!ups.empty()) {
          check(updateRetainedMany(ups.data(), uint32_t(ups.size())), "UpdateRetainedInstances movers");
        }
      }
      remixapi_CameraInfoParameterizedEXT cam {};
      cam.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT;
      const float h = 0.9f * float(side);
      cam.position = { fly ? flyX(frame, frames, h) : 0.f, h, -h };
      cam.forward = { 0.f, -0.707f, 0.707f };
      cam.right = { 1.f, 0.f, 0.f };
      cam.up = { 0.f, 0.707f, 0.707f };
      cam.fovYInDegrees = 60;
      cam.aspect = float(width) / float(height);
      cam.nearPlane = 0.1f;
      cam.farPlane = 1000;
      remixapi_CameraInfo cinfo {};
      cinfo.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO;
      cinfo.pNext = &cam;
      cinfo.type = REMIXAPI_CAMERA_TYPE_WORLD;
      check(g_remix.SetupCamera(&cinfo), "SetupCamera");
      remixapi_InstanceInfo ground {};
      ground.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      ground.mesh = groundMesh;
      ground.transform = translate(0, 0, 0, 0.1f * float(side));
      ground.doubleSided = 1;
      check(g_remix.DrawInstance(&ground), "DrawInstance ground");
      if (alphaCutout) {
        for (int i = 0; i < n; ++i) {
          remixapi_InstanceInfo ii {};
          ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
          ii.mesh = meshes[i];
          ii.transform = transforms[i];
          check(g_remix.DrawInstance(&ii), "DrawInstance cutout cube");
        }
      }
      check(drawRetained(nullptr), "DrawRetainedInstances");
      check(g_remix.DrawLightInstance(sunLight), "DrawLightInstance sun");
      if (d3d11) {
        ID3D11Texture2D* backbuffer = nullptr;
        swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backbuffer));
        check(renderD3D11(backbuffer, 1), "RenderD3D11");
        backbuffer->Release();
        swapchain->Present(0, 0);
      } else {
        remixapi_PresentInfo pi {};
        pi.sType = REMIXAPI_STRUCT_TYPE_PRESENT_INFO;
        check(g_remix.Present(&pi), "Present");
      }
      QueryPerformanceCounter(&t1);
      ms[frame] = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(freq.QuadPart);
    }
    const auto stats = [&](const char* name, int a, int b) {
      a = std::max(a, 10);
      b = std::min(b, frames);
      if (b <= a) {
        return;
      }
      std::vector<double> sorted(ms.begin() + a, ms.begin() + b);
      std::sort(sorted.begin(), sorted.end());
      std::printf("host frame CPU %s (frames %d-%d): p50 %.2f ms, p99 %.2f ms, max %.2f ms\n", name, a, b - 1,
                  sorted[sorted.size() / 2], sorted[std::min(sorted.size() - 1, size_t(0.99 * double(sorted.size())))],
                  sorted.back());
    };
    stats("steady", 10, streamStart);
    stats("streaming", streamStart, streamEnd);
    stats("after", streamEnd, frames);
    if (!alphaCutout) {
      destroyRetained(field.data(), uint32_t(field.size()));
    }
    g_remix.Shutdown();
    if (swapchain) {
      swapchain->Release();
    }
    if (context) {
      context->Release();
    }
    if (device) {
      device->Release();
    }
    std::printf("testhost: %d frames done (clusters %d, stream %d, movers %d / %d, %s)\n", frames, n, streamPerFrame,
                moversCount, moverPeriod, d3d11 ? "d3d11" : "d3d9");
    return 0;
  }

  // Retained instances: two cubes, one with a material override.
  uint64_t retained[2] = {};
  if (originShift) {
    // A field of static cubes around the origin-grid line x = 3 * 16384, the camera crossing it mid-run.
    constexpr float kGrid = 16384.f;
    constexpr float kLine = 3.f * kGrid;
    constexpr int kSide = 40;
    std::vector<uint64_t> field(instanced ? kSide : kSide * kSide);
    remixapi_InstanceInfo ii {};
    ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ii.mesh = cubeMesh;
    if (instanced) {
      std::vector<remixapi_Transform> row(kSide);
      for (int x = 0; x < kSide; ++x) {
        row[x] = translate(3.f * float(x), 0.f, 0.f);
      }
      remixapi_InstanceInfoGpuInstancingEXT gi {};
      gi.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT;
      gi.instanceTransforms_values = row.data();
      gi.instanceTransforms_count = uint32_t(row.size());
      ii.pNext = &gi;
      for (int z = 0; z < kSide; ++z) {
        ii.transform = translate(kLine - 60.f, 0.5f, -60.f + 3.f * float(z));
        check(createRetained(&ii, &field[z]), "CreateRetainedInstance instanced row");
      }
      ii.pNext = nullptr;
    } else {
      std::vector<remixapi_HardcodedVertex> dv;
      std::vector<uint32_t> di;
      if (distinctMeshes) {
        cube(dv, di);
      }
      for (int z = 0; z < kSide; ++z) {
        for (int x = 0; x < kSide; ++x) {
          if (distinctMeshes) {
            remixapi_MeshInfoSurfaceTriangles s {};
            s.vertices_values = dv.data(); s.vertices_count = dv.size();
            s.indices_values = di.data(); s.indices_count = di.size();
            s.material = cubeMat;
            remixapi_MeshInfo mi {};
            mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
            mi.hash = 0xA000000000000000ull + uint64_t(z * kSide + x);
            mi.surfaces_values = &s;
            mi.surfaces_count = 1;
            remixapi_MeshHandle mesh = nullptr;
            check(g_remix.CreateMesh(&mi, &mesh), "CreateMesh field");
            ii.mesh = mesh;
          }
          ii.transform = translate(kLine - 60.f + 3.f * float(x), 0.5f, -60.f + 3.f * float(z));
          check(createRetained(&ii, &field[z * kSide + x]), "CreateRetainedInstance field");
        }
      }
    }
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    std::vector<double> ms(frames, 0.0);
    int shiftFrame = -1;
    float lastOrigin = -1.f;
    for (int frame = 0; frame < frames; ++frame) {
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      QueryPerformanceCounter(&t0);
      // From 60 units before the line to 60 after, then hold the last 30 frames.
      const int t = std::min(frame, std::max(0, frames - 30));
      const float camX = kLine - 60.f + 120.f * float(t) / float(std::max(1, frames - 30));
      const float origin = std::floor(camX / kGrid) * kGrid;
      remixapi_CameraInfoFrameEventsEXT events {};
      events.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT;
      bool shifted = false;
      if (lastOrigin >= 0.f && origin != lastOrigin) {
        shiftFrame = frame;
        shifted = true;
        events.flags = REMIXAPI_CAMERA_FRAME_EVENT_ORIGIN_SHIFT;
        events.originShift = { lastOrigin - origin, 0.f, 0.f };
        std::printf("origin shift at frame %d: %.0f -> %.0f\n", frame, lastOrigin, origin);
      }
      lastOrigin = origin;
      remixapi_CameraInfoParameterizedEXT cam {};
      cam.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT;
      cam.position = { camX - origin, 6.f, -20.f };
      cam.forward = { 0.f, -0.3f, 0.954f };
      cam.right = { 1.f, 0.f, 0.f };
      cam.up = { 0.f, 0.954f, 0.3f };
      cam.fovYInDegrees = 60;
      cam.aspect = float(width) / float(height);
      cam.nearPlane = 0.1f;
      cam.farPlane = 1000;
      remixapi_CameraInfo ci {};
      ci.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO;
      ci.pNext = &cam;
      ci.type = REMIXAPI_CAMERA_TYPE_WORLD;
      if (cameraEvents && shifted) {
        cam.pNext = &events;
      }
      check(g_remix.SetupCamera(&ci), "SetupCamera");
      remixapi_InstanceInfo ground {};
      ground.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      ground.mesh = groundMesh;
      ground.transform = translate(kLine - origin, 0, 0, 10.f);
      ground.doubleSided = 1;
      check(g_remix.DrawInstance(&ground), "DrawInstance ground");
      const float originXYZ[3] = { origin, 0.f, 0.f };
      check(drawRetained(originXYZ), "DrawRetainedInstances");
      check(g_remix.DrawLightInstance(sunLight), "DrawLightInstance sun");
      if (d3d11) {
        ID3D11Texture2D* backbuffer = nullptr;
        swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backbuffer));
        check(renderD3D11(backbuffer, 1), "RenderD3D11");
        backbuffer->Release();
        swapchain->Present(0, 0);
      } else {
        remixapi_PresentInfo pi {};
        pi.sType = REMIXAPI_STRUCT_TYPE_PRESENT_INFO;
        check(g_remix.Present(&pi), "Present");
      }
      QueryPerformanceCounter(&t1);
      ms[frame] = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(freq.QuadPart);
    }
    std::vector<double> sorted(ms.begin() + std::min(frames, 10), ms.end());
    std::sort(sorted.begin(), sorted.end());
    if (!sorted.empty()) {
      std::printf("host frame CPU: p50 %.2f ms, p99 %.2f ms, max %.2f ms\n", sorted[sorted.size() / 2],
                  sorted[std::min(sorted.size() - 1, size_t(0.99 * double(sorted.size())))], sorted.back());
    }
    if (shiftFrame >= 0) {
      for (int f = std::max(0, shiftFrame - 3); f < std::min(frames, shiftFrame + 6); ++f) {
        std::printf("  frame %d: %.2f ms%s\n", f, ms[f], f == shiftFrame ? "  <- origin shift" : "");
      }
    }
    destroyRetained(field.data(), uint32_t(field.size()));
    g_remix.Shutdown();
    if (swapchain) {
      swapchain->Release();
    }
    if (context) {
      context->Release();
    }
    if (device) {
      device->Release();
    }
    std::printf("testhost: %d frames done (origin shift, %s)\n", frames, d3d11 ? "d3d11" : "d3d9");
    return 0;
  }
  {
    remixapi_InstanceInfo ii {};
    ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ii.mesh = cubeMesh;
    ii.transform = translate(-2.5f, 0.5f, 1.5f);
    ii.doubleSided = 0;
    remixapi_InstanceInfoMaterialOverrideEXT ov {};
    ov.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
    ov.material = bc7Mat;
    ii.pNext = bc7Mat ? &ov : nullptr;
    check(createRetained(&ii, &retained[0]), "CreateRetainedInstance 0");
    ov.material = blueMat;
    ii.pNext = &ov;
    ii.transform = translate(2.5f, 0.75f, 1.5f, 1.5f);
    check(createRetained(&ii, &retained[1]), "CreateRetainedInstance 1");
  }
  // --asset-key: a second cube mesh keyed by the host, reaching the cube's mod through an alias.
  remixapi_MeshHandle keyedMesh = nullptr;
  uint64_t keyedInstance = 0;
  if (assetKey) {
    std::vector<remixapi_HardcodedVertex> kv;
    std::vector<uint32_t> ki;
    cube(kv, ki);
    remixapi_MeshInfoSurfaceTriangles ks {};
    ks.vertices_values = kv.data(); ks.vertices_count = kv.size();
    ks.indices_values = ki.data(); ks.indices_count = ki.size();
    ks.material = cubeMat;
    const uint64_t aliases[1] = { 0x8000000000000002ull };
    remixapi_AssetKeyEXT key {};
    key.sType = REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT;
    key.key = 0x0A55E70000000001ull;
    key.aliases_values = aliases;
    key.aliases_count = 1;
    key.assetName = "testhost/keyed_cube";
    remixapi_MeshInfo kmi {};
    kmi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
    kmi.pNext = &key;
    kmi.hash = 0x8000000000000010ull;
    kmi.surfaces_values = &ks;
    kmi.surfaces_count = 1;
    check(g_remix.CreateMesh(&kmi, &keyedMesh), "CreateMesh keyed");
    remixapi_InstanceInfo ki2 {};
    ki2.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ki2.mesh = keyedMesh;
    ki2.transform = translate(0.f, 0.5f, -4.f);
    check(createRetained(&ki2, &keyedInstance), "CreateRetainedInstance keyed");
  }

  // --mesh-buffers (docs/frontend-conformance.md, the mesh-buffers row).
  CaseCalls meshCase { "mesh-buffers" };
  uint64_t meshBufferInstances[4] = {};
  if (meshBuffers) {
    if (!g_remix.QueryFormatSupport || !g_remix.CreateBufferFromData || !g_remix.ImportD3D11Buffer ||
        !g_remix.ReleaseBuffer || !g_remix.CreateMeshFromBuffers) {
      std::printf("FAILED: the runtime has no 1.2 buffer mesh slots\n");
      return 1;
    }
    std::vector<remixapi_HardcodedVertex> bv;
    std::vector<uint32_t> bi;
    cube(bv, bi);
    const uint32_t vertexCount = uint32_t(bv.size());
    const uint32_t indexCount = uint32_t(bi.size());

    remixapi_MeshHandle referenceMesh = nullptr;
    {
      remixapi_MeshInfoSurfaceTriangles rs {};
      rs.vertices_values = bv.data(); rs.vertices_count = bv.size();
      rs.indices_values = bi.data(); rs.indices_count = bi.size();
      rs.material = cubeMat;
      remixapi_MeshInfo rmi {};
      rmi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
      rmi.hash = 0x8000000000000030ull;
      rmi.surfaces_values = &rs;
      rmi.surfaces_count = 1;
      check(g_remix.CreateMesh(&rmi, &referenceMesh), "CreateMesh mesh-buffers reference");
    }

    const auto supported = [&](uint32_t use, uint32_t format) {
      remixapi_Bool out = 0;
      meshCase.expect(g_remix.QueryFormatSupport(use, format, &out), kOk, "QueryFormatSupport");
      return out == 1;
    };
    meshCase.expect(supported(REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_POSITION, 97) ? kOk : kInvalid, kOk,
                    "half4 positions are supported");
    meshCase.expect(supported(REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_TANGENT, 106) ? kInvalid : kOk, kOk,
                    "tangents are not supported");

    // B: the remixapi_HardcodedVertex layout and 32-bit indices, from host data.
    constexpr remixapi_BufferId kFloatVertices = 0xB0F1;
    constexpr remixapi_BufferId kFloatIndices = 0xB0F2;
    meshCase.expect(g_remix.CreateBufferFromData(bv.data(), bv.size() * sizeof(bv[0]), kFloatVertices, REMIXAPI_BUFFER_FLAG_IMMUTABLE),
                    kOk, "CreateBufferFromData float vertices");
    meshCase.expect(g_remix.CreateBufferFromData(bi.data(), bi.size() * sizeof(bi[0]), kFloatIndices, REMIXAPI_BUFFER_FLAG_IMMUTABLE),
                    kOk, "CreateBufferFromData float indices");
    meshCase.expect(g_remix.CreateBufferFromData(bi.data(), bi.size() * sizeof(bi[0]), kFloatIndices, 0),
                    REMIXAPI_ERROR_CODE_LIVE_OBJECT, "CreateBufferFromData live id");

    remixapi_VertexStream floatStream {};
    floatStream.range.buffer = kFloatVertices;
    floatStream.stride = uint32_t(sizeof(remixapi_HardcodedVertex));
    remixapi_VertexAttribute floatAttributes[4] {};
    floatAttributes[0].semantic = REMIXAPI_VERTEX_SEMANTIC_POSITION;
    floatAttributes[0].offset = uint32_t(offsetof(remixapi_HardcodedVertex, position));
    floatAttributes[0].format = 106;  // R32G32B32_SFLOAT
    floatAttributes[1].semantic = REMIXAPI_VERTEX_SEMANTIC_NORMAL;
    floatAttributes[1].offset = uint32_t(offsetof(remixapi_HardcodedVertex, normal));
    floatAttributes[1].format = 106;
    floatAttributes[2].semantic = REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0;
    floatAttributes[2].offset = uint32_t(offsetof(remixapi_HardcodedVertex, texcoord));
    floatAttributes[2].format = 103;  // R32G32_SFLOAT
    floatAttributes[3].semantic = REMIXAPI_VERTEX_SEMANTIC_COLOR0;
    floatAttributes[3].offset = uint32_t(offsetof(remixapi_HardcodedVertex, color));
    floatAttributes[3].format = 44;   // B8G8R8A8_UNORM
    remixapi_SubmeshDesc whole {};
    whole.indexCount = indexCount;
    whole.vertexCount = vertexCount;
    whole.material = reinterpret_cast<uint64_t>(cubeMat);
    whole.boundsMin = { -0.5f, -0.5f, -0.5f };
    whole.boundsMax = { 0.5f, 0.5f, 0.5f };
    remixapi_MeshDescInfo floatDesc {};
    floatDesc.sType = REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO;
    floatDesc.hash = 0x8000000000000031ull;
    floatDesc.streams_values = &floatStream;
    floatDesc.streams_count = 1;
    floatDesc.attributes_values = floatAttributes;
    floatDesc.attributes_count = 4;
    floatDesc.indices.range.buffer = kFloatIndices;
    floatDesc.indices.indexType = 1;  // VK_INDEX_TYPE_UINT32
    floatDesc.indices.topology = 3;   // VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
    floatDesc.submeshes_values = &whole;
    floatDesc.submeshes_count = 1;
    remixapi_MeshHandle floatMesh = nullptr;
    meshCase.expect(g_remix.CreateMeshFromBuffers(&floatDesc, &floatMesh), kOk, "CreateMeshFromBuffers float layout");
    remixapi_MeshHandle ignored = nullptr;
    meshCase.expect(g_remix.CreateMeshFromBuffers(&floatDesc, &ignored), REMIXAPI_ERROR_CODE_LIVE_OBJECT, "CreateMeshFromBuffers live hash");

    // The rejections, each on a new hash.
    {
      remixapi_MeshDescInfo d = floatDesc;
      d.hash = 0x8000000000000040ull;
      remixapi_VertexStream unknownStream = floatStream;
      unknownStream.range.buffer = 0xDEAD;
      d.streams_values = &unknownStream;
      meshCase.expect(g_remix.CreateMeshFromBuffers(&d, &ignored), REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT, "CreateMeshFromBuffers unknown buffer");

      d = floatDesc;
      d.hash = 0x8000000000000041ull;
      remixapi_SubmeshDesc tooMany = whole;
      tooMany.vertexCount = vertexCount + 1;
      d.submeshes_values = &tooMany;
      meshCase.expect(g_remix.CreateMeshFromBuffers(&d, &ignored), kInvalid, "CreateMeshFromBuffers vertex range past the buffer");

      d = floatDesc;
      d.hash = 0x8000000000000042ull;
      remixapi_VertexAttribute withTangents[5] {};
      std::copy(floatAttributes, floatAttributes + 4, withTangents);
      withTangents[4].semantic = REMIXAPI_VERTEX_SEMANTIC_TANGENT;
      withTangents[4].offset = uint32_t(offsetof(remixapi_HardcodedVertex, normal));
      withTangents[4].format = 106;
      d.attributes_values = withTangents;
      d.attributes_count = 5;
      meshCase.expect(g_remix.CreateMeshFromBuffers(&d, &ignored), REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT, "CreateMeshFromBuffers tangents");

      d = floatDesc;
      d.hash = 0x8000000000000043ull;
      remixapi_VertexStream oddStride = floatStream;
      oddStride.stride = 30;
      d.streams_values = &oddStride;
      meshCase.expect(g_remix.CreateMeshFromBuffers(&d, &ignored), REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT, "CreateMeshFromBuffers odd stride");

      // A chained struct the call does not read: skipped without the strict flag, rejected with it.
      remixapi_MeshInfoRefreshGeometryEXT notRead {};
      notRead.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT;
      d = floatDesc;
      d.hash = 0x8000000000000044ull;
      d.pNext = &notRead;
      d.flags = REMIXAPI_VNEXT_FLAG_STRICT_CHAIN;
      meshCase.expect(g_remix.CreateMeshFromBuffers(&d, &ignored), REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT, "CreateMeshFromBuffers strict chain");
      d.flags = 0;
      remixapi_MeshHandle skipped = nullptr;
      meshCase.expect(g_remix.CreateMeshFromBuffers(&d, &skipped), kOk, "CreateMeshFromBuffers skipped struct");
      if (skipped) {
        g_remix.DestroyMesh(skipped);
      }
    }

    // C: one buffer holding 64 bytes of padding, the compact vertices, the texture coordinates and the 16-bit indices.
    struct CompactVertex {
      uint16_t position[4];
      int8_t   normal[4];
      uint8_t  color[4];
    };
    static_assert(sizeof(CompactVertex) == 16);
    const size_t vertexBytes = sizeof(CompactVertex) * vertexCount;
    const size_t texcoordBytes = sizeof(uint32_t) * vertexCount;
    const size_t indexBytes = sizeof(uint16_t) * indexCount;
    constexpr size_t kPad = 64;
    std::vector<uint8_t> blob(kPad + vertexBytes + texcoordBytes + indexBytes, 0xCD);
    for (uint32_t v = 0; v < vertexCount; ++v) {
      CompactVertex cv {};
      for (int c = 0; c < 3; ++c) {
        cv.position[c] = toHalf(bv[v].position[c]);
        cv.normal[c] = int8_t(std::lround(bv[v].normal[c] * 127.f));
      }
      cv.position[3] = toHalf(1.f);
      // remixapi_HardcodedVertex::color is B8G8R8A8. Stored as R8G8B8A8 bytes in B, G, R, A order, it reads back with
      // the BGRA swizzle.
      std::memcpy(cv.color, &bv[v].color, 4);
      std::memcpy(blob.data() + kPad + sizeof(CompactVertex) * v, &cv, sizeof(cv));
      const uint32_t u = uint32_t(std::lround(bv[v].texcoord[0] * 65535.f));
      const uint32_t t = uint32_t(std::lround(bv[v].texcoord[1] * 65535.f));
      const uint32_t packed = u | (t << 16);
      std::memcpy(blob.data() + kPad + vertexBytes + sizeof(uint32_t) * v, &packed, sizeof(packed));
    }
    // Two submeshes: the first half of the indices as they are, the second half stored relative to its first vertex.
    remixapi_SubmeshDesc halves[2] {};
    const uint32_t halfCount = indexCount / 2;
    for (uint32_t h = 0; h < 2; ++h) {
      uint32_t lo = UINT32_MAX;
      uint32_t hi = 0;
      for (uint32_t i = h * halfCount; i < (h + 1) * halfCount; ++i) {
        lo = std::min(lo, bi[i]);
        hi = std::max(hi, bi[i]);
      }
      remixapi_SubmeshDesc& half = halves[h];
      half.firstIndex = h * halfCount;
      half.indexCount = halfCount;
      half.baseVertex = h == 0 ? 0 : int32_t(lo);
      half.firstVertex = lo;
      half.vertexCount = hi - lo + 1;
      half.material = reinterpret_cast<uint64_t>(cubeMat);
      half.boundsMin = { 0.5f, 0.5f, 0.5f };
      half.boundsMax = { -0.5f, -0.5f, -0.5f };
      for (uint32_t v = lo; v <= hi; ++v) {
        half.boundsMin = { std::min(half.boundsMin.x, bv[v].position[0]), std::min(half.boundsMin.y, bv[v].position[1]),
                           std::min(half.boundsMin.z, bv[v].position[2]) };
        half.boundsMax = { std::max(half.boundsMax.x, bv[v].position[0]), std::max(half.boundsMax.y, bv[v].position[1]),
                           std::max(half.boundsMax.z, bv[v].position[2]) };
      }
      for (uint32_t i = h * halfCount; i < (h + 1) * halfCount; ++i) {
        const uint16_t index = uint16_t(bi[i] - uint32_t(half.baseVertex));
        std::memcpy(blob.data() + kPad + vertexBytes + texcoordBytes + sizeof(uint16_t) * i, &index, sizeof(index));
      }
    }
    constexpr remixapi_BufferId kCompactBlob = 0xB0C1;
    meshCase.expect(g_remix.CreateBufferFromData(blob.data(), blob.size(), kCompactBlob, REMIXAPI_BUFFER_FLAG_IMMUTABLE), kOk,
                    "CreateBufferFromData compact blob");
    remixapi_VertexStream compactStreams[2] {};
    compactStreams[0].range = { kCompactBlob, kPad, vertexBytes };
    compactStreams[0].stride = uint32_t(sizeof(CompactVertex));
    compactStreams[1].range = { kCompactBlob, kPad + vertexBytes, texcoordBytes };
    compactStreams[1].stride = uint32_t(sizeof(uint32_t));
    remixapi_VertexAttribute compactAttributes[4] {};
    compactAttributes[0].semantic = REMIXAPI_VERTEX_SEMANTIC_POSITION;
    compactAttributes[0].offset = uint32_t(offsetof(CompactVertex, position));
    compactAttributes[0].format = 97;  // R16G16B16A16_SFLOAT
    compactAttributes[1].semantic = REMIXAPI_VERTEX_SEMANTIC_NORMAL;
    compactAttributes[1].offset = uint32_t(offsetof(CompactVertex, normal));
    compactAttributes[1].format = 38;  // R8G8B8A8_SNORM
    compactAttributes[2].semantic = REMIXAPI_VERTEX_SEMANTIC_COLOR0;
    compactAttributes[2].offset = uint32_t(offsetof(CompactVertex, color));
    compactAttributes[2].format = 37;  // R8G8B8A8_UNORM
    compactAttributes[2].decode = REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA;
    compactAttributes[3].semantic = REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0;
    compactAttributes[3].stream = 1;
    compactAttributes[3].format = 77;  // R16G16_UNORM
    remixapi_MeshDescInfo compactDesc {};
    compactDesc.sType = REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO;
    compactDesc.hash = 0x8000000000000032ull;
    compactDesc.streams_values = compactStreams;
    compactDesc.streams_count = 2;
    compactDesc.attributes_values = compactAttributes;
    compactDesc.attributes_count = 4;
    compactDesc.indices.range = { kCompactBlob, kPad + vertexBytes + texcoordBytes, indexBytes };
    compactDesc.indices.indexType = 0;  // VK_INDEX_TYPE_UINT16
    compactDesc.indices.topology = 3;
    compactDesc.submeshes_values = halves;
    compactDesc.submeshes_count = 2;
    remixapi_MeshHandle compactMesh = nullptr;
    meshCase.expect(g_remix.CreateMeshFromBuffers(&compactDesc, &compactMesh), kOk, "CreateMeshFromBuffers compact layout");

    // D: the same blob as an IMMUTABLE D3D11 buffer.
    remixapi_MeshHandle d3d11Mesh = nullptr;
    constexpr remixapi_BufferId kD3D11Blob = 0xB0D1;
    if (d3d11) {
      D3D11_BUFFER_DESC bd {};
      bd.ByteWidth = UINT((blob.size() + 15) & ~size_t(15));
      bd.Usage = D3D11_USAGE_IMMUTABLE;
      bd.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER;
      std::vector<uint8_t> padded(bd.ByteWidth, 0);
      std::memcpy(padded.data(), blob.data(), blob.size());
      D3D11_SUBRESOURCE_DATA init {};
      init.pSysMem = padded.data();
      ID3D11Buffer* d3d11Blob = nullptr;
      if (FAILED(device->CreateBuffer(&bd, &init, &d3d11Blob))) {
        std::printf("FAILED: CreateBuffer for the D3D11 blob\n");
        return 1;
      }
      meshCase.expect(g_remix.ImportD3D11Buffer(d3d11Blob, kD3D11Blob, REMIXAPI_BUFFER_FLAG_IMMUTABLE), kOk, "ImportD3D11Buffer");
      // The runtime keeps the buffer's memory alive, so the host's reference can go.
      d3d11Blob->Release();
      D3D11_BUFFER_DESC dynamicDesc = bd;
      dynamicDesc.Usage = D3D11_USAGE_DYNAMIC;
      dynamicDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      dynamicDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
      ID3D11Buffer* dynamicBuffer = nullptr;
      if (SUCCEEDED(device->CreateBuffer(&dynamicDesc, nullptr, &dynamicBuffer))) {
        meshCase.expect(g_remix.ImportD3D11Buffer(dynamicBuffer, 0xB0D2, 0), kInvalid, "ImportD3D11Buffer DYNAMIC");
        dynamicBuffer->Release();
      }
      remixapi_VertexStream d3d11Streams[2] = { compactStreams[0], compactStreams[1] };
      d3d11Streams[0].range.buffer = kD3D11Blob;
      d3d11Streams[1].range.buffer = kD3D11Blob;
      remixapi_MeshDescInfo d3d11Desc = compactDesc;
      d3d11Desc.hash = 0x8000000000000033ull;
      d3d11Desc.streams_values = d3d11Streams;
      d3d11Desc.indices.range.buffer = kD3D11Blob;
      meshCase.expect(g_remix.CreateMeshFromBuffers(&d3d11Desc, &d3d11Mesh), kOk, "CreateMeshFromBuffers D3D11 buffer");
      meshCase.expect(g_remix.ReleaseBuffer(kD3D11Blob), kOk, "ReleaseBuffer D3D11 blob");
    } else {
      meshCase.expect(g_remix.ImportD3D11Buffer(blob.data(), kD3D11Blob, 0), REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED,
                      "ImportD3D11Buffer without a D3D11 device");
    }

    meshCase.expect(g_remix.ReleaseBuffer(kFloatVertices), kOk, "ReleaseBuffer float vertices");
    meshCase.expect(g_remix.ReleaseBuffer(kFloatIndices), kOk, "ReleaseBuffer float indices");
    meshCase.expect(g_remix.ReleaseBuffer(kCompactBlob), kOk, "ReleaseBuffer compact blob");
    meshCase.expect(g_remix.ReleaseBuffer(kCompactBlob), REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT, "ReleaseBuffer twice");

    const remixapi_MeshHandle row[4] = {
      referenceMesh,
      meshBuffersReference || !floatMesh ? referenceMesh : floatMesh,
      meshBuffersReference || !compactMesh ? referenceMesh : compactMesh,
      meshBuffersReference || !d3d11Mesh ? referenceMesh : d3d11Mesh,
    };
    for (int k = 0; k < 4; ++k) {
      remixapi_InstanceInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      mi.mesh = row[k];
      mi.transform = translate(-3.f + 2.f * float(k), 0.5f, -4.f);
      check(createRetained(&mi, &meshBufferInstances[k]), "CreateRetainedInstance mesh-buffers");
    }
  }

  // --d3d9-buffers (docs/frontend-conformance.md, the d3d9-buffers row).
  CaseCalls d3d9Case { "d3d9-buffers" };
  uint64_t d3d9BufferInstances[4] = {};
  constexpr remixapi_BufferId kD3D9Vertices = 0xD901;
  constexpr remixapi_BufferId kD3D9Indices = 0xD902;
  constexpr remixapi_BufferId kD3D9DefaultVertices = 0xD903;
  if (d3d9Buffers) {
    if (!g_remix.ImportD3D9Buffer || !g_remix.ImportD3D9TextureVNext || !g_remix.CreateMeshFromBuffers ||
        !g_remix.UpdateMeshFromBuffers || !g_remix.ReleaseBuffer || !g_remix.dxvk_GetTextureHash) {
      std::printf("FAILED: the runtime has no 1.5 D3D9 import slots\n");
      return 1;
    }
    std::vector<remixapi_HardcodedVertex> dv;
    std::vector<uint32_t> di;
    cube(dv, di);
    const UINT vertexBytes = UINT(dv.size() * sizeof(dv[0]));
    const UINT indexBytes = UINT(di.size() * sizeof(di[0]));
    const auto fill = [](auto* buffer, const void* data, UINT bytes) {
      void* mapped = nullptr;
      if (FAILED(buffer->Lock(0, bytes, &mapped, 0)) || !mapped) {
        return false;
      }
      if (data) {
        std::memcpy(mapped, data, bytes);
      } else {
        std::memset(mapped, 0, bytes);
      }
      return SUCCEEDED(buffer->Unlock());
    };

    IDirect3DVertexBuffer9* managedVertices = nullptr;
    IDirect3DIndexBuffer9* managedIndices = nullptr;
    IDirect3DVertexBuffer9* defaultVertices = nullptr;
    IDirect3DTexture9* texture = nullptr;
    if (FAILED(d3d9Device->CreateVertexBuffer(vertexBytes, 0, 0, D3DPOOL_MANAGED, &managedVertices, nullptr)) ||
        FAILED(d3d9Device->CreateIndexBuffer(indexBytes, 0, D3DFMT_INDEX32, D3DPOOL_MANAGED, &managedIndices, nullptr)) ||
        FAILED(d3d9Device->CreateVertexBuffer(vertexBytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &defaultVertices, nullptr)) ||
        FAILED(d3d9Device->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr))) {
      std::printf("FAILED: D3D9 resources for --d3d9-buffers\n");
      return 1;
    }
    // The MANAGED vertex buffer holds zeros when it is imported and the cube afterwards, so the cube shows only when
    // the mesh call uploads the buffer's pending writes first.
    if (!fill(managedVertices, nullptr, vertexBytes) || !fill(managedIndices, di.data(), indexBytes) ||
        !fill(defaultVertices, dv.data(), vertexBytes)) {
      std::printf("FAILED: D3D9 buffer locks for --d3d9-buffers\n");
      return 1;
    }
    {
      D3DLOCKED_RECT locked {};
      if (FAILED(texture->LockRect(0, &locked, nullptr, 0))) {
        std::printf("FAILED: D3D9 texture lock for --d3d9-buffers\n");
        return 1;
      }
      for (uint32_t y = 0; y < 64; ++y) {
        uint32_t* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(locked.pBits) + size_t(y) * locked.Pitch);
        for (uint32_t x = 0; x < 64; ++x) {
          row[x] = ((x / 8 + y / 8) % 2) != 0 ? 0xFFE08020u : 0xFF2060C0u;
        }
      }
      texture->UnlockRect(0);
    }

    d3d9Case.expect(g_remix.ImportD3D9Buffer(nullptr, kD3D9Vertices, 0), kInvalid, "ImportD3D9Buffer without a buffer");
    d3d9Case.expect(g_remix.ImportD3D9Buffer(managedVertices, kD3D9Vertices,
                                             REMIXAPI_BUFFER_FLAG_IMMUTABLE | REMIXAPI_BUFFER_FLAG_HOST_WRITES),
                    kInvalid, "ImportD3D9Buffer with both flags");
    d3d9Case.expect(g_remix.ImportD3D9Buffer(texture, kD3D9Vertices, 0), kInvalid, "ImportD3D9Buffer of a texture");
    d3d9Case.expect(g_remix.ImportD3D9Buffer(managedVertices, kD3D9Vertices, REMIXAPI_BUFFER_FLAG_HOST_WRITES), kOk,
                    "ImportD3D9Buffer MANAGED vertices");
    d3d9Case.expect(g_remix.ImportD3D9Buffer(managedIndices, kD3D9Vertices, 0), REMIXAPI_ERROR_CODE_LIVE_OBJECT,
                    "ImportD3D9Buffer live id");
    d3d9Case.expect(g_remix.ImportD3D9Buffer(managedIndices, kD3D9Indices, REMIXAPI_BUFFER_FLAG_IMMUTABLE), kOk,
                    "ImportD3D9Buffer MANAGED indices");
    d3d9Case.expect(g_remix.ImportD3D9Buffer(defaultVertices, kD3D9DefaultVertices, 0), kOk,
                    "ImportD3D9Buffer DEFAULT vertices");
    if (!fill(managedVertices, dv.data(), vertexBytes)) {
      std::printf("FAILED: D3D9 buffer lock for --d3d9-buffers\n");
      return 1;
    }

    // The texture, under the runtime's hash, or under one of the host's own in the reference run.
    uint64_t textureHash = 0;
    remixapi_TextureHandle importedTexture = nullptr;
    d3d9Case.expect(g_remix.ImportD3D9TextureVNext(texture, 0, 0, 0, &textureHash, &importedTexture), kInvalid,
                    "ImportD3D9TextureVNext hash 0 without the flag");
    d3d9Case.expect(g_remix.ImportD3D9TextureVNext(texture, 5, 0, REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH, &textureHash,
                                                   &importedTexture), kInvalid, "ImportD3D9TextureVNext flag with a hash");
    d3d9Case.expect(g_remix.ImportD3D9TextureVNext(managedVertices, 0, 0, REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH,
                                                   &textureHash, &importedTexture), kInvalid, "ImportD3D9TextureVNext of a buffer");
    if (d3d9BuffersReference) {
      d3d9Case.expect(g_remix.ImportD3D9TextureVNext(texture, 0x6000000000000060ull, 0, 0, &textureHash, &importedTexture), kOk,
                      "ImportD3D9TextureVNext own hash");
    } else {
      d3d9Case.expect(g_remix.ImportD3D9TextureVNext(texture, 0, 0, REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH, &textureHash,
                                                     &importedTexture), kOk, "ImportD3D9TextureVNext runtime hash");
      uint64_t d3d9Hash = 0;
      d3d9Case.expect(g_remix.dxvk_GetTextureHash(texture, &d3d9Hash), kOk, "dxvk_GetTextureHash");
      d3d9Case.expect(textureHash != 0 && textureHash == d3d9Hash ? kOk : kInvalid, kOk,
                      "the runtime hash is the D3D9 image hash");
    }
    const std::wstring texturePath = hashPath(textureHash);
    remixapi_MaterialHandle textureMat = nullptr;
    {
      remixapi_MaterialInfoOpaqueEXT opaque {};
      opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
      opaque.albedoConstant = { 1, 1, 1 };
      opaque.opacityConstant = 1;
      opaque.alphaTestType = 7;
      opaque.useDrawCallAlphaState = 1;
      opaque.roughnessConstant = 0.4f;
      opaque.enableDlssControlMask = 1;
      opaque.dlssControlMaskIntensity = 1;
      opaque.dlssControlMaskToneStrength = 1;
      opaque.dlssControlMaskStructuralStrength = 1;
      remixapi_MaterialInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
      mi.pNext = &opaque;
      mi.hash = 0x7000000000000060ull;
      mi.albedoTexture = texturePath.c_str();
      mi.filterMode = 1;
      mi.wrapModeU = 1;
      mi.wrapModeV = 1;
      check(g_remix.CreateMaterial(&mi, &textureMat), "CreateMaterial d3d9-buffers");
    }

    remixapi_MeshHandle referenceMesh = nullptr;
    {
      remixapi_MeshInfoSurfaceTriangles rs {};
      rs.vertices_values = dv.data(); rs.vertices_count = dv.size();
      rs.indices_values = di.data(); rs.indices_count = di.size();
      rs.material = textureMat;
      remixapi_MeshInfo rmi {};
      rmi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
      rmi.hash = 0x8000000000000060ull;
      rmi.surfaces_values = &rs;
      rmi.surfaces_count = 1;
      check(g_remix.CreateMesh(&rmi, &referenceMesh), "CreateMesh d3d9-buffers reference");
    }

    // The remixapi_HardcodedVertex layout, as the mesh-buffers case's float mesh.
    remixapi_VertexStream stream {};
    stream.range.buffer = kD3D9Vertices;
    stream.stride = uint32_t(sizeof(remixapi_HardcodedVertex));
    remixapi_VertexAttribute attributes[4] {};
    attributes[0].semantic = REMIXAPI_VERTEX_SEMANTIC_POSITION;
    attributes[0].offset = uint32_t(offsetof(remixapi_HardcodedVertex, position));
    attributes[0].format = 106;  // R32G32B32_SFLOAT
    attributes[1].semantic = REMIXAPI_VERTEX_SEMANTIC_NORMAL;
    attributes[1].offset = uint32_t(offsetof(remixapi_HardcodedVertex, normal));
    attributes[1].format = 106;
    attributes[2].semantic = REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0;
    attributes[2].offset = uint32_t(offsetof(remixapi_HardcodedVertex, texcoord));
    attributes[2].format = 103;  // R32G32_SFLOAT
    attributes[3].semantic = REMIXAPI_VERTEX_SEMANTIC_COLOR0;
    attributes[3].offset = uint32_t(offsetof(remixapi_HardcodedVertex, color));
    attributes[3].format = 44;   // B8G8R8A8_UNORM
    remixapi_SubmeshDesc whole {};
    whole.indexCount = uint32_t(di.size());
    whole.vertexCount = uint32_t(dv.size());
    whole.material = reinterpret_cast<uint64_t>(textureMat);
    whole.boundsMin = { -0.5f, -0.5f, -0.5f };
    whole.boundsMax = { 0.5f, 0.5f, 0.5f };
    remixapi_MeshDescInfo desc {};
    desc.sType = REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO;
    desc.hash = 0x8000000000000061ull;
    desc.streams_values = &stream;
    desc.streams_count = 1;
    desc.attributes_values = attributes;
    desc.attributes_count = 4;
    desc.indices.range.buffer = kD3D9Indices;
    desc.indices.indexType = 1;  // VK_INDEX_TYPE_UINT32
    desc.indices.topology = 3;   // VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
    desc.submeshes_values = &whole;
    desc.submeshes_count = 1;
    remixapi_MeshHandle managedMesh = nullptr;
    d3d9Case.expect(g_remix.CreateMeshFromBuffers(&desc, &managedMesh), kOk, "CreateMeshFromBuffers MANAGED buffers");

    remixapi_VertexStream defaultStream = stream;
    defaultStream.range.buffer = kD3D9DefaultVertices;
    remixapi_MeshDescInfo defaultDesc = desc;
    defaultDesc.hash = 0x8000000000000062ull;
    defaultDesc.streams_values = &defaultStream;
    remixapi_MeshHandle defaultMesh = nullptr;
    d3d9Case.expect(g_remix.CreateMeshFromBuffers(&defaultDesc, &defaultMesh), kOk, "CreateMeshFromBuffers DEFAULT vertices");

    remixapi_MeshDescInfo updatableDesc = desc;
    updatableDesc.hash = 0x8000000000000063ull;
    updatableDesc.flags = REMIXAPI_MESH_FLAG_UPDATABLE;
    remixapi_MeshHandle updatableMesh = nullptr;
    d3d9Case.expect(g_remix.CreateMeshFromBuffers(&updatableDesc, &updatableMesh), kOk, "CreateMeshFromBuffers UPDATABLE");

    // The MANAGED buffer written again: the update uploads it before it reads it.
    if (!fill(managedVertices, dv.data(), vertexBytes)) {
      std::printf("FAILED: D3D9 buffer lock for --d3d9-buffers\n");
      return 1;
    }
    remixapi_MeshUpdateInfo update {};
    update.sType = REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO;
    update.submesh = UINT32_MAX;
    d3d9Case.expect(updatableMesh ? g_remix.UpdateMeshFromBuffers(updatableMesh, &update) : kInvalid, kOk,
                    "UpdateMeshFromBuffers MANAGED buffers");

    // The runtime keeps the buffers alive, so the host's references can go.
    managedVertices->Release();
    managedIndices->Release();
    defaultVertices->Release();
    texture->Release();
    d3d9Case.expect(g_remix.ReleaseBuffer(kD3D9Indices), kOk, "ReleaseBuffer D3D9 indices");
    d3d9Case.expect(g_remix.ReleaseBuffer(kD3D9DefaultVertices), kOk, "ReleaseBuffer DEFAULT vertices");

    const remixapi_MeshHandle row[4] = {
      referenceMesh,
      d3d9BuffersReference || !managedMesh ? referenceMesh : managedMesh,
      d3d9BuffersReference || !defaultMesh ? referenceMesh : defaultMesh,
      d3d9BuffersReference || !updatableMesh ? referenceMesh : updatableMesh,
    };
    for (int k = 0; k < 4; ++k) {
      remixapi_InstanceInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      mi.mesh = row[k];
      mi.transform = translate(-3.f + 2.f * float(k), 0.5f, -8.5f);
      check(createRetained(&mi, &d3d9BufferInstances[k]), "CreateRetainedInstance d3d9-buffers");
    }
  }

  // --mesh-deform (docs/frontend-conformance.md, the mesh-deform row). Four cubes in a row at z = 4.5 whose top four
  // corners rise and fall each frame, from the same cube data:
  // 1. CreateMesh, re-created every frame with RefreshGeometryEXT: the reference.
  // 2. An UPDATABLE buffer mesh (two submeshes) from a host buffer, BufferWritten and UpdateMeshFromBuffers each frame.
  // 3. A DEFORMING buffer mesh from a host buffer, BufferWritten only.
  // 4. With --d3d11 a DEFORMING buffer mesh from a DYNAMIC D3D11 buffer mapped with DISCARD each frame, otherwise one
  //    more host buffer mesh like 3. It is drawn with DrawInstance, the others are retained.
  CaseCalls deformCase { "mesh-deform" };
  remixapi_MeshHandle deformReference = nullptr;
  remixapi_MeshHandle deformMeshes[4] = {};
  uint64_t deformInstances[3] = {};
  std::vector<remixapi_HardcodedVertex> deformVertices;
  std::vector<uint32_t> deformIndices;
  void* deformMapped[3] = {};
  ID3D11Buffer* deformDynamic = nullptr;
  constexpr remixapi_BufferId kDeformHost[3] = { 0xD0F1, 0xD0F2, 0xD0F3 };
  constexpr remixapi_BufferId kDeformIndices = 0xD0F4;
  constexpr remixapi_BufferId kDeformDynamic = 0xD0F5;
  // The cube with its top corners raised by lift, which runs over 0..0.5 and is exact in float.
  const auto deformedCube = [&](int t) {
    const float lift = 0.25f + 0.25f * std::sin(0.05f * float(t));
    std::vector<remixapi_HardcodedVertex> v = deformVertices;
    for (remixapi_HardcodedVertex& vertex : v) {
      if (vertex.position[1] > 0.f) {
        vertex.position[1] = 0.5f + lift;
      }
    }
    return v;
  };
  const auto deformReferenceInfo = [&](const std::vector<remixapi_HardcodedVertex>& v, bool refresh,
                                       remixapi_MeshInfoSurfaceTriangles& s, remixapi_MeshInfoRefreshGeometryEXT& ext,
                                       remixapi_MeshInfo& mi) {
    s = {};
    s.vertices_values = v.data(); s.vertices_count = v.size();
    s.indices_values = deformIndices.data(); s.indices_count = deformIndices.size();
    s.material = cubeMat;
    ext = {};
    ext.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT;
    mi = {};
    mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
    mi.pNext = refresh ? &ext : nullptr;
    mi.hash = 0x8000000000000050ull;
    mi.surfaces_values = &s;
    mi.surfaces_count = 1;
  };
  if (meshDeform) {
    if (!g_remix.CreateHostBuffer || !g_remix.BufferWritten || !g_remix.UpdateMeshFromBuffers || !g_remix.CreateMeshFromBuffers) {
      std::printf("FAILED: the runtime has no 1.3 mesh update slots\n");
      return 1;
    }
    cube(deformVertices, deformIndices);
    const uint32_t vertexCount = uint32_t(deformVertices.size());
    const uint32_t indexCount = uint32_t(deformIndices.size());
    const size_t vertexBytes = sizeof(remixapi_HardcodedVertex) * vertexCount;
    const std::vector<remixapi_HardcodedVertex> first = deformedCube(0);
    {
      remixapi_MeshInfoSurfaceTriangles s;
      remixapi_MeshInfoRefreshGeometryEXT ext;
      remixapi_MeshInfo mi;
      deformReferenceInfo(first, false, s, ext, mi);
      check(g_remix.CreateMesh(&mi, &deformReference), "CreateMesh mesh-deform reference");
    }

    deformCase.expect(g_remix.CreateBufferFromData(deformIndices.data(), sizeof(uint32_t) * indexCount, kDeformIndices,
                                                   REMIXAPI_BUFFER_FLAG_IMMUTABLE), kOk, "CreateBufferFromData indices");
    for (int k = 0; k < 3; ++k) {
      deformCase.expect(g_remix.CreateHostBuffer(vertexBytes, kDeformHost[k], 0, &deformMapped[k]), kOk, "CreateHostBuffer");
      if (deformMapped[k]) {
        std::memcpy(deformMapped[k], first.data(), vertexBytes);
        deformCase.expect(g_remix.BufferWritten(kDeformHost[k], 0, 0), kOk, "BufferWritten whole buffer");
      }
    }
    void* ignoredMapped = nullptr;
    deformCase.expect(g_remix.CreateHostBuffer(64, kDeformHost[0], 0, &ignoredMapped), REMIXAPI_ERROR_CODE_LIVE_OBJECT,
                      "CreateHostBuffer live id");
    deformCase.expect(g_remix.BufferWritten(0xDEAD, 0, 0), REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT, "BufferWritten unknown buffer");
    deformCase.expect(g_remix.BufferWritten(kDeformHost[0], vertexBytes - 4, 8), kInvalid, "BufferWritten past the end");
    deformCase.expect(g_remix.BufferWritten(kDeformIndices, 0, 0), kInvalid, "BufferWritten of a data buffer");

    remixapi_VertexAttribute attributes[4] {};
    attributes[0].semantic = REMIXAPI_VERTEX_SEMANTIC_POSITION;
    attributes[0].offset = uint32_t(offsetof(remixapi_HardcodedVertex, position));
    attributes[0].format = 106;  // R32G32B32_SFLOAT
    attributes[1].semantic = REMIXAPI_VERTEX_SEMANTIC_NORMAL;
    attributes[1].offset = uint32_t(offsetof(remixapi_HardcodedVertex, normal));
    attributes[1].format = 106;
    attributes[2].semantic = REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0;
    attributes[2].offset = uint32_t(offsetof(remixapi_HardcodedVertex, texcoord));
    attributes[2].format = 103;  // R32G32_SFLOAT
    attributes[3].semantic = REMIXAPI_VERTEX_SEMANTIC_COLOR0;
    attributes[3].offset = uint32_t(offsetof(remixapi_HardcodedVertex, color));
    attributes[3].format = 44;   // B8G8R8A8_UNORM
    // The bounds hold every pose.
    remixapi_SubmeshDesc whole {};
    whole.indexCount = indexCount;
    whole.vertexCount = vertexCount;
    whole.material = reinterpret_cast<uint64_t>(cubeMat);
    whole.boundsMin = { -0.5f, -0.5f, -0.5f };
    whole.boundsMax = { 0.5f, 1.0f, 0.5f };
    // Two submeshes, each the faces of its own vertex range: faces 0-2 use vertices 0-11, faces 3-5 vertices 12-23.
    remixapi_SubmeshDesc halves[2] { whole, whole };
    halves[0].indexCount = indexCount / 2;
    halves[0].vertexCount = vertexCount / 2;
    halves[1].firstIndex = indexCount / 2;
    halves[1].indexCount = indexCount / 2;
    halves[1].firstVertex = vertexCount / 2;
    halves[1].vertexCount = vertexCount / 2;

    const auto deformDesc = [&](remixapi_BufferId buffer, uint64_t hash, uint32_t flags, const remixapi_SubmeshDesc* submeshes,
                                uint32_t submeshCount, remixapi_VertexStream& stream, remixapi_MeshDescInfo& desc) {
      stream = {};
      stream.range.buffer = buffer;
      stream.stride = uint32_t(sizeof(remixapi_HardcodedVertex));
      desc = {};
      desc.sType = REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO;
      desc.flags = flags;
      desc.hash = hash;
      desc.streams_values = &stream;
      desc.streams_count = 1;
      desc.attributes_values = attributes;
      desc.attributes_count = 4;
      desc.indices.range.buffer = kDeformIndices;
      desc.indices.indexType = 1;  // VK_INDEX_TYPE_UINT32
      desc.indices.topology = 3;   // VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
      desc.submeshes_values = submeshes;
      desc.submeshes_count = submeshCount;
    };
    remixapi_VertexStream stream;
    remixapi_MeshDescInfo desc;
    deformDesc(kDeformHost[0], 0x8000000000000051ull, REMIXAPI_MESH_FLAG_UPDATABLE, halves, 2, stream, desc);
    deformCase.expect(g_remix.CreateMeshFromBuffers(&desc, &deformMeshes[1]), kOk, "CreateMeshFromBuffers UPDATABLE");
    deformDesc(kDeformHost[1], 0x8000000000000052ull, REMIXAPI_MESH_FLAG_DEFORMING, &whole, 1, stream, desc);
    deformCase.expect(g_remix.CreateMeshFromBuffers(&desc, &deformMeshes[2]), kOk, "CreateMeshFromBuffers DEFORMING");
    if (d3d11) {
      D3D11_BUFFER_DESC bd {};
      bd.ByteWidth = UINT(vertexBytes);
      bd.Usage = D3D11_USAGE_DYNAMIC;
      bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
      D3D11_SUBRESOURCE_DATA init {};
      init.pSysMem = first.data();
      if (FAILED(device->CreateBuffer(&bd, &init, &deformDynamic))) {
        std::printf("FAILED: CreateBuffer for the DYNAMIC buffer\n");
        return 1;
      }
      deformCase.expect(g_remix.ImportD3D11Buffer(deformDynamic, kDeformDynamic, 0), kInvalid, "ImportD3D11Buffer DYNAMIC without HOST_WRITES");
      deformCase.expect(g_remix.ImportD3D11Buffer(deformDynamic, kDeformDynamic, REMIXAPI_BUFFER_FLAG_HOST_WRITES), kOk,
                        "ImportD3D11Buffer DYNAMIC");
      deformDesc(kDeformDynamic, 0x8000000000000053ull, REMIXAPI_MESH_FLAG_DEFORMING, &whole, 1, stream, desc);
    } else {
      deformDesc(kDeformHost[2], 0x8000000000000053ull, REMIXAPI_MESH_FLAG_DEFORMING, &whole, 1, stream, desc);
    }
    deformCase.expect(g_remix.CreateMeshFromBuffers(&desc, &deformMeshes[3]), kOk, "CreateMeshFromBuffers DEFORMING, DrawInstance");

    // The rejections, and an update of one submesh's range.
    remixapi_MeshUpdateInfo update {};
    update.sType = REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO;
    update.submesh = 0;
    update.firstVertex = 0;
    update.vertexCount = 4;
    deformCase.expect(g_remix.UpdateMeshFromBuffers(deformMeshes[1], &update), kOk, "UpdateMeshFromBuffers one range");
    update.firstVertex = vertexCount / 2;
    deformCase.expect(g_remix.UpdateMeshFromBuffers(deformMeshes[1], &update), kInvalid, "UpdateMeshFromBuffers range outside the submesh");
    update = {};
    update.sType = REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO;
    update.submesh = 2;
    deformCase.expect(g_remix.UpdateMeshFromBuffers(deformMeshes[1], &update), kInvalid, "UpdateMeshFromBuffers unknown submesh");
    update.submesh = UINT32_MAX;
    deformCase.expect(g_remix.UpdateMeshFromBuffers(deformReference, &update), kInvalid, "UpdateMeshFromBuffers static mesh");
    deformCase.expect(g_remix.UpdateMeshFromBuffers(reinterpret_cast<remixapi_MeshHandle>(0x80000000000000DEull), &update),
                      REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT, "UpdateMeshFromBuffers unknown mesh");
    remixapi_MeshInfoRefreshGeometryEXT notRead {};
    notRead.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT;
    update.pNext = &notRead;
    update.flags = REMIXAPI_VNEXT_FLAG_STRICT_CHAIN;
    deformCase.expect(g_remix.UpdateMeshFromBuffers(deformMeshes[1], &update), REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT,
                      "UpdateMeshFromBuffers strict chain");

    // The index buffer can go: the meshes keep their copies. The host buffers stay, since the host keeps writing them.
    deformCase.expect(g_remix.ReleaseBuffer(kDeformIndices), kOk, "ReleaseBuffer indices");

    for (int k = 0; k < 3; ++k) {
      remixapi_InstanceInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      mi.mesh = meshDeformReference || !deformMeshes[k] ? deformReference : deformMeshes[k];
      mi.transform = translate(-3.f + 2.f * float(k), 0.5f, 4.5f);
      check(createRetained(&mi, &deformInstances[k]), "CreateRetainedInstance mesh-deform");
    }
  }
  // Each frame, before DrawRetainedInstances: the new pose for every mesh, and the fourth cube's draw.
  const auto meshDeformFrame = [&](int t) {
    if (!meshDeform) {
      return;
    }
    const std::vector<remixapi_HardcodedVertex> v = deformedCube(t);
    const size_t vertexBytes = sizeof(remixapi_HardcodedVertex) * v.size();
    {
      remixapi_MeshInfoSurfaceTriangles s;
      remixapi_MeshInfoRefreshGeometryEXT ext;
      remixapi_MeshInfo mi;
      deformReferenceInfo(v, true, s, ext, mi);
      remixapi_MeshHandle refreshed = nullptr;
      check(g_remix.CreateMesh(&mi, &refreshed), "CreateMesh mesh-deform refresh");
    }
    for (int k = 0; k < 3; ++k) {
      if (deformMapped[k]) {
        std::memcpy(deformMapped[k], v.data(), vertexBytes);
        check(g_remix.BufferWritten(kDeformHost[k], 0, 0), "BufferWritten mesh-deform");
      }
    }
    if (deformMeshes[1]) {
      remixapi_MeshUpdateInfo update {};
      update.sType = REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO;
      update.submesh = UINT32_MAX;
      check(g_remix.UpdateMeshFromBuffers(deformMeshes[1], &update), "UpdateMeshFromBuffers mesh-deform");
    }
    if (deformDynamic) {
      D3D11_MAPPED_SUBRESOURCE mapped {};
      if (SUCCEEDED(context->Map(deformDynamic, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, v.data(), vertexBytes);
        context->Unmap(deformDynamic, 0);
      }
    }
    remixapi_InstanceInfo di {};
    di.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    di.mesh = meshDeformReference || !deformMeshes[3] ? deformReference : deformMeshes[3];
    di.transform = translate(3.f, 0.5f, 4.5f);
    check(g_remix.DrawInstance(&di), "DrawInstance mesh-deform");
  };

  // --mesh-skin (docs/frontend-conformance.md, the mesh-skin row). Four two-bone cubes in a row at z = -6.5: the
  // bottom half follows bone 0 (identity), the top half 3/4 bone 1 (a turn about y and a shift in x) and 1/4 bone 0.
  // 1. CreateMesh with skinning and InstanceInfoBoneTransformsEXT: the reference.
  // 2. A buffer mesh with float2 weights and R8G8B8A8_UINT indices in a second stream, bones as TRANSFORM_3X4.
  // 3. A compact buffer mesh: half4 positions, SNORM8 normals, UNORM16 texture coordinates, swizzled colors, half2
  //    weights with IMPLIED_LAST_WEIGHT and R16G16B16A16_UINT indices in one 32-byte vertex, bones as ROW_VECTOR_4X3.
  // 4. A D3D9-style buffer mesh: one float weight with IMPLIED_LAST_WEIGHT and BGRA-ordered UINT8 indices, bones as
  //    COLUMN_MAJOR_4X4 with an 80-byte stride, on a retained instance updated each frame.
  // All weights (1, 0.75, 0.25, 0) are exact in every format used, so all four skin to the same bits.
  CaseCalls skinCase { "mesh-skin" };
  remixapi_MeshHandle skinReference = nullptr;
  remixapi_MeshHandle skinMeshes[4] = {};
  uint64_t skinRetained = 0;
  if (meshSkin) {
    if (!g_remix.QueryStructSupport || !g_remix.CreateMeshFromBuffers || !g_remix.CreateBufferFromData) {
      std::printf("FAILED: the runtime has no buffer mesh slots\n");
      return 1;
    }
    uint32_t revision = 0;
    skinCase.expect(g_remix.QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT,
                                               &revision), kOk, "QueryStructSupport bone palette");
    skinCase.expect(revision == 1 ? kOk : kInvalid, kOk, "DrawInstance reads bone palettes");
    remixapi_Bool supported = 0;
    skinCase.expect(g_remix.QueryFormatSupport(REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES, 95, &supported),
                    kOk, "QueryFormatSupport");
    skinCase.expect(supported == 1 ? kOk : kInvalid, kOk, "R16G16B16A16_UINT indices are supported");

    std::vector<remixapi_HardcodedVertex> sv;
    std::vector<uint32_t> si;
    cube(sv, si);
    const uint32_t vertexCount = uint32_t(sv.size());
    const uint32_t indexCount = uint32_t(si.size());
    const auto top = [&](uint32_t v) { return sv[v].position[1] > 0.f; };

    // 1: two bones per vertex. The top's indices are (1, 0) with weights (0.75, 0.25), the bottom's (0, 1) with (1, 0).
    {
      std::vector<float> weights;
      std::vector<uint32_t> bones;
      for (uint32_t v = 0; v < vertexCount; ++v) {
        weights.push_back(top(v) ? 0.75f : 1.f);
        weights.push_back(top(v) ? 0.25f : 0.f);
        bones.push_back(top(v) ? 1u : 0u);
        bones.push_back(top(v) ? 0u : 1u);
      }
      remixapi_MeshInfoSurfaceTriangles s {};
      s.vertices_values = sv.data(); s.vertices_count = sv.size();
      s.indices_values = si.data(); s.indices_count = si.size();
      s.material = cubeMat;
      s.skinning_hasvalue = 1;
      s.skinning_value.bonesPerVertex = 2;
      s.skinning_value.blendWeights_values = weights.data();
      s.skinning_value.blendWeights_count = uint32_t(weights.size());
      s.skinning_value.blendIndices_values = bones.data();
      s.skinning_value.blendIndices_count = uint32_t(bones.size());
      remixapi_MeshInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
      mi.hash = 0x8000000000000060ull;
      mi.surfaces_values = &s;
      mi.surfaces_count = 1;
      check(g_remix.CreateMesh(&mi, &skinReference), "CreateMesh mesh-skin reference");
    }

    constexpr remixapi_BufferId kSkinIndices = 0x5C11;
    skinCase.expect(g_remix.CreateBufferFromData(si.data(), sizeof(uint32_t) * indexCount, kSkinIndices, REMIXAPI_BUFFER_FLAG_IMMUTABLE),
                    kOk, "CreateBufferFromData skin indices");
    remixapi_SubmeshDesc whole {};
    whole.indexCount = indexCount;
    whole.vertexCount = vertexCount;
    whole.material = reinterpret_cast<uint64_t>(cubeMat);
    // The bounds hold every pose: bone 1 turns the top by up to 0.4 radians and shifts it by up to 0.3.
    whole.boundsMin = { -1.f, -0.5f, -1.f };
    whole.boundsMax = { 1.f, 0.5f, 1.f };
    const auto skinDesc = [&](uint64_t hash, const remixapi_VertexStream* streams, uint32_t streamCount,
                              const remixapi_VertexAttribute* attributes, uint32_t attributeCount, remixapi_MeshDescInfo& desc) {
      desc = {};
      desc.sType = REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO;
      desc.hash = hash;
      desc.streams_values = streams;
      desc.streams_count = streamCount;
      desc.attributes_values = attributes;
      desc.attributes_count = attributeCount;
      desc.indices.range.buffer = kSkinIndices;
      desc.indices.indexType = 1;
      desc.indices.topology = 3;
      desc.submeshes_values = &whole;
      desc.submeshes_count = 1;
    };

    // 2: the CreateMesh vertex in stream 0, and { float w[2]; uint8_t i[4]; } in stream 1.
    constexpr remixapi_BufferId kSkinFloatVertices = 0x5C21;
    constexpr remixapi_BufferId kSkinFloatBlend = 0x5C22;
    struct FloatBlend {
      float   weights[2];
      uint8_t indices[4];
    };
    static_assert(sizeof(FloatBlend) == 12);
    std::vector<FloatBlend> floatBlend(vertexCount);
    for (uint32_t v = 0; v < vertexCount; ++v) {
      floatBlend[v] = FloatBlend { { top(v) ? 0.75f : 1.f, top(v) ? 0.25f : 0.f },
                                   { uint8_t(top(v) ? 1 : 0), uint8_t(top(v) ? 0 : 1), 0, 0 } };
    }
    skinCase.expect(g_remix.CreateBufferFromData(sv.data(), sizeof(remixapi_HardcodedVertex) * vertexCount, kSkinFloatVertices, 0),
                    kOk, "CreateBufferFromData skin float vertices");
    skinCase.expect(g_remix.CreateBufferFromData(floatBlend.data(), sizeof(FloatBlend) * vertexCount, kSkinFloatBlend, 0),
                    kOk, "CreateBufferFromData skin float blend");
    remixapi_VertexStream floatStreams[2] {};
    floatStreams[0].range.buffer = kSkinFloatVertices;
    floatStreams[0].stride = uint32_t(sizeof(remixapi_HardcodedVertex));
    floatStreams[1].range.buffer = kSkinFloatBlend;
    floatStreams[1].stride = uint32_t(sizeof(FloatBlend));
    remixapi_VertexAttribute floatAttributes[6] {};
    floatAttributes[0].semantic = REMIXAPI_VERTEX_SEMANTIC_POSITION;
    floatAttributes[0].offset = uint32_t(offsetof(remixapi_HardcodedVertex, position));
    floatAttributes[0].format = 106;
    floatAttributes[1].semantic = REMIXAPI_VERTEX_SEMANTIC_NORMAL;
    floatAttributes[1].offset = uint32_t(offsetof(remixapi_HardcodedVertex, normal));
    floatAttributes[1].format = 106;
    floatAttributes[2].semantic = REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0;
    floatAttributes[2].offset = uint32_t(offsetof(remixapi_HardcodedVertex, texcoord));
    floatAttributes[2].format = 103;
    floatAttributes[3].semantic = REMIXAPI_VERTEX_SEMANTIC_COLOR0;
    floatAttributes[3].offset = uint32_t(offsetof(remixapi_HardcodedVertex, color));
    floatAttributes[3].format = 44;
    floatAttributes[4].semantic = REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS;
    floatAttributes[4].stream = 1;
    floatAttributes[4].offset = uint32_t(offsetof(FloatBlend, weights));
    floatAttributes[4].format = 103;  // R32G32_SFLOAT: two bones, the second weight implied by the runtime
    floatAttributes[5].semantic = REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES;
    floatAttributes[5].stream = 1;
    floatAttributes[5].offset = uint32_t(offsetof(FloatBlend, indices));
    floatAttributes[5].format = 41;   // R8G8B8A8_UINT
    remixapi_MeshDescInfo desc;
    skinDesc(0x8000000000000061ull, floatStreams, 2, floatAttributes, 6, desc);
    skinCase.expect(g_remix.CreateMeshFromBuffers(&desc, &skinMeshes[1]), kOk, "CreateMeshFromBuffers skin float layout");

    // The rejections, each on a new hash, all against layout 2.
    {
      remixapi_VertexAttribute bad[6];
      const auto reject = [&](uint64_t hash, uint32_t count, const char* what) {
        remixapi_MeshDescInfo d;
        skinDesc(hash, floatStreams, 2, bad, count, d);
        remixapi_MeshHandle ignored = nullptr;
        skinCase.expect(g_remix.CreateMeshFromBuffers(&d, &ignored), REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT, what);
      };
      std::copy(floatAttributes, floatAttributes + 6, bad);
      bad[4].format = 37;  // R8G8B8A8_UNORM: four weights, five bones with the implied one
      bad[4].decode = REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT;
      reject(0x8000000000000068ull, 6, "CreateMeshFromBuffers five bones");
      std::copy(floatAttributes, floatAttributes + 6, bad);
      bad[4] = bad[5];
      reject(0x8000000000000069ull, 5, "CreateMeshFromBuffers indices without weights");
      std::copy(floatAttributes, floatAttributes + 6, bad);
      bad[1] = bad[5];
      reject(0x800000000000006Aull, 5, "CreateMeshFromBuffers skinning without normals");
      std::copy(floatAttributes, floatAttributes + 6, bad);
      bad[4].scale[0] = 2.f;
      reject(0x800000000000006Bull, 6, "CreateMeshFromBuffers scaled weights");
      std::copy(floatAttributes, floatAttributes + 6, bad);
      bad[0].decode = REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT;
      reject(0x800000000000006Cull, 6, "CreateMeshFromBuffers implied weight on positions");
      std::copy(floatAttributes, floatAttributes + 6, bad);
      bad[4].decode = REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT;  // three bones
      bad[5].format = 20;  // R8G8_UINT: two indices
      reject(0x800000000000006Dull, 6, "CreateMeshFromBuffers too few indices");
    }

    // 3: the whole vertex in 32 bytes of one buffer.
    struct CompactSkinVertex {
      uint16_t position[4];
      int8_t   normal[4];
      uint16_t texcoord[2];
      uint8_t  color[4];
      uint16_t weights[2];
      uint16_t indices[4];
    };
    static_assert(sizeof(CompactSkinVertex) == 32);
    std::vector<CompactSkinVertex> compact(vertexCount);
    for (uint32_t v = 0; v < vertexCount; ++v) {
      CompactSkinVertex& c = compact[v];
      c = {};
      for (int k = 0; k < 3; ++k) {
        c.position[k] = toHalf(sv[v].position[k]);
        c.normal[k] = int8_t(std::lround(sv[v].normal[k] * 127.f));
      }
      c.position[3] = toHalf(1.f);
      c.texcoord[0] = uint16_t(std::lround(sv[v].texcoord[0] * 65535.f));
      c.texcoord[1] = uint16_t(std::lround(sv[v].texcoord[1] * 65535.f));
      // remixapi_HardcodedVertex::color is B8G8R8A8, read back with the BGRA swizzle.
      std::memcpy(c.color, &sv[v].color, 4);
      c.weights[0] = toHalf(top(v) ? 0.75f : 1.f);
      c.weights[1] = toHalf(top(v) ? 0.25f : 0.f);
      c.indices[0] = uint16_t(top(v) ? 1 : 0);
      c.indices[1] = uint16_t(top(v) ? 0 : 1);
    }
    constexpr remixapi_BufferId kSkinCompact = 0x5C31;
    skinCase.expect(g_remix.CreateBufferFromData(compact.data(), sizeof(CompactSkinVertex) * vertexCount, kSkinCompact, 0),
                    kOk, "CreateBufferFromData skin compact");
    remixapi_VertexStream compactStream {};
    compactStream.range.buffer = kSkinCompact;
    compactStream.stride = uint32_t(sizeof(CompactSkinVertex));
    remixapi_VertexAttribute compactAttributes[6] {};
    compactAttributes[0].semantic = REMIXAPI_VERTEX_SEMANTIC_POSITION;
    compactAttributes[0].offset = uint32_t(offsetof(CompactSkinVertex, position));
    compactAttributes[0].format = 97;  // R16G16B16A16_SFLOAT
    compactAttributes[1].semantic = REMIXAPI_VERTEX_SEMANTIC_NORMAL;
    compactAttributes[1].offset = uint32_t(offsetof(CompactSkinVertex, normal));
    compactAttributes[1].format = 38;  // R8G8B8A8_SNORM
    compactAttributes[2].semantic = REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0;
    compactAttributes[2].offset = uint32_t(offsetof(CompactSkinVertex, texcoord));
    compactAttributes[2].format = 77;  // R16G16_UNORM
    compactAttributes[3].semantic = REMIXAPI_VERTEX_SEMANTIC_COLOR0;
    compactAttributes[3].offset = uint32_t(offsetof(CompactSkinVertex, color));
    compactAttributes[3].format = 37;  // R8G8B8A8_UNORM
    compactAttributes[3].decode = REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA;
    compactAttributes[4].semantic = REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS;
    compactAttributes[4].offset = uint32_t(offsetof(CompactSkinVertex, weights));
    compactAttributes[4].format = 83;  // R16G16_SFLOAT, three bones with the implied one
    compactAttributes[4].decode = REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT;
    compactAttributes[5].semantic = REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES;
    compactAttributes[5].offset = uint32_t(offsetof(CompactSkinVertex, indices));
    compactAttributes[5].format = 95;  // R16G16B16A16_UINT
    skinDesc(0x8000000000000062ull, &compactStream, 1, compactAttributes, 6, desc);
    skinCase.expect(g_remix.CreateMeshFromBuffers(&desc, &skinMeshes[2]), kOk, "CreateMeshFromBuffers skin compact layout");

    // 4: the CreateMesh vertex, and { float weight; uint8_t indices[4] in B, G, R, A order; } in stream 1.
    struct D3D9Blend {
      float   weight;
      uint8_t indices[4];
    };
    static_assert(sizeof(D3D9Blend) == 8);
    std::vector<D3D9Blend> d3d9Blend(vertexCount);
    for (uint32_t v = 0; v < vertexCount; ++v) {
      const uint8_t i0 = uint8_t(top(v) ? 1 : 0);
      const uint8_t i1 = uint8_t(top(v) ? 0 : 1);
      d3d9Blend[v] = D3D9Blend { top(v) ? 0.75f : 1.f, { 0, i1, i0, 0 } };
    }
    constexpr remixapi_BufferId kSkinD3D9Blend = 0x5C41;
    skinCase.expect(g_remix.CreateBufferFromData(d3d9Blend.data(), sizeof(D3D9Blend) * vertexCount, kSkinD3D9Blend, 0),
                    kOk, "CreateBufferFromData skin D3D9 blend");
    remixapi_VertexStream d3d9Streams[2] = { floatStreams[0], floatStreams[1] };
    d3d9Streams[1].range.buffer = kSkinD3D9Blend;
    d3d9Streams[1].stride = uint32_t(sizeof(D3D9Blend));
    remixapi_VertexAttribute d3d9Attributes[6];
    std::copy(floatAttributes, floatAttributes + 6, d3d9Attributes);
    d3d9Attributes[4].offset = uint32_t(offsetof(D3D9Blend, weight));
    d3d9Attributes[4].format = 100;  // R32_SFLOAT
    d3d9Attributes[4].decode = REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT;
    d3d9Attributes[5].offset = uint32_t(offsetof(D3D9Blend, indices));
    d3d9Attributes[5].format = 41;
    d3d9Attributes[5].decode = REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA;
    skinDesc(0x8000000000000063ull, d3d9Streams, 2, d3d9Attributes, 6, desc);
    skinCase.expect(g_remix.CreateMeshFromBuffers(&desc, &skinMeshes[3]), kOk, "CreateMeshFromBuffers skin D3D9 layout");

    // The meshes keep their copies.
    for (remixapi_BufferId id : { kSkinIndices, kSkinFloatVertices, kSkinFloatBlend, kSkinCompact, kSkinD3D9Blend }) {
      skinCase.expect(g_remix.ReleaseBuffer(id), kOk, "ReleaseBuffer skin");
    }

    remixapi_InstanceInfo ri {};
    ri.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ri.mesh = meshSkinReference || !skinMeshes[3] ? skinReference : skinMeshes[3];
    ri.transform = translate(3.f, 0.5f, -6.5f);
    check(createRetained(&ri, &skinRetained), "CreateRetainedInstance mesh-skin");
  }
  // Bone 1 of the pose at t: a turn of angle radians about y and a shift of shift in x.
  const auto skinBone = [](int t) {
    const float angle = 0.4f * std::sin(0.05f * float(t));
    const float shift = 0.3f * std::sin(0.03f * float(t));
    remixapi_Transform bone {};
    bone.matrix[0][0] = std::cos(angle);  bone.matrix[0][2] = std::sin(angle); bone.matrix[0][3] = shift;
    bone.matrix[1][1] = 1.f;
    bone.matrix[2][0] = -std::sin(angle); bone.matrix[2][2] = std::cos(angle);
    return bone;
  };
  // Each frame, before DrawRetainedInstances: three skinned draws and the retained instance's new pose.
  bool skinRejectionsSent = false;
  const auto meshSkinFrame = [&](int t) {
    if (!meshSkin) {
      return;
    }
    const remixapi_Transform bones[2] = { translate(0.f, 0.f, 0.f), skinBone(t) };
    remixapi_InstanceInfoBoneTransformsEXT transforms {};
    transforms.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT;
    transforms.boneTransforms_values = bones;
    transforms.boneTransforms_count = 2;

    // The same bones in the three engine layouts.
    float rowVector4x3[2][12] = {};
    float columnMajor4x4[2][20] = {};  // 16 floats and 16 bytes of padding per bone
    for (int b = 0; b < 2; ++b) {
      for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) {
          rowVector4x3[b][c * 3 + r] = bones[b].matrix[r][c];
          columnMajor4x4[b][c * 4 + r] = bones[b].matrix[r][c];
        }
      }
      columnMajor4x4[b][15] = 1.f;
    }
    remixapi_InstanceInfoBonePaletteEXT palettes[3] {};
    for (remixapi_InstanceInfoBonePaletteEXT& p : palettes) {
      p.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT;
      p.boneCount = 2;
    }
    palettes[0].data = bones;
    palettes[0].stride = uint32_t(sizeof(remixapi_Transform));
    palettes[0].layout = REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4;
    palettes[1].data = rowVector4x3;
    palettes[1].stride = uint32_t(sizeof(rowVector4x3[0]));
    palettes[1].layout = REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X3;
    palettes[2].data = columnMajor4x4;
    palettes[2].stride = uint32_t(sizeof(columnMajor4x4[0]));
    palettes[2].layout = REMIXAPI_MATRIX_LAYOUT_COLUMN_MAJOR_4X4;

    for (int k = 0; k < 3; ++k) {
      const bool reference = meshSkinReference || !skinMeshes[k];
      remixapi_InstanceInfo si {};
      si.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      si.pNext = reference ? static_cast<void*>(&transforms) : static_cast<void*>(&palettes[k == 0 ? 0 : k - 1]);
      si.mesh = reference ? skinReference : skinMeshes[k];
      si.transform = translate(-3.f + 2.f * float(k), 0.5f, -6.5f);
      check(g_remix.DrawInstance(&si), "DrawInstance mesh-skin");
    }
    if (skinRetained != 0) {
      const bool reference = meshSkinReference || !skinMeshes[3];
      remixapi_InstanceInfo ri {};
      ri.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      ri.pNext = reference ? static_cast<void*>(&transforms) : static_cast<void*>(&palettes[2]);
      ri.mesh = reference ? skinReference : skinMeshes[3];
      ri.transform = translate(3.f, 0.5f, -6.5f);
      check(updateRetained(skinRetained, &ri), "UpdateRetainedInstance mesh-skin");
    }

    // A bad layout and a short stride, once.
    if (!skinRejectionsSent) {
      skinRejectionsSent = true;
      remixapi_InstanceInfoBonePaletteEXT bad = palettes[0];
      remixapi_InstanceInfo bi {};
      bi.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      bi.pNext = &bad;
      bi.mesh = skinMeshes[1] ? skinMeshes[1] : skinReference;
      bi.transform = translate(0.f, -20.f, 0.f);
      bad.layout = 7;
      skinCase.expect(g_remix.DrawInstance(&bi), kInvalid, "DrawInstance unknown bone layout");
      bad.layout = REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4;
      bad.stride = 40;
      skinCase.expect(g_remix.DrawInstance(&bi), kInvalid, "DrawInstance short bone stride");
    }
  };

  // --instance-ids (docs/frontend-conformance.md, the instance-ids row). Six cubes in a row at z = 7, described by id
  // with remixapi_ObjectIdentityEXT. Each has one kind of change, sent with UpdateInstances:
  // 0. its transform every frame, 1. its visibility every 20 frames, 2. its material every 30 frames, 3. its texture
  // transform every frame, 4. its categories every 50 frames, and
  // 5. its identity: a new generation with REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY at frame 100, a new generation
  //    without it at frame 200, and a destroy and a describe of the id in one frame at frame 300.
  // It also sends the case's rejections and prints "instance-ids: N calls, M unexpected results".
  // --instance-ids-reference makes every change by describing the instance again in full, without identities, and with
  // a destroy and a describe where the new generation does not inherit. The two runs' screenshots must match, and so
  // must the "instances made" counts of their [SceneRetained] lines (printed every 600 frames).
  CaseCalls idsCase { "instance-ids" };
  constexpr uint64_t kIdBase = 0x5000;
  constexpr int kIdCount = 6;
  struct IdState {
    remixapi_InstanceDescInfo desc {};
    remixapi_ObjectIdentityEXT identity {};
    remixapi_InstanceInfoMaterialOverrideEXT material {};
  };
  IdState idStates[kIdCount];
  uint32_t idGeneration = 1;
  uint32_t idIdentityFlags = 0;
  const auto toDescTransform = [](const remixapi_Transform& t, float* out) {
    std::memset(out, 0, 16 * sizeof(float));
    std::memcpy(out, &t.matrix[0][0], sizeof(t.matrix));
  };
  const auto idHidden = [](int t) { return (t / 20) % 2 == 1; };
  const auto idMaterial = [&](int t) { return (t / 30) % 2 == 1 ? blueMat : nullptr; };
  const auto idCategories = [](int t) {
    return (t / 50) % 2 == 1 ? remixapi_InstanceCategoryFlags(REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ANTI_CULLING) : 0u;
  };
  const auto idTextureTransform = [](int t, float* out) {
    const float row[6] = { 1.f, 0.f, 0.01f * float(t), 0.f, 1.f, 0.f };
    std::memcpy(out, row, sizeof(row));
  };
  const auto idObjectTransform = [](int k, int t) {
    const float y = k == 0 ? 0.5f + 0.3f * std::sin(0.1f * float(t)) : 0.5f;
    return translate(-5.f + 2.f * float(k), y, 7.f, 0.8f);
  };
  // Fills cube k's whole description as it is at t. The reference run never chains an identity.
  const auto fillIdDesc = [&](int k, int t) -> remixapi_InstanceDescInfo& {
    IdState& s = idStates[k];
    s.material = {};
    s.material.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
    s.material.material = k == 2 ? idMaterial(t) : nullptr;
    s.identity = {};
    s.identity.sType = REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT;
    s.identity.pNext = k == 2 ? &s.material : nullptr;
    s.identity.bodySize = uint32_t(sizeof(remixapi_ObjectIdentityEXT) - offsetof(remixapi_ObjectIdentityEXT, bodySize));
    s.identity.revision = 1;
    s.identity.engineObject = 0xE000 + uint64_t(k);
    s.identity.generation = k == 5 ? idGeneration : 1;
    s.identity.flags = k == 5 ? idIdentityFlags : 0;
    s.desc = {};
    s.desc.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO;
    if (instanceIdsReference) {
      s.desc.pNext = k == 2 ? &s.material : nullptr;
    } else {
      s.desc.pNext = &s.identity;
    }
    s.desc.id = kIdBase + uint64_t(k);
    s.desc.flags = k == 1 && idHidden(t) ? REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN : 0u;
    s.desc.categoryFlags = k == 4 ? idCategories(t) : 0u;
    s.desc.mesh = cubeMesh;
    toDescTransform(idObjectTransform(k, t), s.desc.transform);
    if (k == 3) {
      idTextureTransform(t, s.desc.textureTransform);
    }
    return s.desc;
  };
  if (instanceIds) {
    if (!g_remix.DescribeInstances || !g_remix.UpdateInstances || !g_remix.DestroyInstances || !g_remix.SetSceneConventions) {
      std::printf("FAILED: the runtime has no 1.4 instance slots\n");
      return 1;
    }
    remixapi_InstanceDescInfo descs[kIdCount];
    for (int k = 0; k < kIdCount; ++k) {
      descs[k] = fillIdDesc(k, 0);
    }
    idsCase.expect(g_remix.DescribeInstances(descs, kIdCount), kOk, "DescribeInstances instance-ids");

    // Rejections. A call with one bad description describes none of them.
    remixapi_InstanceDescInfo bad[2] = { fillIdDesc(0, 0), fillIdDesc(0, 0) };
    bad[0].id = kIdBase + 0x100;
    bad[1].id = 0;
    idsCase.expect(g_remix.DescribeInstances(bad, 2), kInvalid, "DescribeInstances id 0");
    remixapi_InstanceUpdate probe {};
    probe.id = kIdBase + 0x100;
    probe.flags = REMIXAPI_INSTANCE_UPDATE_VISIBILITY;
    probe.visible = 1;
    idsCase.expect(g_remix.UpdateInstances(&probe, 1), REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT,
                   "UpdateInstances of an id a rejected call named");
    bad[1] = bad[0];
    bad[1].flags = 0x4;
    idsCase.expect(g_remix.DescribeInstances(&bad[1], 1), kInvalid, "DescribeInstances reserved flag");
    bad[1] = bad[0];
    bad[1].transform[3] = std::nanf("");
    idsCase.expect(g_remix.DescribeInstances(&bad[1], 1), kInvalid, "DescribeInstances NaN transform");
    remixapi_AssetKeyEXT notRead {};
    notRead.sType = REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT;
    bad[1] = bad[0];
    bad[1].pNext = &notRead;
    bad[1].flags = REMIXAPI_VNEXT_FLAG_STRICT_CHAIN;
    idsCase.expect(g_remix.DescribeInstances(&bad[1], 1), REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT, "DescribeInstances strict chain");
    remixapi_ObjectIdentityEXT badIdentity = idStates[0].identity;
    badIdentity.pNext = nullptr;
    badIdentity.flags = 0x2;
    bad[1] = bad[0];
    bad[1].pNext = &badIdentity;
    idsCase.expect(g_remix.DescribeInstances(&bad[1], 1), kInvalid, "DescribeInstances reserved identity flag");
    badIdentity.flags = 0;
    badIdentity.bodySize = 8;
    idsCase.expect(g_remix.DescribeInstances(&bad[1], 1), kInvalid, "DescribeInstances short identity body");
    remixapi_InstanceUpdate badUpdate {};
    badUpdate.id = 0xDEAD;
    badUpdate.flags = REMIXAPI_INSTANCE_UPDATE_VISIBILITY;
    idsCase.expect(g_remix.UpdateInstances(&badUpdate, 1), REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT, "UpdateInstances unknown id");
    badUpdate.id = kIdBase;
    badUpdate.flags = 0x80;
    idsCase.expect(g_remix.UpdateInstances(&badUpdate, 1), kInvalid, "UpdateInstances reserved flag");
    badUpdate.flags = REMIXAPI_INSTANCE_UPDATE_STREAM;
    idsCase.expect(g_remix.UpdateInstances(&badUpdate, 1), kInvalid, "UpdateInstances stream of an instance without one");
    const uint64_t unknownId = 0xDEAD;
    idsCase.expect(g_remix.DestroyInstances(&unknownId, 1), REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT, "DestroyInstances unknown id");
    remixapi_SceneConventionsInfo late {};
    late.sType = REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO;
    idsCase.expect(g_remix.SetSceneConventions(&late), REMIXAPI_ERROR_CODE_ALREADY_EXISTS, "SetSceneConventions after instances");
  }
  // Each frame, before DrawRetainedInstances.
  const auto instanceIdsFrame = [&](int frame, int t) {
    if (!instanceIds) {
      return;
    }
    if (!instanceIdsReference) {
      std::vector<remixapi_InstanceUpdate> updates;
      remixapi_InstanceUpdate u {};
      u.id = kIdBase;
      u.flags = REMIXAPI_INSTANCE_UPDATE_TRANSFORM;
      toDescTransform(idObjectTransform(0, t), u.transform);
      updates.push_back(u);
      if (t % 20 == 0) {
        u = {};
        u.id = kIdBase + 1;
        u.flags = REMIXAPI_INSTANCE_UPDATE_VISIBILITY;
        u.visible = idHidden(t) ? 0u : 1u;
        updates.push_back(u);
      }
      if (t % 30 == 0) {
        u = {};
        u.id = kIdBase + 2;
        u.flags = REMIXAPI_INSTANCE_UPDATE_MATERIAL;
        u.material = reinterpret_cast<uint64_t>(idMaterial(t));
        updates.push_back(u);
      }
      u = {};
      u.id = kIdBase + 3;
      u.flags = REMIXAPI_INSTANCE_UPDATE_TEXTURE_TRANSFORM;
      idTextureTransform(t, u.textureTransform);
      updates.push_back(u);
      if (t % 50 == 0) {
        u = {};
        u.id = kIdBase + 4;
        u.flags = REMIXAPI_INSTANCE_UPDATE_CATEGORIES;
        u.categoryFlags = idCategories(t);
        updates.push_back(u);
      }
      check(g_remix.UpdateInstances(updates.data(), uint32_t(updates.size())), "UpdateInstances instance-ids");
    } else {
      std::vector<remixapi_InstanceDescInfo> descs;
      descs.push_back(fillIdDesc(0, t));
      if (t % 20 == 0) {
        descs.push_back(fillIdDesc(1, t));
      }
      if (t % 30 == 0) {
        descs.push_back(fillIdDesc(2, t));
      }
      descs.push_back(fillIdDesc(3, t));
      if (t % 50 == 0) {
        descs.push_back(fillIdDesc(4, t));
      }
      check(g_remix.DescribeInstances(descs.data(), uint32_t(descs.size())), "DescribeInstances instance-ids reference");
    }

    // Cube 5's identity changes. fillIdDesc copies its identity into the chain, so the descriptions are made after it.
    const uint64_t lastId = kIdBase + 5;
    if (frame == 100) {
      idGeneration = 2;
      idIdentityFlags = REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY;
      idsCase.expect(g_remix.DescribeInstances(&fillIdDesc(5, t), 1), kOk, "DescribeInstances generation that inherits");
    } else if (frame == 200) {
      idGeneration = 3;
      idIdentityFlags = 0;
      if (instanceIdsReference) {
        idsCase.expect(g_remix.DestroyInstances(&lastId, 1), kOk, "DestroyInstances for a new object");
      }
      idsCase.expect(g_remix.DescribeInstances(&fillIdDesc(5, t), 1), kOk, "DescribeInstances generation that starts over");
    } else if (frame == 300) {
      idGeneration = 4;
      idsCase.expect(g_remix.DestroyInstances(&lastId, 1), kOk, "DestroyInstances before a describe in the same frame");
      idsCase.expect(g_remix.DescribeInstances(&fillIdDesc(5, t), 1), kOk, "DescribeInstances after a destroy in the same frame");
    }
  };

  // --conventions (docs/frontend-conformance.md, the conventions row). Three cubes in a row at z = -3, made in a
  // Z-up, left-handed, centimeter world with D3D-style row-vector matrices, texture coordinates from the bottom left and
  // counter-clockwise front faces, on a runtime set to meters (rtx.sceneScale 0.01). At frame 5, once the option has
  // taken effect, SetSceneConventions declares that, and a buffer mesh and three instances by id follow. The third one
  // turns each frame with UpdateInstances. --conventions-reference declares nothing: the host converts the texture
  // coordinates and the transforms on the CPU and draws the same cubes as CreateRetainedInstance instances of a
  // FRONT_FACE_CCW buffer mesh. The two runs' screenshots must match. It prints
  // "conventions: N calls, M unexpected results". It runs without the other v-next cases, whose content the
  // conventions would change.
  CaseCalls convCase { "conventions" };
  constexpr int kConventionsFrame = 5;
  constexpr uint64_t kConvBase = 0x5200;
  constexpr remixapi_BufferId kConvVertices = 0x5280, kConvIndices = 0x5281;
  remixapi_MeshHandle convMesh = nullptr;
  uint64_t convRetained[3] = {};
  // An engine transform: a turn about the engine's up axis (Z) and a translation, in centimeters, as a 4x4 matrix
  // for column vectors (m[row][column]).
  struct Mat4 {
    float m[4][4];
  };
  const auto convEngineTransform = [](int k, int t) {
    const float angle = 0.3f * float(k) + (k == 2 ? 0.02f * float(t) : 0.f);
    Mat4 e {};
    e.m[0][0] = std::cos(angle); e.m[0][1] = -std::sin(angle);
    e.m[1][0] = std::sin(angle); e.m[1][1] = std::cos(angle);
    e.m[2][2] = 1.f;
    e.m[3][3] = 1.f;
    // The runtime's (x, 0.5, -3) in meters is the engine's (100 x, -300, 50) in centimeters.
    e.m[0][3] = 100.f * (-1.5f + 1.5f * float(k));
    e.m[1][3] = -300.f;
    e.m[2][3] = 50.f;
    return e;
  };
  // The engine transform in the declared layout, ROW_VECTOR_4X4: row c of the D3D matrix is column c of e.
  const auto convRowVector = [](const Mat4& e, float* out) {
    for (int c = 0; c < 4; ++c) {
      for (int r = 0; r < 4; ++r) {
        out[c * 4 + r] = e.m[r][c];
      }
    }
  };
  // The reference's CPU conversion into the runtime's Y-up, right-handed meters: swap Y and Z and scale by 1/100, the
  // matrix SetSceneConventions builds, applied as a full product.
  const auto convRuntimeTransform = [](const Mat4& e) {
    Mat4 c {};
    c.m[0][0] = 0.01f;
    c.m[1][2] = 0.01f;
    c.m[2][1] = 0.01f;
    c.m[3][3] = 1.f;
    remixapi_Transform out {};
    for (int r = 0; r < 3; ++r) {
      for (int col = 0; col < 4; ++col) {
        float value = 0.f;
        for (int k = 0; k < 4; ++k) {
          value += c.m[r][k] * e.m[k][col];
        }
        out.matrix[r][col] = value;
      }
    }
    return out;
  };
  const auto convDesc = [&](int k, int t) {
    remixapi_InstanceDescInfo d {};
    d.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO;
    d.id = kConvBase + uint64_t(k);
    d.mesh = convMesh;
    convRowVector(convEngineTransform(k, t), d.transform);
    return d;
  };
  if (conventions) {
    if (!g_remix.SetSceneConventions || !g_remix.DescribeInstances || !g_remix.CreateMeshFromBuffers) {
      std::printf("FAILED: the runtime has no 1.4 convention slots\n");
      return 1;
    }
    g_remix.SetConfigVariable("rtx.sceneScale", "0.01");
  }
  const auto conventionsFrame = [&](int frame, int t) {
    if (!conventions) {
      return;
    }
    if (frame == kConventionsFrame) {
      if (!conventionsReference) {
        remixapi_SceneConventionsInfo info {};
        info.sType = REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO;
        info.flags = REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD | REMIXAPI_SCENE_CONVENTIONS_FLAG_FRONT_FACE_CCW;
        info.matrixLayout = REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X4;
        info.uvOrigin = REMIXAPI_UV_ORIGIN_BOTTOM_LEFT;
        info.zUp = 1;
        info.leftHanded = 1;
        info.unitsPerMeter = 100.f;
        convCase.expect(g_remix.SetSceneConventions(&info), kOk, "SetSceneConventions");
        convCase.expect(g_remix.SetSceneConventions(&info), REMIXAPI_ERROR_CODE_ALREADY_EXISTS, "SetSceneConventions twice");
      }
      // The cube in engine terms: centimeters, v from the bottom, counter-clockwise front faces. The reference turns
      // v back on the CPU.
      std::vector<remixapi_HardcodedVertex> v;
      std::vector<uint32_t> idx;
      cube(v, idx);
      for (remixapi_HardcodedVertex& vertex : v) {
        for (float& p : vertex.position) {
          p *= 100.f;
        }
        const float engineV = 1.f - vertex.texcoord[1];
        vertex.texcoord[1] = conventionsReference ? 1.f - engineV : engineV;
      }
      for (size_t i = 0; i + 2 < idx.size(); i += 3) {
        std::swap(idx[i + 1], idx[i + 2]);
      }
      convCase.expect(g_remix.CreateBufferFromData(v.data(), sizeof(remixapi_HardcodedVertex) * v.size(), kConvVertices,
                                                   REMIXAPI_BUFFER_FLAG_IMMUTABLE), kOk, "CreateBufferFromData conventions vertices");
      convCase.expect(g_remix.CreateBufferFromData(idx.data(), sizeof(uint32_t) * idx.size(), kConvIndices,
                                                   REMIXAPI_BUFFER_FLAG_IMMUTABLE), kOk, "CreateBufferFromData conventions indices");
      remixapi_VertexAttribute attributes[3] {};
      attributes[0].semantic = REMIXAPI_VERTEX_SEMANTIC_POSITION;
      attributes[0].offset = uint32_t(offsetof(remixapi_HardcodedVertex, position));
      attributes[0].format = 106;  // R32G32B32_SFLOAT
      attributes[1].semantic = REMIXAPI_VERTEX_SEMANTIC_NORMAL;
      attributes[1].offset = uint32_t(offsetof(remixapi_HardcodedVertex, normal));
      attributes[1].format = 106;
      attributes[2].semantic = REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0;
      attributes[2].offset = uint32_t(offsetof(remixapi_HardcodedVertex, texcoord));
      attributes[2].format = 103;  // R32G32_SFLOAT
      remixapi_VertexStream stream {};
      stream.range.buffer = kConvVertices;
      stream.stride = uint32_t(sizeof(remixapi_HardcodedVertex));
      remixapi_SubmeshDesc submesh {};
      submesh.indexCount = uint32_t(idx.size());
      submesh.vertexCount = uint32_t(v.size());
      submesh.material = reinterpret_cast<uint64_t>(cubeMat);
      submesh.boundsMin = { -50.f, -50.f, -50.f };
      submesh.boundsMax = { 50.f, 50.f, 50.f };
      remixapi_MeshDescInfo desc {};
      desc.sType = REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO;
      desc.flags = REMIXAPI_MESH_FLAG_FRONT_FACE_CCW | REMIXAPI_MESH_FLAG_FRONT_FACE_CW;
      desc.hash = 0x8000000000000061ull;
      desc.streams_values = &stream;
      desc.streams_count = 1;
      desc.attributes_values = attributes;
      desc.attributes_count = 3;
      desc.indices.range.buffer = kConvIndices;
      desc.indices.indexType = 1;  // VK_INDEX_TYPE_UINT32
      desc.indices.topology = 3;   // VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
      desc.submeshes_values = &submesh;
      desc.submeshes_count = 1;
      convCase.expect(g_remix.CreateMeshFromBuffers(&desc, &convMesh), kInvalid, "CreateMeshFromBuffers both front faces");
      desc.flags = conventionsReference ? REMIXAPI_MESH_FLAG_FRONT_FACE_CCW : 0u;
      convCase.expect(g_remix.CreateMeshFromBuffers(&desc, &convMesh), kOk, "CreateMeshFromBuffers conventions");
      convCase.expect(g_remix.ReleaseBuffer(kConvVertices), kOk, "ReleaseBuffer conventions vertices");
      convCase.expect(g_remix.ReleaseBuffer(kConvIndices), kOk, "ReleaseBuffer conventions indices");
      if (!convMesh) {
        return;
      }
      if (!conventionsReference) {
        remixapi_InstanceDescInfo descs[3] = { convDesc(0, t), convDesc(1, t), convDesc(2, t) };
        convCase.expect(g_remix.DescribeInstances(descs, 3), kOk, "DescribeInstances conventions");
      } else {
        for (int k = 0; k < 3; ++k) {
          remixapi_InstanceInfo ii {};
          ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
          ii.mesh = convMesh;
          ii.transform = convRuntimeTransform(convEngineTransform(k, t));
          check(createRetained(&ii, &convRetained[k]), "CreateRetainedInstance conventions reference");
        }
      }
    } else if (frame > kConventionsFrame && convMesh) {
      if (!conventionsReference) {
        remixapi_InstanceUpdate u {};
        u.id = kConvBase + 2;
        u.flags = REMIXAPI_INSTANCE_UPDATE_TRANSFORM;
        convRowVector(convEngineTransform(2, t), u.transform);
        check(g_remix.UpdateInstances(&u, 1), "UpdateInstances conventions");
      } else {
        remixapi_RetainedInstanceUpdate u {};
        u.handle = convRetained[2];
        u.flags = REMIXAPI_RETAINED_UPDATE_TRANSFORM;
        u.transform = convRuntimeTransform(convEngineTransform(2, t));
        check(updateRetainedMany(&u, 1), "UpdateRetainedInstances conventions reference");
      }
    }
  };

  // --instance-streams (docs/frontend-conformance.md, the instance-streams row). Two grids of 16 small cubes at
  // y = 2.4, each one instance by id with remixapi_InstanceStreamEXT: on the left a static grid from a CreateBufferFromData
  // buffer in the POS_ROT_SCALE layout, on the right a turning grid in the MATRIX layout from a CreateHostBuffer buffer
  // that the host rewrites each frame and reads again with UpdateInstances (REMIXAPI_INSTANCE_UPDATE_STREAM). It also
  // sends the case's rejections and prints "instance-streams: N calls, M unexpected results".
  // --instance-streams-reference draws the same 32 cubes as individual CreateRetainedInstance instances whose
  // transforms the host makes on the CPU. The two runs' screenshots must match.
  CaseCalls streamCase { "instance-streams" };
  struct StreamElement {
    float position[3];
    float rotation[4];
    float scale;
  };
  constexpr uint32_t kStreamCopies = 16;
  constexpr uint32_t kMovingStride = 64;
  constexpr uint32_t kMovingOffset = 16;
  constexpr remixapi_BufferId kStreamStatic = 0x5300, kStreamMoving = 0x5301;
  constexpr uint64_t kStreamIdStatic = 0x5310, kStreamIdMoving = 0x5311;
  void* streamMapped = nullptr;
  uint64_t streamRetained[2 * kStreamCopies] = {};
  const auto staticElement = [](uint32_t i) {
    StreamElement e {};
    e.position[0] = 0.6f * float(i % 4) - 0.9f;
    e.position[2] = 0.6f * float(i / 4) - 0.9f;
    const float a = 0.3f * float(i);
    e.rotation[1] = std::sin(0.5f * a);
    e.rotation[3] = std::cos(0.5f * a);
    e.scale = 0.25f;
    return e;
  };
  // A copy of the moving grid, relative to its instance.
  const auto movingElement = [](uint32_t i, int t) {
    const float a = 0.02f * float(t) + 0.4f * float(i);
    const float c = std::cos(a), s = std::sin(a);
    remixapi_Transform m {};
    m.matrix[0][0] = 0.25f * c;  m.matrix[0][2] = 0.25f * s;
    m.matrix[1][1] = 0.25f;
    m.matrix[2][0] = -0.25f * s; m.matrix[2][2] = 0.25f * c;
    m.matrix[0][3] = 0.6f * float(i % 4) - 0.9f;
    m.matrix[2][3] = 0.6f * float(i / 4) - 0.9f;
    return m;
  };
  const float staticBase[3] = { -2.f, 2.4f, 0.f };
  const float movingBase[3] = { 2.f, 2.4f, 0.f };
  // The reference's world transform of a static copy: the quaternion turned into a matrix as the runtime does it, then
  // scaled, then moved by the instance.
  const auto staticWorld = [&](uint32_t i) {
    const StreamElement e = staticElement(i);
    const float x = e.rotation[0], y = e.rotation[1], z = e.rotation[2], w = e.rotation[3];
    const float columns[3][3] = {
      { 1.f - 2.f * (y * y + z * z), 2.f * (x * y + z * w), 2.f * (z * x - y * w) },
      { 2.f * (x * y - z * w), 1.f - 2.f * (z * z + x * x), 2.f * (y * z + x * w) },
      { 2.f * (z * x + y * w), 2.f * (y * z - x * w), 1.f - 2.f * (y * y + x * x) },
    };
    remixapi_Transform out {};
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) {
        out.matrix[r][c] = columns[c][r] * e.scale;
      }
      out.matrix[r][3] = staticBase[r] + e.position[r];
    }
    return out;
  };
  const auto movingWorld = [&](uint32_t i, int t) {
    remixapi_Transform out = movingElement(i, t);
    for (int r = 0; r < 3; ++r) {
      out.matrix[r][3] += movingBase[r];
    }
    return out;
  };
  const auto writeMoving = [&](int t) {
    uint8_t* bytes = static_cast<uint8_t*>(streamMapped);
    for (uint32_t i = 0; i < kStreamCopies; ++i) {
      const remixapi_Transform m = movingElement(i, t);
      std::memcpy(bytes + i * kMovingStride + kMovingOffset, &m, sizeof(m));
    }
  };
  if (instanceStreams) {
    if (!g_remix.DescribeInstances || !g_remix.UpdateInstances || !g_remix.CreateHostBuffer || !g_remix.CreateBufferFromData) {
      std::printf("FAILED: the runtime has no 1.4 instance slots\n");
      return 1;
    }
    if (!instanceStreamsReference) {
      StreamElement elements[kStreamCopies];
      for (uint32_t i = 0; i < kStreamCopies; ++i) {
        elements[i] = staticElement(i);
      }
      streamCase.expect(g_remix.CreateBufferFromData(elements, sizeof(elements), kStreamStatic, REMIXAPI_BUFFER_FLAG_IMMUTABLE),
                        kOk, "CreateBufferFromData static stream");
      streamCase.expect(g_remix.CreateHostBuffer(kStreamCopies * kMovingStride, kStreamMoving, 0, &streamMapped), kOk,
                        "CreateHostBuffer moving stream");
      if (!streamMapped) {
        std::printf("FAILED: no memory for the moving stream\n");
        return 1;
      }
      writeMoving(0);

      remixapi_InstanceStreamEXT staticStream {};
      staticStream.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT;
      staticStream.bodySize = uint32_t(sizeof(remixapi_InstanceStreamEXT) - offsetof(remixapi_InstanceStreamEXT, bodySize));
      staticStream.revision = 1;
      staticStream.range.buffer = kStreamStatic;
      staticStream.stride = uint32_t(sizeof(StreamElement));
      staticStream.count = kStreamCopies;
      staticStream.layout = REMIXAPI_INSTANCE_STREAM_LAYOUT_POS_ROT_SCALE;
      staticStream.positionOffset = uint32_t(offsetof(StreamElement, position));
      staticStream.rotationOffset = uint32_t(offsetof(StreamElement, rotation));
      staticStream.scaleOffset = uint32_t(offsetof(StreamElement, scale));
      remixapi_InstanceStreamEXT movingStream = staticStream;
      movingStream.range.buffer = kStreamMoving;
      movingStream.stride = kMovingStride;
      movingStream.layout = REMIXAPI_INSTANCE_STREAM_LAYOUT_MATRIX;
      movingStream.matrixOffset = kMovingOffset;
      movingStream.positionOffset = 0;
      movingStream.rotationOffset = REMIXAPI_INSTANCE_STREAM_NO_FIELD;
      movingStream.scaleOffset = REMIXAPI_INSTANCE_STREAM_NO_FIELD;

      remixapi_InstanceDescInfo descs[2] {};
      for (int g = 0; g < 2; ++g) {
        const float* base = g == 0 ? staticBase : movingBase;
        descs[g].sType = REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO;
        descs[g].pNext = g == 0 ? &staticStream : &movingStream;
        descs[g].id = g == 0 ? kStreamIdStatic : kStreamIdMoving;
        descs[g].mesh = cubeMesh;
        toDescTransform(translate(base[0], base[1], base[2]), descs[g].transform);
      }
      streamCase.expect(g_remix.DescribeInstances(descs, 2), kOk, "DescribeInstances streams");

      // Rejections, each on a copy of the static description under an id that is never described.
      remixapi_InstanceDescInfo bad = descs[0];
      bad.id = kStreamIdStatic + 0x100;
      remixapi_InstanceStreamEXT badStream = staticStream;
      bad.pNext = &badStream;
      badStream.range.buffer = 0xDEAD;
      streamCase.expect(g_remix.DescribeInstances(&bad, 1), REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT, "stream of an unknown buffer");
      badStream = staticStream;
      badStream.count = 0;
      streamCase.expect(g_remix.DescribeInstances(&bad, 1), kInvalid, "stream of no copies");
      badStream = staticStream;
      badStream.range.size = sizeof(StreamElement) * (kStreamCopies - 1);
      streamCase.expect(g_remix.DescribeInstances(&bad, 1), kInvalid, "stream past its range");
      badStream = staticStream;
      badStream.layout = 5;
      streamCase.expect(g_remix.DescribeInstances(&bad, 1), REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT, "stream of an unknown layout");
      badStream = movingStream;
      badStream.matrixOffset = kMovingStride - 8;
      streamCase.expect(g_remix.DescribeInstances(&bad, 1), kInvalid, "stream matrix past its element");
      badStream = staticStream;
      badStream.bodySize = 16;
      streamCase.expect(g_remix.DescribeInstances(&bad, 1), kInvalid, "stream with a short body");
      remixapi_Transform one = translate(0.f, 0.f, 0.f);
      remixapi_InstanceInfoGpuInstancingEXT instancing {};
      instancing.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT;
      instancing.instanceTransforms_values = &one;
      instancing.instanceTransforms_count = 1;
      badStream = staticStream;
      badStream.pNext = &instancing;
      streamCase.expect(g_remix.DescribeInstances(&bad, 1), kInvalid, "stream and GPU instancing together");
      remixapi_InstanceUpdate probe {};
      probe.id = bad.id;
      probe.flags = REMIXAPI_INSTANCE_UPDATE_STREAM;
      streamCase.expect(g_remix.UpdateInstances(&probe, 1), REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT, "no rejected stream is described");
      streamCase.expect(g_remix.ReleaseBuffer(kStreamStatic), kOk, "ReleaseBuffer static stream");
      probe.id = kStreamIdStatic;
      streamCase.expect(g_remix.UpdateInstances(&probe, 1), REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT,
                        "stream read again from a released buffer");
    } else {
      for (uint32_t i = 0; i < kStreamCopies; ++i) {
        remixapi_InstanceInfo ii {};
        ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
        ii.mesh = cubeMesh;
        ii.transform = staticWorld(i);
        check(createRetained(&ii, &streamRetained[i]), "CreateRetainedInstance static stream reference");
        ii.transform = movingWorld(i, 0);
        check(createRetained(&ii, &streamRetained[kStreamCopies + i]), "CreateRetainedInstance moving stream reference");
      }
    }
  }
  // Each frame, before DrawRetainedInstances.
  const auto instanceStreamsFrame = [&](int t) {
    if (!instanceStreams) {
      return;
    }
    if (!instanceStreamsReference) {
      if (streamMapped) {
        writeMoving(t);
        remixapi_InstanceUpdate u {};
        u.id = kStreamIdMoving;
        u.flags = REMIXAPI_INSTANCE_UPDATE_STREAM;
        check(g_remix.UpdateInstances(&u, 1), "UpdateInstances moving stream");
      }
    } else {
      remixapi_RetainedInstanceUpdate updates[kStreamCopies] {};
      for (uint32_t i = 0; i < kStreamCopies; ++i) {
        updates[i].handle = streamRetained[kStreamCopies + i];
        updates[i].flags = REMIXAPI_RETAINED_UPDATE_TRANSFORM;
        updates[i].transform = movingWorld(i, t);
      }
      check(updateRetainedMany(updates, kStreamCopies), "UpdateRetainedInstances moving stream reference");
    }
  };

  // ---- Material descriptions (1.6): --material-mapping, --instance-tint and --bc-textures ----------------------------
  // docs/frontend-conformance.md, the material-mapping, instance-tint and bc-textures rows. Each case draws its cubes as
  // retained instances of meshes of their own, with materials that read the engine's data as it is, and its reference
  // mode draws the same cubes with materials whose textures the host converted on the CPU into the layout the material
  // reads. The two runs' screenshots must match.
  const bool materialCases = materialMapping || instanceTint || bcTextures;
  if (materialCases && (!g_remix.QueryStructSupport || !g_remix.QueryFormatSupport || !g_remix.DescribeInstances)) {
    std::printf("FAILED: the runtime has no discovery or instance slots\n");
    return 1;
  }
  // A size x size RGBA8 texture with a full mip chain, each mip made by texel(x, y, mipSize).
  const auto rgbaMips = [](uint32_t size, uint32_t& mips, const auto& texel) {
    std::vector<uint8_t> out;
    mips = 0;
    for (uint32_t s = size; s >= 1; s /= 2) {
      for (uint32_t y = 0; y < s; ++y) {
        for (uint32_t x = 0; x < s; ++x) {
          const std::array<uint8_t, 4> c = texel(x, y, s);
          out.insert(out.end(), c.begin(), c.end());
        }
      }
      ++mips;
      if (s == 1) {
        break;
      }
    }
    return out;
  };
  // Maps each RGBA8 texel of a texture through convert, as a host converting a texture on the CPU does.
  const auto convertTexels = [](std::vector<uint8_t> pixels, const auto& convert) {
    for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
      convert(&pixels[i]);
    }
    return pixels;
  };
  const auto toByte = [](float value) {
    return uint8_t(std::lround(std::clamp(value, 0.f, 1.f) * 255.f));
  };
  const auto srgbToLinear = [](float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
  };
  const auto linearToSrgb = [](float c) {
    c = std::clamp(c, 0.f, 1.f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.f / 2.4f) - 0.055f;
  };
  const auto luminance = [](const uint8_t* texel) {
    return 0.2126f * float(texel[0]) / 255.f + 0.7152f * float(texel[1]) / 255.f + 0.0722f * float(texel[2]) / 255.f;
  };
  // vkFormat 0 uploads format as it is; otherwise remixapi_TextureInfoHostImportEXT names the VkFormat and encoding.
  const auto createTexture = [&](uint64_t hash, uint32_t width, uint32_t height, uint32_t mips, const std::vector<uint8_t>& data,
                                 remixapi_Format format, uint32_t vkFormat, uint32_t encoding, const char* what) {
    remixapi_TextureInfoHostImportEXT hostImport {};
    hostImport.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT;
    hostImport.vkFormat = vkFormat;
    hostImport.encoding = encoding;
    remixapi_TextureInfo ti {};
    ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
    ti.pNext = (vkFormat != 0 || encoding != 0) ? &hostImport : nullptr;
    ti.hash = hash;
    ti.width = width; ti.height = height; ti.depth = 1; ti.mipLevels = mips;
    ti.format = format;
    ti.data = data.data();
    ti.dataSize = data.size();
    remixapi_TextureHandle h;
    check(g_remix.CreateTexture(&ti, &h), what);
  };
  // An opaque material that names textures by hash (0 = none). alphaTest: opacity greater than 127 of 255.
  struct MaterialTextures {
    uint64_t albedo = 0;
    uint64_t normal = 0;
    uint64_t roughness = 0;
    uint64_t metallic = 0;
  };
  const auto createMaterial = [&](uint64_t hash, const MaterialTextures& textures, bool alphaTest, void* chain,
                                  remixapi_MaterialHandle& out) {
    const std::wstring albedo = textures.albedo ? hashPath(textures.albedo) : std::wstring();
    const std::wstring normal = textures.normal ? hashPath(textures.normal) : std::wstring();
    const std::wstring roughness = textures.roughness ? hashPath(textures.roughness) : std::wstring();
    const std::wstring metallic = textures.metallic ? hashPath(textures.metallic) : std::wstring();
    remixapi_MaterialInfoOpaqueEXT opaque {};
    opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
    opaque.pNext = chain;
    opaque.albedoConstant = { 1, 1, 1 };
    opaque.opacityConstant = 1;
    opaque.alphaTestType = alphaTest ? 4 : 7;  // greater, or always
    opaque.alphaReferenceValue = 127;
    opaque.useDrawCallAlphaState = 0;
    opaque.roughnessConstant = 0.5f;
    opaque.metallicConstant = 0;
    opaque.roughnessTexture = textures.roughness ? roughness.c_str() : nullptr;
    opaque.metallicTexture = textures.metallic ? metallic.c_str() : nullptr;
    opaque.enableDlssControlMask = 1;
    opaque.dlssControlMaskIntensity = 1;
    opaque.dlssControlMaskToneStrength = 1;
    opaque.dlssControlMaskStructuralStrength = 1;
    remixapi_MaterialInfo mi {};
    mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
    mi.pNext = &opaque;
    mi.hash = hash;
    mi.albedoTexture = textures.albedo ? albedo.c_str() : nullptr;
    mi.normalTexture = textures.normal ? normal.c_str() : nullptr;
    mi.filterMode = 1;
    mi.wrapModeU = 1;
    mi.wrapModeV = 1;
    return g_remix.CreateMaterial(&mi, &out);
  };
  // A cube mesh of its own with one material and one vertex color (D3DCOLOR, ARGB).
  const auto createCubeMesh = [&](uint64_t hash, remixapi_MaterialHandle material, uint32_t color) {
    std::vector<remixapi_HardcodedVertex> cv;
    std::vector<uint32_t> ci;
    cube(cv, ci);
    for (remixapi_HardcodedVertex& v : cv) {
      v.color = color;
    }
    remixapi_MeshInfoSurfaceTriangles s {};
    s.vertices_values = cv.data(); s.vertices_count = cv.size();
    s.indices_values = ci.data(); s.indices_count = ci.size();
    s.material = material;
    remixapi_MeshInfo mi {};
    mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
    mi.hash = hash;
    mi.surfaces_values = &s;
    mi.surfaces_count = 1;
    remixapi_MeshHandle mesh = nullptr;
    check(g_remix.CreateMesh(&mi, &mesh), "CreateMesh material case cube");
    return mesh;
  };
  const auto retainCube = [&](remixapi_MeshHandle mesh, float x, float y, float z, uint64_t& out) {
    remixapi_InstanceInfo ii {};
    ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ii.mesh = mesh;
    ii.transform = translate(x, y, z, 0.8f);
    check(createRetained(&ii, &out), "CreateRetainedInstance material case cube");
  };
  const auto slotOf = [](uint64_t texture, uint32_t channel, uint32_t flags, float scale, float bias) {
    remixapi_TextureSlot slot {};
    slot.texture = texture;
    slot.channel = channel;
    slot.flags = flags;
    slot.scale = scale;
    slot.bias = bias;
    return slot;
  };
  const auto newMapping = []() {
    remixapi_MaterialInfoMappingEXT mapping {};
    mapping.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT;
    mapping.bodySize = uint32_t(sizeof(mapping) - offsetof(remixapi_MaterialInfoMappingEXT, bodySize));
    mapping.revision = 1;
    return mapping;
  };
  const auto newMappingAlbedo = []() {
    remixapi_MaterialInfoMappingAlbedoEXT albedo {};
    albedo.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT;
    albedo.bodySize = uint32_t(sizeof(albedo) - offsetof(remixapi_MaterialInfoMappingAlbedoEXT, bodySize));
    albedo.revision = 1;
    return albedo;
  };
  // The engine's textures of the mapping and tint cases, 64 x 64 with mips: an albedo checker of a bright and a dark
  // color, a packed map (gloss in G, metalness in B), a mask in R, and a normal map with X in A and Y in G.
  constexpr uint64_t kMapAlbedo = 0x6100000000000001ull;
  constexpr uint64_t kMapPacked = 0x6100000000000002ull;
  constexpr uint64_t kMapMask = 0x6100000000000003ull;
  constexpr uint64_t kMapNormal = 0x6100000000000004ull;
  constexpr uint64_t kMapPalette = 0x6100000000000005ull;
  const auto checkerOdd = [](uint32_t x, uint32_t y, uint32_t s) {
    return (((x * 8) / std::max(1u, s)) + ((y * 8) / std::max(1u, s))) & 1;
  };
  uint32_t mapMips = 0;
  const std::vector<uint8_t> mapAlbedo = rgbaMips(64, mapMips, [&](uint32_t x, uint32_t y, uint32_t s) {
    return checkerOdd(x, y, s) ? std::array<uint8_t, 4> { 20, 40, 90, 255 } : std::array<uint8_t, 4> { 230, 200, 60, 255 };
  });
  const std::vector<uint8_t> mapPacked = rgbaMips(64, mapMips, [&](uint32_t x, uint32_t y, uint32_t s) {
    const bool odd = checkerOdd(x, y, s);
    return std::array<uint8_t, 4> { 0, uint8_t(odd ? 60 : 200), uint8_t(odd ? 0 : 255), 255 };
  });
  const std::vector<uint8_t> mapMask = rgbaMips(64, mapMips, [&](uint32_t x, uint32_t, uint32_t s) {
    return std::array<uint8_t, 4> { uint8_t((x * 4) / std::max(1u, s) % 2 ? 0 : 255), 0, 0, 255 };
  });
  const std::vector<uint8_t> mapNormal = rgbaMips(64, mapMips, [&](uint32_t x, uint32_t y, uint32_t s) {
    const bool odd = checkerOdd(x, y, s);
    return std::array<uint8_t, 4> { 0, uint8_t(odd ? 98 : 158), 0, uint8_t(odd ? 168 : 88) };
  });
  const std::vector<uint8_t> mapPalette = { 40, 20, 120, 255, 250, 180, 30, 255 };
  // Cubes 3 and 4: a checker of a dark blue (bright in B only) and a near-black, a gradient with the gray in G and other
  // values in R and B, and a 4 x 2 sRGB palette.
  constexpr uint64_t kMapMaxAlpha = 0x6100000000000006ull;
  constexpr uint64_t kMapGray = 0x6100000000000007ull;
  constexpr uint64_t kMapPaletteSrgb = 0x6100000000000008ull;
  constexpr uint64_t kMadeAlbedo4 = 0x6100000000000020ull;
  const std::vector<uint8_t> mapMaxAlpha = rgbaMips(64, mapMips, [&](uint32_t x, uint32_t y, uint32_t s) {
    return checkerOdd(x, y, s) ? std::array<uint8_t, 4> { 20, 30, 200, 255 } : std::array<uint8_t, 4> { 10, 10, 10, 255 };
  });
  const std::vector<uint8_t> mapGray = rgbaMips(64, mapMips, [&](uint32_t x, uint32_t, uint32_t s) {
    const uint8_t g = uint8_t((x * 255) / std::max(1u, s - 1));
    return std::array<uint8_t, 4> { uint8_t(255 - g), g, 128, 255 };
  });
  const std::vector<uint8_t> mapPaletteSrgb = {
    255, 0, 0, 255,   0, 255, 0, 255,   0, 0, 255, 255,       255, 255, 255, 255,
    30, 10, 5, 255,   120, 60, 20, 255, 200, 150, 80, 255,    250, 230, 190, 255,
  };

  // --material-mapping: three cubes in a row at y = 3.6, z = -1.
  //   0: albedo scaled and biased (0.5, 0.25), opacity from the albedo's luminance (alpha-tested), roughness from the
  //      packed map's G inverted, metalness from its B scaled and biased (0.5, 0.25), and the vertex color (255, 204,
  //      153) multiplying the albedo.
  //   1: opacity from the mask's R (an alpha slot), and a normal map with X in A and Y in G flipped, as tangent X / Y.
  //   2: the albedo through a 2-texel palette at its luminance, tinted (0.8, 0.6, 1.0) and floored at 0.2.
  //   3 (x = 4): opacity from the largest of the albedo's R, G and B (alpha-tested), which keeps the dark blue squares
  //      that a luminance alpha cuts.
  //   4 (x = -4): the gradient through the sRGB palette's second row by its G, linearized, at u = pow(G, 1 / 2.2),
  //      looked up in linear space and shaded by 1.8 x G, under a made albedo hash that a second material shares and
  //      drops at once.
  // It also sends the case's rejections and prints "material-mapping: N calls, M unexpected results".
  CaseCalls mappingCase { "material-mapping" };
  uint64_t mappingInstances[5] = {};
  const float mappingX[5] = { -2.f, 0.f, 2.f, 4.f, -4.f };
  constexpr uint32_t kMappingVertexColor = 0xFFFFCC99u;  // A 255, R 255, G 204, B 153
  if (materialMapping) {
    createTexture(kMapAlbedo, 64, 64, mapMips, mapAlbedo, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping albedo");
    createTexture(kMapPacked, 64, 64, mapMips, mapPacked, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping packed");
    createTexture(kMapMask, 64, 64, mapMips, mapMask, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping mask");
    createTexture(kMapNormal, 64, 64, mapMips, mapNormal, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping normal");
    createTexture(kMapPalette, 2, 1, 1, mapPalette, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping palette");
    createTexture(kMapMaxAlpha, 64, 64, mapMips, mapMaxAlpha, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping max alpha");
    createTexture(kMapGray, 64, 64, mapMips, mapGray, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping gray");
    createTexture(kMapPaletteSrgb, 4, 2, 1, mapPaletteSrgb, REMIXAPI_FORMAT_R8G8B8A8_SRGB, 0, 0, "CreateTexture mapping sRGB palette");

    uint32_t revision = 0;
    mappingCase.expect(g_remix.QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT,
                                                  &revision), kOk, "QueryStructSupport mapping");
    mappingCase.expect(revision == 2 ? kOk : kInvalid, kOk, "the runtime reads material descriptions with the largest-channel alpha");
    revision = 0;
    mappingCase.expect(g_remix.QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT,
                                                  &revision), kOk, "QueryStructSupport made albedo");
    mappingCase.expect(revision == 1 ? kOk : kInvalid, kOk, "the runtime reads the made albedo's description");

    remixapi_MaterialHandle materials[5] = {};
    if (!materialMappingReference) {
      remixapi_MaterialInfoMappingEXT m0 = newMapping();
      m0.albedo = slotOf(kMapAlbedo, REMIXAPI_TEXTURE_CHANNEL_R, 0, 0.5f, 0.25f);
      m0.alphaSource = REMIXAPI_ALPHA_SOURCE_ALBEDO_LUMINANCE;
      m0.roughness = slotOf(kMapPacked, REMIXAPI_TEXTURE_CHANNEL_G, REMIXAPI_TEXTURE_SLOT_FLAG_INVERT, 1.f, 0.f);
      m0.metallic = slotOf(kMapPacked, REMIXAPI_TEXTURE_CHANNEL_B, 0, 0.5f, 0.25f);
      m0.vertexColor = REMIXAPI_VERTEX_COLOR_MULTIPLY_RGB;
      mappingCase.expect(createMaterial(0x7100000000000001ull, {}, true, &m0, materials[0]), kOk, "CreateMaterial mapping 0");

      remixapi_MaterialInfoMappingEXT m1 = newMapping();
      m1.albedo = slotOf(kMapAlbedo, REMIXAPI_TEXTURE_CHANNEL_R, 0, 1.f, 0.f);
      m1.alphaSource = REMIXAPI_ALPHA_SOURCE_SLOT;
      m1.alpha = slotOf(kMapMask, REMIXAPI_TEXTURE_CHANNEL_R, 0, 1.f, 0.f);
      m1.normal = slotOf(kMapNormal, REMIXAPI_TEXTURE_CHANNEL_A, REMIXAPI_TEXTURE_SLOT_FLAG_INVERT, 1.f, 0.f);
      m1.normal.encoding = REMIXAPI_TEXTURE_ENCODING_NORMAL_TANGENT_XY;
      mappingCase.expect(createMaterial(0x7100000000000002ull, {}, true, &m1, materials[1]), kOk, "CreateMaterial mapping 1");

      remixapi_MaterialInfoMappingEXT m2 = newMapping();
      m2.albedo = slotOf(kMapAlbedo, REMIXAPI_TEXTURE_CHANNEL_R, 0, 1.f, 0.f);
      m2.paletteTexture = kMapPalette;
      m2.paletteRow = 0.5f;
      m2.albedoTint[0] = 0.8f; m2.albedoTint[1] = 0.6f; m2.albedoTint[2] = 1.f;
      m2.albedoFloor = 0.2f;
      mappingCase.expect(createMaterial(0x7100000000000003ull, {}, false, &m2, materials[2]), kOk, "CreateMaterial mapping 2");

      remixapi_MaterialInfoMappingEXT m3 = newMapping();
      m3.revision = 2;
      m3.albedo = slotOf(kMapMaxAlpha, REMIXAPI_TEXTURE_CHANNEL_R, 0, 1.f, 0.f);
      m3.alphaSource = REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB;
      mappingCase.expect(createMaterial(0x7100000000000004ull, {}, true, &m3, materials[3]), kOk, "CreateMaterial mapping 3");

      remixapi_MaterialInfoMappingAlbedoEXT a4 = newMappingAlbedo();
      a4.madeHash = kMadeAlbedo4;
      a4.paletteInput = REMIXAPI_PALETTE_INPUT_G;
      a4.paletteFlags = REMIXAPI_PALETTE_FLAG_INPUT_SRGB | REMIXAPI_PALETTE_FLAG_LINEAR;
      a4.paletteGamma = 1.f / 2.2f;
      a4.paletteShade = 1.8f;
      remixapi_MaterialInfoMappingEXT m4 = newMapping();
      m4.pNext = &a4;
      m4.albedo = slotOf(kMapGray, REMIXAPI_TEXTURE_CHANNEL_R, 0, 1.f, 0.f);
      m4.paletteTexture = kMapPaletteSrgb;
      m4.paletteRow = 0.75f;
      // The first material makes the albedo, the second shares it, and the first goes again at once.
      remixapi_MaterialHandle shared = nullptr;
      mappingCase.expect(createMaterial(0x7100000000000005ull, {}, false, &m4, shared), kOk, "CreateMaterial mapping 4, shared");
      mappingCase.expect(createMaterial(0x7100000000000006ull, {}, false, &m4, materials[4]), kOk, "CreateMaterial mapping 4");
      mappingCase.expect(g_remix.DestroyMaterial(shared), kOk, "DestroyMaterial mapping 4, shared");

      // Rejections. A material with a mapping that cannot be read is not made.
      remixapi_MaterialHandle rejected = nullptr;
      remixapi_MaterialInfoMappingEXT bad = m0;
      bad.roughness.channel = 5;
      mappingCase.expect(createMaterial(0x71000000000000F1ull, {}, false, &bad, rejected), kInvalid, "CreateMaterial unknown channel");
      bad = m0;
      bad.metallic.flags = 0x4;
      mappingCase.expect(createMaterial(0x71000000000000F2ull, {}, false, &bad, rejected), kInvalid, "CreateMaterial reserved slot flag");
      bad = m0;
      bad.albedo.texcoordSet = 1;
      mappingCase.expect(createMaterial(0x71000000000000F3ull, {}, false, &bad, rejected), kInvalid, "CreateMaterial second texture coordinate set");
      bad = m0;
      bad.alpha.texture = kMapMask;
      mappingCase.expect(createMaterial(0x71000000000000F4ull, {}, false, &bad, rejected), kInvalid, "CreateMaterial alpha texture without SLOT");
      bad = m0;
      bad.bodySize = 8;
      mappingCase.expect(createMaterial(0x71000000000000F5ull, {}, false, &bad, rejected), kInvalid, "CreateMaterial short body");
      bad = m0;
      bad.albedo.texture = 0;
      mappingCase.expect(createMaterial(0x71000000000000F6ull, {}, false, &bad, rejected), kInvalid, "CreateMaterial alpha source without albedo");
      bad = m1;
      bad.normal.encoding = REMIXAPI_TEXTURE_ENCODING_SMOOTHNESS_IN_RED;
      mappingCase.expect(createMaterial(0x71000000000000F7ull, {}, false, &bad, rejected), kInvalid, "CreateMaterial normal encoding");
      bad = m3;
      bad.alphaSource = 5;
      mappingCase.expect(createMaterial(0x71000000000000F9ull, {}, false, &bad, rejected), kInvalid, "CreateMaterial unknown alpha source");
      remixapi_MaterialInfoMappingAlbedoEXT badAlbedo = a4;
      bad = m4;
      bad.pNext = &badAlbedo;
      badAlbedo.paletteInput = 4;
      mappingCase.expect(createMaterial(0x71000000000000FAull, {}, false, &bad, rejected), kInvalid, "CreateMaterial unknown palette input");
      badAlbedo = a4;
      badAlbedo.paletteFlags = 0x4;
      mappingCase.expect(createMaterial(0x71000000000000FBull, {}, false, &bad, rejected), kInvalid, "CreateMaterial reserved palette flag");
      badAlbedo = a4;
      badAlbedo.bodySize = 8;
      mappingCase.expect(createMaterial(0x71000000000000FCull, {}, false, &bad, rejected), kInvalid, "CreateMaterial short made-albedo body");
      badAlbedo = a4;
      badAlbedo.paletteGamma = -1.f;
      mappingCase.expect(createMaterial(0x71000000000000FDull, {}, false, &bad, rejected), kInvalid, "CreateMaterial negative palette gamma");
      remixapi_MaterialInfoTranslucentEXT translucent {};
      translucent.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT;
      translucent.pNext = &m2;
      translucent.refractiveIndex = 1.3f;
      translucent.transmittanceColor = { 1, 1, 1 };
      translucent.transmittanceMeasurementDistance = 1;
      remixapi_MaterialInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
      mi.pNext = &translucent;
      mi.hash = 0x71000000000000F8ull;
      mappingCase.expect(g_remix.CreateMaterial(&mi, &rejected), kInvalid, "CreateMaterial mapping without an opaque material");
    } else {
      // The same textures, converted on the CPU into the layout the material reads.
      const std::vector<uint8_t> albedo0 = convertTexels(mapAlbedo, [&](uint8_t* p) {
        const float vertexColor[3] = { 1.f, 204.f / 255.f, 153.f / 255.f };
        const float lum = luminance(p);
        for (int c = 0; c < 3; ++c) {
          const uint8_t scaled = toByte(float(p[c]) / 255.f * 0.5f + 0.25f);
          p[c] = toByte(float(scaled) / 255.f * vertexColor[c]);
        }
        p[3] = toByte(lum);
      });
      const std::vector<uint8_t> roughness0 = convertTexels(mapPacked, [&](uint8_t* p) {
        const uint8_t r = uint8_t(255 - p[1]);
        p[0] = p[1] = p[2] = r;
        p[3] = 255;
      });
      const std::vector<uint8_t> metallic0 = convertTexels(mapPacked, [&](uint8_t* p) {
        const uint8_t m = toByte(float(p[2]) / 255.f * 0.5f + 0.25f);
        p[0] = p[1] = p[2] = m;
        p[3] = 255;
      });
      std::vector<uint8_t> albedo1 = mapAlbedo;
      for (size_t i = 0; i + 3 < albedo1.size(); i += 4) {
        albedo1[i + 3] = mapMask[i];
      }
      const std::vector<uint8_t> normal1 = convertTexels(mapNormal, [&](uint8_t* p) {
        const uint8_t x = p[3];
        const uint8_t y = uint8_t(255 - p[1]);
        p[0] = x; p[1] = y; p[2] = 255; p[3] = 255;
      });
      const std::vector<uint8_t> albedo2 = convertTexels(mapAlbedo, [&](uint8_t* p) {
        // The palette's two texels, filtered linearly at u = luminance.
        const float u = std::clamp(2.f * luminance(p) - 0.5f, 0.f, 1.f);
        const float tint[3] = { 0.8f, 0.6f, 1.f };
        for (int c = 0; c < 3; ++c) {
          const float entry = (float(mapPalette[c]) + (float(mapPalette[4 + c]) - float(mapPalette[c])) * u) / 255.f;
          p[c] = toByte(std::max(entry * tint[c], 0.2f));
        }
      });
      const std::vector<uint8_t> albedo3 = convertTexels(mapMaxAlpha, [&](uint8_t* p) {
        p[3] = std::max(p[0], std::max(p[1], p[2]));
      });
      const std::vector<uint8_t> albedo4 = convertTexels(mapGray, [&](uint8_t* p) {
        // The palette's second row (v = 0.75 is its texel center), filtered in linear space at u.
        const float value = srgbToLinear(float(p[1]) / 255.f);
        const float x = std::clamp(std::pow(value, 1.f / 2.2f) * 4.f - 0.5f, 0.f, 3.f);
        const int x0 = int(std::floor(x));
        const int x1 = std::min(x0 + 1, 3);
        const float w = x - float(x0);
        for (int c = 0; c < 3; ++c) {
          const float e0 = srgbToLinear(float(mapPaletteSrgb[size_t(4 + x0) * 4 + c]) / 255.f);
          const float e1 = srgbToLinear(float(mapPaletteSrgb[size_t(4 + x1) * 4 + c]) / 255.f);
          p[c] = toByte(linearToSrgb((e0 + (e1 - e0) * w) * 1.8f * value));
        }
      });
      constexpr uint64_t kRefAlbedo3 = 0x6100000000000017ull, kRefAlbedo4 = 0x6100000000000018ull;
      createTexture(kRefAlbedo3, 64, 64, mapMips, albedo3, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping reference albedo 3");
      createTexture(kRefAlbedo4, 64, 64, mapMips, albedo4, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping reference albedo 4");
      MaterialTextures t3;
      t3.albedo = kRefAlbedo3;
      check(createMaterial(0x7100000000000004ull, t3, true, nullptr, materials[3]), "CreateMaterial mapping reference 3");
      MaterialTextures t4;
      t4.albedo = kRefAlbedo4;
      check(createMaterial(0x7100000000000006ull, t4, false, nullptr, materials[4]), "CreateMaterial mapping reference 4");
      constexpr uint64_t kRefAlbedo0 = 0x6100000000000011ull, kRefRoughness0 = 0x6100000000000012ull;
      constexpr uint64_t kRefMetallic0 = 0x6100000000000013ull, kRefAlbedo1 = 0x6100000000000014ull;
      constexpr uint64_t kRefNormal1 = 0x6100000000000015ull, kRefAlbedo2 = 0x6100000000000016ull;
      createTexture(kRefAlbedo0, 64, 64, mapMips, albedo0, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping reference albedo 0");
      createTexture(kRefRoughness0, 64, 64, mapMips, roughness0, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping reference roughness 0");
      createTexture(kRefMetallic0, 64, 64, mapMips, metallic0, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping reference metallic 0");
      createTexture(kRefAlbedo1, 64, 64, mapMips, albedo1, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping reference albedo 1");
      createTexture(kRefNormal1, 64, 64, mapMips, normal1, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 37,
                    REMIXAPI_TEXTURE_ENCODING_NORMAL_TANGENT_XY, "CreateTexture mapping reference normal 1");
      createTexture(kRefAlbedo2, 64, 64, mapMips, albedo2, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture mapping reference albedo 2");
      MaterialTextures t0;
      t0.albedo = kRefAlbedo0;
      t0.roughness = kRefRoughness0;
      t0.metallic = kRefMetallic0;
      check(createMaterial(0x7100000000000001ull, t0, true, nullptr, materials[0]), "CreateMaterial mapping reference 0");
      MaterialTextures t1;
      t1.albedo = kRefAlbedo1;
      t1.normal = kRefNormal1;
      check(createMaterial(0x7100000000000002ull, t1, true, nullptr, materials[1]), "CreateMaterial mapping reference 1");
      MaterialTextures t2;
      t2.albedo = kRefAlbedo2;
      check(createMaterial(0x7100000000000003ull, t2, false, nullptr, materials[2]), "CreateMaterial mapping reference 2");
    }
    for (int k = 0; k < 5; ++k) {
      const remixapi_MeshHandle mesh = createCubeMesh(0x8100000000000001ull + uint64_t(k), materials[k],
                                                      k == 0 ? kMappingVertexColor : 0xFFFFFFFFu);
      retainCube(mesh, mappingX[k], 3.6f, -1.f, mappingInstances[k]);
    }
  }

  // --instance-tint: four cubes in a row at y = 3.6, z = 1, all of one material whose albedo texture has opaque and
  // 0.6-alpha halves (alpha-tested at 0.5): instances by id with InstanceTintEXT (0.8, 0.6, 0.2, 1) and (1, 0.4, 0.4,
  // 0.6), whose tint alpha cuts the 0.6 half, one whose tint UpdateInstances changes every 40 frames between
  // (0.2, 0.8, 0.4, 1) and none, and one drawn with DrawInstance every frame with InstanceTintEXT (0.4, 0.4, 1, 1).
  // --instance-tint-reference uses materials whose textures were tinted on the CPU instead, switched by describing the
  // instance again and by InstanceInfoMaterialOverrideEXT. It prints "instance-tint: N calls, M unexpected results".
  CaseCalls tintCase { "instance-tint" };
  constexpr uint64_t kTintBase = 0x5200;
  constexpr uint64_t kTintTexture = 0x6200000000000001ull;
  const float tints[4][4] = { { 0.8f, 0.6f, 0.2f, 1.f }, { 1.f, 0.4f, 0.4f, 0.6f }, { 0.2f, 0.8f, 0.4f, 1.f }, { 0.4f, 0.4f, 1.f, 1.f } };
  remixapi_MeshHandle tintMesh = nullptr;
  remixapi_MaterialHandle tintMaterials[4] = {};
  const auto tintOn = [](int t) { return (t / 40) % 2 == 0; };
  const auto tintDesc = [&](int k, remixapi_InstanceTintEXT& tintExt, remixapi_InstanceInfoMaterialOverrideEXT& material,
                            bool tinted) {
    tintExt = {};
    tintExt.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT;
    tintExt.bodySize = uint32_t(sizeof(tintExt) - offsetof(remixapi_InstanceTintEXT, bodySize));
    tintExt.revision = 1;
    std::memcpy(tintExt.tint, tints[k], sizeof(tintExt.tint));
    material = {};
    material.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
    material.material = tintMaterials[k];
    remixapi_InstanceDescInfo desc {};
    desc.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO;
    desc.pNext = !tinted ? nullptr : instanceTintReference ? static_cast<void*>(&material) : static_cast<void*>(&tintExt);
    desc.id = kTintBase + uint64_t(k);
    desc.mesh = tintMesh;
    const remixapi_Transform transform = translate(-3.f + 2.f * float(k), 3.6f, 1.f, 0.8f);
    std::memcpy(desc.transform, &transform.matrix[0][0], sizeof(transform.matrix));
    return desc;
  };
  if (instanceTint) {
    uint32_t mips = 0;
    const std::vector<uint8_t> base = rgbaMips(64, mips, [&](uint32_t x, uint32_t y, uint32_t s) {
      const bool odd = checkerOdd(x, y, s);
      const uint8_t alpha = x * 2 < s ? 255 : 153;
      return odd ? std::array<uint8_t, 4> { 200, 200, 200, alpha } : std::array<uint8_t, 4> { 120, 160, 220, alpha };
    });
    createTexture(kTintTexture, 64, 64, mips, base, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture tint");
    MaterialTextures textures;
    textures.albedo = kTintTexture;
    remixapi_MaterialHandle tintMaterial = nullptr;
    check(createMaterial(0x7200000000000001ull, textures, true, nullptr, tintMaterial), "CreateMaterial tint");
    tintMesh = createCubeMesh(0x8200000000000001ull, tintMaterial, 0xFFFFFFFFu);
    if (instanceTintReference) {
      for (int k = 0; k < 4; ++k) {
        const std::vector<uint8_t> tinted = convertTexels(base, [&](uint8_t* p) {
          for (int c = 0; c < 4; ++c) {
            p[c] = toByte(float(p[c]) / 255.f * tints[k][c]);
          }
        });
        createTexture(kTintTexture + 1 + uint64_t(k), 64, 64, mips, tinted, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0,
                      "CreateTexture tint reference");
        MaterialTextures reference;
        reference.albedo = kTintTexture + 1 + uint64_t(k);
        check(createMaterial(0x7200000000000002ull + uint64_t(k), reference, true, nullptr, tintMaterials[k]),
              "CreateMaterial tint reference");
      }
    }
    uint32_t revision = 0;
    tintCase.expect(g_remix.QueryStructSupport(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT,
                                               &revision), kOk, "QueryStructSupport tint");
    tintCase.expect(revision == 1 ? kOk : kInvalid, kOk, "the runtime reads instance tints");
    remixapi_InstanceTintEXT tintExts[3];
    remixapi_InstanceInfoMaterialOverrideEXT overrides[3];
    remixapi_InstanceDescInfo descs[3];
    for (int k = 0; k < 3; ++k) {
      descs[k] = tintDesc(k, tintExts[k], overrides[k], true);
    }
    tintCase.expect(g_remix.DescribeInstances(descs, 3), kOk, "DescribeInstances tint");

    // Rejections.
    remixapi_InstanceTintEXT badTint = tintExts[0];
    badTint.pNext = nullptr;
    badTint.bodySize = 8;
    remixapi_InstanceDescInfo bad = descs[0];
    bad.pNext = &badTint;
    tintCase.expect(g_remix.DescribeInstances(&bad, 1), kInvalid, "DescribeInstances short tint body");
    badTint.bodySize = tintExts[0].bodySize;
    badTint.tint[1] = std::nanf("");
    tintCase.expect(g_remix.DescribeInstances(&bad, 1), kInvalid, "DescribeInstances NaN tint");
    remixapi_InstanceUpdate badUpdate {};
    badUpdate.id = kTintBase + 2;
    badUpdate.flags = REMIXAPI_INSTANCE_UPDATE_TINT;
    badUpdate.tint[0] = std::nanf("");
    tintCase.expect(g_remix.UpdateInstances(&badUpdate, 1), kInvalid, "UpdateInstances NaN tint");
  }
  // Each frame, before DrawRetainedInstances.
  const auto instanceTintFrame = [&](int t) {
    if (!instanceTint) {
      return;
    }
    if (t % 40 == 0 && t > 0) {
      if (!instanceTintReference) {
        remixapi_InstanceUpdate u {};
        u.id = kTintBase + 2;
        u.flags = REMIXAPI_INSTANCE_UPDATE_TINT;
        const float none[4] = { 1.f, 1.f, 1.f, 1.f };
        std::memcpy(u.tint, tintOn(t) ? tints[2] : none, sizeof(u.tint));
        check(g_remix.UpdateInstances(&u, 1), "UpdateInstances tint");
      } else {
        remixapi_InstanceTintEXT tintExt;
        remixapi_InstanceInfoMaterialOverrideEXT material;
        const remixapi_InstanceDescInfo desc = tintDesc(2, tintExt, material, tintOn(t));
        check(g_remix.DescribeInstances(&desc, 1), "DescribeInstances tint reference");
      }
    }
    remixapi_InstanceTintEXT tintExt {};
    tintExt.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT;
    tintExt.bodySize = uint32_t(sizeof(tintExt) - offsetof(remixapi_InstanceTintEXT, bodySize));
    tintExt.revision = 1;
    std::memcpy(tintExt.tint, tints[3], sizeof(tintExt.tint));
    remixapi_InstanceInfoMaterialOverrideEXT material {};
    material.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
    material.material = tintMaterials[3];
    remixapi_InstanceInfo ii {};
    ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ii.pNext = instanceTintReference ? static_cast<void*>(&material) : static_cast<void*>(&tintExt);
    ii.mesh = tintMesh;
    ii.transform = translate(3.f, 3.6f, 1.f, 0.8f);
    check(g_remix.DrawInstance(&ii), "DrawInstance tint");
  };

  // --bc-textures: six cubes in a row at y = 4.8, z = 0, from block-compressed textures uploaded as they are: BC1
  // (REMIXAPI_FORMAT_BC1_RGB_UNORM), BC1 with punch-through alpha (VkFormat 133), BC2 (135), BC3
  // (REMIXAPI_FORMAT_BC3_UNORM), BC4 (139) as the albedo, and the BC4 texture as a smoothness map (roughness from R
  // inverted) through a material description. The blocks use only their endpoints, so every decoder gives the same
  // texels. --bc-textures-reference uploads the same images as RGBA8 (the smoothness one converted to roughness). The
  // alpha cubes are alpha-tested at 0.5. It prints "bc-textures: N calls, M unexpected results".
  CaseCalls bcCase { "bc-textures" };
  uint64_t bcInstances[6] = {};
  if (bcTextures) {
    // A 64 x 64 image with 7 mips. Each 4 x 4 block holds two colors from the block's position and mip, laid out as a
    // 2 x 2 checker inside the block, and with alpha an opaque left half and a transparent (or 0.4) right half.
    const auto rgb565 = [](uint8_t r, uint8_t g, uint8_t b) {
      return uint16_t(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    };
    const auto expand565 = [](uint16_t c, uint8_t* out) {
      const uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
      out[0] = uint8_t((r << 3) | (r >> 2));
      out[1] = uint8_t((g << 2) | (g >> 4));
      out[2] = uint8_t((b << 3) | (b >> 2));
    };
    struct BlockColors {
      uint16_t c0;
      uint16_t c1;
    };
    const auto blockColors = [&](uint32_t bx, uint32_t by, uint32_t mip, bool punchThrough) {
      const uint8_t a = uint8_t(40 + 25 * ((bx + 2 * by + mip) % 8));
      const uint8_t b = uint8_t(230 - 20 * ((3 * bx + by) % 8));
      BlockColors colors { rgb565(a, uint8_t(255 - a), b), rgb565(b, a, uint8_t(120 + mip * 15)) };
      // Four-color blocks have c0 > c1, punch-through blocks c0 <= c1.
      if ((colors.c0 > colors.c1) == punchThrough) {
        std::swap(colors.c0, colors.c1);
      }
      if (colors.c0 == colors.c1) {
        colors.c1 ^= 1;
        if ((colors.c0 > colors.c1) == punchThrough) {
          std::swap(colors.c0, colors.c1);
        }
      }
      return colors;
    };
    enum class Bc { Bc1, Bc1Alpha, Bc2, Bc3, Bc4 };
    // Writes the blocks of all mips, and the RGBA8 texels they decode to.
    const auto makeBc = [&](Bc kind, std::vector<uint8_t>& blocks, std::vector<uint8_t>& texels) {
      uint32_t mip = 0;
      for (uint32_t s = 64; s >= 1; s /= 2, ++mip) {
        const uint32_t blocksPerSide = std::max(1u, (s + 3) / 4);
        std::vector<uint8_t> image(size_t(blocksPerSide) * 4 * blocksPerSide * 4 * 4);
        for (uint32_t by = 0; by < blocksPerSide; ++by) {
          for (uint32_t bx = 0; bx < blocksPerSide; ++bx) {
            const BlockColors colors = blockColors(bx, by, mip, kind == Bc::Bc1Alpha);
            uint8_t rgb0[3], rgb1[3];
            expand565(colors.c0, rgb0);
            expand565(colors.c1, rgb1);
            const uint8_t red0 = uint8_t(30 + 28 * ((bx + by + mip) % 8)), red1 = uint8_t(250 - 30 * ((bx + 3 * by) % 8));
            uint32_t colorIndices = 0;
            uint64_t alphaBits = 0;      // BC2: 4 bits per texel. BC3 and BC4: 3-bit indices.
            for (uint32_t ty = 0; ty < 4; ++ty) {
              for (uint32_t tx = 0; tx < 4; ++tx) {
                const uint32_t i = ty * 4 + tx;
                const uint32_t index = ((tx / 2) + (ty / 2)) & 1;
                const bool rightHalf = (bx * 4 + tx) * 2 >= s;
                uint8_t* texel = &image[((size_t(by) * 4 + ty) * blocksPerSide * 4 + bx * 4 + tx) * 4];
                switch (kind) {
                case Bc::Bc1:
                case Bc::Bc1Alpha:
                case Bc::Bc2:
                case Bc::Bc3:
                {
                  const bool transparent = kind == Bc::Bc1Alpha && rightHalf;
                  colorIndices |= uint32_t(transparent ? 3 : index) << (2 * i);
                  const uint8_t* rgb = index ? rgb1 : rgb0;
                  texel[0] = transparent ? 0 : rgb[0];
                  texel[1] = transparent ? 0 : rgb[1];
                  texel[2] = transparent ? 0 : rgb[2];
                  texel[3] = transparent ? 0 : 255;
                  if (kind == Bc::Bc2) {
                    const uint64_t alpha4 = rightHalf ? 6 : 15;   // 102 or 255
                    alphaBits |= alpha4 << (4 * i);
                    texel[3] = uint8_t(alpha4 * 17);
                  } else if (kind == Bc::Bc3) {
                    alphaBits |= uint64_t(rightHalf ? 1 : 0) << (3 * i);   // alpha0 255, alpha1 102
                    texel[3] = rightHalf ? 102 : 255;
                  }
                  break;
                }
                case Bc::Bc4:
                  alphaBits |= uint64_t(index) << (3 * i);
                  texel[0] = index ? red1 : red0;
                  texel[1] = 0;
                  texel[2] = 0;
                  texel[3] = 255;
                  break;
                }
              }
            }
            const auto put8 = [&](uint8_t v) { blocks.push_back(v); };
            const auto put16 = [&](uint16_t v) { put8(uint8_t(v & 0xFF)); put8(uint8_t(v >> 8)); };
            const auto put32 = [&](uint32_t v) { put16(uint16_t(v & 0xFFFF)); put16(uint16_t(v >> 16)); };
            const auto put48 = [&](uint64_t v) { for (int k = 0; k < 6; ++k) { put8(uint8_t((v >> (8 * k)) & 0xFF)); } };
            switch (kind) {
            case Bc::Bc2:
              put32(uint32_t(alphaBits & 0xFFFFFFFFu));
              put32(uint32_t(alphaBits >> 32));
              break;
            case Bc::Bc3:
              put8(255);
              put8(102);
              put48(alphaBits);
              break;
            case Bc::Bc4:
              put8(red0);
              put8(red1);
              put48(alphaBits);
              break;
            default:
              break;
            }
            if (kind != Bc::Bc4) {
              put16(colors.c0);
              put16(colors.c1);
              put32(colorIndices);
            }
          }
        }
        // The texels of the mip, without the block padding of mips smaller than a block.
        for (uint32_t y = 0; y < s; ++y) {
          const uint8_t* row = &image[size_t(y) * blocksPerSide * 4 * 4];
          texels.insert(texels.end(), row, row + size_t(s) * 4);
        }
        if (s == 1) {
          break;
        }
      }
    };
    struct BcCube {
      Bc kind;
      remixapi_Format format;
      uint32_t vkFormat;
      bool alphaTest;
    };
    const BcCube cubes[5] = {
      { Bc::Bc1, REMIXAPI_FORMAT_BC1_RGB_UNORM, 0, false },
      { Bc::Bc1Alpha, REMIXAPI_FORMAT_BC1_RGB_UNORM, 133, true },
      { Bc::Bc2, REMIXAPI_FORMAT_BC1_RGB_UNORM, 135, true },
      { Bc::Bc3, REMIXAPI_FORMAT_BC3_UNORM, 0, true },
      { Bc::Bc4, REMIXAPI_FORMAT_BC1_RGB_UNORM, 139, false },
    };
    remixapi_MaterialHandle materials[6] = {};
    std::vector<uint8_t> bc4Texels;
    for (int k = 0; k < 5; ++k) {
      std::vector<uint8_t> blocks, texels;
      makeBc(cubes[k].kind, blocks, texels);
      remixapi_Bool supported = 0;
      if (cubes[k].vkFormat != 0) {
        bcCase.expect(g_remix.QueryFormatSupport(REMIXAPI_FORMAT_USE_TEXTURE, cubes[k].vkFormat, &supported), kOk,
                      "QueryFormatSupport texture");
        bcCase.expect(supported ? kOk : kInvalid, kOk, "the runtime takes the BC format");
      }
      const uint64_t hash = 0x6300000000000001ull + uint64_t(k);
      if (!bcTexturesReference) {
        createTexture(hash, 64, 64, 7, blocks, cubes[k].format, cubes[k].vkFormat, 0, "CreateTexture bc");
      } else {
        createTexture(hash, 64, 64, 7, texels, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture bc reference");
      }
      if (cubes[k].kind == Bc::Bc4) {
        bc4Texels = texels;
      }
      MaterialTextures textures;
      textures.albedo = hash;
      check(createMaterial(0x7300000000000001ull + uint64_t(k), textures, cubes[k].alphaTest, nullptr, materials[k]),
            "CreateMaterial bc");
    }
    // The BC4 texture as a smoothness map: a material description reads it as it is, the reference converts it.
    MaterialTextures smooth;
    smooth.albedo = 0x6300000000000001ull;
    if (!bcTexturesReference) {
      remixapi_MaterialInfoMappingEXT mapping = newMapping();
      mapping.roughness = slotOf(0x6300000000000005ull, REMIXAPI_TEXTURE_CHANNEL_R, REMIXAPI_TEXTURE_SLOT_FLAG_INVERT, 1.f, 0.f);
      bcCase.expect(createMaterial(0x7300000000000006ull, smooth, false, &mapping, materials[5]), kOk, "CreateMaterial bc smoothness");
    } else {
      const std::vector<uint8_t> roughness = convertTexels(bc4Texels, [](uint8_t* p) {
        const uint8_t r = uint8_t(255 - p[0]);
        p[0] = p[1] = p[2] = r;
        p[3] = 255;
      });
      createTexture(0x6300000000000010ull, 64, 64, 7, roughness, REMIXAPI_FORMAT_R8G8B8A8_UNORM, 0, 0, "CreateTexture bc reference roughness");
      smooth.roughness = 0x6300000000000010ull;
      check(createMaterial(0x7300000000000006ull, smooth, false, nullptr, materials[5]), "CreateMaterial bc reference smoothness");
    }
    for (int k = 0; k < 6; ++k) {
      const remixapi_MeshHandle mesh = createCubeMesh(0x8300000000000001ull + uint64_t(k), materials[k], 0xFFFFFFFFu);
      retainCube(mesh, -5.f + 2.f * float(k), 4.8f, 0.f, bcInstances[k]);
    }
  }

  uint64_t serviced[3] = {};
  if (particles) {
    remixapi_InstanceInfoParticleSystemEXT ps {};
    ps.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT;
    ps.maxNumParticles = 2000;
    ps.hideEmitter = 1;
    ps.minTimeToLive = 1.f;
    ps.maxTimeToLive = 3.f;
    ps.spawnRatePerSecond = 300.f;
    ps.initialVelocityFromNormal = 2.f;
    ps.initialVelocityConeAngleDegrees = 30.f;
    ps.gravityForce = -0.5f;
    remixapi_InstanceInfo pi {};
    pi.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    pi.pNext = &ps;
    pi.mesh = cubeMesh;
    pi.transform = translate(0.f, 0.5f, 3.f, 0.5f);
    check(createRetained(&pi, &serviced[0]), "CreateRetainedInstance particles");
    pi.pNext = nullptr;
    pi.categoryFlags = REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE_EMITTER;
    pi.transform = translate(-3.f, 0.5f, 3.f, 0.5f);
    check(createRetained(&pi, &serviced[1]), "CreateRetainedInstance emitter category");
    pi.categoryFlags = REMIXAPI_INSTANCE_CATEGORY_BIT_VIEW_MODEL;
    pi.transform = translate(3.f, 0.5f, 3.f, 0.5f);
    check(createRetained(&pi, &serviced[2]), "CreateRetainedInstance view model");
  }

  // --bad-values and --lifecycle (docs/frontend-conformance.md).
  const float kNaN = std::nanf("");
  const float kInf = HUGE_VALF;
  CaseCalls bad { "bad-values" };
  CaseCalls life { "lifecycle" };
  std::vector<remixapi_HardcodedVertex> caseCube;
  std::vector<uint32_t> caseCubeIdx;
  cube(caseCube, caseCubeIdx);
  // A mesh of one cube surface, with optional skinning: bone 0 holds the bottom half, bone 1 the top half.
  const auto caseMesh = [&](uint64_t hash, const std::vector<remixapi_HardcodedVertex>& v, const std::vector<uint32_t>& idx,
                            const std::vector<uint32_t>* blendIndices, remixapi_MeshHandle* out, bool batched = false) {
    std::vector<float> weights(v.size(), 1.f);
    remixapi_MeshInfoSurfaceTriangles s {};
    s.vertices_values = v.data(); s.vertices_count = v.size();
    s.indices_values = idx.data(); s.indices_count = idx.size();
    s.material = cubeMat;
    if (blendIndices != nullptr) {
      s.skinning_hasvalue = 1;
      s.skinning_value.bonesPerVertex = 1;
      s.skinning_value.blendWeights_values = weights.data();
      s.skinning_value.blendWeights_count = uint32_t(weights.size());
      s.skinning_value.blendIndices_values = blendIndices->data();
      s.skinning_value.blendIndices_count = uint32_t(blendIndices->size());
    }
    remixapi_MeshInfo mi {};
    mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
    mi.hash = hash;
    mi.surfaces_values = &s;
    mi.surfaces_count = 1;
    return batched ? g_remix.CreateMeshBatched(&mi, out) : g_remix.CreateMesh(&mi, out);
  };
  std::vector<uint32_t> twoBones(caseCube.size());
  for (size_t v = 0; v < caseCube.size(); ++v) {
    twoBones[v] = caseCube[v].position[1] > 0.f ? 1u : 0u;
  }
  // A cube twice as tall, for the meshes whose hash is reused for other geometry.
  std::vector<remixapi_HardcodedVertex> tallCube = caseCube;
  for (remixapi_HardcodedVertex& v : tallCube) {
    v.position[1] *= 2.f;
  }
  remixapi_MeshHandle caseSkinned = nullptr, caseNaN = nullptr, caseIndex = nullptr, caseEmpty = nullptr,
                      caseBoneIndex = nullptr, reusedMesh = nullptr;
  uint64_t reusedInstance = 0;
  if (badValues) {
    check(caseMesh(0x8000000000000020ull, caseCube, caseCubeIdx, &twoBones, &caseSkinned), "CreateMesh case skinned");
  }
  if (lifecycle) {
    check(caseMesh(0x8000000000000031ull, caseCube, caseCubeIdx, nullptr, &reusedMesh), "CreateMesh reused");
    remixapi_InstanceInfo ri {};
    ri.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ri.mesh = reusedMesh;
    ri.transform = translate(-4.f, 0.5f, -3.f, 0.6f);
    check(createRetained(&ri, &reusedInstance), "CreateRetainedInstance reused");
  }
  // A skinned case cube drawn with the given bones.
  const auto drawSkinned = [&](remixapi_MeshHandle mesh, const remixapi_Transform* bones, uint32_t count, float x) {
    remixapi_InstanceInfoBoneTransformsEXT bonesExt {};
    bonesExt.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT;
    bonesExt.boneTransforms_values = bones;
    bonesExt.boneTransforms_count = count;
    remixapi_InstanceInfo si {};
    si.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    si.pNext = &bonesExt;
    si.mesh = mesh;
    si.transform = translate(x, 0.5f, -4.f, 0.6f);
    return g_remix.DrawInstance(&si);
  };
  const auto drawCase = [&](remixapi_MeshHandle mesh, float x) {
    remixapi_InstanceInfo ci {};
    ci.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ci.mesh = mesh;
    ci.transform = translate(x, 0.5f, -4.f, 0.6f);
    check(g_remix.DrawInstance(&ci), "DrawInstance case mesh");
  };
  // The broken values of one frame. The clean run sends the same calls with valid values.
  const auto badValuesFrame = [&](int frame, const remixapi_CameraInfo& goodCamera) {
    const int k = frame - caseFrame;
    if (k < 0) {
      return;
    }
    const float x = clean ? 1.f : kNaN;
    const remixapi_ErrorCode rejected = clean ? kOk : kInvalid;
    if (k == 0) {
      remixapi_InstanceInfo ii {};
      ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      ii.mesh = cubeMesh;
      ii.transform = translate(0.f, 3.f, 0.f, 0.3f);
      ii.transform.matrix[0][3] = clean ? 0.f : kNaN;
      bad.expect(g_remix.DrawInstance(&ii), rejected, "DrawInstance NaN transform");
      ii.transform.matrix[1][1] = clean ? 0.3f : kInf;
      ii.transform.matrix[0][3] = 0.f;
      bad.expect(g_remix.DrawInstance(&ii), rejected, "DrawInstance infinite transform");
      ii.transform = translate(0.f, 3.f, 1.f, 0.3f);
      ii.transform.matrix[2][3] = clean ? 1.f : kNaN;
      uint64_t created = 0;
      bad.expect(createRetained(&ii, &created), rejected, "CreateRetainedInstance NaN transform");
      if (created != 0) {
        destroyRetained(&created, 1);
      }
      remixapi_RetainedInstanceUpdate up {};
      up.handle = retained[1];
      up.flags = REMIXAPI_RETAINED_UPDATE_TRANSFORM;
      up.transform = translate(2.5f, 0.75f, 1.5f, 1.5f);
      up.transform.matrix[1][3] = clean ? 0.75f : kNaN;
      bad.expect(updateRetainedMany(&up, 1), kOk, "UpdateRetainedInstances NaN transform");
      remixapi_Transform copies[2] = { translate(0.f, 0.f, 0.f), translate(1.f, 0.f, 0.f) };
      copies[1].matrix[0][0] = clean ? 1.f : kNaN;
      remixapi_InstanceInfoGpuInstancingEXT gi {};
      gi.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT;
      gi.instanceTransforms_values = copies;
      gi.instanceTransforms_count = 2;
      ii.pNext = &gi;
      ii.transform = translate(0.f, 3.f, 2.f, 0.3f);
      bad.expect(g_remix.DrawInstance(&ii), rejected, "DrawInstance NaN GPU-instance transform");
      // A decal order past 255. The clean run sends the highest valid order.
      remixapi_InstanceInfoDecalOrderEXT order {};
      order.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT;
      order.sortOrder = clean ? 255u : 256u;
      ii.pNext = &order;
      ii.categoryFlags = REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_STATIC;
      ii.transform = translate(0.f, 3.f, 3.f, 0.3f);
      bad.expect(g_remix.DrawInstance(&ii), rejected, "DrawInstance decal order 256");
      created = 0;
      bad.expect(createRetained(&ii, &created), rejected, "CreateRetainedInstance decal order 256");
      if (created != 0) {
        destroyRetained(&created, 1);
      }
      ii.categoryFlags = 0;
      ii.pNext = nullptr;
      // A second camera after the good one, which is rejected without touching the good one.
      remixapi_CameraInfoParameterizedEXT cam = *static_cast<const remixapi_CameraInfoParameterizedEXT*>(goodCamera.pNext);
      cam.position.y = clean ? cam.position.y : kNaN;
      remixapi_CameraInfo ci = goodCamera;
      ci.pNext = &cam;
      bad.expect(g_remix.SetupCamera(&ci), kOk, "SetupCamera NaN position");

      std::vector<remixapi_HardcodedVertex> nanCube = caseCube;
      if (!clean) {
        nanCube[3].position[0] = kNaN;
        nanCube[17].position[2] = -kInf;
      }
      bad.expect(caseMesh(0x8000000000000021ull, nanCube, caseCubeIdx, nullptr, &caseNaN), kOk, "CreateMesh NaN positions");
      std::vector<uint32_t> farIndex = caseCubeIdx;
      if (!clean) {
        farIndex[7] = 1000;
      }
      bad.expect(caseMesh(0x8000000000000022ull, caseCube, farIndex, nullptr, &caseIndex), kOk, "CreateMesh index past the vertex count");
      {
        remixapi_MeshInfoSurfaceTriangles s[2] = {};
        s[0].vertices_values = caseCube.data(); s[0].vertices_count = clean ? caseCube.size() : 0;
        s[0].indices_values = caseCubeIdx.data(); s[0].indices_count = clean ? caseCubeIdx.size() : 0;
        s[0].material = cubeMat;
        s[1] = s[0];
        s[1].vertices_count = caseCube.size();
        s[1].indices_count = caseCubeIdx.size();
        remixapi_MeshInfo mi {};
        mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
        mi.hash = 0x8000000000000023ull;
        mi.surfaces_values = clean ? &s[1] : s;
        mi.surfaces_count = clean ? 1 : 2;
        bad.expect(g_remix.CreateMesh(&mi, &caseEmpty), kOk, "CreateMesh with an empty surface");
        remixapi_MeshHandle none = nullptr;
        mi.hash = 0x8000000000000024ull;
        mi.surfaces_values = &s[1];
        mi.surfaces_count = clean ? 1 : 0;
        bad.expect(g_remix.CreateMesh(&mi, &none), rejected, "CreateMesh without surfaces");
        if (clean && none != nullptr) {
          g_remix.DestroyMesh(none);
        }
      }
      {
        std::vector<uint32_t> shortIndices = twoBones;
        if (!clean) {
          shortIndices.resize(shortIndices.size() / 2);
        }
        remixapi_MeshHandle none = nullptr;
        bad.expect(caseMesh(0x8000000000000025ull, caseCube, caseCubeIdx, &shortIndices, &none), rejected,
                   "CreateMesh with too few blend indices");
        if (clean && none != nullptr) {
          g_remix.DestroyMesh(none);
        }
      }
      std::vector<uint32_t> wideIndex = twoBones;
      if (!clean) {
        wideIndex[0] = 300;
      }
      bad.expect(caseMesh(0x8000000000000026ull, caseCube, caseCubeIdx, &wideIndex, &caseBoneIndex), kOk, "CreateMesh blend index 300");

      remixapi_Transform bones[2] = { translate(0, 0, 0), translate(0, 0, 0) };
      bones[1].matrix[1][1] = clean ? 1.f : kNaN;
      bad.expect(drawSkinned(caseSkinned, bones, 2, -1.f), kOk, "DrawInstance NaN bone");
      std::vector<remixapi_Transform> many(clean ? 2 : 300, translate(0, 0, 0));
      bad.expect(drawSkinned(caseSkinned, many.data(), uint32_t(many.size()), 0.f), kOk, "DrawInstance 300 bones");
      bad.expect(drawSkinned(caseSkinned, clean ? bones : nullptr, 2, 1.f), rejected, "DrawInstance null bones");
    }
    if (k < 10) {
      const remixapi_Transform bones[2] = { translate(0, 0, 0), translate(0.2f, 0, 0) };
      bad.expect(drawSkinned(caseSkinned, bones, clean ? 2 : 1, 2.f), kOk, "DrawInstance missing bone");
    }
    drawCase(caseNaN, -3.f);
    drawCase(caseIndex, -2.f);
    drawCase(caseEmpty, 3.f);
    const remixapi_Transform bones[2] = { translate(0, 0, 0), translate(0.2f, 0, 0) };
    check(drawSkinned(caseBoneIndex, bones, 2, 4.f), "DrawInstance blend index 300");
  };
  // --caller-threads: the cubes and meshes of thread t are those whose index modulo the thread count is t.
  constexpr int kThreadCubes = 32;
  constexpr int kThreadMeshes = 2;
  remixapi_MeshHandle threadMeshes[kThreadMeshes] = {};
  const auto callerThreadsFrame = [&](int frame) {
    const auto work = [&](int t) {
      for (int m = t; m < kThreadMeshes; m += callerThreads) {
        if (frame == caseFrame) {
          check(caseMesh(0x8000000000000040ull + uint64_t(m), m == 0 ? caseCube : tallCube, caseCubeIdx, nullptr,
                         &threadMeshes[m], m == 0), m == 0 ? "CreateMeshBatched thread" : "CreateMesh thread");
        }
        if (frame >= caseFrame) {
          remixapi_InstanceInfo mi {};
          mi.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
          mi.mesh = threadMeshes[m];
          mi.transform = translate(-1.f + 2.f * float(m), 1.5f, 4.f, 0.5f);
          check(g_remix.DrawInstance(&mi), "DrawInstance thread mesh");
        }
      }
      for (int c = t; c < kThreadCubes; c += callerThreads) {
        remixapi_InstanceInfo ci {};
        ci.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
        ci.mesh = cubeMesh;
        ci.transform = translate(-6.f + 0.4f * float(c), 0.2f, -6.f, 0.3f);
        check(g_remix.DrawInstance(&ci), "DrawInstance thread cube");
      }
    };
    std::vector<std::thread> threads;
    for (int t = 1; t < callerThreads; ++t) {
      threads.emplace_back(work, t);
    }
    work(0);
    for (std::thread& thread : threads) {
      thread.join();
    }
  };
  // The calls in unexpected orders of one frame.
  const auto lifecycleFrame = [&](int frame) {
    if (frame == caseFrame) {
      const uint64_t unknown = 0xDEAD000000000001ull;
      life.expect(destroyRetained(&unknown, 1), kOk, "DestroyRetainedInstances unknown");
      remixapi_InstanceInfo ii {};
      ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      ii.mesh = cubeMesh;
      ii.transform = translate(4.f, 0.5f, -3.f, 0.5f);
      uint64_t a = 0;
      check(createRetained(&ii, &a), "CreateRetainedInstance lifecycle");
      life.expect(destroyRetained(&a, 1), kOk, "DestroyRetainedInstances");
      life.expect(destroyRetained(&a, 1), kOk, "DestroyRetainedInstances twice");
      remixapi_RetainedInstanceUpdate up {};
      up.handle = a;
      up.flags = REMIXAPI_RETAINED_UPDATE_TRANSFORM;
      up.transform = translate(4.f, 1.f, -3.f, 0.5f);
      life.expect(updateRetainedMany(&up, 1), kOk, "UpdateRetainedInstances after destroy");
      life.expect(updateRetained(a, &ii), kOk, "UpdateRetainedInstance after destroy");

      life.expect(g_remix.DestroyMesh(reinterpret_cast<remixapi_MeshHandle>(0x80000000DEAD0001ull)), kOk, "DestroyMesh unknown");
      remixapi_MeshHandle once = nullptr;
      check(caseMesh(0x8000000000000030ull, caseCube, caseCubeIdx, nullptr, &once), "CreateMesh lifecycle");
      life.expect(g_remix.DestroyMesh(once), kOk, "DestroyMesh");
      life.expect(g_remix.DestroyMesh(once), kOk, "DestroyMesh twice");

      // A live hash created again with other geometry is dropped: the instance keeps the first geometry.
      remixapi_MeshHandle again = nullptr;
      life.expect(caseMesh(0x8000000000000031ull, tallCube, caseCubeIdx, nullptr, &again), kOk, "CreateMesh live hash");

      // A batched create and a destroy of the same hash before the next draw, then the hash with other geometry.
      remixapi_MeshHandle batched = nullptr;
      life.expect(caseMesh(0x8000000000000032ull, caseCube, caseCubeIdx, nullptr, &batched, true), kOk, "CreateMeshBatched");
      life.expect(g_remix.DestroyMesh(batched), kOk, "DestroyMesh of a pending batched create");
      life.expect(caseMesh(0x8000000000000032ull, tallCube, caseCubeIdx, nullptr, &batched, true), kOk, "CreateMeshBatched again");
      ii.mesh = batched;
      ii.transform = translate(5.f, 1.f, -3.f, 0.5f);
      uint64_t b = 0;
      check(createRetained(&ii, &b), "CreateRetainedInstance batched");
    } else if (frame == caseFrame + 10) {
      // The reused hash destroyed and created with other geometry, and its instance described again.
      life.expect(g_remix.DestroyMesh(reusedMesh), kOk, "DestroyMesh reused");
      life.expect(caseMesh(0x8000000000000031ull, tallCube, caseCubeIdx, nullptr, &reusedMesh), kOk, "CreateMesh reused again");
      remixapi_InstanceInfo ri {};
      ri.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      ri.mesh = reusedMesh;
      ri.transform = translate(-4.f, 0.5f, -3.f, 0.6f);
      life.expect(updateRetained(reusedInstance, &ri), kOk, "UpdateRetainedInstance reused");
    }
  };

  // --texture-update. The texture is made before frame 300, and the patches run inside the log window of frames 300-599.
  CaseCalls textures { "texture-update" };
  constexpr uint64_t kPatchedTextureHash = 0x80000000000000B0ull;
  constexpr uint64_t kCompressedTextureHash = 0x80000000000000B1ull;
  constexpr uint32_t kPatchedSize = 256;
  std::vector<uint32_t> patchedChain;
  std::vector<uint32_t> patchPixels(16 * 16, 0xFF2040E0u);
  remixapi_TextureHandle patchedTexture = nullptr, compressedTexture = nullptr;
  remixapi_MaterialHandle patchedMaterial = nullptr;
  remixapi_MeshHandle patchedMesh = nullptr;
  uint64_t patchedRetained = 0;
  std::wstring patchedPath;
  const auto textureUpdateFrame = [&](int frame) {
    if (frame == 10) {
      uint32_t mips = 0;
      for (uint32_t size = kPatchedSize; size > 0; size >>= 1) {
        patchedChain.insert(patchedChain.end(), size_t(size) * size, 0xFF808080u);
        ++mips;
      }
      remixapi_TextureInfo ti {};
      ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
      ti.hash = kPatchedTextureHash;
      ti.width = kPatchedSize;
      ti.height = kPatchedSize;
      ti.depth = 1;
      ti.mipLevels = mips;
      ti.format = REMIXAPI_FORMAT_R8G8B8A8_SRGB;
      ti.data = patchedChain.data();
      ti.dataSize = patchedChain.size() * sizeof(uint32_t);
      check(g_remix.CreateTexture(&ti, &patchedTexture), "CreateTexture patched");
      static const uint8_t kBlock[8] = {};
      ti.hash = kCompressedTextureHash;
      ti.width = 4;
      ti.height = 4;
      ti.mipLevels = 1;
      ti.format = REMIXAPI_FORMAT_BC1_RGB_UNORM;
      ti.data = kBlock;
      ti.dataSize = sizeof(kBlock);
      check(g_remix.CreateTexture(&ti, &compressedTexture), "CreateTexture compressed");

      wchar_t buffer[32];
      swprintf(buffer, 32, L"0x%llX", static_cast<unsigned long long>(kPatchedTextureHash));
      patchedPath = buffer;
      remixapi_MaterialInfoOpaqueEXT opaque {};
      opaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
      opaque.albedoConstant = { 1.f, 1.f, 1.f };
      opaque.opacityConstant = 1.f;
      opaque.roughnessConstant = 0.5f;
      opaque.alphaTestType = 7;
      remixapi_MaterialInfo mi {};
      mi.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
      mi.pNext = &opaque;
      mi.hash = 0x80000000000000B2ull;
      mi.albedoTexture = patchedPath.c_str();
      check(g_remix.CreateMaterial(&mi, &patchedMaterial), "CreateMaterial patched");
      remixapi_MeshInfoSurfaceTriangles s {};
      s.vertices_values = caseCube.data(); s.vertices_count = caseCube.size();
      s.indices_values = caseCubeIdx.data(); s.indices_count = caseCubeIdx.size();
      s.material = patchedMaterial;
      remixapi_MeshInfo mesh {};
      mesh.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
      mesh.hash = 0x80000000000000B3ull;
      mesh.surfaces_values = &s;
      mesh.surfaces_count = 1;
      check(g_remix.CreateMesh(&mesh, &patchedMesh), "CreateMesh patched");
      remixapi_InstanceInfo ri {};
      ri.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      ri.mesh = patchedMesh;
      ri.transform = translate(3.f, 0.5f, -4.f, 0.5f);
      check(createRetained(&ri, &patchedRetained), "CreateRetainedInstance patched");
    }
    if (frame >= caseFrame && frame < caseFrame + 100) {
      remixapi_TextureUpdateRect rect {};
      rect.x = 8 + uint32_t(frame - caseFrame) * 2;
      rect.y = 8;
      rect.width = 16;
      rect.height = 16;
      rect.rowPitch = 16 * 4;
      rect.pixels = patchPixels.data();
      const remixapi_TextureUpdateInfo info { patchedTexture, &rect, 1 };
      textures.expect(updateTexture(&info, 1), kOk, "UpdateTexture");
    } else if (frame == caseFrame + 110) {
      remixapi_TextureUpdateRect rect {};
      rect.width = 4;
      rect.height = 4;
      rect.pixels = patchPixels.data();
      remixapi_TextureUpdateInfo info { compressedTexture, &rect, 1 };
      textures.expect(updateTexture(&info, 1), REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE, "UpdateTexture compressed");
      info.texture = reinterpret_cast<remixapi_TextureHandle>(0x80000000DEAD00B0ull);
      textures.expect(updateTexture(&info, 1), kInvalid, "UpdateTexture stale handle");
      info.texture = patchedTexture;
      rect.x = kPatchedSize - 2;
      textures.expect(updateTexture(&info, 1), kInvalid, "UpdateTexture outside the texture");
      rect.x = 0;
      rect.rowPitch = 4;
      textures.expect(updateTexture(&info, 1), kInvalid, "UpdateTexture short pitch");
      rect.rowPitch = 0;
      rect.pixels = nullptr;
      textures.expect(updateTexture(&info, 1), kInvalid, "UpdateTexture null pixels");
      textures.expect(updateTexture(nullptr, 1), kInvalid, "UpdateTexture null array");
      textures.expect(updateTexture(nullptr, 0), kOk, "UpdateTexture empty");
    }
  };

  // --material-update. The rest of the scene holds still (staticScene below), so an update is the only change and the
  // runtime may skip its scene uploads. The runtime logs [MaterialUpdate] and its material self-checks every 300 frames:
  //   10       the cubes are made.
  //   320-580  per-frame parameter updates, with nothing else changing.
  //   400      calls that must fail or change nothing.
  //   620-710  a second material loses its only user, is updated, gets the user back, and is updated back to its
  //            first value, all in place.
  //   740      an alpha test change, which rebuilds the users.
  //   760-880  per-frame parameter updates after the rebuild.
  // The case needs at least 900 frames.
  CaseCalls materials { "material-update" };
  constexpr uint64_t kUpdatedMaterialHash = 0x80000000000000A0ull;
  constexpr uint64_t kCycledMaterialHash = 0x80000000000000A3ull;
  remixapi_MaterialInfoOpaqueEXT updatedOpaque {};
  updatedOpaque.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT;
  updatedOpaque.albedoConstant = { 0.6f, 0.6f, 0.6f };
  updatedOpaque.opacityConstant = 1.f;
  updatedOpaque.roughnessConstant = 0.5f;
  updatedOpaque.alphaTestType = 7;
  updatedOpaque.alphaReferenceValue = 0;
  remixapi_MaterialInfo updatedInfo {};
  updatedInfo.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO;
  updatedInfo.pNext = &updatedOpaque;
  updatedInfo.hash = kUpdatedMaterialHash;
  remixapi_MaterialInfoOpaqueEXT cycledOpaque = updatedOpaque;
  cycledOpaque.albedoConstant = { 0.2f, 0.8f, 0.2f };
  remixapi_MaterialInfo cycledInfo = updatedInfo;
  cycledInfo.pNext = &cycledOpaque;
  cycledInfo.hash = kCycledMaterialHash;
  remixapi_MaterialHandle updatedMaterial = nullptr, overrideBase = nullptr, cycledMaterial = nullptr;
  remixapi_MeshHandle updatedMesh = nullptr, overrideMesh = nullptr, cycledMesh = nullptr;
  uint64_t updatedRetained[2] = {};
  uint64_t cycledRetained = 0;
  const auto createCycledInstance = [&]() {
    remixapi_InstanceInfo ri {};
    ri.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ri.mesh = cycledMesh;
    ri.transform = translate(-2.5f, 0.5f, -5.f, 0.5f);
    materials.expect(createRetained(&ri, &cycledRetained), kOk, "CreateRetainedInstance cycled");
  };
  const auto updateParameters = [&](float t) {
    updatedOpaque.roughnessConstant = 0.1f + 0.8f * t;
    updatedInfo.emissiveIntensity = 1.f + 3.f * t;
    updatedInfo.emissiveColorConstant = { 1.f, 0.5f, 0.2f };
    materials.expect(updateMaterial(updatedMaterial, &updatedInfo), kOk, "UpdateMaterial parameters");
  };
  const auto materialUpdateFrame = [&](int frame) {
    if (frame == 10) {
      check(g_remix.CreateMaterial(&updatedInfo, &updatedMaterial), "CreateMaterial updated");
      remixapi_MaterialInfo baseInfo = updatedInfo;
      baseInfo.hash = kUpdatedMaterialHash + 1;
      check(g_remix.CreateMaterial(&baseInfo, &overrideBase), "CreateMaterial override base");
      check(g_remix.CreateMaterial(&cycledInfo, &cycledMaterial), "CreateMaterial cycled");
      const auto meshOf = [&](uint64_t hash, remixapi_MaterialHandle material, remixapi_MeshHandle* out) {
        remixapi_MeshInfoSurfaceTriangles s {};
        s.vertices_values = caseCube.data(); s.vertices_count = caseCube.size();
        s.indices_values = caseCubeIdx.data(); s.indices_count = caseCubeIdx.size();
        s.material = material;
        remixapi_MeshInfo mi {};
        mi.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
        mi.hash = hash;
        mi.surfaces_values = &s;
        mi.surfaces_count = 1;
        check(g_remix.CreateMesh(&mi, out), "CreateMesh material-update");
      };
      meshOf(0x80000000000000A1ull, updatedMaterial, &updatedMesh);
      meshOf(0x80000000000000A2ull, overrideBase, &overrideMesh);
      meshOf(0x80000000000000A4ull, cycledMaterial, &cycledMesh);
      remixapi_InstanceInfo ri {};
      ri.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      ri.mesh = updatedMesh;
      ri.transform = translate(-3.f, 0.5f, -4.f, 0.5f);
      check(createRetained(&ri, &updatedRetained[0]), "CreateRetainedInstance material-update");
      remixapi_InstanceInfoMaterialOverrideEXT over {};
      over.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
      over.material = updatedMaterial;
      ri.pNext = &over;
      ri.mesh = overrideMesh;
      ri.transform = translate(-2.f, 0.5f, -4.f, 0.5f);
      check(createRetained(&ri, &updatedRetained[1]), "CreateRetainedInstance material-update override");
      createCycledInstance();
    }
    if (frame >= 320 && frame <= 580) {
      updateParameters(float(frame - 320) / 260.f);
    } else if (frame >= 760 && frame <= 880) {
      updateParameters(1.f - float(frame - 760) / 120.f);
    }
    if (frame == caseFrame) {
      // The description of the update made earlier in this frame is no change.
      materials.expect(updateMaterial(updatedMaterial, &updatedInfo), kOk, "UpdateMaterial repeat");
      remixapi_MaterialInfoTranslucentEXT translucent {};
      translucent.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT;
      remixapi_MaterialInfo other = updatedInfo;
      other.pNext = &translucent;
      materials.expect(updateMaterial(updatedMaterial, &other), kInvalid, "UpdateMaterial type change");
      materials.expect(updateMaterial(reinterpret_cast<remixapi_MaterialHandle>(0x80000000DEAD00A0ull), &updatedInfo), kInvalid, "UpdateMaterial stale handle");
      other = updatedInfo;
      other.sType = REMIXAPI_STRUCT_TYPE_NONE;
      materials.expect(updateMaterial(updatedMaterial, &other), kInvalid, "UpdateMaterial wrong sType");
      other = updatedInfo;
      other.hash = kUpdatedMaterialHash + 7;
      materials.expect(updateMaterial(updatedMaterial, &other), kInvalid, "UpdateMaterial other hash");
    }
    if (frame == 620) {
      materials.expect(destroyRetained(&cycledRetained, 1), kOk, "DestroyRetainedInstances cycled");
    } else if (frame == 650) {
      // The material has no user now. Its surface material must take the new value all the same.
      cycledOpaque.albedoConstant = { 0.8f, 0.2f, 0.2f };
      materials.expect(updateMaterial(cycledMaterial, &cycledInfo), kOk, "UpdateMaterial without users");
    } else if (frame == 680) {
      createCycledInstance();
    } else if (frame == 710) {
      // Back to the first value, which a surface material left unwritten would still hold.
      cycledOpaque.albedoConstant = { 0.2f, 0.8f, 0.2f };
      materials.expect(updateMaterial(cycledMaterial, &cycledInfo), kOk, "UpdateMaterial back to the first value");
    } else if (frame == 740) {
      updatedOpaque.alphaTestType = 4;
      updatedOpaque.alphaReferenceValue = 16;
      materials.expect(updateMaterial(updatedMaterial, &updatedInfo), kOk, "UpdateMaterial alpha test");
    }
    if (updatedMesh != nullptr) {
      remixapi_InstanceInfo di {};
      di.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      di.mesh = updatedMesh;
      di.transform = translate(-1.f, 0.5f, -4.f, 0.5f);
      check(g_remix.DrawInstance(&di), "DrawInstance material-update");
    }
  };

  // --config-layers. A step's result is read 10 frames later, since the render thread may run a few frames behind.
  CaseCalls layers { "config-layers" };
  constexpr float kLayerValue = 3.f;
  float layerBase = 0.f;
  uint64_t layerHandle = 0;
  const auto readLayerOption = [&]() {
    char text[64] = {};
    uint32_t size = sizeof(text);
    layers.expect(getConfigValue("rtx.emissiveIntensity", text, &size), kOk, "GetConfigValue");
    return float(std::atof(text));
  };
  const auto expectLayerOption = [&](float want, const char* what) {
    const float got = readLayerOption();
    layers.expect(std::fabs(got - want) < 0.01f ? kOk : REMIXAPI_ERROR_CODE_GENERAL_FAILURE, kOk, what);
  };
  const auto setLayerBlend = [&](float strength, float threshold, const char* what) {
    const remixapi_ConfigLayerBlend blend { layerHandle, strength, threshold };
    layers.expect(setConfigLayerBlends(&blend, 1), kOk, what);
  };
  const auto configLayersFrame = [&](int frame) {
    if (frame == caseFrame) {
      layerBase = readLayerOption();
      const fs::path conf = fs::temp_directory_path() / "remix_testhost_config_layer.conf";
      if (FILE* out = _wfopen(conf.c_str(), L"wb")) {
        std::fprintf(out, "rtx.emissiveIntensity = %f\n", kLayerValue);
        std::fclose(out);
      }
      const std::wstring path = conf.wstring();
      remixapi_ConfigLayerInfoEXT info {};
      info.sType = REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT;
      info.confPath = L"remix_testhost_no_such_file.conf";
      info.priority = 10000;
      info.initialStrength = 1.f;
      info.initialThreshold = 0.1f;
      layers.expect(createConfigLayer(&info, &layerHandle), REMIXAPI_ERROR_CODE_GENERAL_FAILURE, "CreateConfigLayer missing file");
      info.confPath = path.c_str();
      info.initialStrength = kNaN;
      layers.expect(createConfigLayer(&info, &layerHandle), kInvalid, "CreateConfigLayer NaN strength");
      info.initialStrength = 1.f;
      info.sType = REMIXAPI_STRUCT_TYPE_NONE;
      layers.expect(createConfigLayer(&info, &layerHandle), kInvalid, "CreateConfigLayer wrong sType");
      info.sType = REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT;
      layers.expect(createConfigLayer(&info, &layerHandle), kOk, "CreateConfigLayer");

      char tiny[1] = {};
      uint32_t size = 0;
      layers.expect(getConfigValue("rtx.emissiveIntensity", nullptr, &size), kOk, "GetConfigValue size query");
      layers.expect(size > 1 ? kOk : REMIXAPI_ERROR_CODE_GENERAL_FAILURE, kOk, "GetConfigValue reports a size");
      const uint32_t needed = size;
      size = sizeof(tiny);
      layers.expect(getConfigValue("rtx.emissiveIntensity", tiny, &size), REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL, "GetConfigValue small buffer");
      layers.expect(size == needed ? kOk : REMIXAPI_ERROR_CODE_GENERAL_FAILURE, kOk, "GetConfigValue reports the needed size");
      layers.expect(getConfigValue("rtx.no.such.option", nullptr, &size), REMIXAPI_ERROR_CODE_GENERAL_FAILURE, "GetConfigValue unknown key");
    } else if (frame == caseFrame + 10) {
      expectLayerOption(kLayerValue, "strength 1 applies");
      setLayerBlend(0.5f, 0.1f, "SetConfigLayerBlends 0.5");
    } else if (frame == caseFrame + 20) {
      expectLayerOption(layerBase + (kLayerValue - layerBase) * 0.5f, "strength 0.5 blends");
      setLayerBlend(0.25f, 0.1f, "SetConfigLayerBlends lower");
    } else if (frame == caseFrame + 30) {
      expectLayerOption(layerBase + (kLayerValue - layerBase) * 0.25f, "a lower strength applies");
    } else if (frame == caseFrame + 50) {
      expectLayerOption(layerBase + (kLayerValue - layerBase) * 0.25f, "the strength holds without calls");
      const remixapi_ConfigLayerBlend nan { layerHandle, kInf, 0.1f };
      layers.expect(setConfigLayerBlends(&nan, 1), kInvalid, "SetConfigLayerBlends infinity");
      const remixapi_ConfigLayerBlend stale { 0xDEAD0001ull, 0.5f, 0.1f };
      layers.expect(setConfigLayerBlends(&stale, 1), kInvalid, "SetConfigLayerBlends stale handle");
      layers.expect(destroyConfigLayer(layerHandle), kOk, "DestroyConfigLayer");
      layers.expect(destroyConfigLayer(layerHandle), kInvalid, "DestroyConfigLayer twice");
    } else if (frame == caseFrame + 60) {
      expectLayerOption(layerBase, "the option's value returns after the destroy");

      const remixapi_ConfigLayerValue good[] = { { "rtx.emissiveIntensity", "2.0" } };
      const remixapi_ConfigLayerValue other[] = { { "rtx.emissiveIntensity", "2.5" } };
      const remixapi_ConfigLayerValue unknown[] = { { "rtx.no.such.option", "1" } };
      const remixapi_ConfigLayerValue invalid[] = { { "rtx.emissiveIntensity", "banana" } };
      remixapi_ConfigLayerInfoEXT info {};
      info.sType = REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT;
      info.priority = 10000;
      info.initialStrength = 1.f;
      info.initialThreshold = 0.1f;
      layers.expect(createConfigLayer(&info, &layerHandle), kInvalid, "CreateConfigLayer no source");
      info.values_values = good;
      info.values_count = 1;
      info.layerName = "Testhost look";
      info.confPath = L"remix_testhost_config_layer.conf";
      layers.expect(createConfigLayer(&info, &layerHandle), kInvalid, "CreateConfigLayer both sources");
      info.confPath = nullptr;
      info.values_values = unknown;
      layers.expect(createConfigLayer(&info, &layerHandle), kInvalid, "CreateConfigLayer unknown key");
      info.values_values = invalid;
      layers.expect(createConfigLayer(&info, &layerHandle), kInvalid, "CreateConfigLayer invalid value");
      info.values_values = good;
      info.layerName = "looks/testhost";
      layers.expect(createConfigLayer(&info, &layerHandle), kInvalid, "CreateConfigLayer path in name");
      info.layerName = "Testhost look";
      layers.expect(createConfigLayer(&info, &layerHandle), kOk, "CreateConfigLayer in memory");
      uint64_t second = 0;
      info.values_values = other;
      layers.expect(createConfigLayer(&info, &second), REMIXAPI_ERROR_CODE_ALREADY_EXISTS, "CreateConfigLayer name with other values");
      info.values_values = good;
      info.priority = 20000;
      layers.expect(createConfigLayer(&info, &second), REMIXAPI_ERROR_CODE_ALREADY_EXISTS, "CreateConfigLayer name at another priority");
      info.priority = 10000;
      layers.expect(createConfigLayer(&info, &second), kOk, "CreateConfigLayer shares the layer");
      layers.expect(destroyConfigLayer(second), kOk, "DestroyConfigLayer shared handle");
    } else if (frame == caseFrame + 70) {
      expectLayerOption(2.f, "the in-memory layer applies");
      layers.expect(destroyConfigLayer(layerHandle), kOk, "DestroyConfigLayer in memory");
    } else if (frame == caseFrame + 80) {
      expectLayerOption(layerBase, "the option's value returns after the in-memory layer");
    }
  };

  // --material-update proves that an update reaches the GPU while nothing else changes, --origin-step the same for a
  // move of the origin.
  const bool staticScene = materialUpdate || far_world::g.step > 0;
  for (int frame = 0; frame < frames; ++frame) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    // The last 30 frames are static, so a screenshot taken on any of them shows the same scene.
    // With staticScene nothing moves at all, so the runtime sees an unchanged scene unless a case changes it.
    const int t = staticScene ? 0 : std::min(frame, std::max(0, frames - 30));
    const float angle = 0.6f + 0.01f * float(t);
    remixapi_CameraInfoParameterizedEXT cam {};
    cam.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT;
    cam.position = { 9.f * std::sin(angle), 3.5f, -9.f * std::cos(angle) };
    if (fly) {
      cam.position = { flyX(t, frames, 12.f), 3.5f, -9.f };
    }
    const float fx = -cam.position.x, fy = -cam.position.y + 0.5f, fz = -cam.position.z;
    const float fl = std::sqrt(fx * fx + fy * fy + fz * fz);
    cam.forward = { fx / fl, fy / fl, fz / fl };
    // right = up(0,1,0) x forward, normalized; up = forward x right
    float rx = cam.forward.z, rz = -cam.forward.x;
    const float rl = std::sqrt(rx * rx + rz * rz);
    rx /= rl; rz /= rl;
    cam.right = { rx, 0, rz };
    cam.up = { cam.forward.y * rz, cam.forward.z * rx - cam.forward.x * rz, -cam.forward.y * rx };
    cam.fovYInDegrees = 60;
    cam.aspect = float(width) / float(height);
    cam.nearPlane = 0.1f;
    cam.farPlane = 1000;
    remixapi_CameraInfo ci {};
    ci.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO;
    ci.pNext = &cam;
    ci.type = REMIXAPI_CAMERA_TYPE_WORLD;
    check(g_remix.SetupCamera(&ci), "SetupCamera");
    if (badValues) {
      badValuesFrame(frame, ci);
    }
    if (lifecycle) {
      lifecycleFrame(frame);
    }
    if (configLayers && createConfigLayer != nullptr) {
      configLayersFrame(frame);
    }
    if (materialUpdate && updateMaterial != nullptr) {
      materialUpdateFrame(frame);
    }
    if (textureUpdate && updateTexture != nullptr) {
      textureUpdateFrame(frame);
    }
    if (callerThreads > 0) {
      callerThreadsFrame(frame);
    }

    remixapi_InstanceInfo ii {};
    ii.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    ii.mesh = groundMesh;
    ii.transform = translate(0, 0, 0);
    ii.doubleSided = 1;
    check(g_remix.DrawInstance(&ii), "DrawInstance ground");

    remixapi_Transform row[3] = { translate(-1.2f, 0.5f, -1.5f), translate(0, 0.5f + 0.5f * std::sin(0.1f * float(t)), -1.5f), translate(1.2f, 0.5f, -1.5f) };
    remixapi_InstanceInfoGpuInstancingEXT inst {};
    inst.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT;
    inst.instanceTransforms_values = row;
    inst.instanceTransforms_count = 3;
    remixapi_InstanceInfoMaterialOverrideEXT rowMaterial {};
    rowMaterial.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT;
    rowMaterial.material = bc1Mat;
    inst.pNext = bc1Mat ? &rowMaterial : nullptr;
    ii.pNext = &inst;
    ii.mesh = cubeMesh;
    ii.doubleSided = 0;
    check(g_remix.DrawInstance(&ii), "DrawInstance cubes");
    // --usd-mod: the replaced cube once more as a plain per-frame draw, without GPU instancing.
    if (usdMod) {
      ii.pNext = nullptr;
      ii.transform = translate(0.f, 0.5f, 3.5f);
      check(g_remix.DrawInstance(&ii), "DrawInstance replaced cube");
    }

    meshDeformFrame(t);
    meshSkinFrame(t);
    instanceIdsFrame(frame, t);
    conventionsFrame(frame, t);
    instanceStreamsFrame(t);
    instanceTintFrame(t);

    if (!staticScene) {
      remixapi_RetainedInstanceUpdate up {};
      up.handle = retained[0];
      up.flags = REMIXAPI_RETAINED_UPDATE_TRANSFORM;
      up.transform = translate(-2.5f, 0.5f, 1.5f + 0.02f * float(t));
      check(updateRetainedMany(&up, 1), "UpdateRetainedInstances");
    }
    check(drawRetained(nullptr), "DrawRetainedInstances");

    for (int k = 0; k < skinnedCount; ++k) {
      const int s = reorder ? (k + frame) % skinnedCount : k;
      const float a = 6.2831853f * float(s) / float(skinnedCount);
      remixapi_Transform boneTransforms[2] = { translate(0, 0, 0), translate(0.3f * std::sin(0.05f * float(t) + a), 0, 0) };
      remixapi_InstanceInfoBoneTransformsEXT bonesExt {};
      bonesExt.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT;
      bonesExt.boneTransforms_values = boneTransforms;
      bonesExt.boneTransforms_count = 2;
      remixapi_InstanceInfo si {};
      si.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
      si.pNext = &bonesExt;
      si.mesh = skinnedMesh;
      si.transform = translate(5.f * std::cos(a), 0.5f, 5.f * std::sin(a), 0.6f);
      check(g_remix.DrawInstance(&si), "DrawInstance skinned");
    }

    check(g_remix.DrawLightInstance(sphereLight), "DrawLightInstance sphere");
    check(g_remix.DrawLightInstance(sunLight), "DrawLightInstance sun");
    if (usdMod && frame == modEditFrame) {
      writeUsdMod(800.f, 1.4f);
      std::printf("frame %d: mod rewritten\n", frame);
    }
    for (int u = 0; u < lightUpdates && !gridLights.empty(); ++u) {
      const int k = (frame * std::max(1, lightUpdates) + u) % kGridLights;
      remixapi_LightInfoSphereEXT sphere;
      remixapi_LightInfo li;
      gridLightInfo(k, 0.05f * std::sin(0.1f * float(t) + float(k)), sphere, li);
      check(g_remix.UpdateLightDefinition(gridLights[k], &li), "UpdateLightDefinition grid");
    }
    if (lightResend && !gridLights.empty()) {
      const int movedStart = (frame * std::max(1, lightUpdates)) % kGridLights;
      for (int k = 0; k < kGridLights; ++k) {
        if ((k - movedStart + kGridLights) % kGridLights < std::max(lightUpdates, 0)) {
          continue;
        }
        remixapi_LightInfoSphereEXT sphere;
        remixapi_LightInfo li;
        gridLightInfo(k, 0.f, sphere, li);
        check(g_remix.UpdateLightDefinition(gridLights[k], &li), "UpdateLightDefinition grid resend");
      }
    }
    for (int r = 0; r < lightRecreate && !gridLights.empty(); ++r) {
      const int k = (frame * lightRecreate + r) % kGridLights;
      remixapi_LightInfoSphereEXT sphere;
      remixapi_LightInfo li;
      gridLightInfo(k, 0.f, sphere, li);
      check(g_remix.DestroyLight(gridLights[k]), "DestroyLight grid");
      check(g_remix.CreateLight(&li, &gridLights[k]), "CreateLight grid again");
    }

    // --vram-budget: fill, free three of four, check the level falls, fill again, check it rises.
    if (vramBudgetMB > 0 && !vram.done) {
      remixapi_MemoryPressureInfo p {};
      p.structSize = sizeof(p);
      check(getPressure(&p), "GetMemoryPressure");
      const double demand = double(p.usageBytes) / double(vram.budget);
      const int inPhase = frame - vram.phaseStart;
      const auto next = [&](const char* what) {
        std::printf("vram-budget frame %d: %s (demand %.1f%% of %d MiB, level %u, %zu textures)\n", frame, what,
                    100.0 * demand, vramBudgetMB, p.level, vram.textures.size());
        ++vram.phase;
        vram.phaseStart = frame;
      };
      const auto fill = [&](double target) {
        if (demand >= target) {
          return true;
        }
        for (int n = 0; n < 16; ++n) {
          remixapi_TextureInfo ti {};
          ti.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
          ti.hash = vram.nextHash++;
          ti.width = 1024; ti.height = 1024; ti.depth = 1; ti.mipLevels = 1;
          ti.format = REMIXAPI_FORMAT_R8G8B8A8_UNORM;
          ti.data = vram.pixels.data();
          ti.dataSize = vram.pixels.size();
          remixapi_TextureHandle h = nullptr;
          check(g_remix.CreateTexture(&ti, &h), "CreateTexture vram-budget");
          vram.textures.push_back(h);
        }
        return false;
      };
      // Textures created in one frame wait a few frames for the budget's next sample, so filling stops at the target.
      const uint64_t maxTextures = (vram.budget >> 22) * 2;
      switch (vram.phase) {
      case 0:
        if (inPhase >= 60) {
          next("warm-up done, filling");
        }
        break;
      case 1:
      case 4:
        if (vram.textures.size() >= maxTextures) {
          std::printf("FAIL vram-budget: demand stayed at %.1f%% after %zu textures\n", 100.0 * demand, vram.textures.size());
          vram.failed = true;
          vram.done = true;
        } else if (inPhase % 4 == 0 && fill(vram.phase == 1 ? 0.93 : 0.96)) {
          next(vram.phase == 1 ? "filled, destroying three of every four textures" : "filled again, waiting for the level");
        }
        break;
      case 2: {
        std::vector<remixapi_TextureHandle> kept;
        for (size_t i = 0; i < vram.textures.size(); ++i) {
          if (i % 4 == 0) {
            kept.push_back(vram.textures[i]);
          } else {
            check(g_remix.DestroyTexture(vram.textures[i]), "DestroyTexture vram-budget");
          }
        }
        vram.textures.swap(kept);
        next("destroyed, waiting for the level to relax");
        break;
      }
      case 3:
        // Up to three levels relax one per 60 frames, after the slack figure's 15-frame refresh.
        if (inPhase >= 300) {
          const int logged = loggedVramLevel();
          if (p.level == 0 && logged == 0) {
            std::printf("PASS vram-budget: level 0 at %.1f%% demand with the freed space still inside chunks\n", 100.0 * demand);
          } else {
            std::printf("FAIL vram-budget: level %u (runtime log: %d) at %.1f%% demand; slack inside chunks keeps the level up\n",
                        p.level, logged, 100.0 * demand);
            vram.failed = true;
          }
          next("refilling");
        }
        break;
      case 5:
        vram.maxLevel = std::max(vram.maxLevel, p.level);
        if (inPhase >= 120) {
          const int logged = loggedVramLevel();
          if (vram.maxLevel >= 1 && logged >= 1) {
            std::printf("PASS vram-budget: level %u (runtime log: %d) at %.1f%% demand\n", vram.maxLevel, logged, 100.0 * demand);
          } else {
            std::printf("FAIL vram-budget: level %u (runtime log: %d) at %.1f%% demand\n", vram.maxLevel, logged, 100.0 * demand);
            vram.failed = true;
          }
          for (remixapi_TextureHandle h : vram.textures) {
            check(g_remix.DestroyTexture(h), "DestroyTexture vram-budget");
          }
          vram.textures.clear();
          vram.done = true;
        }
        break;
      default:
        break;
      }
    }

    // A streamed mip upgrade: the cube texture's image is replaced in place with a green checker.
    if (d3d11 && frame == 10) {
      uint32_t mips;
      std::vector<uint8_t> px = checker(128, mips, 30, 200, 60, 240, 240, 240);
      importD3D11(DXGI_FORMAT_R8G8B8A8_UNORM, 128, 0, px, D3D11_USAGE_IMMUTABLE, 0, 0,
                  reinterpret_cast<remixapi_TextureHandle>(cubeTexHash));
    }

    if (d3d11) {
      ID3D11Texture2D* backbuffer = nullptr;
      swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backbuffer));
      check(renderD3D11(backbuffer, 1), "RenderD3D11");
      backbuffer->Release();
      swapchain->Present(0, 0);
    } else {
      remixapi_PresentInfo pi {};
      pi.sType = REMIXAPI_STRUCT_TYPE_PRESENT_INFO;
      check(g_remix.Present(&pi), "Present");
    }
    if (vramBudgetMB > 0 && vram.done) {
      break;
    }
  }
  if (vramBudgetMB > 0 && !vram.done) {
    std::printf("FAIL vram-budget: not finished in %d frames (phase %d)\n", frames, vram.phase);
    vram.failed = true;
  }

  if (badValues) {
    std::printf("%s: %d calls, %d unexpected results\n", bad.name, bad.calls, bad.unexpected);
  }
  if (textureUpdate) {
    std::printf("%s: %d calls, %d unexpected results\n", textures.name, textures.calls, updateTexture != nullptr ? textures.unexpected : 1);
    destroyRetained(&patchedRetained, 1);
  }
  if (materialUpdate) {
    std::printf("%s: %d calls, %d unexpected results\n", materials.name, materials.calls, updateMaterial != nullptr ? materials.unexpected : 1);
    destroyRetained(updatedRetained, 2);
    destroyRetained(&cycledRetained, 1);
  }
  if (configLayers) {
    std::printf("%s: %d calls, %d unexpected results\n", layers.name, layers.calls, createConfigLayer != nullptr ? layers.unexpected : 1);
  }
  if (lifecycle) {
    std::printf("%s: %d calls, %d unexpected results\n", life.name, life.calls, life.unexpected);
    destroyRetained(&reusedInstance, 1);
  }
  if (meshBuffers) {
    std::printf("%s: %d calls, %d unexpected results\n", meshCase.name, meshCase.calls, meshCase.unexpected);
    destroyRetained(meshBufferInstances, 4);
  }
  if (d3d9Buffers) {
    std::printf("%s: %d calls, %d unexpected results\n", d3d9Case.name, d3d9Case.calls, d3d9Case.unexpected);
    destroyRetained(d3d9BufferInstances, 4);
    g_remix.ReleaseBuffer(kD3D9Vertices);
  }
  if (meshDeform) {
    std::printf("%s: %d calls, %d unexpected results\n", deformCase.name, deformCase.calls, deformCase.unexpected);
    destroyRetained(deformInstances, 3);
    for (remixapi_BufferId id : kDeformHost) {
      g_remix.ReleaseBuffer(id);
    }
    if (deformDynamic) {
      g_remix.ReleaseBuffer(kDeformDynamic);
      deformDynamic->Release();
    }
  }
  if (meshSkin) {
    std::printf("%s: %d calls, %d unexpected results\n", skinCase.name, skinCase.calls, skinCase.unexpected);
    if (skinRetained != 0) {
      destroyRetained(&skinRetained, 1);
    }
  }
  if (instanceIds) {
    std::printf("%s: %d calls, %d unexpected results\n", idsCase.name, idsCase.calls, idsCase.unexpected);
    std::printf("%s: compare the \"instances made\" count of the last [SceneRetained] line with the other run's\n", idsCase.name);
    uint64_t ids[kIdCount];
    for (int k = 0; k < kIdCount; ++k) {
      ids[k] = kIdBase + uint64_t(k);
    }
    g_remix.DestroyInstances(ids, kIdCount);
  }
  if (conventions) {
    std::printf("%s: %d calls, %d unexpected results\n", convCase.name, convCase.calls, convCase.unexpected);
    if (conventionsReference) {
      for (uint64_t handle : convRetained) {
        if (handle != 0) {
          destroyRetained(&handle, 1);
        }
      }
    } else if (convMesh) {
      const uint64_t ids[3] = { kConvBase, kConvBase + 1, kConvBase + 2 };
      g_remix.DestroyInstances(ids, 3);
    }
  }
  if (instanceStreams) {
    std::printf("%s: %d calls, %d unexpected results\n", streamCase.name, streamCase.calls, streamCase.unexpected);
    if (instanceStreamsReference) {
      destroyRetained(streamRetained, 2 * kStreamCopies);
    } else {
      const uint64_t ids[2] = { kStreamIdStatic, kStreamIdMoving };
      g_remix.DestroyInstances(ids, 2);
      g_remix.ReleaseBuffer(kStreamMoving);
    }
  }
  if (materialMapping) {
    std::printf("%s: %d calls, %d unexpected results\n", mappingCase.name, mappingCase.calls, mappingCase.unexpected);
    destroyRetained(mappingInstances, 5);
  }
  if (instanceTint) {
    std::printf("%s: %d calls, %d unexpected results\n", tintCase.name, tintCase.calls, tintCase.unexpected);
    const uint64_t ids[3] = { kTintBase, kTintBase + 1, kTintBase + 2 };
    g_remix.DestroyInstances(ids, 3);
  }
  if (bcTextures) {
    std::printf("%s: %d calls, %d unexpected results\n", bcCase.name, bcCase.calls, bcCase.unexpected);
    destroyRetained(bcInstances, 6);
  }
  destroyRetained(retained, 2);
  if (keyedInstance != 0) {
    destroyRetained(&keyedInstance, 1);
  }
  if (particles) {
    destroyRetained(serviced, 3);
  }
  g_remix.Shutdown();
  if (usdMod) {
    std::error_code ec;
    fs::remove_all(usdModDir, ec);
  }
  if (swapchain) {
    swapchain->Release();
  }
  if (context) {
    context->Release();
  }
  if (device) {
    device->Release();
  }
  std::printf("testhost: %d frames done (%s)\n", frames, d3d11 ? "d3d11" : "d3d9");
  return vram.failed ? 1 : 0;
}
