// The Remix Plus C API (remix_c.h) on top of the mobile renderer.
#include "remix_mobile.h"
#include "renderer.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_set>

using namespace rpm;

struct remixapi_TextureHandle_T { uint64_t hash; Texture* gpu; bool srgbData; };
struct remixapi_MaterialHandle_T {
  uint64_t hash = 0, albedoTex = 0, emissiveTex = 0, roughnessTex = 0, metallicTex = 0;
  float albedo[4] = { 1, 1, 1, 1 }, tint[3] = { 1, 1, 1 }, emissive[3] = { 0, 0, 0 };
  float emissiveIntensity = 0, roughness = 0.7f, metallic = 0;
  uint8_t filterMode = 1, wrapU = 1, wrapV = 1, alphaRef = 0;
  int alphaTestType = 7, blendType = -1;
  bool useDrawCallAlpha = false;
  float uvScale[2] = { 1, 1 }, uvOffset[2] = { 0, 0 }, uvRotation = 0, scrollRate = 0, scrollAngle = 0;
};
struct remixapi_MeshHandle_T { uint64_t hash; Mesh* gpu; std::vector<remixapi_MaterialHandle> materials; std::vector<std::array<float, 12>> lastTransforms, transforms; uint64_t lastFrame = 0; };
struct remixapi_LightHandle_T { uint64_t hash; GpuLight light; bool distant; };

namespace {

struct Options {
  bool enableRaytracing = true, zUp = false, ignoreBakedVertexColor = false, syncPresent = false;
  int pathMaxBounces = 1, fallbackLightMode = 1, samplesPerPixel = 1, denoisePasses = 4, maxHistory = 32, blasTriangles = 250000;
  float resolutionScale = 0.5f, fallbackLightAngle = 5, skyBrightness = 1, emissiveIntensity = 1, exposureBias = 0, exposure = 0.5f, vertexColorStrength = 0.6f;
  float fallbackLightDirection[3] = { -0.2f, -1, 0.4f }, fallbackLightRadiance[3] = { 1.6f, 1.8f, 2 };
  float skyZenith[3] = { 0.20f, 0.35f, 0.65f }, skyHorizon[3] = { 0.55f, 0.62f, 0.70f };
};

struct DrawnInstance { remixapi_MeshHandle mesh; float transform[3][4]; float previous[3][4]; uint32_t category; bool doubleSided; remixapi_MaterialHandle overrideMaterial; bool hasBlend; remixapi_InstanceInfoBlendEXT blend; };

struct State {
  std::mutex lock;
  std::unique_ptr<Renderer> renderer;
  Options opt;
  std::map<std::string, std::unordered_set<uint64_t>> textureSets;
  std::map<std::string, std::string> gameValues;                       // survives Shutdown
  std::unordered_map<uint64_t, remixapi_TextureHandle> textures;
  std::unordered_map<uint64_t, remixapi_MaterialHandle> materials;
  std::unordered_map<uint64_t, remixapi_MeshHandle> meshes;
  std::unordered_map<uint64_t, remixapi_LightHandle> lights;
  std::set<const void*> live;                                          // every handle that may be passed in
  std::vector<DrawnInstance> drawn;
  std::map<std::pair<uint32_t, uint32_t>, uint32_t> ignored;
  uint32_t outWidth = 1280, outHeight = 720;
  std::unordered_map<uint64_t, GpuLight> lastLights; float history = 255;
  bool haveCamera = false, cameraCut = false;
  float view[4][4], proj[4][4], prevViewProj[16]; bool havePrev = false;
  uint64_t frame = 1;
  remixapi_UIState ui = REMIXAPI_UI_STATE_NONE;
  PFN_remixapi_BridgeCallback beginScene = nullptr, endScene = nullptr, present = nullptr;
  remixapi_MobileStats stats{};
} g;

using Lock = std::lock_guard<std::mutex>;
constexpr auto OK = REMIXAPI_ERROR_CODE_SUCCESS;
constexpr auto FAIL = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
constexpr auto BAD_ARGS = REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
constexpr auto NOT_STARTED = REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;

bool alive(const void* h) { return h && g.live.count(h); }

// ---------------------------------------------------------------- pNext chains

struct Base { remixapi_StructType sType; void* pNext; };
const std::pair<uint32_t, uint32_t> kReads[] = {
  { REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO }, { REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT },
  { REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT }, { REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT },
  { REMIXAPI_FUNCTION_CREATE_MESH, REMIXAPI_STRUCT_TYPE_MESH_INFO },
  { REMIXAPI_FUNCTION_SETUP_CAMERA, REMIXAPI_STRUCT_TYPE_CAMERA_INFO }, { REMIXAPI_FUNCTION_SETUP_CAMERA, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT },
  { REMIXAPI_FUNCTION_SETUP_CAMERA, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT },
  { REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO }, { REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT },
  { REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT },
  { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO }, { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT },
  { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT }, { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT },
  { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT },
  { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO }, { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT },
  { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT }, { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT },
  { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT },
  { REMIXAPI_FUNCTION_CREATE_TEXTURE, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO }, { REMIXAPI_FUNCTION_CREATE_TEXTURE, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT },
};
bool reads(uint32_t function, uint32_t sType) { return std::find(std::begin(kReads), std::end(kReads), std::make_pair(function, sType)) != std::end(kReads); }

template <typename T> const T* find(const void* chain, remixapi_StructType type) {
  for (auto* b = static_cast<const Base*>(chain); b; b = static_cast<const Base*>(b->pNext)) if (b->sType == type) return reinterpret_cast<const T*>(b);
  return nullptr;
}
void noteIgnored(uint32_t function, const void* chain) {
  for (auto* b = static_cast<const Base*>(chain); b; b = static_cast<const Base*>(b->pNext)) {
    if (reads(function, b->sType)) continue;
    auto key = std::make_pair(function, uint32_t(b->sType));
    if (g.ignored.count(key) || g.ignored.size() < 64) ++g.ignored[key];
  }
}

// ---------------------------------------------------------------- math. mat4 memory is the D3D9 row-vector layout, the same bytes as GL column-major.

void mul(const float a[16], const float b[16], float out[16]) { // out = a then b, for row vectors
  float r[16];
  for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { r[i * 4 + j] = 0; for (int k = 0; k < 4; ++k) r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j]; }
  std::memcpy(out, r, sizeof(r));
}
bool invertAffine(const float m[16], float out[16]) {
  double a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], p = m[8], q = m[9], r = m[10];
  double det = a * (e * r - f * q) - b * (d * r - f * p) + c * (d * q - e * p);
  if (!(std::fabs(det) > 1e-30)) return false;
  double i[9] = { (e * r - f * q) / det, (c * q - b * r) / det, (b * f - c * e) / det, (f * p - d * r) / det, (a * r - c * p) / det, (c * d - a * f) / det, (d * q - e * p) / det, (b * p - a * q) / det, (a * e - b * d) / det };
  for (int y = 0; y < 3; ++y) { for (int x = 0; x < 3; ++x) out[y * 4 + x] = float(i[y * 3 + x]); out[y * 4 + 3] = 0; }
  for (int x = 0; x < 3; ++x) out[12 + x] = float(-(m[12] * i[x] + m[13] * i[3 + x] + m[14] * i[6 + x]));
  out[15] = 1;
  return true;
}
void normalize(float v[3]) { float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 0) for (int i = 0; i < 3; ++i) v[i] /= l; }
uint32_t packNormal(const float n[3]) {
  float v[3] = { n[0], n[1], n[2] }; normalize(v); uint32_t out = 0;
  for (int i = 0; i < 3; ++i) out |= uint32_t(uint8_t(int8_t(std::lround(std::clamp(v[i], -1.0f, 1.0f) * 127)))) << (8 * i);
  return out;
}

// ---------------------------------------------------------------- options

bool parseHash(const char* s, uint64_t& out) { char* end; out = std::strtoull(s, &end, 16); while (*end == ' ' || *end == '\t') ++end; return end != s && !*end && out; }
bool isTextureSet(const std::string& key) { return key.compare(0, 4, "rtx.") == 0 && key.size() > 12 && key.compare(key.size() - 8, 8, "Textures") == 0; }

bool parse(const char* v, float& o) { char* e; float x = std::strtof(v, &e); if (e == v || !std::isfinite(x)) return false; o = x; return true; }
bool parse(const char* v, int& o) { char* e; long x = std::strtol(v, &e, 10); if (e == v) return false; o = int(x); return true; }
bool parse(const char* v, bool& o) { std::string s(v); for (char& c : s) c = char(std::tolower(c)); if (s == "true" || s == "1") o = true; else if (s == "false" || s == "0") o = false; else return false; return true; }
bool parse(const char* v, float (&o)[3]) { float t[3]; if (std::sscanf(v, "%f , %f , %f", &t[0], &t[1], &t[2]) != 3) return false; std::memcpy(o, t, sizeof(t)); return true; }

// Calls fn with the option that key names. One list for reading and writing.
template <typename F> bool withOption(const std::string& key, F&& fn) {
  Options& o = g.opt;
#define RPM_OPT(name, field) if (key == name) { fn(o.field); return true; }
  RPM_OPT("rtx.enableRaytracing", enableRaytracing) RPM_OPT("rtx.zUp", zUp) RPM_OPT("rtx.ignoreAllVertexColorBakedLighting", ignoreBakedVertexColor)
  RPM_OPT("rtx.pathMaxBounces", pathMaxBounces) RPM_OPT("rtx.resolutionScale", resolutionScale) RPM_OPT("rtx.vertexColorStrength", vertexColorStrength)
  RPM_OPT("rtx.fallbackLightMode", fallbackLightMode) RPM_OPT("rtx.fallbackLightAngle", fallbackLightAngle) RPM_OPT("rtx.fallbackLightDirection", fallbackLightDirection)
  RPM_OPT("rtx.fallbackLightRadiance", fallbackLightRadiance) RPM_OPT("rtx.skyBrightness", skyBrightness) RPM_OPT("rtx.emissiveIntensity", emissiveIntensity)
  RPM_OPT("rtx.tonemap.exposureBias", exposureBias) RPM_OPT("mobile.samplesPerPixel", samplesPerPixel) RPM_OPT("mobile.denoisePasses", denoisePasses)
  RPM_OPT("mobile.maxHistory", maxHistory) RPM_OPT("mobile.blasTrianglesPerFrame", blasTriangles) RPM_OPT("mobile.syncPresent", syncPresent)
  RPM_OPT("mobile.exposure", exposure) RPM_OPT("mobile.skyZenith", skyZenith) RPM_OPT("mobile.skyHorizon", skyHorizon)
#undef RPM_OPT
  return false;
}
std::string text(bool v) { return v ? "True" : "False"; }
std::string text(int v) { return std::to_string(v); }
std::string text(float v) { char b[32]; std::snprintf(b, sizeof(b), "%.6g", double(v)); return b; }
std::string text(const float (&v)[3]) { return text(v[0]) + ", " + text(v[1]) + ", " + text(v[2]); }

remixapi_ErrorCode setOption(const std::string& key, const char* v) {
  remixapi_ErrorCode result = OK;
  if (withOption(key, [&](auto& field) { if (!parse(v, field)) result = BAD_ARGS; })) return result;
  if (isTextureSet(key)) {
    std::unordered_set<uint64_t> set; std::string s(v); size_t at = 0;
    while (at <= s.size()) {
      size_t comma = std::min(s.find(',', at), s.size()); std::string item = s.substr(at, comma - at); at = comma + 1;
      if (item.find_first_not_of(" \t") == std::string::npos) continue;
      uint64_t h; if (!parseHash(item.c_str(), h)) return BAD_ARGS;
      set.insert(h);
    }
    g.textureSets[key] = std::move(set);
    return OK;
  }
  return FAIL;
}
bool tagged(const char* set, uint64_t hash) { auto it = g.textureSets.find(set); return it != g.textureSets.end() && it->second.count(hash); }

// ---------------------------------------------------------------- lifecycle

void destroyAll() {
  for (auto& [h, m] : g.meshes) { if (g.renderer) g.renderer->destroyMesh(m->gpu); delete m; }
  for (auto& [h, t] : g.textures) { if (g.renderer) g.renderer->destroyTexture(t->gpu); delete t; }
  for (auto& [h, m] : g.materials) delete m;
  for (auto& [h, l] : g.lights) delete l;
  g.meshes.clear(); g.textures.clear(); g.materials.clear(); g.lights.clear(); g.live.clear(); g.drawn.clear();
  g.haveCamera = g.havePrev = false;
}

remixapi_ErrorCode REMIXAPI_CALL Startup(const remixapi_StartupInfo* info) {
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_STARTUP_INFO) return BAD_ARGS;
  Lock l(g.lock);
  if (g.renderer) return REMIXAPI_ERROR_CODE_ALREADY_EXISTS;
  auto r = std::make_unique<Renderer>(); std::string error;
  if (!r->init(error)) { logf("Startup failed: %s", error.c_str()); return REMIXAPI_ERROR_CODE_HRESULT_NO_REQUIRED_GPU_FEATURES; }
  g.renderer = std::move(r);
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL Shutdown() {
  Lock l(g.lock);
  if (!g.renderer) return OK;
  g.renderer->waitIdle(); destroyAll(); g.renderer->shutdown(); g.renderer.reset(); g.stats = {};
  return OK;
}

// ---------------------------------------------------------------- textures and materials

remixapi_ErrorCode REMIXAPI_CALL CreateTexture(const remixapi_TextureInfo* info, remixapi_TextureHandle* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_TEXTURE_INFO || !info->data || !info->hash || !info->width || !info->height || info->depth > 1) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  noteIgnored(REMIXAPI_FUNCTION_CREATE_TEXTURE, info->pNext);
  auto* import = find<remixapi_TextureInfoHostImportEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT);
  VkFormat format = VkFormat(info->format);
  switch (info->format) { case REMIXAPI_FORMAT_BC3_UNORM: format = VK_FORMAT_BC3_UNORM_BLOCK; break; case REMIXAPI_FORMAT_BC3_SRGB: format = VK_FORMAT_BC3_SRGB_BLOCK; break; case REMIXAPI_FORMAT_BC5_UNORM: format = VK_FORMAT_BC5_UNORM_BLOCK; break; default: break; }
  if (import && import->vkFormat) format = VkFormat(import->vkFormat);
  if (!g.renderer->formatSupported(format)) return BAD_ARGS;
  auto existing = g.textures.find(info->hash);
  bool replace = import && (import->flags & REMIXAPI_TEXTURE_HOST_IMPORT_FLAG_REPLACE);
  if (existing != g.textures.end() && !replace) { *out = existing->second; return OK; }
  Texture* t = g.renderer->createTexture(info->width, info->height, std::max(1u, info->mipLevels), format, info->data, size_t(info->dataSize));
  if (!t) return FAIL;
  t->linear = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R16G16B16A16_SFLOAT || format == VK_FORMAT_BC1_RGB_SRGB_BLOCK
           || format == VK_FORMAT_BC1_RGBA_SRGB_BLOCK || format == VK_FORMAT_BC2_SRGB_BLOCK || format == VK_FORMAT_BC3_SRGB_BLOCK || format == VK_FORMAT_BC7_SRGB_BLOCK
           || format == VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK || format == VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK || format == VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK
           || (format >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && format <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK && ((format - VK_FORMAT_ASTC_4x4_UNORM_BLOCK) & 1));
  if (existing != g.textures.end()) { g.renderer->destroyTexture(existing->second->gpu); existing->second->gpu = t; *out = existing->second; return OK; }
  auto* h = new remixapi_TextureHandle_T{ info->hash, t, t->linear };
  g.textures[info->hash] = h; g.live.insert(h); *out = h;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL DestroyTexture(remixapi_TextureHandle h) {
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  if (!alive(h)) return BAD_ARGS;
  g.renderer->destroyTexture(h->gpu); g.textures.erase(h->hash); g.live.erase(h); delete h;
  return OK;
}

uint64_t pathHash(remixapi_Path p) { // API textures are named "0x<hash>"
  if (!p || p[0] != L'0' || (p[1] != L'x' && p[1] != L'X')) return 0;
  uint64_t v = 0;
  for (p += 2; *p; ++p) { int d = *p >= L'0' && *p <= L'9' ? *p - L'0' : *p >= L'a' && *p <= L'f' ? *p - L'a' + 10 : *p >= L'A' && *p <= L'F' ? *p - L'A' + 10 : -1; if (d < 0) return 0; v = v << 4 | uint64_t(d); }
  return v;
}

remixapi_ErrorCode REMIXAPI_CALL CreateMaterial(const remixapi_MaterialInfo* info, remixapi_MaterialHandle* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_MATERIAL_INFO || !info->hash) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  noteIgnored(REMIXAPI_FUNCTION_CREATE_MATERIAL, info->pNext);
  remixapi_MaterialHandle_T m;
  m.hash = info->hash; m.albedoTex = pathHash(info->albedoTexture); m.emissiveTex = pathHash(info->emissiveTexture);
  m.emissive[0] = info->emissiveColorConstant.x; m.emissive[1] = info->emissiveColorConstant.y; m.emissive[2] = info->emissiveColorConstant.z;
  m.emissiveIntensity = info->emissiveIntensity; m.filterMode = info->filterMode; m.wrapU = info->wrapModeU; m.wrapV = info->wrapModeV;
  if (auto* o = find<remixapi_MaterialInfoOpaqueEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT)) {
    m.albedo[0] = o->albedoConstant.x; m.albedo[1] = o->albedoConstant.y; m.albedo[2] = o->albedoConstant.z; m.albedo[3] = o->opacityConstant;
    m.roughness = o->roughnessConstant; m.metallic = o->metallicConstant; m.roughnessTex = pathHash(o->roughnessTexture); m.metallicTex = pathHash(o->metallicTexture);
    m.useDrawCallAlpha = o->useDrawCallAlphaState; m.alphaTestType = o->alphaTestType; m.alphaRef = o->alphaReferenceValue; m.blendType = o->blendType_hasvalue ? o->blendType_value : -1;
  }
  if (auto* t = find<remixapi_MaterialInfoOpaqueAlbedoTintEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT)) { m.tint[0] = t->albedoTint.x; m.tint[1] = t->albedoTint.y; m.tint[2] = t->albedoTint.z; }
  if (auto* t = find<remixapi_MaterialInfoTextureTransformEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT)) {
    if (t->textureScale_hasvalue) { m.uvScale[0] = t->textureScale_value.x; m.uvScale[1] = t->textureScale_value.y; }
    m.uvOffset[0] = t->textureOffset.x; m.uvOffset[1] = t->textureOffset.y; m.uvRotation = t->textureRotation; m.scrollRate = t->textureScrollRate; m.scrollAngle = t->textureScrollAngle;
  }
  auto& slot = g.materials[info->hash];
  if (slot) *slot = m; else { slot = new remixapi_MaterialHandle_T(m); g.live.insert(slot); }
  *out = slot;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL DestroyMaterial(remixapi_MaterialHandle h) {
  Lock l(g.lock);
  if (!alive(h)) return BAD_ARGS;
  g.materials.erase(h->hash); g.live.erase(h); delete h;
  return OK;
}

// ---------------------------------------------------------------- meshes

remixapi_ErrorCode REMIXAPI_CALL CreateMesh(const remixapi_MeshInfo* info, remixapi_MeshHandle* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_MESH_INFO || !info->hash || !info->surfaces_values || !info->surfaces_count) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  noteIgnored(REMIXAPI_FUNCTION_CREATE_MESH, info->pNext);
  auto it = g.meshes.find(info->hash);
  if (it != g.meshes.end()) { *out = it->second; return OK; }
  std::vector<Vertex> vertices; std::vector<uint32_t> indices; std::vector<SurfaceRange> ranges; std::vector<remixapi_MaterialHandle> materials;
  for (uint32_t s = 0; s < info->surfaces_count; ++s) {
    const auto& in = info->surfaces_values[s];
    uint64_t count = in.indices_values ? in.indices_count : in.vertices_count;
    if (!in.vertices_values || !in.vertices_count || in.vertices_count > 0xffffffffull || count < 3 || count % 3) return BAD_ARGS;
    ranges.push_back({ uint32_t(vertices.size()), uint32_t(in.vertices_count), uint32_t(indices.size()), uint32_t(count) });
    for (uint64_t i = 0; i < in.vertices_count; ++i) {
      const auto& v = in.vertices_values[i];
      vertices.push_back({ { v.position[0], v.position[1], v.position[2] }, packNormal(v.normal), { v.texcoord[0], v.texcoord[1] }, v.color, 0 });
    }
    for (uint64_t i = 0; i < count; ++i) { uint32_t x = in.indices_values ? in.indices_values[i] : uint32_t(i); if (x >= in.vertices_count) return BAD_ARGS; indices.push_back(x); }
    materials.push_back(in.material);
  }
  Mesh* gpu = g.renderer->createMesh(vertices, indices, std::move(ranges));
  if (!gpu) return FAIL;
  auto* h = new remixapi_MeshHandle_T{ info->hash, gpu, std::move(materials), {}, {}, 0 };
  g.meshes[info->hash] = h; g.live.insert(h); *out = h;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL DestroyMesh(remixapi_MeshHandle h) {
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  if (!alive(h)) return BAD_ARGS;
  g.drawn.erase(std::remove_if(g.drawn.begin(), g.drawn.end(), [&](const DrawnInstance& d) { return d.mesh == h; }), g.drawn.end());
  g.renderer->destroyMesh(h->gpu); g.meshes.erase(h->hash); g.live.erase(h); delete h;
  return OK;
}

// ---------------------------------------------------------------- camera and instances

remixapi_ErrorCode REMIXAPI_CALL SetupCamera(const remixapi_CameraInfo* info) {
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_CAMERA_INFO) return BAD_ARGS;
  Lock l(g.lock);
  noteIgnored(REMIXAPI_FUNCTION_SETUP_CAMERA, info->pNext);
  if (info->type != REMIXAPI_CAMERA_TYPE_WORLD) return OK;
  if (auto* p = find<remixapi_CameraInfoParameterizedEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT)) {
    const remixapi_Float3D* axes[3] = { &p->right, &p->up, &p->forward };
    if (!(p->fovYInDegrees > 0 && p->fovYInDegrees < 180) || !(p->aspect > 0)) return BAD_ARGS;
    std::memset(g.view, 0, sizeof(g.view)); std::memset(g.proj, 0, sizeof(g.proj));
    for (int c = 0; c < 3; ++c) { const auto& a = *axes[c]; g.view[0][c] = a.x; g.view[1][c] = a.y; g.view[2][c] = a.z; g.view[3][c] = -(a.x * p->position.x + a.y * p->position.y + a.z * p->position.z); }
    g.view[3][3] = 1;
    float f = 1 / std::tan(p->fovYInDegrees * 0.00872664626f), zn = p->nearPlane, zf = p->farPlane;
    g.proj[0][0] = f / p->aspect; g.proj[1][1] = f; g.proj[2][2] = zf / (zf - zn); g.proj[2][3] = 1; g.proj[3][2] = -zn * zf / (zf - zn);
  } else {
    if (std::fabs(info->projection[2][3]) < 1e-6f || info->projection[0][0] == 0 || info->projection[1][1] == 0) return BAD_ARGS; // perspective only
    std::memcpy(g.view, info->view, sizeof(g.view)); std::memcpy(g.proj, info->projection, sizeof(g.proj));
  }
  if (auto* e = find<remixapi_CameraInfoFrameEventsEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT))
    g.cameraCut |= (e->flags & (REMIXAPI_CAMERA_FRAME_EVENT_CAMERA_CUT | REMIXAPI_CAMERA_FRAME_EVENT_HISTORY_INVALID)) != 0;
  g.haveCamera = true;
  return OK;
}

remixapi_ErrorCode REMIXAPI_CALL DrawInstance(const remixapi_InstanceInfo* info) {
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_INSTANCE_INFO) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  if (!alive(info->mesh)) return BAD_ARGS;
  noteIgnored(REMIXAPI_FUNCTION_DRAW_INSTANCE, info->pNext);
  for (auto& row : info->transform.matrix) for (float v : row) if (!std::isfinite(v)) return BAD_ARGS;
  DrawnInstance d{}; d.mesh = info->mesh; d.category = info->categoryFlags; d.doubleSided = info->doubleSided;
  std::memcpy(d.transform, info->transform.matrix, sizeof(d.transform));
  if (auto* o = find<remixapi_InstanceInfoMaterialOverrideEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT)) d.overrideMaterial = alive(o->material) ? o->material : nullptr;
  if (auto* b = find<remixapi_InstanceInfoBlendEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT)) { d.hasBlend = true; d.blend = *b; }
  // The nth draw of a mesh continues the nth draw of the frame before, which gives motion vectors.
  auto* m = d.mesh;
  if (m->lastFrame != g.frame) { if (m->lastFrame + 1 == g.frame) m->lastTransforms.swap(m->transforms); else m->lastTransforms.clear(); m->transforms.clear(); m->lastFrame = g.frame; }
  size_t n = m->transforms.size();
  std::memcpy(d.previous, n < m->lastTransforms.size() ? static_cast<const void*>(m->lastTransforms[n].data()) : d.transform, sizeof(d.previous));
  m->transforms.emplace_back(); std::memcpy(m->transforms.back().data(), d.transform, sizeof(d.transform));
  g.drawn.push_back(d);
  return OK;
}

// ---------------------------------------------------------------- lights

template <typename T> void shaping(GpuLight& l, const T& e) {
  l.shapeDir[3] = -2; // no cone
  if (!e.shaping_hasvalue) return;
  l.shapeDir[0] = e.shaping_value.direction.x; l.shapeDir[1] = e.shaping_value.direction.y; l.shapeDir[2] = e.shaping_value.direction.z; normalize(l.shapeDir);
  l.shapeDir[3] = std::cos(std::min(e.shaping_value.coneAngleDegrees, 180.0f) * 0.0174532925f); l.dir[3] = std::max(e.shaping_value.coneSoftness, 0.0f);
}
remixapi_ErrorCode convertLight(const remixapi_LightInfo* info, GpuLight& l, bool& distant) {
  l = {}; distant = false;
  auto set = [](float* d, const remixapi_Float3D& s, float w) { d[0] = s.x; d[1] = s.y; d[2] = s.z; d[3] = w; };
  if (auto* s = find<remixapi_LightInfoSphereEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT)) {
    if (!(s->radius > 0)) return BAD_ARGS;
    set(l.posRadius, s->position, s->radius); set(l.radianceType, info->radiance, 0); shaping(l, *s);
  } else if (auto* r = find<remixapi_LightInfoRectEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT)) {
    set(l.posRadius, r->position, 0); set(l.radianceType, info->radiance, 1); set(l.dir, r->direction, 0); set(l.xAxis, r->xAxis, r->xSize * 0.5f); set(l.yAxis, r->yAxis, r->ySize * 0.5f); shaping(l, *r);
  } else if (auto* k = find<remixapi_LightInfoDiskEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT)) {
    set(l.posRadius, k->position, 0); set(l.radianceType, info->radiance, 2); set(l.dir, k->direction, 0); set(l.xAxis, k->xAxis, k->xRadius); set(l.yAxis, k->yAxis, k->yRadius); shaping(l, *k);
  } else if (auto* d = find<remixapi_LightInfoDistantEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT)) {
    distant = true; set(l.radianceType, info->radiance, 3); set(l.dir, d->direction, 0); normalize(l.dir);
    l.dir[3] = std::cos(std::clamp(d->angularDiameterDegrees, 0.0f, 180.0f) * 0.00872664626f);
  } else return BAD_ARGS; // cylinder, dome and USD lights are not available on mobile
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL CreateLight(const remixapi_LightInfo* info, remixapi_LightHandle* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_LIGHT_INFO || !info->hash) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  noteIgnored(REMIXAPI_FUNCTION_CREATE_LIGHT, info->pNext);
  GpuLight gl; bool distant;
  if (auto e = convertLight(info, gl, distant); e != OK) return e;
  auto& slot = g.lights[info->hash];
  if (!slot) { slot = new remixapi_LightHandle_T{ info->hash, {}, false }; g.live.insert(slot); }
  slot->light = gl; slot->distant = distant; *out = slot;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL DestroyLight(remixapi_LightHandle h) {
  Lock l(g.lock);
  if (!alive(h)) return BAD_ARGS;
  g.lights.erase(h->hash); g.live.erase(h); delete h;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL UpdateLightDefinition(remixapi_LightHandle h, const remixapi_LightInfo* info) {
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_LIGHT_INFO) return BAD_ARGS;
  Lock l(g.lock);
  if (!alive(h)) return BAD_ARGS;
  noteIgnored(REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, info->pNext);
  GpuLight gl; bool distant;
  if (auto e = convertLight(info, gl, distant); e != OK) return e;
  h->light = gl; h->distant = distant;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL DrawLightInstance(remixapi_LightHandle h) { Lock l(g.lock); return alive(h) ? OK : BAD_ARGS; } // lights are persistent
remixapi_ErrorCode REMIXAPI_CALL AutoInstancePersistentLights() { return OK; }

// ---------------------------------------------------------------- present

uint32_t slotOf(uint64_t hash, bool* linear = nullptr) {
  auto it = hash ? g.textures.find(hash) : g.textures.end();
  if (it == g.textures.end()) return kNoTexture;
  if (linear) *linear = it->second->gpu->linear;
  return it->second->gpu->slot;
}

// Accumulated light goes stale when lights change: a scene that lost its only light starts over, a flicker among many hardly counts.
float historyLength(int longest) {
  auto lum = [](const GpuLight& l) { return 0.2126f * l.radianceType[0] + 0.7152f * l.radianceType[1] + 0.0722f * l.radianceType[2]; };
  float change = 0; size_t gone = g.lastLights.size();
  for (auto& [hash, l] : g.lights) {
    auto it = g.lastLights.find(hash);
    if (it == g.lastLights.end()) { change += 1; continue; }
    --gone; const float a = lum(l->light), b = lum(it->second);
    change += std::fabs(a - b) / std::max({ a, b, 1e-6f });
    if (std::memcmp(l->light.posRadius, it->second.posRadius, 16) || std::memcmp(l->light.dir, it->second.dir, 16)) change += 0.1f;
  }
  change = (change + float(gone)) / float(std::max<size_t>({ g.lights.size(), g.lastLights.size(), 1 }));
  g.lastLights.clear(); for (auto& [hash, l] : g.lights) g.lastLights[hash] = l->light;
  g.history = std::min(g.history + 1, float(longest));
  if (change > 0) g.history = std::min(g.history, std::max(1.0f, 0.8f / change));
  return g.history;
}

remixapi_ErrorCode renderFrame() {
  const Options& o = g.opt;
  g.renderer->waitIdle();
  g.renderer->buildMeshes(uint32_t(std::max(o.blasTriangles, 1)));
  if (!g.haveCamera || !o.enableRaytracing) return OK;

  FrameInput in{}; GpuFrame& f = in.frame;
  float scale = std::clamp(o.resolutionScale, 0.1f, 1.0f);
  in.width = std::max(16u, uint32_t(std::lround(g.outWidth * scale))); in.height = std::max(16u, uint32_t(std::lround(g.outHeight * scale)));
  in.denoisePasses = uint32_t(std::clamp(o.denoisePasses, 0, 5)); in.sync = o.syncPresent;
  if (!invertAffine(&g.view[0][0], f.camToWorld)) return BAD_ARGS;
  float viewProj[16]; mul(&g.view[0][0], &g.proj[0][0], viewProj);
  std::memcpy(f.prevViewProj, g.havePrev ? g.prevViewProj : viewProj, sizeof(viewProj));
  std::memcpy(g.prevViewProj, viewProj, sizeof(viewProj));
  f.projXY[0] = g.proj[0][0]; f.projXY[1] = g.proj[1][1]; f.projXY[2] = g.proj[2][0]; f.projXY[3] = g.proj[2][1];
  f.camera[0] = g.proj[2][3] > 0 ? 1.0f : -1.0f; f.camera[1] = std::fabs(1.0f / g.proj[1][1]) / float(in.height);
  if (std::fabs(std::fabs(g.proj[2][3]) - 1) > 1e-4f) for (float& p : f.projXY) p /= std::fabs(g.proj[2][3]);
  for (int i = 0; i < 3; ++i) { f.skyZenith[i] = o.skyZenith[i] * o.skyBrightness; f.skyHorizon[i] = o.skyHorizon[i] * o.skyBrightness; }
  f.params[0] = o.exposure * std::exp2(o.exposureBias); f.params[1] = o.skyBrightness; f.params[2] = historyLength(std::clamp(o.maxHistory, 1, 255)); f.params[3] = o.emissiveIntensity;
  f.size[2] = uint32_t(std::clamp(o.pathMaxBounces, 0, 15)); f.size[3] = uint32_t(std::clamp(o.samplesPerPixel, 1, 64));
  f.worldUp[o.zUp ? 2 : 1] = 1;
  if (!g.havePrev || g.cameraCut) f.counts[3] |= kFlagReset;
  g.havePrev = true; g.cameraCut = false;

  for (auto& [h, l] : g.lights) if (!l->distant) in.lights.push_back(l->light);
  f.counts[0] = uint32_t(in.lights.size());
  for (auto& [h, l] : g.lights) if (l->distant) in.lights.push_back(l->light);
  if (o.fallbackLightMode == 2 || (o.fallbackLightMode == 1 && in.lights.empty())) {
    GpuLight l{}; std::memcpy(l.dir, o.fallbackLightDirection, 12); normalize(l.dir); l.dir[3] = std::cos(o.fallbackLightAngle * 0.00872664626f);
    std::memcpy(l.radianceType, o.fallbackLightRadiance, 12); l.radianceType[3] = 3; in.lights.push_back(l);
  }
  f.counts[1] = uint32_t(in.lights.size()) - f.counts[0];

  static const remixapi_MaterialHandle_T kDefault;
  static const auto epoch = std::chrono::steady_clock::now();
  const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - epoch).count();
  std::map<std::tuple<const void*, uint32_t, uint32_t, bool>, uint32_t> materialIds;
  const uint32_t skip = REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE | REMIXAPI_INSTANCE_CATEGORY_BIT_HIDDEN | REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI;
  for (const DrawnInstance& d : g.drawn) {
    if ((d.category & skip) || !d.mesh->gpu->blas) continue;
    const uint32_t first = uint32_t(in.surfaces.size()); bool opaque = true, additive = false, sky = d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_SKY, drop = false;
    for (size_t s = 0; s < d.mesh->materials.size() && !drop; ++s) {
      const remixapi_MaterialHandle_T* m = d.overrideMaterial ? d.overrideMaterial : alive(d.mesh->materials[s]) ? d.mesh->materials[s] : &kDefault;
      if (tagged("rtx.ignoreTextures", m->albedoTex) || tagged("rtx.hideInstanceTextures", m->albedoTex) || tagged("rtx.uiTextures", m->albedoTex)) { drop = true; break; }
      sky |= tagged("rtx.skyBoxTextures", m->albedoTex);
      // VkCompareOp: 0 never, 4 greater, 6 greater or equal, 7 always.
      int test = m->alphaTestType, blend = m->blendType; uint32_t ref = m->alphaRef;
      if (m->useDrawCallAlpha && d.hasBlend) {
        test = d.blend.alphaTestEnabled ? int(d.blend.alphaTestCompareOp) : 7; ref = d.blend.alphaTestReferenceValue; blend = -1;
        if (d.blend.alphaBlendEnabled) blend = d.blend.dstColorBlendFactor == VK_BLEND_FACTOR_ONE ? 6 : d.blend.dstColorBlendFactor == VK_BLEND_FACTOR_ZERO ? -1 : 0;
      }
      if (test == 0) { drop = true; break; }
      uint32_t mode = blend == 6 || blend == 1 ? kAlphaAdditive : blend >= 0 ? kAlphaBlend : (test == 4 || test == 6) ? kAlphaTest : kAlphaOpaque;
      if (mode == kAlphaBlend && (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_ALPHA_BLEND_TO_CUTOUT)) { mode = kAlphaTest; ref = 128; }
      if (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ALPHA_CHANNEL) mode = kAlphaOpaque;
      opaque &= mode == kAlphaOpaque; additive |= mode == kAlphaAdditive;
      bool baked = o.ignoreBakedVertexColor || (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_BAKED_LIGHTING) || (d.hasBlend && d.blend.isVertexColorBakedLighting);
      auto [it, fresh] = materialIds.try_emplace({ m, mode, ref, baked }, uint32_t(in.materials.size()));
      if (fresh) {
        GpuMaterial gm{}; std::memcpy(gm.albedo, m->albedo, 16); std::memcpy(gm.tint, m->tint, 12); std::memcpy(gm.emissive, m->emissive, 12); gm.emissive[3] = m->emissiveIntensity;
        gm.roughness = m->roughness; gm.metallic = m->metallic; gm.alphaRef = (float(ref) + (test == 4 ? 0.5f : 0.0f)) / 255.0f; gm.vertexColor = baked ? 0 : std::clamp(o.vertexColorStrength, 0.0f, 1.0f);
        bool linear = false; gm.texAlbedo = slotOf(m->albedoTex, &linear); gm.texEmissive = slotOf(m->emissiveTex); gm.texRoughness = slotOf(m->roughnessTex); gm.texMetallic = slotOf(m->metallicTex);
        gm.flags = mode | (m->wrapU == 1 ? 0u : uint32_t(kMatClampU)) | (m->wrapV == 1 ? 0u : uint32_t(kMatClampV)) | (linear ? uint32_t(kMatAlbedoLinear) : 0u) | (m->filterMode == 0 ? uint32_t(kMatNearest) : 0u);
        const float deg = 0.0174532925f, c = std::cos(m->uvRotation * deg), sn = std::sin(m->uvRotation * deg), scroll = m->scrollRate * seconds;
        const float r0[4] = { c * m->uvScale[0], -sn * m->uvScale[1], std::fmod(m->uvOffset[0] + scroll * std::cos(m->scrollAngle * deg), 1024.0f), 0 };
        const float r1[4] = { sn * m->uvScale[0], c * m->uvScale[1], std::fmod(m->uvOffset[1] + scroll * std::sin(m->scrollAngle * deg), 1024.0f), 0 };
        std::memcpy(gm.uvRow0, r0, 16); std::memcpy(gm.uvRow1, r1, 16);
        in.materials.push_back(gm);
      }
      const SurfaceRange& r = d.mesh->gpu->surfaces[s]; const Buffer& b = d.mesh->gpu->geometry;
      uint64_t va = b.address + r.firstVertex * sizeof(Vertex), ia = b.address + d.mesh->gpu->indexOffset + r.firstIndex * 4ull;
      GpuSurface gs{}; gs.vertices[0] = uint32_t(va); gs.vertices[1] = uint32_t(va >> 32); gs.indices[0] = uint32_t(ia); gs.indices[1] = uint32_t(ia >> 32); gs.material = it->second;
      std::memcpy(gs.prev, d.previous, sizeof(gs.prev)); in.surfaces.push_back(gs);
    }
    if (drop) { in.surfaces.resize(first); continue; }
    InstanceInput i{}; i.mesh = d.mesh->gpu; i.firstSurface = first; std::memcpy(i.transform, d.transform, sizeof(i.transform));
    i.mask = sky ? kMaskSky : additive ? kMaskAdditive : kMaskWorld; i.opaque = opaque; i.doubleSided = d.doubleSided || sky || additive;
    if (sky) f.counts[3] |= kFlagHasSky; else if (additive) f.counts[3] |= kFlagHasAdditive;
    in.instances.push_back(i);
  }
  g.stats.instances = uint32_t(in.instances.size()); g.stats.surfaces = uint32_t(in.surfaces.size());
  return g.renderer->render(in) ? OK : FAIL;
}

remixapi_ErrorCode REMIXAPI_CALL Present(const remixapi_PresentInfo*) {
  PFN_remixapi_BridgeCallback end, present, begin; remixapi_ErrorCode result;
  { Lock l(g.lock); if (!g.renderer) return NOT_STARTED; end = g.endScene; present = g.present; begin = g.beginScene; }
  if (end) end();
  {
    Lock l(g.lock);
    if (!g.renderer) return NOT_STARTED;
    auto t0 = std::chrono::steady_clock::now();
    result = renderFrame();
    g.drawn.clear(); ++g.frame;
    g.stats.cpuMilliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
  }
  if (present) present();
  if (begin) begin();
  return result;
}

// ---------------------------------------------------------------- everything else

remixapi_ErrorCode REMIXAPI_CALL SetConfigVariable(const char* key, const char* value) { if (!key || !*key || !value) return BAD_ARGS; Lock l(g.lock); return setOption(key, value); }
remixapi_ErrorCode changeHash(const char* set, const char* hash, bool add) {
  uint64_t h; if (!set || !hash || !parseHash(hash, h)) return BAD_ARGS;
  if (!isTextureSet(set)) return FAIL;
  Lock l(g.lock); if (add) g.textureSets[set].insert(h); else g.textureSets[set].erase(h);
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL AddTextureHash(const char* c, const char* h) { return changeHash(c, h, true); }
remixapi_ErrorCode REMIXAPI_CALL RemoveTextureHash(const char* c, const char* h) { return changeHash(c, h, false); }
remixapi_UIState REMIXAPI_CALL GetUIState() { Lock l(g.lock); return g.ui; }
remixapi_ErrorCode REMIXAPI_CALL SetUIState(remixapi_UIState s) { Lock l(g.lock); g.ui = s; return OK; }

// Slots of the 1.0 table that need D3D9, a GUI or picking. Table callers of 1.0 expect every slot to be set.
template <typename... A> remixapi_ErrorCode REMIXAPI_CALL Unavailable(A...) { return FAIL; }
template <typename... A> void unavailable(remixapi_ErrorCode (REMIXAPI_PTR*& slot)(A...)) { slot = &Unavailable<A...>; }

} // namespace

extern "C" {

remixapi_ErrorCode REMIXAPI_CALL remixapi_SetGameValue(const char* key, const char* value) {
  if (!key || !*key) return BAD_ARGS;
  Lock l(g.lock); g.gameValues[key] = value ? value : ""; return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_GetGameValue(const char* key, char* buffer, uint32_t size, uint32_t* actual) {
  if (!key || !*key || !actual || (size && !buffer)) return BAD_ARGS;
  Lock l(g.lock); auto it = g.gameValues.find(key); *actual = 0;
  if (it == g.gameValues.end()) return OK;
  *actual = uint32_t(it->second.size() + 1);
  if (size >= *actual) std::memcpy(buffer, it->second.c_str(), *actual);
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_RegisterCallbacks(PFN_remixapi_BridgeCallback b, PFN_remixapi_BridgeCallback e, PFN_remixapi_BridgeCallback p) { Lock l(g.lock); g.beginScene = b; g.endScene = e; g.present = p; return OK; }

remixapi_ErrorCode REMIXAPI_CALL remixapi_QueryStructSupport(uint32_t function, remixapi_StructType sType, uint32_t* out) {
  if (!out || function < REMIXAPI_FUNCTION_CREATE_MATERIAL || function > REMIXAPI_FUNCTION_DESCRIBE_INSTANCES) return BAD_ARGS;
  *out = reads(function, sType); return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_TakeIgnoredStructs(remixapi_IgnoredStruct* out, uint32_t capacity, uint32_t* count) {
  if (!count) return BAD_ARGS;
  Lock l(g.lock);
  if (!out) { *count = uint32_t(g.ignored.size()); return OK; }
  uint32_t n = 0;
  while (n < capacity && !g.ignored.empty()) { auto it = g.ignored.begin(); out[n++] = { it->first.first, remixapi_StructType(it->first.second), it->second, 0 }; g.ignored.erase(it); }
  *count = n; return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_QueryFormatSupport(uint32_t use, uint32_t format, uint32_t* out) {
  if (!out || use != REMIXAPI_FORMAT_USE_TEXTURE) return BAD_ARGS;
  Lock l(g.lock); if (!g.renderer) return NOT_STARTED;
  *out = g.renderer->formatSupported(VkFormat(format)); return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_GetConfigValue(const char* key, char* value, uint32_t* size) {
  if (!key || !*key || !size) return BAD_ARGS;
  Lock l(g.lock); std::string out;
  if (!withOption(key, [&](auto& field) { out = text(field); })) {
    if (!isTextureSet(key)) return FAIL;
    if (auto it = g.textureSets.find(key); it != g.textureSets.end()) { std::set<uint64_t> sorted(it->second.begin(), it->second.end()); for (uint64_t h : sorted) { char b[24]; std::snprintf(b, sizeof(b), "%s0x%016llX", out.empty() ? "" : ", ", static_cast<unsigned long long>(h)); out += b; } }
  }
  const uint32_t room = *size; *size = uint32_t(out.size() + 1);
  if (!value) return OK;
  if (room < *size) return REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL;
  std::memcpy(value, out.c_str(), *size); return OK;
}
uint32_t REMIXAPI_CALL remixapi_GetMaterialAlbedoTintVersion() { return 1; }

REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_InitializeLibrary(const remixapi_InitializeLibraryInfo* info, remixapi_Interface* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO) return BAD_ARGS;
  const uint64_t major = REMIXAPI_VERSION_GET_MAJOR(info->version), minor = REMIXAPI_VERSION_GET_MINOR(info->version);
  if (!(major == REMIXAPI_VERSION_MAJOR && minor <= REMIXAPI_VERSION_MINOR) && !(major == 0 && minor == 1000)) return REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION;
  remixapi_Interface i{};
  i.Shutdown = Shutdown; i.CreateMaterial = CreateMaterial; i.DestroyMaterial = DestroyMaterial; i.CreateMesh = CreateMesh; i.CreateMeshBatched = CreateMesh; i.DestroyMesh = DestroyMesh;
  i.SetupCamera = SetupCamera; i.DrawInstance = DrawInstance; i.CreateLight = CreateLight; i.CreateLightBatched = CreateLight; i.DestroyLight = DestroyLight; i.DrawLightInstance = DrawLightInstance;
  i.SetConfigVariable = SetConfigVariable; i.AddTextureHash = AddTextureHash; i.RemoveTextureHash = RemoveTextureHash; i.CreateTexture = CreateTexture; i.DestroyTexture = DestroyTexture;
  i.Startup = Startup; i.Present = Present; i.GetUIState = GetUIState; i.SetUIState = SetUIState; i.RegisterCallbacks = remixapi_RegisterCallbacks;
  i.AutoInstancePersistentLights = AutoInstancePersistentLights; i.UpdateLightDefinition = UpdateLightDefinition; i.SetGameValue = remixapi_SetGameValue; i.GetGameValue = remixapi_GetGameValue;
  unavailable(i.dxvk_CreateD3D9); unavailable(i.dxvk_RegisterD3D9Device); unavailable(i.dxvk_GetExternalSwapchain); unavailable(i.dxvk_GetVkImage); unavailable(i.dxvk_CopyRenderingOutput);
  unavailable(i.dxvk_SetDefaultOutput); unavailable(i.dxvk_GetTextureHash); unavailable(i.dxvk_GetSharedD3D11TextureHandle); unavailable(i.pick_RequestObjectPicking); unavailable(i.pick_HighlightObjects);
  unavailable(i.SetCameraMediumMaterial); unavailable(i.DrawScreenOverlay); unavailable(i.RequestVramCompaction); unavailable(i.GetVramStats); unavailable(i.RequestTextureVramFree);
  i.QueryStructSupport = remixapi_QueryStructSupport; i.TakeIgnoredStructs = remixapi_TakeIgnoredStructs; i.QueryFormatSupport = remixapi_QueryFormatSupport;
  // Later slots stay null, which remix_c.h tells hosts to check for. Older callers have a shorter table.
  size_t size = sizeof(i);
  if (major == 0 || minor < 1) size = offsetof(remixapi_Interface, QueryStructSupport);
  else if (minor < 2) size = offsetof(remixapi_Interface, QueryFormatSupport);
  else if (minor < 3) size = offsetof(remixapi_Interface, CreateHostBuffer);
  else if (minor < 4) size = offsetof(remixapi_Interface, SetSceneConventions);
  else if (minor < 5) size = offsetof(remixapi_Interface, ImportD3D9Buffer);
  else if (minor < 9) size = offsetof(remixapi_Interface, SetDistortionVolumes);
  std::memcpy(out, &i, size);
  return OK;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetCaps(remixapi_MobileCaps* c) {
  if (!c || c->structSize != sizeof(*c)) return BAD_ARGS;
  DeviceInfo i = Renderer::probe();
  *c = { sizeof(*c), REMIXAPI_MOBILE_VERSION, i.apiVersion, i.vendorId, i.deviceId, i.supported, i.maxTextures, {}, {} };
  std::snprintf(c->deviceName, sizeof(c->deviceName), "%s", i.name.c_str()); std::snprintf(c->missing, sizeof(c->missing), "%s", i.missing.c_str());
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_SetOutputSize(uint32_t w, uint32_t h) { if (!w || !h || w > 8192 || h > 8192) return BAD_ARGS; Lock l(g.lock); g.outWidth = w; g.outHeight = h; return OK; }
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetFrame(remixapi_MobileFrame* f) {
  if (!f || f->structSize != sizeof(*f)) return BAD_ARGS;
  Lock l(g.lock); if (!g.renderer) return NOT_STARTED;
  *f = { sizeof(*f), g.renderer->frameWidth(), g.renderer->frameHeight(), g.renderer->frameWidth() * 4, g.renderer->frameIndex(), g.renderer->framePixels() };
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetStats(remixapi_MobileStats* s) {
  if (!s || s->structSize != sizeof(*s)) return BAD_ARGS;
  Lock l(g.lock); *s = g.stats; s->structSize = sizeof(*s);
  s->meshes = uint32_t(g.meshes.size()); s->materials = uint32_t(g.materials.size()); s->textures = uint32_t(g.textures.size()); s->lights = uint32_t(g.lights.size());
  if (g.renderer) { s->pendingBlasBuilds = g.renderer->pendingBuilds(); s->deviceMemoryBytes = g.renderer->memoryBytes(); s->gpuMilliseconds = g.renderer->gpuMs(); }
  return OK;
}

} // extern "C"
