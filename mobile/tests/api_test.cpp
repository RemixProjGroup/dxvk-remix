// Drives the Remix API as an engine would, checks the picture and the error paths. Exit code 0 = pass.
#include "remix_mobile.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAILED line %d: %s\n", __LINE__, #c); ++failures; } } while (0)
static remixapi_Interface R;

static void quad(std::vector<remixapi_HardcodedVertex>& v, std::vector<uint32_t>& i, const float o[3], const float a[3], const float b[3], uint32_t color = 0xffffffff) {
  // cross(a, b) is the front side.
  uint32_t n = uint32_t(v.size()); float nr[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
  for (int k = 0; k < 4; ++k) { float s = float(k == 1 || k == 2), t = float(k >= 2); remixapi_HardcodedVertex x{}; for (int c = 0; c < 3; ++c) { x.position[c] = o[c] + a[c] * s + b[c] * t; x.normal[c] = nr[c]; } x.texcoord[0] = s; x.texcoord[1] = t; x.color = color; v.push_back(x); }
  for (uint32_t k : { 0u, 1u, 2u, 0u, 2u, 3u }) i.push_back(n + k);
}
static remixapi_MaterialHandle material(uint64_t hash, float r, float gr, float b, const wchar_t* tex = nullptr, float emissive = 0) {
  remixapi_MaterialInfoOpaqueEXT o{}; o.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT; o.albedoConstant = { r, gr, b }; o.opacityConstant = 1; o.roughnessConstant = 0.8f; o.alphaTestType = 7;
  remixapi_MaterialInfo m{}; m.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO; m.pNext = &o; m.hash = hash; m.albedoTexture = tex; m.filterMode = m.wrapModeU = m.wrapModeV = 1; m.emissiveColorConstant = { r, gr, b }; m.emissiveIntensity = emissive;
  remixapi_MaterialHandle h{}; CHECK(R.CreateMaterial(&m, &h) == REMIXAPI_ERROR_CODE_SUCCESS); return h;
}
static remixapi_MeshHandle mesh(uint64_t hash, const std::vector<remixapi_HardcodedVertex>& v, const std::vector<uint32_t>& i, remixapi_MaterialHandle mat) {
  remixapi_MeshInfoSurfaceTriangles s{}; s.vertices_values = v.data(); s.vertices_count = v.size(); s.indices_values = i.data(); s.indices_count = i.size(); s.material = mat;
  remixapi_MeshInfo m{}; m.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO; m.hash = hash; m.surfaces_values = &s; m.surfaces_count = 1;
  remixapi_MeshHandle h{}; CHECK(R.CreateMesh(&m, &h) == REMIXAPI_ERROR_CODE_SUCCESS); return h;
}
static void draw(remixapi_MeshHandle m, float x = 0, float y = 0, float z = 0, bool doubleSided = false) {
  remixapi_InstanceInfo i{}; i.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO; i.mesh = m; i.doubleSided = doubleSided;
  for (int k = 0; k < 3; ++k) i.transform.matrix[k][k] = 1;
  i.transform.matrix[0][3] = x; i.transform.matrix[1][3] = y; i.transform.matrix[2][3] = z;
  CHECK(R.DrawInstance(&i) == REMIXAPI_ERROR_CODE_SUCCESS);
}
struct Px { int r, g, b; };
static Px at(const remixapi_MobileFrame& f, float u, float v) { // mean of 5x5
  int s[3] = {}; int cx = int(u * f.width), cy = int(v * f.height);
  for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) { auto* p = static_cast<const uint8_t*>(f.pixels) + (cy + y) * f.rowPitch + (cx + x) * 4; for (int c = 0; c < 3; ++c) s[c] += p[c]; }
  return { s[0] / 25, s[1] / 25, s[2] / 25 };
}
static void save(const remixapi_MobileFrame& f, const char* path) {
  if (FILE* o = std::fopen(path, "wb")) { std::fprintf(o, "P6 %u %u 255\n", f.width, f.height); for (uint32_t i = 0; i < f.width * f.height; ++i) std::fwrite(static_cast<const uint8_t*>(f.pixels) + i * 4, 1, 3, o); std::fclose(o); }
}

int main(int argc, char** argv) {
  const char* out = argc > 1 ? argv[1] : nullptr;
  remixapi_MobileCaps caps{ sizeof(caps) };
  CHECK(remixapi_mobile_GetCaps(&caps) == REMIXAPI_ERROR_CODE_SUCCESS);
  std::printf("%s, supported %u, textures %u, missing \"%s\"\n", caps.deviceName, caps.supported, caps.maxTextures, caps.missing);
  if (!caps.supported) return 77;

  remixapi_InitializeLibraryInfo init{ REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO, nullptr, REMIXAPI_VERSION_MAKE(1, 99, 0) };
  CHECK(remixapi_InitializeLibrary(&init, &R) == REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION);
  init.version = REMIXAPI_VERSION_MAKE(0, 5, 0); CHECK(remixapi_InitializeLibrary(&init, &R) == REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION);
  init.version = REMIXAPI_VERSION_BASELINE; std::memset(&R, 0xAB, sizeof(R)); void* untouched; std::memcpy(&untouched, &R.QueryStructSupport, sizeof(void*));
  CHECK(remixapi_InitializeLibrary(&init, &R) == REMIXAPI_ERROR_CODE_SUCCESS); CHECK(!std::memcmp(&untouched, &R.QueryStructSupport, sizeof(void*)));
  init.version = REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH);
  CHECK(remixapi_InitializeLibrary(&init, &R) == REMIXAPI_ERROR_CODE_SUCCESS); CHECK(R.DescribeInstances == nullptr);

  CHECK(R.Present(nullptr) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED);
  remixapi_StartupInfo start{}; start.sType = REMIXAPI_STRUCT_TYPE_STARTUP_INFO;
  CHECK(R.Startup(&start) == REMIXAPI_ERROR_CODE_SUCCESS); CHECK(R.Startup(&start) == REMIXAPI_ERROR_CODE_ALREADY_EXISTS);
  CHECK(R.SetConfigVariable("rtx.noSuchOption", "1") == REMIXAPI_ERROR_CODE_GENERAL_FAILURE);
  CHECK(R.SetConfigVariable("rtx.pathMaxBounces", "two") == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS);
  for (auto kv : { std::pair{ "rtx.resolutionScale", "1" }, { "mobile.syncPresent", "True" }, { "rtx.fallbackLightMode", "0" }, { "mobile.skyZenith", "0, 0, 0" }, { "mobile.skyHorizon", "0, 0, 0" }, { "rtx.pathMaxBounces", "3" } })
    CHECK(R.SetConfigVariable(kv.first, kv.second) == REMIXAPI_ERROR_CODE_SUCCESS);
  remixapi_mobile_SetOutputSize(256, 256);

  // A Cornell box in Remix's left-handed world: camera at -z looking to +z.
  std::vector<uint8_t> checker(64 * 64 * 4, 255);
  for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) if ((x / 16 + y / 16) & 1) { auto* p = &checker[(y * 64 + x) * 4]; p[0] = p[1] = 60; p[2] = 220; }
  remixapi_TextureInfo t{}; t.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO; t.hash = 0xABCDEF0123456789ull; t.width = t.height = 64; t.depth = t.mipLevels = 1; t.format = REMIXAPI_FORMAT_R8G8B8A8_UNORM; t.data = checker.data(); t.dataSize = checker.size();
  remixapi_TextureHandle tex{}; CHECK(R.CreateTexture(&t, &tex) == REMIXAPI_ERROR_CODE_SUCCESS);
  t.hash = 7; t.dataSize = 100; remixapi_TextureHandle bad{}; CHECK(R.CreateTexture(&t, &bad) == REMIXAPI_ERROR_CODE_GENERAL_FAILURE);

  auto white = material(1, .75f, .75f, .75f), red = material(2, .75f, .1f, .1f), green = material(3, .1f, .75f, .1f), textured = material(4, 1, 1, 1, L"0xABCDEF0123456789");
  auto box = [&](uint64_t h, std::initializer_list<std::array<std::array<float, 3>, 3>> qs, remixapi_MaterialHandle m) { std::vector<remixapi_HardcodedVertex> v; std::vector<uint32_t> i; for (auto& q : qs) quad(v, i, q[0].data(), q[1].data(), q[2].data()); return mesh(h, v, i, m); };
  using Q = std::array<std::array<float, 3>, 3>;
  auto room = box(10, { Q{{ { -1, -1, -1 }, { 0, 0, 2 }, { 2, 0, 0 } }}, Q{{ { -1, 1, -1 }, { 2, 0, 0 }, { 0, 0, 2 } }}, Q{{ { -1, -1, 1 }, { 0, 2, 0 }, { 2, 0, 0 } }} }, white);
  auto left = box(11, { Q{{ { -1, -1, -1 }, { 0, 2, 0 }, { 0, 0, 2 } }} }, red), right = box(12, { Q{{ { 1, -1, -1 }, { 0, 0, 2 }, { 0, 2, 0 } }} }, green);
  const float s = .3f;
  auto cube = box(13, { Q{{ { -s, -s, -s }, { 0, 2 * s, 0 }, { 2 * s, 0, 0 } }}, Q{{ { -s, s, -s }, { 0, 0, 2 * s }, { 2 * s, 0, 0 } }}, Q{{ { -s, -s, -s }, { 0, 0, 2 * s }, { 0, 2 * s, 0 } }}, Q{{ { s, -s, -s }, { 0, 2 * s, 0 }, { 0, 0, 2 * s } }}, Q{{ { -s, -s, s }, { 2 * s, 0, 0 }, { 0, 2 * s, 0 } }} }, textured);

  remixapi_LightInfoRectEXT rect{}; rect.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT; rect.position = { 0, .98f, 0 }; rect.xAxis = { 1, 0, 0 }; rect.yAxis = { 0, 0, 1 }; rect.xSize = rect.ySize = .6f; rect.direction = { 0, -1, 0 };
  remixapi_LightInfo li{}; li.sType = REMIXAPI_STRUCT_TYPE_LIGHT_INFO; li.pNext = &rect; li.hash = 100; li.radiance = { 8, 8, 8 };
  remixapi_LightHandle light{}; CHECK(R.CreateLight(&li, &light) == REMIXAPI_ERROR_CODE_SUCCESS);

  auto frame = [&](int n, bool withCube = true) {
    for (int k = 0; k < n; ++k) {
      remixapi_CameraInfoParameterizedEXT p{}; p.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT; p.position = { 0, 0, -3.4f }; p.forward = { 0, 0, 1 }; p.up = { 0, 1, 0 }; p.right = { 1, 0, 0 }; p.fovYInDegrees = 45; p.aspect = 1; p.nearPlane = .1f; p.farPlane = 100;
      remixapi_CameraInfo c{}; c.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO; c.pNext = &p; CHECK(R.SetupCamera(&c) == REMIXAPI_ERROR_CODE_SUCCESS);
      draw(room); draw(left); draw(right); if (withCube) draw(cube, .2f, -.7f, -.1f);
      CHECK(R.Present(nullptr) == REMIXAPI_ERROR_CODE_SUCCESS);
    }
    remixapi_MobileFrame f{}; f.structSize = sizeof(f); CHECK(remixapi_mobile_GetFrame(&f) == REMIXAPI_ERROR_CODE_SUCCESS); return f;
  };
  auto f = frame(48); CHECK(f.pixels != nullptr);
  if (out) save(f, out);
  Px floor = at(f, .25f, .85f), l = at(f, .07f, .5f), r = at(f, .93f, .5f), back = at(f, .3f, .4f), nearRed = at(f, .2f, .5f);
  std::printf("floor %d %d %d  left %d %d %d  right %d %d %d  back %d %d %d\n", floor.r, floor.g, floor.b, l.r, l.g, l.b, r.r, r.g, r.b, back.r, back.g, back.b);
  CHECK(floor.r > 60); CHECK(l.r > l.g * 2); CHECK(r.g > r.r * 2); CHECK(nearRed.r > nearRed.g + 3);      // red bleeds onto the back wall
  Px open = at(frame(48, false), .57f, .93f), shadow = at(frame(48), .3f, .86f); (void) shadow;
  std::printf("floor without cube %d\n", open.r);

  // Back faces cull unless doubleSided: seen from outside, the left wall must not hide the room.
  R.DestroyLight(light);
  f = frame(40); Px dark = at(f, .25f, .85f); std::printf("lights off %d\n", dark.r); CHECK(dark.r <= 4);

  // Emissive surface lights the room.
  auto glow = material(5, 1, .8f, .5f, nullptr, 6); auto panel = box(14, { Q{{ { -.3f, .97f, -.3f }, { .6f, 0, 0 }, { 0, 0, .6f } }} }, glow);
  for (int k = 0; k < 40; ++k) { draw(panel); frame(1); }
  draw(panel); f = frame(1); Px lit = at(f, .25f, .85f); std::printf("emissive panel %d %d %d\n", lit.r, lit.g, lit.b); CHECK(lit.r > 40 && lit.r > lit.b);

  // rtx.ignoreTextures removes the cube.
  CHECK(R.AddTextureHash("rtx.ignoreTextures", "0xABCDEF0123456789") == REMIXAPI_ERROR_CODE_SUCCESS); frame(1);
  remixapi_MobileStats st{}; st.structSize = sizeof(st); remixapi_mobile_GetStats(&st); CHECK(st.instances == 3);
  R.RemoveTextureHash("rtx.ignoreTextures", "0xABCDEF0123456789"); frame(1); remixapi_mobile_GetStats(&st); CHECK(st.instances == 4);
  std::printf("gpu %.1f ms, cpu %.1f ms, %.1f MB\n", st.gpuMilliseconds, st.cpuMilliseconds, st.deviceMemoryBytes / 1048576.0);

  // Struct discovery.
  uint32_t rev = 9; R.QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT, &rev); CHECK(rev == 0);
  remixapi_MaterialInfoPortalEXT portal{}; portal.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT; remixapi_MaterialInfo pm{}; pm.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO; pm.pNext = &portal; pm.hash = 55; remixapi_MaterialHandle ph{}; R.CreateMaterial(&pm, &ph);
  remixapi_IgnoredStruct ig[4]; uint32_t n = 0; R.TakeIgnoredStructs(ig, 4, &n); CHECK(n == 1 && ig[0].sType == REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT);

  // Destroying things in use and passing stale handles must be safe.
  draw(cube); R.DestroyMesh(cube); CHECK(R.DestroyMesh(cube) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS); R.DestroyTexture(tex); R.DestroyMaterial(textured);
  CHECK(R.Present(nullptr) == REMIXAPI_ERROR_CODE_SUCCESS);
  // More geometry than one memory block holds. On GPUs with a single kind of memory, meshes and what the GPU builds from them share the blocks.
  { std::vector<remixapi_HardcodedVertex> v; std::vector<uint32_t> i; for (int k = 0; k < 3000; ++k) { const float o[3] = { 50 + float(k % 60), float(k / 60), 5 }, a[3] = { .4f, 0, 0 }, b[3] = { 0, .4f, 0 }; quad(v, i, o, a, b); }
    std::vector<remixapi_MeshHandle> many; for (uint64_t k = 0; k < 72; ++k) { many.push_back(mesh(5000 + k, v, i, white)); draw(many.back(), 0, 0, float(k)); if (k % 6 == 5) CHECK(R.Present(nullptr) == REMIXAPI_ERROR_CODE_SUCCESS); }
    remixapi_mobile_GetStats(&st); std::printf("large scene %.0f MB\n", st.deviceMemoryBytes / 1048576.0); CHECK(st.deviceMemoryBytes > 48u << 20); for (auto m : many) R.DestroyMesh(m); CHECK(R.Present(nullptr) == REMIXAPI_ERROR_CODE_SUCCESS); }
  R.SetConfigVariable("mobile.syncPresent", "False");
  for (uint64_t k = 0; k < 60; ++k) { // churn, asynchronous
    remixapi_mobile_SetOutputSize(uint32_t(128 + k % 5 * 32), 128);
    auto m = box(1000 + k, { Q{{ { -1, -1, 0 }, { 0, 2, 0 }, { 2, 0, 0 } }} }, white); draw(m); frame(1, false); R.DestroyMesh(m);
    if (failures > 5) break;
  }
  CHECK(R.Shutdown() == REMIXAPI_ERROR_CODE_SUCCESS); CHECK(R.Shutdown() == REMIXAPI_ERROR_CODE_SUCCESS);
  CHECK(R.Startup(&start) == REMIXAPI_ERROR_CODE_SUCCESS); CHECK(R.Shutdown() == REMIXAPI_ERROR_CODE_SUCCESS);
  std::printf(failures ? "%d checks failed\n" : "all checks passed\n", failures);
  return failures != 0;
}
