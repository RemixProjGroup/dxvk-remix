// The OpenGL ES wrapper: watches a game's GLES calls, rebuilds its 3D scene through the Remix API and draws the path-traced
// frame under the game's UI. The game's own calls always go through, so an unsupported draw or GPU leaves the game as it was.
#include "gles_layer.h"
#include "remix_mobile.h"
#include "../menu/menu.h"
#include "imgui.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cwchar>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <dlfcn.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unwind.h>
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>

constexpr const char* kWrapperVersion = "0.3";
namespace rpm { void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2))); }
using rpm::logf;

namespace {

// ---------------------------------------------------------------- the real GL underneath

void* (*g_resolve)(void*, const char*) = nullptr; void* g_resolveUser = nullptr;
bool isAndroidUi();
void androidWindowSwap();
// The game's calls go to hook_*. Android draws its own windows with GLES in the same process, and those calls go straight through.
#define FORWARD(ret, name, params, args) ret (*next_##name) params = nullptr; ret hook_##name params; ret layer_##name params { if (!isAndroidUi()) return hook_##name args; if constexpr (#name[0] == 'e' && #name[3] == 'S') androidWindowSwap(); return next_##name args; }
#include "hooks.inl"
#undef FORWARD
#define GLR(name) ([]() { static auto f = reinterpret_cast<decltype(&::name)>(g_resolve ? g_resolve(g_resolveUser, #name) : nullptr); return f; }())

struct RemixHook { const char* name; RemixProc replacement; RemixProc* next; };
const RemixHook kHooks[] = {
#define FORWARD(ret, name, params, args) { #name, reinterpret_cast<RemixProc>(layer_##name), reinterpret_cast<RemixProc*>(&next_##name) },
#include "hooks.inl"
#undef FORWARD
};

// Whether this thread belongs to Android's UI toolkit, which names its threads. An engine can use the same name for its own thread,
// and then a library from the app's folder is among the callers.
bool isAndroidUi() {
  static thread_local int answer = -1;
  if (answer >= 0) return answer == 1;
  char name[16] = {}; prctl(PR_GET_NAME, name);
  answer = !std::strcmp(name, "RenderThread") || !std::strncmp(name, "hwuiTask", 8) || !std::strncmp(name, "GrallocUpload", 13);
  if (answer) {
    struct Search { int frames = 0; bool app = false; const void* own = nullptr; } search; Dl_info me{}; if (dladdr(reinterpret_cast<void*>(&isAndroidUi), &me)) search.own = me.dli_fbase;
    _Unwind_Backtrace([](_Unwind_Context* c, void* arg) {
      auto& f = *static_cast<Search*>(arg); Dl_info i{};
      if (dladdr(reinterpret_cast<void*>(_Unwind_GetIP(c)), &i) && i.dli_fbase != f.own && i.dli_fname && (std::strstr(i.dli_fname, "/data/app/") || std::strstr(i.dli_fname, "/data/data/"))) f.app = true;
      return ++f.frames < 24 && !f.app ? _URC_NO_REASON : _URC_END_OF_STACK;
    }, &search);
    if (search.app) answer = 0;
  }
  return answer == 1;
}

uint64_t hashBytes(const void* data, size_t size, uint64_t seed) {
  const auto* p = static_cast<const uint8_t*>(data); uint64_t h = seed ^ (size * 0x9E3779B185EBCA87ull);
  auto mix = [&](uint64_t v) { h ^= v * 0xC2B2AE3D27D4EB4Full; h = ((h << 31) | (h >> 33)) * 0x9E3779B185EBCA87ull; };
  while (size >= 8) { uint64_t v; std::memcpy(&v, p, 8); mix(v); p += 8; size -= 8; }
  uint64_t v = 0; std::memcpy(&v, p, size); mix(v);
  h ^= h >> 33; h *= 0xff51afd7ed558ccdull; h ^= h >> 33; h *= 0xc4ceb9fe1a85ec53ull; h ^= h >> 33;
  return h ? h : 1;
}
template <typename T> uint64_t hashValue(const T& v, uint64_t seed) { return hashBytes(&v, sizeof(v), seed); }

// ---------------------------------------------------------------- shadow state

struct BufferObj { std::vector<uint8_t> data; uint32_t version = 0; void* mapped = nullptr; size_t mapOffset = 0, mapSize = 0; GLbitfield access = 0; };
struct Sampling { bool nearest = false, clampU = false, clampV = false; };
struct TextureObj {
  Sampling sampling;
  uint64_t hash = 0, sent = 0; uint32_t width = 0, height = 0; GLenum internal = 0; bool is2D = false, failed = false; uint64_t renderedFrame = 0;
};
struct Attrib { bool on = false, norm = false, integer = false; GLuint buffer = 0, divisor = 0; GLint size = 4; GLenum type = GL_FLOAT; GLsizei stride = 0; const void* ptr = nullptr; };
constexpr GLuint kAttribs = 16; constexpr GLuint kUnits = 32;
struct Vao { Attrib a[kAttribs]; GLuint elements = 0; };
struct Fbo { bool color = false; GLuint texture = 0; };

enum Role { kNone = -1, kWorld, kView, kProj, kModelView, kViewProj, kMvp, kRoles };
struct Uniform { std::string name; GLenum type = 0; int size = 1, block = -1, offset = 0, stride = 16; bool rowMajor = false; std::vector<float> value; };
// What became of a draw, for the report.
enum Outcome { kTraced, kFlat, kOtherCamera, kInstanced, kNotTriangles, kNoPosition, kNoData, kNoCamera, kOutcomes };
const char* const kOutcomeNames[kOutcomes] = { "traced", "flat or unknown matrices", "other camera", "instanced", "not triangles", "no position", "no vertex data", "no camera" };

struct Program {
  uint64_t outcomes[kOutcomes] = {}; std::string about;               // triangles by outcome; inputs and matrices by name
  bool linked = false, cutout = false, skinned = false, capture = false, appFeedback = false;
  std::vector<Uniform> uniforms; std::unordered_map<GLint, std::pair<int, int>> locations; std::vector<GLuint> blockBinding;
  int role[kRoles]; std::vector<int> mat4s; int sampler = -1, tint = -1, st = -1; std::vector<int> samplers; std::unordered_map<int, GLint> units;
  int position = -1, texcoord = -1, normal = -1, color = -1; std::vector<GLuint> shaders;
  Program() { std::fill(std::begin(role), std::end(role), -1); }
};
// Buffers, textures and programs belong to a context and those that share with it. Another context uses the same numbers for its own.
struct Objects { std::unordered_map<GLuint, BufferObj> buffers; std::unordered_map<GLuint, TextureObj> textures; std::unordered_map<GLuint, Program> programs; std::unordered_map<GLuint, bool> discards; std::unordered_map<GLuint, Sampling> samplers; };
struct Context {
  std::shared_ptr<Objects> objects = std::make_shared<Objects>();
  int version = 0; std::unordered_map<GLenum, GLuint> bound; std::map<GLuint, std::array<GLintptr, 3>> uniformBuffers;
  std::unordered_map<GLuint, Vao> vaos; GLuint vao = 0; float current[kAttribs][4]; GLuint program = 0, unit = 0, tex2D[kUnits] = {}, sampler[kUnits] = {}, drawFbo = 0, readFbo = 0;
  std::unordered_map<GLuint, Fbo> fbos; bool blend = false, depthTest = false, depthMask = true, cull = false, colorMask = true; GLenum src = GL_ONE, dst = GL_ZERO, cullFace = GL_BACK, frontFace = GL_CCW;
  GLint viewport[4] = {};
  GLuint overlayProgram = 0, copyProgram = 0, overlayTexture = 0, copyFbo = 0, copyTexture = 0; GLint copySrgb = -1; int overlayW = 0, overlayH = 0, copySize = 0;
  GLuint menuProgram = 0, menuFont = 0; GLint menuScale = -1; unsigned menuFontVersion = 0;
  bool front = false; GLuint clearedFbo = 0;                          // the depth was cleared after 3D draws: a hand or weapon follows
  std::vector<std::pair<GLuint, GLsizeiptr>> captureBuffers; size_t captureUsed = 0;
  Context() { for (auto& c : current) { c[0] = c[1] = c[2] = 0; c[3] = 1; } }
};

struct SceneMesh { remixapi_MeshHandle handle = nullptr; uint64_t used = 0; uint32_t triangles = 0; float radius = 0; };
struct Capture { GLuint buffer; uint32_t count; std::vector<remixapi_HardcodedVertex> vertices; std::vector<uint32_t> indices; };
struct Record {
  uint64_t mesh = 0; float clip[16], world[16], viewProj[16], view[16], proj[16], modelView[16]; bool hasWorld = false, hasViewProj = false, hasViewAndProj = false, hasModelView = false;
  uint32_t triangles = 0; GLuint texture = 0, program = 0; Sampling sampling; float tint[4], st[4]; bool additive = false, blend = false, cutout = false, doubleSided = false, sky = false, front = false; GLenum src = GL_ONE, dst = GL_ZERO; int capture = -1;
};

struct Config {
  bool enable = true, menu = true, rayTracing = true, skipRaster = false, logDraws = false, dumpTextures = false, captureSkinned = true, autoSky = true, vertexColors = true;
  int textureSize = 512, texturesPerFrame = 8, evictFrames = 240, skinnedVertexLimit = 65536;
  std::vector<std::string> names[kRoles], albedoSamplers; std::unordered_set<uint64_t> uiTextures;
  std::vector<std::pair<std::string, std::string>> runtime; std::string path, folder, menuButton = "right, 0.38";
};
struct Stats { uint32_t recorded = 0, instanced = 0, unresolved = 0, otherCamera = 0, noPosition = 0, notTriangles = 0, noShadow = 0; };

std::recursive_mutex g_lock; using Lock = std::lock_guard<std::recursive_mutex>;
std::unordered_map<EGLContext, Context> g_contexts; thread_local Context* t_ctx = nullptr;
std::unordered_map<uint64_t, SceneMesh> g_meshes; std::unordered_map<uint64_t, std::pair<remixapi_TextureHandle, uint64_t>> g_remixTextures; std::unordered_map<uint64_t, std::pair<remixapi_MaterialHandle, uint64_t>> g_materials;
std::vector<Record> g_records; std::vector<Capture> g_captures; std::unordered_set<GLuint> g_wanted;
Config g_config; Stats g_stats; remixapi_Interface g_remix{}; enum { kUntried, kRunning, kOff } g_state = kUntried;
// The contexts that draw the 3D scene, and when they last finished a frame. Until one does, the menu goes to the largest window.
std::shared_ptr<Objects> g_scene; std::chrono::steady_clock::time_point g_sceneSeen; int g_sceneArea = 0, g_largest = 0;
uint64_t g_gameFrames = 0, g_androidFrames = 0, g_tracedFrames = 0; std::string g_glName;  // for the report
uint64_t g_frame = 1; bool g_injected = false, g_configLoaded = false; EGLint g_surfaceW = 0, g_surfaceH = 0;
Stats g_lastTotals, g_lastFrame; uint32_t g_traced = 0, g_tracedNow = 0; bool g_cutNext = false; std::string g_problem;

Context& ctx() {
  if (!t_ctx) { Lock l(g_lock); t_ctx = &g_contexts[GLR(eglGetCurrentContext) ? GLR(eglGetCurrentContext)() : EGL_NO_CONTEXT]; }
  if (!t_ctx->version) {
    const char* v = reinterpret_cast<const char*>(GLR(glGetString)(GL_VERSION)); // "OpenGL ES 3.2 ..."
    int major = 2; if (v) if (const char* es = std::strstr(v, "ES ")) std::sscanf(es + 3, "%d", &major);
    t_ctx->version = major;
  }
  return *t_ctx;
}
std::unordered_map<GLuint, BufferObj>& buffers() { return ctx().objects->buffers; }
std::unordered_map<GLuint, TextureObj>& allTextures() { return ctx().objects->textures; }
std::unordered_map<GLuint, Program>& programs() { return ctx().objects->programs; }
std::unordered_map<GLuint, bool>& discards() { return ctx().objects->discards; }

// ---------------------------------------------------------------- configuration

std::string trim(const std::string& s) { size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n"); return a == std::string::npos ? "" : s.substr(a, b - a + 1); }
std::vector<std::string> split(const std::string& s) { std::vector<std::string> out; size_t at = 0; while (at <= s.size()) { size_t c = std::min(s.find(',', at), s.size()); std::string t = trim(s.substr(at, c - at)); if (!t.empty()) out.push_back(t); at = c + 1; } return out; }

// The wrapper's own settings, by name.
bool* boolSetting(const std::string& k) {
  Config& c = g_config; static const std::unordered_map<std::string, bool*> t = { { "mobile.enable", &c.enable }, { "mobile.menu", &c.menu }, { "mobile.skipRaster", &c.skipRaster }, { "mobile.logDraws", &c.logDraws }, { "mobile.dumpTextures", &c.dumpTextures },
    { "mobile.captureSkinned", &c.captureSkinned }, { "mobile.autoSky", &c.autoSky }, { "mobile.vertexColors", &c.vertexColors } };
  auto it = t.find(k); return it == t.end() ? nullptr : it->second;
}
struct IntSetting { int* value; int low, high; };
const IntSetting* intSetting(const std::string& k) {
  Config& c = g_config; static const std::unordered_map<std::string, IntSetting> t = { { "mobile.textureSize", { &c.textureSize, 16, 4096 } }, { "mobile.texturesPerFrame", { &c.texturesPerFrame, 1, 1000 } }, { "mobile.evictFrames", { &c.evictFrames, 2, 1000000 } }, { "mobile.skinnedVertexLimit", { &c.skinnedVertexLimit, 0, 100000000 } } };
  auto it = t.find(k); return it == t.end() ? nullptr : &it->second;
}
bool isOn(const std::string& v) { return v == "True" || v == "true" || v == "1"; }
bool setOwn(const std::string& k, const std::string& v) {
  if (bool* b = boolSetting(k)) { *b = isOn(v); return true; }
  if (auto* i = intSetting(k)) { *i->value = std::clamp(std::atoi(v.c_str()), i->low, i->high); return true; }
  if (k == "mobile.menuButton") { g_config.menuButton = v; return true; }
  return false;
}

void loadConfig() {
  if (g_configLoaded) return;
  g_configLoaded = true;
  std::vector<std::string> paths;
  if (const char* env = std::getenv("REMIX_MOBILE_CONF")) paths.push_back(env);
#ifdef __ANDROID__
  char package[256] = {}; if (FILE* f = std::fopen("/proc/self/cmdline", "r")) { size_t n = std::fread(package, 1, sizeof(package) - 1, f); package[n] = 0; std::fclose(f); }
  if (char* colon = std::strchr(package, ':')) *colon = 0;
  for (const char* dir : { "/data/data/", "/sdcard/Android/data/" }) for (const char* sub : { "/", "/files/" }) paths.push_back(std::string(dir) + package + sub + "remix_mobile.conf");
  g_config.path = std::string("/data/data/") + package + "/remix_mobile.conf"; g_config.folder = std::string("/data/data/") + package + "/";
#endif
  FILE* f = nullptr; std::string path;
  for (auto& p : paths) if ((f = std::fopen(p.c_str(), "r"))) { path = p; break; }
  if (!f) { logf("no remix_mobile.conf, using defaults"); return; }
  logf("settings from %s", path.c_str()); g_config.path = path; g_config.folder = path.substr(0, path.rfind('/') + 1);
  char line[8192];
  while (std::fgets(line, sizeof(line), f)) {
    std::string s(line); s = trim(s.substr(0, s.find('#'))); size_t eq = s.find('=');
    if (eq == std::string::npos) continue;
    std::string k = trim(s.substr(0, eq)), v = trim(s.substr(eq + 1));
    static const std::pair<const char*, Role> roles[] = { { "mobile.matrix.world", kWorld }, { "mobile.matrix.view", kView }, { "mobile.matrix.projection", kProj }, { "mobile.matrix.modelView", kModelView }, { "mobile.matrix.viewProjection", kViewProj }, { "mobile.matrix.modelViewProjection", kMvp } };
    bool mine = setOwn(k, v);
    if (k == "mobile.albedoSamplers") { g_config.albedoSamplers = split(v); mine = true; }
    for (auto& r : roles) if (k == r.first) { g_config.names[r.second] = split(v); mine = true; }
    if (k == "rtx.enableRaytracing") g_config.rayTracing = isOn(v);
    if (k == "rtx.uiTextures") for (auto& h : split(v)) g_config.uiTextures.insert(std::strtoull(h.c_str(), nullptr, 16));
    if (!mine) g_config.runtime.emplace_back(k, v);
  }
  std::fclose(f);
}

bool startRuntime() {
  if (g_state != kUntried) return g_state == kRunning;
  g_state = kOff; loadConfig();
  if (!g_config.enable) return false;
  remixapi_InitializeLibraryInfo init{ REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO, nullptr, REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH) };
  remixapi_StartupInfo start{}; start.sType = REMIXAPI_STRUCT_TYPE_STARTUP_INFO;
  if (remixapi_InitializeLibrary(&init, &g_remix) != REMIXAPI_ERROR_CODE_SUCCESS) return false;
  auto e = g_remix.Startup(&start);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS && e != REMIXAPI_ERROR_CODE_ALREADY_EXISTS) { remixapi_MobileCaps caps{}; caps.structSize = sizeof(caps); remixapi_mobile_GetCaps(&caps);
    g_problem = std::string("Ray tracing cannot run on this phone, so the game looks as usual. ") + (caps.deviceName[0] ? caps.deviceName : "The GPU") + " lacks " + caps.missing + ".";
    logf("ray tracing is off, the game renders as usual: %s lacks %s (error 0x%X)", caps.deviceName, caps.missing, unsigned(e)); return false; }
  for (auto& [k, v] : g_config.runtime) if (g_remix.SetConfigVariable(k.c_str(), v.c_str()) != REMIXAPI_ERROR_CODE_SUCCESS) logf("setting ignored: %s = %s", k.c_str(), v.c_str());
  g_state = kRunning;
  return true;
}

// ---------------------------------------------------------------- matrices. float[16] in GL column-major memory: p' = p * M for row vectors.

void mul(const float* a, const float* b, float* out) { float r[16]; for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j]; std::memcpy(out, r, 64); }
bool invert(const float* m, double* out) {
  double a[4][8]; for (int i = 0; i < 4; ++i) for (int j = 0; j < 8; ++j) a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i);
  for (int c = 0; c < 4; ++c) {
    int p = c; for (int r = c + 1; r < 4; ++r) if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
    if (!(std::fabs(a[p][c]) > 1e-20)) return false;
    std::swap(a[p], a[c]); double d = a[c][c]; for (double& v : a[c]) v /= d;
    for (int r = 0; r < 4; ++r) if (r != c) { double k = a[r][c]; for (int j = 0; j < 8; ++j) a[r][j] -= k * a[c][j]; }
  }
  for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) out[i * 4 + j] = a[i][4 + j];
  return true;
}
bool isAffine(const float* m) { return std::fabs(m[3]) + std::fabs(m[7]) + std::fabs(m[11]) < 1e-5f * (std::fabs(m[15]) + 1e-20f); }
bool isPerspective(const float* m) { float w = std::sqrt(m[3] * m[3] + m[7] * m[7] + m[11] * m[11]); return std::isfinite(w) && w > 1e-6f; }
bool isProjection(const float* m) { return std::fabs(std::fabs(m[11]) - 1) < 1e-3f && std::fabs(m[15]) < 1e-3f && std::fabs(m[3]) < 1e-5f && std::fabs(m[7]) < 1e-5f && m[0] != 0 && m[5] != 0; }

// Splits clip = view * projection when only the product is known. The view keeps any uniform scale.
bool decompose(const float* c, float* view, float* proj) {
  float w[3] = { c[3], c[7], c[11] }, k = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
  if (!(k > 1e-12f)) return false;
  float f[3] = { w[0] / k, w[1] / k, w[2] / k }, x[3], y[3], ax = c[0] * f[0] + c[4] * f[1] + c[8] * f[2], ay = c[1] * f[0] + c[5] * f[1] + c[9] * f[2];
  for (int i = 0; i < 3; ++i) { x[i] = c[i * 4] - ax * f[i]; y[i] = c[i * 4 + 1] - ay * f[i]; }
  float px = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]) / k, py = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]) / k;
  if (!(px > 1e-6f) || !(py > 1e-6f)) return false;
  float z[3] = { x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0] };
  float s = z[0] * f[0] + z[1] * f[1] + z[2] * f[2] < 0 ? -1.0f : 1.0f; // right-handed views look down -z
  std::memset(view, 0, 64); std::memset(proj, 0, 64);
  proj[0] = px; proj[5] = py; proj[8] = s * ax / k; proj[9] = s * ay / k; proj[11] = s;
  for (int i = 0; i < 4; ++i) { view[i * 4 + 2] = s * c[i * 4 + 3]; view[i * 4] = (c[i * 4] - proj[8] * view[i * 4 + 2]) / px; view[i * 4 + 1] = (c[i * 4 + 1] - proj[9] * view[i * 4 + 2]) / py; }
  view[3] = view[7] = view[11] = 0; view[15] = 1;
  proj[10] = (c[2] * view[2] + c[6] * view[6] + c[10] * view[10]) / (k * k); proj[14] = c[14] - proj[10] * view[14]; // depth is linear in view z
  return true;
}
// Rotation and uniform scale only. A decomposed product passes when the object is not stretched, so its projection is right.
bool isRigid(const float* m, float* scale = nullptr) {
  float l[3], d[3]; for (int i = 0; i < 3; ++i) { l[i] = 0; d[i] = 0; const int j = (i + 1) % 3; for (int k = 0; k < 3; ++k) { l[i] += m[i * 4 + k] * m[i * 4 + k]; d[i] += m[i * 4 + k] * m[j * 4 + k]; } }
  const float mean = (l[0] + l[1] + l[2]) / 3; if (scale) *scale = std::sqrt(mean);
  for (int i = 0; i < 3; ++i) if (!(std::fabs(l[i] - mean) < 2e-3f * mean) || !(std::fabs(d[i]) < 1e-3f * mean)) return false;
  return mean > 0;
}
bool nearlyEqual(const float* a, const float* b) { float d = 0, n = 0; for (int i = 0; i < 16; ++i) { d = std::max(d, std::fabs(a[i] - b[i])); n = std::max(n, std::fabs(a[i])); } return d <= 1e-4f * n; }

// ---------------------------------------------------------------- programs

std::string simplify(const std::string& name) {
  std::string s = name.substr(0, name.find('[')); size_t dot = s.rfind('.'); if (dot != std::string::npos) s = s.substr(dot + 1);
  std::string out; for (char c : s) if (std::isalnum(static_cast<unsigned char>(c))) out += char(std::tolower(c));
  if (out.compare(0, 12, "hlslccmtx4x4") == 0) out = out.substr(12);
  return out;
}
bool has(const std::string& s, std::initializer_list<const char*> words) { for (const char* w : words) if (s.find(w) != std::string::npos) return true; return false; }
bool ends(const std::string& s, const char* e) { size_t n = std::strlen(e); return s.size() >= n && !s.compare(s.size() - n, n, e); }

Role roleOf(const std::string& raw) {
  std::string plain = raw.substr(0, raw.find('['));
  for (int r = 0; r < kRoles; ++r) for (auto& n : g_config.names[r]) if (n == plain) return Role(r);
  std::string s = simplify(raw);
  if (has(s, { "inv", "prev", "last", "shadow", "light", "normal", "texture", "texmat", "nonjitter", "bone", "joint", "worldtoobject", "worldtolocal" })) return kNone;
  if (has(s, { "modelviewproj", "worldviewproj", "mvp", "wvp", "objecttoclip", "localtoclip", "modeltoclip" })) return kMvp;
  if (has(s, { "viewproj", "projview", "matrixvp", "worldtoclip", "vpmatrix" }) || s == "vp" || s == "uvp" || s == "pv") return kViewProj;
  if (has(s, { "modelview", "worldview", "objecttoview", "mvmatrix" }) || ends(s, "matrixmv") || s == "mv" || s == "umv") return kModelView;
  if (has(s, { "worldtoview", "worldtocamera" })) return kView;
  if (has(s, { "objecttoworld", "modeltoworld", "localtoworld", "world", "model" })) return kWorld;
  if (has(s, { "proj" }) || ends(s, "matrixp")) return kProj;
  if (has(s, { "view", "camera" }) || ends(s, "matrixv")) return kView;
  return kNone;
}

void reflect(GLuint id, Program& p) {
  auto keepShaders = p.shaders; bool feedback = p.appFeedback, capture = p.capture;
  p = Program(); p.shaders = keepShaders; p.appFeedback = feedback; p.capture = capture;
  GLint ok = 0; GLR(glGetProgramiv)(id, GL_LINK_STATUS, &ok); if (!ok) return;
  p.linked = true; bool es3 = ctx().version >= 3; char name[512]; GLint n = 0;
  for (GLuint s : p.shaders) p.cutout |= discards().count(s) && discards()[s];

  int bestPos = 0; GLR(glGetProgramiv)(id, GL_ACTIVE_ATTRIBUTES, &n);
  for (GLint i = 0; i < n; ++i) {
    GLint size; GLenum type; GLR(glGetActiveAttrib)(id, GLuint(i), sizeof(name), nullptr, &size, &type, name);
    int loc = GLR(glGetAttribLocation)(id, name); if (loc < 0 || loc >= int(kAttribs)) continue;
    if (p.about.size() < 400) { p.about += p.about.empty() ? "in " : ", "; p.about += name; }
    std::string s = simplify(name);
    if (has(s, { "weight", "joint", "bone", "blendindic", "skin" })) { p.skinned = true; continue; }
    int score = has(s, { "position" }) ? 4 : has(s, { "pos", "vertex" }) ? 3 : 0;
    if (has(s, { "normal", "color", "uv", "coord", "tangent", "instance" })) score = 0;
    if (type != GL_FLOAT_VEC2 && type != GL_FLOAT_VEC3 && type != GL_FLOAT_VEC4) score = 0;
    if (score > bestPos) { bestPos = score; p.position = loc; }
    if (p.normal < 0 && has(s, { "normal" })) p.normal = loc;
    if (p.color < 0 && has(s, { "color", "colour" })) p.color = loc;
    if (has(s, { "texcoord", "uv", "coord" }) && (p.texcoord < 0 || ends(s, "0") || s.back() < '0' || s.back() > '9')) if (p.texcoord < 0 || ends(s, "0")) p.texcoord = loc;
  }
  if (p.position < 0 && n > 0) p.position = 0;

  if (es3) { GLint blocks = 0; GLR(glGetProgramiv)(id, GL_ACTIVE_UNIFORM_BLOCKS, &blocks); for (GLint b = 0; b < blocks; ++b) { GLint binding = 0; GLR(glGetActiveUniformBlockiv)(id, GLuint(b), GL_UNIFORM_BLOCK_BINDING, &binding); p.blockBinding.push_back(GLuint(binding)); } }
  int bestSampler = -100; GLR(glGetProgramiv)(id, GL_ACTIVE_UNIFORMS, &n);
  for (GLint i = 0; i < n; ++i) {
    Uniform u; GLint size; GLR(glGetActiveUniform)(id, GLuint(i), sizeof(name), nullptr, &size, &u.type, name); u.name = name; u.size = size;
    const int index = int(p.uniforms.size()); const bool mat = u.type == GL_FLOAT_MAT4, vec4 = u.type == GL_FLOAT_VEC4, vec3 = u.type == GL_FLOAT_VEC3;
    if (es3) {
      GLuint k = GLuint(i); GLint v = -1; GLR(glGetActiveUniformsiv)(id, 1, &k, GL_UNIFORM_BLOCK_INDEX, &v); u.block = v;
      if (v >= 0) { GLR(glGetActiveUniformsiv)(id, 1, &k, GL_UNIFORM_OFFSET, &u.offset); GLR(glGetActiveUniformsiv)(id, 1, &k, mat ? GL_UNIFORM_MATRIX_STRIDE : GL_UNIFORM_ARRAY_STRIDE, &u.stride); GLR(glGetActiveUniformsiv)(id, 1, &k, GL_UNIFORM_IS_ROW_MAJOR, &v); u.rowMajor = v > 0; }
    }
    std::string base = u.name.substr(0, u.name.find('[')), s = simplify(u.name);
    if (u.block < 0) {
      if (mat || vec4 || vec3) u.value.assign(size_t(size) * (mat ? 16 : 4), 0.0f);
      for (int e = 0; e < size; ++e) { GLint loc = GLR(glGetUniformLocation)(id, size > 1 ? (base + "[" + std::to_string(e) + "]").c_str() : name); if (loc >= 0) p.locations[loc] = { index, e }; }
    }
    if (mat || (vec4 && size == 4 && has(u.name, { "mtx4x4", "Matrix", "matrix" }))) { p.mat4s.push_back(index); Role r = roleOf(u.name); if (p.about.size() < 800) p.about += "; mat4 " + u.name + (u.block >= 0 ? " (block)" : ""); if (r != kNone && p.role[r] < 0) p.role[r] = index; }
    if ((vec4 || vec3) && size == 1 && p.tint < 0 && (s == "color" || s == "ucolor" || has(s, { "basecolor", "diffusecolor", "maincolor", "albedocolor", "tint" }))) p.tint = index;
    if (u.type == GL_SAMPLER_2D) {
      p.samplers.push_back(index); GLint unit = 0, loc = GLR(glGetUniformLocation)(id, name); if (loc >= 0) GLR(glGetUniformiv)(id, loc, &unit); p.units[index] = unit;
      int score = has(s, { "maintex", "basemap", "basetex", "albedo", "diffuse", "basecolor", "colormap" }) ? 3 : has(s, { "tex", "map", "sampler" }) ? 1 : 0;
      if (has(s, { "light", "shadow", "normal", "bump", "lut", "spec", "env", "noise", "mask", "detail", "depth", "occlusion", "metal", "rough", "emiss", "ramp" })) score = -2;
      for (size_t o = 0; o < g_config.albedoSamplers.size(); ++o) if (g_config.albedoSamplers[o] == base) score = 100 - int(o);
      if (score > bestSampler) { bestSampler = score; p.sampler = index; }
    }
    p.uniforms.push_back(std::move(u));
  }
  if (bestSampler < 0) p.sampler = -1;
  if (p.sampler >= 0) p.about += "; texture " + p.uniforms[p.sampler].name;
  if (p.sampler >= 0) { std::string want = p.uniforms[p.sampler].name.substr(0, p.uniforms[p.sampler].name.find('[')) + "_ST"; for (size_t i = 0; i < p.uniforms.size(); ++i) if (p.uniforms[i].type == GL_FLOAT_VEC4 && p.uniforms[i].name.substr(0, p.uniforms[i].name.find('[')) == want) p.st = int(i); }
  if (g_config.logDraws) {
    static const char* const roles[] = { "world", "view", "projection", "modelView", "viewProjection", "mvp" }; std::string found;
    for (int r = 0; r < kRoles; ++r) if (p.role[r] >= 0) found += std::string(" ") + roles[r] + "=" + p.uniforms[p.role[r]].name;
    if (found.empty()) { found = " none by name; mat4:"; for (int m : p.mat4s) found += " " + p.uniforms[m].name; }
    logf("program %u: albedo=%s%s%s, matrices%s", id, p.sampler >= 0 ? p.uniforms[p.sampler].name.c_str() : "none", p.skinned ? ", skinned" : "", p.cutout ? ", cutout" : "", found.c_str());
  }
}

const float* readFloats(const Program& p, int index, int floats, float* out) {
  const Uniform& u = p.uniforms[index];
  if (u.block < 0) { if (int(u.value.size()) < floats) return nullptr; std::memcpy(out, u.value.data(), size_t(floats) * 4); return out; }
  const Context& c = *t_ctx; auto b = c.uniformBuffers.find(size_t(u.block) < p.blockBinding.size() ? p.blockBinding[u.block] : 0); if (b == c.uniformBuffers.end()) return nullptr;
  auto obj = buffers().find(GLuint(b->second[0])); if (obj == buffers().end()) return nullptr;
  const auto& data = obj->second.data; size_t at = size_t(b->second[1]) + size_t(u.offset), stride = floats == 16 ? size_t(std::max(u.stride, 16)) : 16;
  for (int row = 0; row * 4 < floats; ++row) { size_t bytes = size_t(std::min(4, floats - row * 4)) * 4; if (at + row * stride + bytes > data.size()) return nullptr; std::memcpy(out + row * 4, data.data() + at + row * stride, bytes); }
  if (floats == 16 && u.rowMajor) for (int i = 0; i < 4; ++i) for (int j = 0; j < i; ++j) std::swap(out[i * 4 + j], out[j * 4 + i]);
  return out;
}

// Fills the record's matrices. Returns false when the draw is not a perspective 3D draw.
bool readMatrices(const Program& p, Record& r) {
  float m[kRoles][16]; bool got[kRoles];
  for (int i = 0; i < kRoles; ++i) got[i] = p.role[i] >= 0 && readFloats(p, p.role[i], 16, m[i]);
  if (!std::any_of(got, got + kRoles, [](bool b) { return b; })) // no known names: judge by the values
    for (int index : p.mat4s) { float v[16]; if (!readFloats(p, index, 16, v)) continue; Role role = isProjection(v) ? kProj : isPerspective(v) ? kMvp : isAffine(v) && std::fabs(v[15] - 1) < 1e-4f ? kModelView : kNone; if (role != kNone && !got[role]) { got[role] = true; std::memcpy(m[role], v, 64); } }
  if (got[kViewProj]) { std::memcpy(r.viewProj, m[kViewProj], 64); r.hasViewProj = true; }
  if (got[kView] && got[kProj]) { std::memcpy(r.view, m[kView], 64); std::memcpy(r.proj, m[kProj], 64); r.hasViewAndProj = true; if (!r.hasViewProj) { mul(r.view, r.proj, r.viewProj); r.hasViewProj = true; } }
  if (got[kWorld]) { std::memcpy(r.world, m[kWorld], 64); r.hasWorld = true; }
  if (got[kModelView]) { std::memcpy(r.modelView, m[kModelView], 64); if (got[kProj]) { std::memcpy(r.proj, m[kProj], 64); r.hasModelView = true; } }
  if (got[kMvp]) std::memcpy(r.clip, m[kMvp], 64);
  else if (r.hasModelView) mul(r.modelView, r.proj, r.clip);
  else if (r.hasViewProj) { if (r.hasWorld) mul(r.world, r.viewProj, r.clip); else { std::memcpy(r.clip, r.viewProj, 64); static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; std::memcpy(r.world, I, 64); r.hasWorld = true; } }
  else return false;
  if (r.hasViewProj && !isPerspective(r.viewProj)) return false;
  return isPerspective(r.clip);
}

// ---------------------------------------------------------------- geometry

size_t typeSize(GLenum t) { switch (t) { case GL_BYTE: case GL_UNSIGNED_BYTE: return 1; case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: return 2; default: return 4; } }
size_t attribBytes(const Attrib& a) { return a.type == GL_INT_2_10_10_10_REV || a.type == GL_UNSIGNED_INT_2_10_10_10_REV ? 4 : typeSize(a.type) * size_t(a.size); }
float halfToFloat(uint16_t h) {
  uint32_t s = uint32_t(h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 1023; if (e == 0) { float f = float(m) * (1.0f / 16777216.0f); return s ? -f : f; }
  uint32_t v = s | (e == 31 ? 0x7f800000u | m << 13 : (e + 112) << 23 | m << 13); float f; std::memcpy(&f, &v, 4); return f;
}
void decode(const Attrib& a, const uint8_t* p, float out[4]) {
  out[0] = out[1] = out[2] = 0; out[3] = 1;
  if (a.type == GL_INT_2_10_10_10_REV || a.type == GL_UNSIGNED_INT_2_10_10_10_REV) {
    uint32_t v; std::memcpy(&v, p, 4); bool sg = a.type == GL_INT_2_10_10_10_REV;
    for (int i = 0; i < 4; ++i) { int bits = i < 3 ? 10 : 2; int32_t x = int32_t((v >> (10 * i)) & ((1u << bits) - 1)); if (sg && (x >> (bits - 1))) x -= 1 << bits; out[i] = a.norm ? std::max(float(x) / float((1 << (bits - (sg ? 1 : 0))) - 1), -1.0f) : float(x); }
    return;
  }
  for (int i = 0; i < a.size && i < 4; ++i) switch (a.type) {
    case GL_FLOAT: std::memcpy(&out[i], p + i * 4, 4); break;
    case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: { uint16_t h; std::memcpy(&h, p + i * 2, 2); out[i] = halfToFloat(h); break; }
    case GL_BYTE: { auto v = int8_t(p[i]); out[i] = a.norm ? std::max(v / 127.0f, -1.0f) : v; break; }
    case GL_UNSIGNED_BYTE: out[i] = a.norm ? p[i] / 255.0f : p[i]; break;
    case GL_SHORT: { int16_t v; std::memcpy(&v, p + i * 2, 2); out[i] = a.norm ? std::max(v / 32767.0f, -1.0f) : v; break; }
    case GL_UNSIGNED_SHORT: { uint16_t v; std::memcpy(&v, p + i * 2, 2); out[i] = a.norm ? v / 65535.0f : v; break; }
    case GL_FIXED: { int32_t v; std::memcpy(&v, p + i * 4, 4); out[i] = float(v) / 65536.0f; break; }
    default: break;
  }
}

struct DrawCall { GLenum mode; GLsizei count; GLint first; GLenum indexType; const void* indices; GLint baseVertex; GLsizei instances; };

bool readIndices(const DrawCall& d, const Vao& vao, std::vector<uint32_t>& out) {
  std::vector<uint32_t> raw(size_t(d.count));
  if (d.indexType == 0) for (GLsizei i = 0; i < d.count; ++i) raw[size_t(i)] = uint32_t(d.first + i);
  else {
    const size_t size = typeSize(d.indexType); const uint8_t* src = static_cast<const uint8_t*>(d.indices);
    if (vao.elements) { auto b = buffers().find(vao.elements); size_t at = reinterpret_cast<size_t>(d.indices); if (b == buffers().end() || at + size * size_t(d.count) > b->second.data.size()) return false; src = b->second.data.data() + at; }
    if (!src) return false;
    for (size_t i = 0; i < raw.size(); ++i) { uint32_t v = 0; std::memcpy(&v, src + i * size, size); raw[i] = v; }
  }
  const uint32_t restart = d.indexType == GL_UNSIGNED_BYTE ? 0xff : d.indexType == GL_UNSIGNED_SHORT ? 0xffff : 0xffffffffu;
  if (d.mode == GL_TRIANGLES) out = std::move(raw);
  else for (size_t start = 0, i = 0; i <= raw.size(); ++i) {
    if (i < raw.size() && !(d.indexType && raw[i] == restart)) continue;
    for (size_t k = start; k + 2 < i; ++k) { uint32_t a = d.mode == GL_TRIANGLE_FAN ? raw[start] : raw[k], b = raw[k + 1], c = raw[k + 2]; if (d.mode == GL_TRIANGLE_STRIP && ((k - start) & 1)) std::swap(a, b); if (a != b && b != c && a != c) { out.push_back(a); out.push_back(b); out.push_back(c); } }
    start = i + 1;
  }
  out.resize(out.size() / 3 * 3);
  if (d.baseVertex) for (uint32_t& v : out) v = uint32_t(int64_t(v) + d.baseVertex);
  return !out.empty();
}

// Turns the draw into Remix vertices with compact indices. False when its data is not on the CPU side.
bool readGeometry(const Context& c, const Program& p, const DrawCall& d, bool flip, std::vector<remixapi_HardcodedVertex>& vertices, std::vector<uint32_t>& indices, uint32_t& lowest) {
  const Vao& vao = c.vaos.at(c.vao);
  if (!readIndices(d, vao, indices)) return false;
  auto [lo, hi] = std::minmax_element(indices.begin(), indices.end()); lowest = *lo; const size_t count = size_t(*hi) - lowest + 1;
  if (count > 4000000) return false;
  struct Source { const uint8_t* data; size_t stride; const Attrib* a; } src[4]; const int locs[4] = { p.position, p.normal, p.texcoord, g_config.vertexColors ? p.color : -1 };
  for (int k = 0; k < 4; ++k) {
    src[k] = { nullptr, 0, nullptr }; if (locs[k] < 0) continue;
    const Attrib& a = vao.a[locs[k]];
    if (!a.on || a.divisor) { if (k == 0) return false; continue; }
    const size_t bytes = attribBytes(a), stride = a.stride ? size_t(a.stride) : bytes; const uint8_t* base = static_cast<const uint8_t*>(a.ptr);
    if (a.buffer) { auto b = buffers().find(a.buffer); size_t at = reinterpret_cast<size_t>(a.ptr); if (b == buffers().end() || at + stride * *hi + bytes > b->second.data.size()) { if (k == 0) return false; continue; } base = b->second.data.data() + at; }
    if (!base) { if (k == 0) return false; continue; }
    src[k] = { base, stride, &a };
  }
  vertices.assign(count, {});
  for (size_t i = 0; i < count; ++i) {
    auto& v = vertices[i]; float f[4]; const size_t at = lowest + i;
    decode(*src[0].a, src[0].data + at * src[0].stride, f); std::memcpy(v.position, f, 12); if (src[0].a->size == 4 && f[3] != 0 && f[3] != 1) for (float& x : v.position) x /= f[3];
    if (src[1].data) { decode(*src[1].a, src[1].data + at * src[1].stride, f); std::memcpy(v.normal, f, 12); }
    if (src[2].data) { decode(*src[2].a, src[2].data + at * src[2].stride, f); std::memcpy(v.texcoord, f, 8); }
    v.color = 0xffffffff;
    if (src[3].data) { decode(*src[3].a, src[3].data + at * src[3].stride, f); auto b = [](float x) { return uint32_t(std::lround(std::clamp(x, 0.0f, 1.0f) * 255)); }; v.color = b(f[3]) << 24 | b(f[0]) << 16 | b(f[1]) << 8 | b(f[2]); }
  }
  for (uint32_t& i : indices) i -= lowest;
  if (flip) for (size_t i = 0; i < indices.size(); i += 3) std::swap(indices[i + 1], indices[i + 2]);
  return true;
}

remixapi_MeshHandle createMesh(uint64_t hash, const std::vector<remixapi_HardcodedVertex>& v, const std::vector<uint32_t>& i) {
  remixapi_MeshInfoSurfaceTriangles s{}; s.vertices_values = v.data(); s.vertices_count = v.size(); s.indices_values = i.data(); s.indices_count = i.size();
  remixapi_MeshInfo m{}; m.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO; m.hash = hash; m.surfaces_values = &s; m.surfaces_count = 1; remixapi_MeshHandle h = nullptr;
  return g_remix.CreateMesh(&m, &h) == REMIXAPI_ERROR_CODE_SUCCESS ? h : nullptr;
}

// A skinned shader poses its vertices on the GPU. Running it once more as points with transform feedback returns the pose.
bool captureSkinned(Context& c, uint32_t first, uint32_t count, GLuint& buffer) {
  GLboolean active = GL_FALSE; GLR(glGetBooleanv)(GL_TRANSFORM_FEEDBACK_ACTIVE, &active);
  if (active || int(count) > g_config.skinnedVertexLimit) return false;
  if (c.captureUsed == c.captureBuffers.size()) { GLuint b = 0; GLR(glGenBuffers)(1, &b); c.captureBuffers.emplace_back(b, 0); }
  auto& slot = c.captureBuffers[c.captureUsed++]; buffer = slot.first;
  GLint object = 0, generic = 0, indexed = 0; GLR(glGetIntegerv)(GL_TRANSFORM_FEEDBACK_BINDING, &object); GLR(glBindTransformFeedback)(GL_TRANSFORM_FEEDBACK, 0);
  GLR(glGetIntegerv)(GL_TRANSFORM_FEEDBACK_BUFFER_BINDING, &generic); GLR(glGetIntegeri_v)(GL_TRANSFORM_FEEDBACK_BUFFER_BINDING, 0, &indexed);
  const GLboolean discarding = GLR(glIsEnabled)(GL_RASTERIZER_DISCARD);
  next_glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
  if (slot.second < GLsizeiptr(count) * 16) { slot.second = GLsizeiptr(count) * 16; next_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, slot.second, nullptr, GL_STREAM_READ); }
  next_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
  next_glEnable(GL_RASTERIZER_DISCARD); GLR(glBeginTransformFeedback)(GL_POINTS); next_glDrawArrays(GL_POINTS, GLint(first), GLsizei(count)); GLR(glEndTransformFeedback)();
  if (!discarding) next_glDisable(GL_RASTERIZER_DISCARD);
  next_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, GLuint(indexed)); next_glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, GLuint(generic)); GLR(glBindTransformFeedback)(GL_TRANSFORM_FEEDBACK, GLuint(object));
  return true;
}

// ---------------------------------------------------------------- our own GL work

const char* const kQuadVs = "attribute vec2 p; varying highp vec2 uv; void main() { uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }";
const char* const kOverlayFs = "precision mediump float; varying highp vec2 uv; uniform sampler2D t; void main() { gl_FragColor = vec4(texture2D(t, vec2(uv.x, 1.0 - uv.y)).rgb, 1.0); }";
const char* const kCopyFs = "precision highp float; varying highp vec2 uv; uniform sampler2D t; uniform float srgb; void main() { vec4 c = texture2D(t, uv);"
  " if (srgb > 0.5) c.rgb = mix(c.rgb * 12.92, 1.055 * pow(max(c.rgb, vec3(0.0031308)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c.rgb)); gl_FragColor = c; }";

GLuint buildProgram(const char* fs, const char* vs = kQuadVs) {
  GLuint p = GLR(glCreateProgram)();
  for (auto [type, src] : { std::pair{ GLenum(GL_VERTEX_SHADER), vs }, { GLenum(GL_FRAGMENT_SHADER), fs } }) { GLuint s = GLR(glCreateShader)(type); next_glShaderSource(s, 1, &src, nullptr); GLR(glCompileShader)(s); next_glAttachShader(p, s); GLR(glDeleteShader)(s); }
  GLR(glBindAttribLocation)(p, 0, "p"); GLR(glBindAttribLocation)(p, 1, "t"); GLR(glBindAttribLocation)(p, 2, "c"); next_glLinkProgram(p);
  GLint ok = 0; GLR(glGetProgramiv)(p, GL_LINK_STATUS, &ok); if (!ok) { char log[512] = {}; GLR(glGetProgramInfoLog)(p, sizeof(log), nullptr, log); logf("overlay shader: %s", log); }
  next_glUseProgram(p); next_glUniform1i(GLR(glGetUniformLocation)(p, "t"), 0);
  return p;
}

// Saves everything our quads touch, and puts it back.
struct StateGuard {
  Context& c; bool es3; GLint fboDraw = 0, fboRead = 0, viewport[4], sampler = 0, packBuffer = 0, unpackBuffer = 0, pack[2] = {}, unpack[5] = {}, texture = 0; GLboolean mask[4], depthMask;
  GLboolean on[6]; static constexpr GLenum caps[6] = { GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_DITHER };
  static constexpr GLenum unpackNames[5] = { GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_IMAGE_HEIGHT };
  explicit StateGuard(Context& context) : c(context), es3(context.version >= 3) {
    auto get = GLR(glGetIntegerv); get(es3 ? GL_DRAW_FRAMEBUFFER_BINDING : GL_FRAMEBUFFER_BINDING, &fboDraw); if (es3) get(GL_READ_FRAMEBUFFER_BINDING, &fboRead);
    get(GL_VIEWPORT, viewport); GLR(glGetBooleanv)(GL_COLOR_WRITEMASK, mask); GLR(glGetBooleanv)(GL_DEPTH_WRITEMASK, &depthMask);
    for (int i = 0; i < 6; ++i) { on[i] = GLR(glIsEnabled)(caps[i]); next_glDisable(caps[i]); }
    next_glColorMask(1, 1, 1, 1); next_glDepthMask(0);
    get(GL_PACK_ALIGNMENT, &pack[0]); GLR(glPixelStorei)(GL_PACK_ALIGNMENT, 4);
    for (int i = 0; i < (es3 ? 5 : 1); ++i) { get(unpackNames[i], &unpack[i]); GLR(glPixelStorei)(unpackNames[i], i ? 0 : 4); }
    if (es3) { get(GL_PACK_ROW_LENGTH, &pack[1]); GLR(glPixelStorei)(GL_PACK_ROW_LENGTH, 0); get(GL_PIXEL_PACK_BUFFER_BINDING, &packBuffer); get(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer); next_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); next_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); next_glBindVertexArray(0); }
    next_glActiveTexture(GL_TEXTURE0); get(GL_TEXTURE_BINDING_2D, &texture); if (es3) { get(GL_SAMPLER_BINDING, &sampler); GLR(glBindSampler)(0, 0); }
    next_glBindBuffer(GL_ARRAY_BUFFER, 0);
    next_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    if (next_glVertexAttribDivisor) for (GLuint i = 0; i < 3; ++i) if (c.vaos[0].a[i].divisor) next_glVertexAttribDivisor(i, 0);
    for (GLuint i = 1; i < kAttribs; ++i) if (c.vaos[0].a[i].on) next_glDisableVertexAttribArray(i);
  }
  void quad() const { static const float v[] = { -1, -1, 3, -1, -1, 3 }; next_glEnableVertexAttribArray(0); next_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, v); next_glDrawArrays(GL_TRIANGLES, 0, 3); }
  ~StateGuard() {
    const Vao& base = c.vaos[0];
    for (GLuint i = 0; i < kAttribs; ++i) {
      const Attrib& a = base.a[i];
      if (i < 3) { next_glBindBuffer(GL_ARRAY_BUFFER, a.buffer); next_glVertexAttribPointer(i, a.size, a.type, a.norm, a.stride, a.ptr); if (a.divisor && next_glVertexAttribDivisor) next_glVertexAttribDivisor(i, a.divisor); }
      if (a.on) next_glEnableVertexAttribArray(i); else if (i < 3) next_glDisableVertexAttribArray(i);
    }
    next_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, base.elements);
    if (es3) { next_glBindVertexArray(c.vao); next_glBindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(packBuffer)); next_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(unpackBuffer)); GLR(glPixelStorei)(GL_PACK_ROW_LENGTH, pack[1]); GLR(glBindSampler)(0, GLuint(sampler)); }
    next_glBindBuffer(GL_ARRAY_BUFFER, c.bound[GL_ARRAY_BUFFER]);
    GLR(glPixelStorei)(GL_PACK_ALIGNMENT, pack[0]); for (int i = 0; i < (es3 ? 5 : 1); ++i) GLR(glPixelStorei)(unpackNames[i], unpack[i]);
    next_glBindTexture(GL_TEXTURE_2D, GLuint(texture)); next_glActiveTexture(GL_TEXTURE0 + c.unit); next_glUseProgram(c.program);
    if (es3) { next_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(fboDraw)); next_glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(fboRead)); } else next_glBindFramebuffer(GL_FRAMEBUFFER, GLuint(fboDraw));
    for (int i = 0; i < 6; ++i) if (on[i]) next_glEnable(caps[i]);
    next_glColorMask(mask[0], mask[1], mask[2], mask[3]); next_glDepthMask(depthMask); next_glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
  }
};
constexpr GLenum StateGuard::caps[6]; constexpr GLenum StateGuard::unpackNames[5];

bool isSrgb(GLenum f) { return f == GL_SRGB8 || f == GL_SRGB8_ALPHA8 || f == GL_SRGB_EXT || f == GL_SRGB_ALPHA_EXT || f == GL_COMPRESSED_SRGB8_ETC2 || f == GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2 || f == GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC || (f >= GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR && f <= GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x12_KHR); }

// Lets the driver decode the texture (ASTC, ETC2 and all others) by drawing it, reads it back once and hands it to Remix.
void sendTexture(Context& c, const StateGuard& guard, TextureObj& t, GLuint id) {
  const int limit = g_config.textureSize; float scale = std::min(1.0f, float(limit) / float(std::max(t.width, t.height)));
  const int w = std::max(1, int(std::lround(float(t.width) * scale))), h = std::max(1, int(std::lround(float(t.height) * scale)));
  if (!c.copyProgram) { c.copyProgram = buildProgram(kCopyFs); c.copySrgb = GLR(glGetUniformLocation)(c.copyProgram, "srgb"); GLR(glGenFramebuffers)(1, &c.copyFbo); GLR(glGenTextures)(1, &c.copyTexture); }
  next_glBindTexture(GL_TEXTURE_2D, c.copyTexture);
  if (c.copySize != limit) { next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, limit, limit, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr); GLR(glTexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); c.copySize = limit; }
  next_glBindFramebuffer(GL_FRAMEBUFFER, c.copyFbo); next_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c.copyTexture, 0);
  if (GLR(glCheckFramebufferStatus)(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { t.failed = true; return; }
  next_glBindTexture(GL_TEXTURE_2D, id); next_glUseProgram(c.copyProgram); GLR(glUniform1f)(c.copySrgb, isSrgb(t.internal) ? 1.0f : 0.0f);
  next_glViewport(0, 0, w, h); guard.quad();
  std::vector<uint8_t> pixels(size_t(w) * size_t(h) * 4); GLR(glReadPixels)(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  remixapi_TextureInfo info{}; info.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO; info.hash = t.hash; info.width = uint32_t(w); info.height = uint32_t(h); info.depth = info.mipLevels = 1; info.format = REMIXAPI_FORMAT_R8G8B8A8_UNORM; info.data = pixels.data(); info.dataSize = pixels.size();
  remixapi_TextureHandle handle = nullptr;
  if (g_remix.CreateTexture(&info, &handle) != REMIXAPI_ERROR_CODE_SUCCESS) { t.failed = true; return; }
  g_remixTextures[t.hash] = { handle, g_frame }; t.sent = t.hash;
  if (g_config.logDraws) logf("texture 0x%016llX %ux%u format 0x%X", static_cast<unsigned long long>(t.hash), t.width, t.height, t.internal);
  if (g_config.dumpTextures) {
    std::string dir = g_config.folder + "remix_textures"; mkdir(dir.c_str(), 0755); char name[40]; std::snprintf(name, sizeof(name), "/%016llX.tga", static_cast<unsigned long long>(t.hash));
    if (FILE* f = std::fopen((dir + name).c_str(), "wb")) { uint8_t head[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, uint8_t(w), uint8_t(w >> 8), uint8_t(h), uint8_t(h >> 8), 32, 0x28 }; for (size_t i = 0; i < pixels.size(); i += 4) std::swap(pixels[i], pixels[i + 2]); std::fwrite(head, 1, 18, f); std::fwrite(pixels.data(), 1, pixels.size(), f); std::fclose(f); }
  }
}

// ---------------------------------------------------------------- the frame

remixapi_MaterialHandle materialFor(const Record& r, uint64_t texture) {
  float key[8]; for (int i = 0; i < 4; ++i) { key[i] = std::round(r.tint[i] * 255) / 255; key[4 + i] = std::round(r.st[i] * 4096) / 4096; }
  const uint8_t sampling[3] = { r.sampling.nearest, r.sampling.clampU, r.sampling.clampV };
  uint64_t hash = hashBytes(key, sizeof(key), hashBytes(sampling, sizeof(sampling), hashValue(texture, 0x6d61746cull))); auto& slot = g_materials[hash]; slot.second = g_frame;
  if (slot.first) return slot.first;
  wchar_t path[24]; std::swprintf(path, 24, L"0x%016llX", static_cast<unsigned long long>(texture));
  remixapi_MaterialInfoTextureTransformEXT uv{}; uv.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT; uv.textureScale_hasvalue = 1; uv.textureScale_value = { key[4], key[5] }; uv.textureOffset = { key[6], key[7] };
  remixapi_MaterialInfoOpaqueAlbedoTintEXT tint{}; tint.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT; tint.pNext = &uv; tint.albedoTint = { key[0], key[1], key[2] };
  remixapi_MaterialInfoOpaqueEXT o{}; o.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT; o.pNext = &tint; o.opacityConstant = key[3]; o.roughnessConstant = 0.7f; o.alphaTestType = 7; o.useDrawCallAlphaState = 1;
  auto linear = [](float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }; o.albedoConstant = { linear(key[0]), linear(key[1]), linear(key[2]) };
  remixapi_MaterialInfo m{}; m.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO; m.pNext = &o; m.hash = hash; m.albedoTexture = texture ? path : nullptr; m.filterMode = !r.sampling.nearest; m.wrapModeU = !r.sampling.clampU; m.wrapModeV = !r.sampling.clampV;
  // Additive draws glow. Their texture is the light, so the runtime reads it as the emission.
  g_remix.CreateMaterial(&m, &slot.first);
  return slot.first;
}

uint32_t vkBlendFactor(GLenum f) {
  switch (f) { case GL_ZERO: return 0; case GL_ONE: return 1; case GL_SRC_COLOR: return 2; case GL_ONE_MINUS_SRC_COLOR: return 3; case GL_DST_COLOR: return 4; case GL_ONE_MINUS_DST_COLOR: return 5; case GL_SRC_ALPHA: return 6; case GL_ONE_MINUS_SRC_ALPHA: return 7; case GL_DST_ALPHA: return 8; case GL_ONE_MINUS_DST_ALPHA: return 9; default: return 1; }
}

// clip * inverse = the transform left once the camera is taken out. False when the draw used another projection.
bool withoutCamera(const float* clip, const double* inverse, float* out) {
  double m[16], size = 0;
  for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { m[i * 4 + j] = 0; for (int k = 0; k < 4; ++k) m[i * 4 + j] += double(clip[i * 4 + k]) * inverse[k * 4 + j]; }
  if (!(std::fabs(m[15]) > 1e-12)) return false;
  for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) size = std::max(size, std::fabs(m[i * 4 + j] / m[15]));
  for (int i = 0; i < 16; ++i) out[i] = float(m[i] / m[15]);
  return std::fabs(out[3]) + std::fabs(out[7]) + std::fabs(out[11]) <= 1e-3 * std::max(size, 1e-6);
}

float g_lastProj[16]; bool g_haveLastProj = false; uint64_t g_anchor = 0;

// The camera that most triangles were drawn with. Shadow and reflection passes lose the vote.
bool pickCamera(float* view, float* proj, float* viewProj, bool& cut) {
  struct Vote { float m[16]; const Record* record; uint64_t triangles; }; std::vector<Vote> votes;
  auto vote = [&](const float* m, const Record& r) { auto it = std::find_if(votes.begin(), votes.end(), [&](const Vote& v) { return nearlyEqual(v.m, m); }); if (it != votes.end()) { it->triangles += r.triangles; return; } votes.push_back({ {}, &r, uint64_t(r.triangles) + 1 }); std::memcpy(votes.back().m, m, 64); };
  auto winner = [&] { return std::max_element(votes.begin(), votes.end(), [](const Vote& a, const Vote& b) { return a.triangles < b.triangles; }); };
  cut = false;
  for (const Record& r : g_records) if (r.hasViewProj) vote(r.viewProj, r);
  if (!votes.empty()) {
    const Record& best = *winner()->record; std::memcpy(viewProj, best.viewProj, 64);
    if (best.hasViewAndProj && isAffine(best.view) && isProjection(best.proj)) { std::memcpy(view, best.view, 64); std::memcpy(proj, best.proj, 64); return true; }
    return decompose(viewProj, view, proj);
  }
  // The game only tells where each object is relative to the camera. First the projection, then a world frame.
  for (const Record& r : g_records) {
    if (r.hasModelView) { if (isProjection(r.proj)) vote(r.proj, r); continue; }
    float mv[16], p[16]; if (decompose(r.clip, mv, p) && isRigid(mv)) vote(p, r);
  }
  if (!votes.empty()) { std::memcpy(g_lastProj, winner()->m, 64); g_haveLastProj = true; }
  double inverse[16]; if (!g_haveLastProj || !invert(g_lastProj, inverse)) return false;
  std::memcpy(proj, g_lastProj, 64);
  // The largest unstretched object, most likely the level, stands still: its frame is the world, so the sun and sky do not turn with the camera.
  float best = 0, now = 0; uint64_t bestKey = 0; float bestView[16], anchorView[16]; bool found = false;
  for (const Record& r : g_records) {
    auto it = g_meshes.find(r.mesh); float mv[16], k; if (r.capture >= 0 || r.sky || it == g_meshes.end() || !withoutCamera(r.clip, inverse, mv) || !isRigid(mv, &k)) continue;
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) mv[i * 4 + j] /= k;
    const float size = it->second.radius * k;
    if (size > best) { best = size; bestKey = r.mesh; std::memcpy(bestView, mv, 64); }
    if (r.mesh == g_anchor && !found) { found = true; now = size; std::memcpy(anchorView, mv, 64); }
  }
  if (found && now * 4 >= best) std::memcpy(view, anchorView, 64);
  else if (bestKey) { std::memcpy(view, bestView, 64); cut = g_anchor != 0; g_anchor = bestKey; }
  else { std::memset(view, 0, 64); view[0] = view[5] = view[10] = view[15] = 1; }
  mul(view, proj, viewProj);
  return true;
}

// Puts an object that was drawn with another projection where it belongs in front of the scene's camera.
bool handTransform(const Record& r, const float* viewProj, const float* view, const float* proj, float* world) {
  if (r.hasViewProj && nearlyEqual(viewProj, r.viewProj)) return false;
  float toCamera[16], projection[16]; double back[16];
  if (r.hasModelView) { std::memcpy(toCamera, r.modelView, 64); std::memcpy(projection, r.proj, 64); } else if (!decompose(r.clip, toCamera, projection) || !isRigid(toCamera)) return false;
  if (!invert(view, back) || proj[0] == 0 || proj[5] == 0) return false;
  for (int i = 0; i < 4; ++i) { toCamera[i * 4] *= projection[0] / proj[0]; toCamera[i * 4 + 1] *= projection[5] / proj[5]; } // as large on the screen as the game draws it
  for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { double s = 0; for (int k = 0; k < 4; ++k) s += double(toCamera[i * 4 + k]) * back[k * 4 + j]; world[i * 4 + j] = float(s); }
  return true;
}

void submitScene(Context& c) {
  float view[16], proj[16], viewProj[16]; double inverse[16]; bool cut;
  g_tracedNow = 0;
  auto became = [](const Record& r, Outcome o) { if (auto p = programs().find(r.program); p != programs().end()) p->second.outcomes[o] += r.triangles; };
  if (!pickCamera(view, proj, viewProj, cut) || !invert(viewProj, inverse)) { for (const Record& r : g_records) became(r, kNoCamera); g_stats.unresolved += uint32_t(g_records.size()); return; }
  remixapi_CameraInfo cam{}; cam.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO; cam.type = REMIXAPI_CAMERA_TYPE_WORLD; std::memcpy(cam.view, view, 64); std::memcpy(cam.projection, proj, 64);
  remixapi_CameraInfoFrameEventsEXT events{}; events.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT; events.flags = REMIXAPI_CAMERA_FRAME_EVENT_HISTORY_INVALID; if (cut || g_cutNext) cam.pNext = &events; g_cutNext = false;
  if (g_remix.SetupCamera(&cam) != REMIXAPI_ERROR_CODE_SUCCESS) return;

  std::unordered_set<uint64_t> seen; std::vector<remixapi_MeshHandle> temporary; GLint copyRead = 0;
  if (!g_captures.empty()) GLR(glGetIntegerv)(GL_COPY_READ_BUFFER_BINDING, &copyRead);
  for (Record& r : g_records) {
    float world[16]; remixapi_MeshHandle mesh = nullptr; const bool sameCamera = r.hasViewProj && nearlyEqual(viewProj, r.viewProj);
    const bool hand = r.front && r.capture < 0 && handTransform(r, viewProj, view, proj, world); // drawn over the scene, often with a field of view of its own
    if (!hand && r.hasViewProj && !sameCamera) { ++g_stats.otherCamera; became(r, kOtherCamera); continue; }
    if (r.capture >= 0) {
      Capture& cap = g_captures[size_t(r.capture)]; next_glBindBuffer(GL_COPY_READ_BUFFER, cap.buffer);
      auto* p = static_cast<const float*>(next_glMapBufferRange(GL_COPY_READ_BUFFER, 0, GLsizeiptr(cap.count) * 16, GL_MAP_READ_BIT)); if (!p) continue;
      for (uint32_t i = 0; i < cap.count; ++i) { // clip space back to the world
        double q[4]; for (int k = 0; k < 4; ++k) q[k] = p[i * 4] * inverse[k] + p[i * 4 + 1] * inverse[4 + k] + p[i * 4 + 2] * inverse[8 + k] + p[i * 4 + 3] * inverse[12 + k];
        auto& v = cap.vertices[i]; for (int k = 0; k < 3; ++k) v.position[k] = std::fabs(q[3]) > 1e-12 ? float(q[k] / q[3]) : 0; v.normal[0] = v.normal[1] = v.normal[2] = 0;
      }
      next_glUnmapBuffer(GL_COPY_READ_BUFFER);
      std::vector<float> sums(cap.vertices.size() * 3, 0.0f); // the posed normals never leave the shader, so make smooth ones
      for (size_t i = 0; i < cap.indices.size(); i += 3) { const float *a = cap.vertices[cap.indices[i]].position, *b = cap.vertices[cap.indices[i + 1]].position, *d = cap.vertices[cap.indices[i + 2]].position; float e[3], f[3]; for (int k = 0; k < 3; ++k) { e[k] = b[k] - a[k]; f[k] = d[k] - a[k]; } float n[3] = { e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0] }; for (int j = 0; j < 3; ++j) for (int k = 0; k < 3; ++k) sums[cap.indices[i + size_t(j)] * 3 + size_t(k)] += n[k]; }
      for (size_t i = 0; i < cap.vertices.size(); ++i) std::memcpy(cap.vertices[i].normal, &sums[i * 3], 12);
      mesh = createMesh(hashValue(g_frame, hashValue(r.capture, 0x736b696eull)), cap.vertices, cap.indices); if (mesh) temporary.push_back(mesh);
      static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; std::memcpy(world, I, 64);
    } else {
      auto it = g_meshes.find(r.mesh); if (it == g_meshes.end()) continue; mesh = it->second.handle;
      if (hand) {}
      else if (sameCamera && r.hasWorld) std::memcpy(world, r.world, 64);
      else if (!withoutCamera(r.clip, inverse, world)) { ++g_stats.otherCamera; became(r, kOtherCamera); continue; }
    }
    if (!mesh) continue;
    if (r.capture < 0) { float q[12]; for (int i = 0; i < 12; ++i) q[i] = std::round(world[i / 3 * 4 + i % 3] * 1024); if (!seen.insert(hashBytes(q, sizeof(q), r.mesh)).second) continue; } // depth prepass or second pass
    uint64_t texture = 0;
    if (r.texture) if (auto t = allTextures().find(r.texture); t != allTextures().end() && !t->second.failed) { texture = t->second.hash; auto s = g_remixTextures.find(texture); if (s != g_remixTextures.end()) s->second.second = g_frame; else if (t->second.is2D && texture) g_wanted.insert(r.texture); }
    if (r.sky && !texture) continue;                                  // cube-mapped sky: the runtime's own sky stands in
    remixapi_InstanceInfoMaterialOverrideEXT material{}; material.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT; material.material = materialFor(r, texture);
    remixapi_InstanceInfoBlendEXT blend{}; blend.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT; blend.pNext = &material; blend.alphaTestEnabled = r.cutout && !r.blend; blend.alphaTestReferenceValue = 128; blend.alphaTestCompareOp = 6;
    blend.alphaBlendEnabled = r.blend; blend.srcColorBlendFactor = vkBlendFactor(r.src); blend.dstColorBlendFactor = vkBlendFactor(r.dst);
    remixapi_InstanceInfo inst{}; inst.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO; inst.pNext = &blend; inst.mesh = mesh; inst.doubleSided = r.doubleSided; inst.categoryFlags = r.sky ? REMIXAPI_INSTANCE_CATEGORY_BIT_SKY : 0;
    for (int row = 0; row < 3; ++row) for (int col = 0; col < 4; ++col) inst.transform.matrix[row][col] = world[col * 4 + row];
    if (g_remix.DrawInstance(&inst) == REMIXAPI_ERROR_CODE_SUCCESS) { ++g_stats.recorded; ++g_tracedNow; became(r, kTraced); }
  }
  if (!g_captures.empty()) next_glBindBuffer(GL_COPY_READ_BUFFER, GLuint(copyRead));

  {
    StateGuard guard(c); int sent = 0;
    for (auto it = g_wanted.begin(); it != g_wanted.end() && sent < g_config.texturesPerFrame; it = g_wanted.erase(it), ++sent) if (auto t = allTextures().find(*it); t != allTextures().end() && t->second.hash && !g_remixTextures.count(t->second.hash)) sendTexture(c, guard, t->second, t->first);
  }
  remixapi_mobile_SetOutputSize(uint32_t(g_surfaceW), uint32_t(g_surfaceH));
  auto e = g_remix.Present(nullptr);
  for (auto m : temporary) g_remix.DestroyMesh(m);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS) { g_problem = "The GPU stopped answering, so ray tracing is off. Restart the game to try again."; logf("Present failed (0x%X), ray tracing is off", unsigned(e)); g_remix.Shutdown(); g_meshes.clear(); g_remixTextures.clear(); g_materials.clear(); g_state = kOff; return; }

  remixapi_MobileFrame f{}; f.structSize = sizeof(f);
  if (remixapi_mobile_GetFrame(&f) != REMIXAPI_ERROR_CODE_SUCCESS || !f.pixels) return;
  StateGuard guard(c);
  if (!c.overlayProgram) { c.overlayProgram = buildProgram(kOverlayFs); GLR(glGenTextures)(1, &c.overlayTexture); }
  next_glBindTexture(GL_TEXTURE_2D, c.overlayTexture);
  if (c.overlayW != int(f.width) || c.overlayH != int(f.height)) {
    next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GLsizei(f.width), GLsizei(f.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, f.pixels); c.overlayW = int(f.width); c.overlayH = int(f.height);
    for (auto [k, v] : { std::pair{ GL_TEXTURE_MIN_FILTER, GL_LINEAR }, { GL_TEXTURE_MAG_FILTER, GL_LINEAR }, { GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE }, { GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE } }) GLR(glTexParameteri)(GL_TEXTURE_2D, GLenum(k), v);
  } else next_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLsizei(f.width), GLsizei(f.height), GL_RGBA, GL_UNSIGNED_BYTE, f.pixels);
  next_glBindFramebuffer(GL_FRAMEBUFFER, 0); next_glUseProgram(c.overlayProgram); next_glViewport(0, 0, g_surfaceW, g_surfaceH); guard.quad();
}

void inject() {
  g_injected = true;
  if (g_state != kRunning || g_records.empty()) return;
  EGLDisplay d = GLR(eglGetCurrentDisplay)(); EGLSurface s = GLR(eglGetCurrentSurface)(EGL_DRAW);
  GLR(eglQuerySurface)(d, s, EGL_WIDTH, &g_surfaceW); GLR(eglQuerySurface)(d, s, EGL_HEIGHT, &g_surfaceH);
  if (g_surfaceW > 0 && g_surfaceH > 0) submitScene(ctx());
}

void surfaceSize(EGLint& w, EGLint& h) { EGLDisplay d = GLR(eglGetCurrentDisplay)(); EGLSurface s = GLR(eglGetCurrentSurface)(EGL_DRAW); w = h = 0; if (s == EGL_NO_SURFACE) return; GLR(eglQuerySurface)(d, s, EGL_WIDTH, &w); GLR(eglQuerySurface)(d, s, EGL_HEIGHT, &h); }
void leaveScene() { g_scene.reset(); g_sceneArea = g_largest = 0; g_records.clear(); g_captures.clear(); g_wanted.clear(); g_injected = false; }

// ---------------------------------------------------------------- the menu

struct MenuHost final : rpm_menu::Host {
  std::map<std::string, std::string> before; // values at the last save, for the settings that changed since
  bool get(const char* key, std::string& v) override {
    const std::string k = key;
    if (bool* b = boolSetting(k)) { v = *b ? "True" : "False"; return true; }
    if (auto* i = intSetting(k)) { v = std::to_string(*i->value); return true; }
    if (k == "mobile.menuButton") { v = g_config.menuButton; return true; }
    uint32_t size = 0; if (remixapi_GetConfigValue(key, nullptr, &size) != REMIXAPI_ERROR_CODE_SUCCESS) return false;
    v.resize(size); if (remixapi_GetConfigValue(key, &v[0], &size) != REMIXAPI_ERROR_CODE_SUCCESS) return false;
    v.resize(size - 1); return true;
  }
  void apply(const std::string& k, const std::string& v) {
    if (setOwn(k, v)) return;
    remixapi_Interface& r = g_remix; if (r.SetConfigVariable) r.SetConfigVariable(k.c_str(), v.c_str());
    if (k == "rtx.enableRaytracing") { g_config.rayTracing = isOn(v); g_cutNext = true; }
    if (k == "rtx.uiTextures") { g_config.uiTextures.clear(); for (auto& h : split(v)) g_config.uiTextures.insert(std::strtoull(h.c_str(), nullptr, 16)); }
  }
  void set(const char* key, const std::string& v) override { std::string old; if (!get(key, old) || old == v) return; if (!std::strcmp(key, "mobile.menuButton")) { apply(key, v); write({ { key, "" } }); return; } before.emplace(key, old); apply(key, v); std::string now; if (get(key, now) && before[key] == now) before.erase(key); }
  bool dirty() override { return !before.empty(); }
  void undo() override { auto old = std::move(before); before.clear(); for (auto& [k, v] : old) apply(k, v); }
  // Rewrites only the lines that changed, so the file keeps its comments and order.
  bool write(const std::map<std::string, std::string>& keys) {
    std::vector<std::string> lines; if (FILE* f = g_config.path.empty() ? nullptr : std::fopen(g_config.path.c_str(), "r")) { char b[8192]; while (std::fgets(b, sizeof(b), f)) { std::string l = b; while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back(); lines.push_back(l); } std::fclose(f); }
    for (auto& [k, unused] : keys) {
      std::string v; if (!get(k.c_str(), v)) continue;
      size_t live = lines.size(), sample = lines.size();
      for (size_t i = 0; i < lines.size(); ++i) { std::string l = trim(lines[i]); const bool off = !l.empty() && l[0] == '#'; if (off) l = trim(l.substr(1)); size_t eq = l.find('='); if (eq == std::string::npos || trim(l.substr(0, eq)) != k) continue; if (off) sample = i; else live = i; } // the last one counts when loading
      const std::string text = k + " = " + v;
      if (live < lines.size()) { size_t c = lines[live].find('#'); std::string note = c == std::string::npos ? "" : lines[live].substr(c); lines[live] = note.empty() ? text : text + std::string(text.size() + 1 < c ? c - text.size() : 1, ' ') + note; }
      else if (sample < lines.size()) lines.insert(lines.begin() + long(sample) + 1, text); else lines.push_back(text);
    }
    const std::string temp = g_config.path + ".new"; FILE* f = g_config.path.empty() ? nullptr : std::fopen(temp.c_str(), "w"); bool ok = f != nullptr;
    if (f) { for (auto& l : lines) ok &= std::fprintf(f, "%s\n", l.c_str()) >= 0; ok &= std::fclose(f) == 0; ok = ok && std::rename(temp.c_str(), g_config.path.c_str()) == 0; }
    if (!ok) logf("could not write %s", g_config.path.empty() ? "settings: no file is set" : g_config.path.c_str());
    return ok;
  }
  bool save(std::string& message) override { const bool ok = write(before); if (ok) before.clear(); message = ok ? "Saved" : "Could not save"; return ok; }
  static const char* setName(rpm_menu::Tag t) { static const char* const n[] = { "", "rtx.uiTextures", "rtx.skyBoxTextures", "rtx.ignoreTextures" }; return n[t]; }
  std::vector<uint64_t> hashes(rpm_menu::Tag t) { std::vector<uint64_t> out; std::string v; if (get(setName(t), v)) for (auto& h : split(v)) out.push_back(std::strtoull(h.c_str(), nullptr, 16)); return out; }
  void tag(uint64_t hash, rpm_menu::Tag tag) override {
    for (auto t : { rpm_menu::kUi, rpm_menu::kSky, rpm_menu::kIgnore }) {
      std::string v; for (uint64_t h : hashes(t)) if (h != hash) { char b[24]; std::snprintf(b, sizeof(b), "0x%016llX", static_cast<unsigned long long>(h)); v += (v.empty() ? "" : ", ") + std::string(b); }
      if (t == tag) { char b[24]; std::snprintf(b, sizeof(b), "0x%016llX", static_cast<unsigned long long>(hash)); v += (v.empty() ? "" : ", ") + std::string(b); }
      set(setName(t), v);
    }
  }
  std::vector<rpm_menu::TextureItem> textures() override {
    std::unordered_map<uint64_t, rpm_menu::Tag> tags; for (auto t : { rpm_menu::kUi, rpm_menu::kSky, rpm_menu::kIgnore }) for (uint64_t h : hashes(t)) tags[h] = t;
    std::vector<rpm_menu::TextureItem> out; std::unordered_set<uint64_t> seen;
    for (auto& [id, t] : allTextures()) {
      auto sent = g_remixTextures.find(t.hash); auto tag = tags.find(t.hash); if (!t.hash || !t.is2D || !t.width || (tag == tags.end() && (sent == g_remixTextures.end() || sent->second.second + 120 < g_frame)) || !seen.insert(t.hash).second) continue;
      out.push_back({ t.hash, id, t.width, t.height, tag == tags.end() ? rpm_menu::kWorld : tag->second });
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.width * a.height != b.width * b.height ? a.width * a.height > b.width * b.height : a.hash < b.hash; }); // a stable order, so nothing moves under the finger
    return out;
  }
  rpm_menu::Stats stats() override {
    remixapi_MobileStats s{}; s.structSize = sizeof(s); remixapi_mobile_GetStats(&s); static const std::string gpu = [] { remixapi_MobileCaps c{}; c.structSize = sizeof(c); remixapi_mobile_GetCaps(&c); return std::string(c.deviceName); }();
    rpm_menu::Stats o; o.gpu = gpu; o.gpuMs = s.gpuMilliseconds; o.waitMs = s.cpuMilliseconds; o.memoryMb = float(double(s.deviceMemoryBytes) / 1048576); o.traced = g_traced; o.meshes = s.meshes; o.textures = s.textures;
    o.instanced = g_lastFrame.instanced; o.otherCamera = g_lastFrame.otherCamera; o.noData = g_lastFrame.noShadow + g_lastFrame.noPosition + g_lastFrame.notTriangles; o.noMatrix = g_lastFrame.unresolved; return o;
  }
  std::string problem() override { return g_state == kRunning ? "" : g_state == kUntried ? "Waiting for the game to draw." : g_problem.empty() ? "Ray tracing is switched off in remix_mobile.conf (mobile.enable)." : g_problem; }
  int uiState() override { return g_remix.GetUIState ? int(g_remix.GetUIState()) : 0; }
  void setUiState(int s) override { if (g_remix.SetUIState) g_remix.SetUIState(remixapi_UIState(s)); }
} g_menuHost;

const char* const kMenuVs = "attribute vec2 p; attribute vec2 t; attribute vec4 c; uniform vec2 scale; varying highp vec2 uv; varying lowp vec4 color; void main() { uv = t; color = c; gl_Position = vec4(p.x * scale.x - 1.0, 1.0 - p.y * scale.y, 0.0, 1.0); }";
const char* const kMenuFs = "precision mediump float; varying highp vec2 uv; varying lowp vec4 color; uniform sampler2D t; void main() { gl_FragColor = color * texture2D(t, uv); }";

void drawMenu() {
  EGLDisplay display = GLR(eglGetCurrentDisplay)(); EGLSurface surface = GLR(eglGetCurrentSurface)(EGL_DRAW); EGLint w = 0, h = 0;
  if (!GLR(eglQuerySurface)(display, surface, EGL_WIDTH, &w) || !GLR(eglQuerySurface)(display, surface, EGL_HEIGHT, &h) || w < 64 || h < 64) return;
  static auto last = std::chrono::steady_clock::now(); auto now = std::chrono::steady_clock::now(); const float seconds = std::chrono::duration<float>(now - last).count(); last = now;
  rpm_menu::startTouch();
  ImDrawData* data = rpm_menu::frame(g_menuHost, w, h, seconds); if (!data || !data->TotalVtxCount) return;

  Context& c = ctx(); GLint scissor[4], blend[4], equation[2]; auto get = GLR(glGetIntegerv); get(GL_SCISSOR_BOX, scissor);
  get(GL_BLEND_SRC_RGB, &blend[0]); get(GL_BLEND_DST_RGB, &blend[1]); get(GL_BLEND_SRC_ALPHA, &blend[2]); get(GL_BLEND_DST_ALPHA, &blend[3]); get(GL_BLEND_EQUATION_RGB, &equation[0]); get(GL_BLEND_EQUATION_ALPHA, &equation[1]);
  {
    StateGuard guard(c); unsigned char* pixels; int fw, fh; const unsigned version = rpm_menu::fontAtlas(&pixels, &fw, &fh);
    if (!c.menuProgram) { c.menuProgram = buildProgram(kMenuFs, kMenuVs); c.menuScale = GLR(glGetUniformLocation)(c.menuProgram, "scale"); GLR(glGenTextures)(1, &c.menuFont); }
    if (c.menuFontVersion != version) {
      next_glBindTexture(GL_TEXTURE_2D, c.menuFont); next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, fw, fh, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels); c.menuFontVersion = version;
      for (auto [k, v] : { std::pair{ GL_TEXTURE_MIN_FILTER, GL_LINEAR }, { GL_TEXTURE_MAG_FILTER, GL_LINEAR }, { GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE }, { GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE } }) GLR(glTexParameteri)(GL_TEXTURE_2D, GLenum(k), v);
    }
    next_glBindFramebuffer(GL_FRAMEBUFFER, 0); next_glViewport(0, 0, w, h); next_glUseProgram(c.menuProgram); GLR(glUniform2f)(c.menuScale, 2.0f / float(w), 2.0f / float(h));
    next_glEnable(GL_BLEND); next_glEnable(GL_SCISSOR_TEST); GLR(glBlendEquation)(GL_FUNC_ADD); next_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    for (GLuint i = 0; i < 3; ++i) next_glEnableVertexAttribArray(i);
    for (ImDrawList* list : data->CmdLists) {
      const auto* v = reinterpret_cast<const char*>(list->VtxBuffer.Data);
      next_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(ImDrawVert), v + offsetof(ImDrawVert, pos)); next_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(ImDrawVert), v + offsetof(ImDrawVert, uv)); next_glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ImDrawVert), v + offsetof(ImDrawVert, col));
      for (const ImDrawCmd& cmd : list->CmdBuffer) {
        const int x0 = std::max(0, int(cmd.ClipRect.x)), y0 = std::max(0, int(cmd.ClipRect.y)), x1 = std::min(w, int(cmd.ClipRect.z)), y1 = std::min(h, int(cmd.ClipRect.w)); if (x1 <= x0 || y1 <= y0) continue;
        GLR(glScissor)(x0, h - y1, x1 - x0, y1 - y0); next_glBindTexture(GL_TEXTURE_2D, cmd.GetTexID() ? GLuint(cmd.GetTexID()) : c.menuFont); next_glDrawElements(GL_TRIANGLES, GLsizei(cmd.ElemCount), GL_UNSIGNED_SHORT, list->IdxBuffer.Data + cmd.IdxOffset);
      }
    }
    next_glDisable(GL_SCISSOR_TEST);
  }
  GLR(glScissor)(scissor[0], scissor[1], scissor[2], scissor[3]); next_glBlendFuncSeparate(GLenum(blend[0]), GLenum(blend[1]), GLenum(blend[2]), GLenum(blend[3])); GLR(glBlendEquationSeparate)(GLenum(equation[0]), GLenum(equation[1]));
}

void endFrame() {
  Context& c = ctx(); EGLint w, h; surfaceSize(w, h);
  if (!g_gameFrames++) { auto text = [](GLenum e) { auto* t = reinterpret_cast<const char*>(GLR(glGetString)(e)); return std::string(t ? t : "?"); }; g_glName = text(GL_RENDERER) + ", " + text(GL_VERSION); }
  if (c.objects == g_scene) { g_sceneSeen = std::chrono::steady_clock::now(); g_sceneArea = std::max(g_sceneArea, w * h); }
  else if (g_scene && std::chrono::steady_clock::now() - g_sceneSeen < std::chrono::seconds(2)) return;
  else { if (g_scene) leaveScene(); if (w * h < g_largest) return; g_largest = w * h; }
  if (!g_injected && !g_records.empty()) inject();
  if (g_tracedNow) ++g_tracedFrames;
  g_traced = g_tracedNow; g_tracedNow = 0;
  g_lastFrame.instanced = g_stats.instanced - g_lastTotals.instanced; g_lastFrame.otherCamera = g_stats.otherCamera - g_lastTotals.otherCamera; g_lastFrame.noShadow = g_stats.noShadow - g_lastTotals.noShadow;
  g_lastFrame.noPosition = g_stats.noPosition - g_lastTotals.noPosition; g_lastFrame.notTriangles = g_stats.notTriangles - g_lastTotals.notTriangles; g_lastFrame.unresolved = g_stats.unresolved - g_lastTotals.unresolved; g_lastTotals = g_stats;
  loadConfig(); drawMenu();
  if (g_frame % 300 == 0 && g_state == kRunning) {
    remixapi_MobileStats s{}; s.structSize = sizeof(s); remixapi_mobile_GetStats(&s);
    logf("frame %llu: %u traced per frame, gpu %.1f ms, wait %.1f ms, %.0f MB, %u meshes, %u textures; per 300 frames: %u other camera, %u instanced, %u no position, %u not triangles, %u no vertex data, %u no camera", static_cast<unsigned long long>(g_frame), g_stats.recorded / 300, s.gpuMilliseconds, s.cpuMilliseconds, double(s.deviceMemoryBytes) / 1048576, s.meshes, s.textures, g_stats.otherCamera, g_stats.instanced, g_stats.noPosition, g_stats.notTriangles, g_stats.noShadow, g_stats.unresolved);
    g_stats = {}; g_lastTotals = {};
  }
  const uint64_t keep = uint64_t(g_config.evictFrames);
  if (g_state == kRunning && g_frame % 30 == 0) {
    for (auto it = g_meshes.begin(); it != g_meshes.end();) if (it->second.used + keep < g_frame) { if (it->second.handle) g_remix.DestroyMesh(it->second.handle); it = g_meshes.erase(it); } else ++it;
    for (auto it = g_materials.begin(); it != g_materials.end();) if (it->second.second + keep < g_frame) { g_remix.DestroyMaterial(it->second.first); it = g_materials.erase(it); } else ++it;
    for (auto it = g_remixTextures.begin(); it != g_remixTextures.end();) if (it->second.second + keep * 4 < g_frame) { g_remix.DestroyTexture(it->second.first); it = g_remixTextures.erase(it); } else ++it;
  }
  g_records.clear(); g_captures.clear(); c.captureUsed = 0; c.front = false;
  g_injected = false; ++g_frame;
}

// The first line is a word for the app, the rest is for whoever looks into a problem.
std::string reportText() {
  Lock l(g_lock); std::string out; char b[600];
  auto line = [&](const char* f, auto... v) { std::snprintf(b, sizeof(b), f, v...); out += b; out += '\n'; };
  const char* result = g_state == kOff ? "off" : g_tracedFrames ? "traced" : !g_gameFrames ? "no-opengl" : g_state == kRunning && g_scene ? "nothing-traced" : "no-3d";
  line("%s", result); line("wrapper %s", kWrapperVersion);
  if (g_state == kOff) line("problem: %s", g_problem.empty() ? "switched off in the settings file" : g_problem.c_str());
  line("frames: %llu by the game, %llu by Android's windows, %llu traced", static_cast<unsigned long long>(g_gameFrames), static_cast<unsigned long long>(g_androidFrames), static_cast<unsigned long long>(g_tracedFrames));
  if (!g_glName.empty()) line("OpenGL: %s", g_glName.c_str());
  if (g_state == kRunning) {
    remixapi_MobileStats s{}; s.structSize = sizeof(s); remixapi_mobile_GetStats(&s); remixapi_MobileCaps caps{}; caps.structSize = sizeof(caps); remixapi_mobile_GetCaps(&caps);
    line("Vulkan: %s", caps.deviceName); line("picture: %d x %d, ray tracing %.1f ms, %.0f MB, %u meshes, %u textures", g_surfaceW, g_surfaceH, double(s.gpuMilliseconds), double(s.deviceMemoryBytes) / 1048576, s.meshes, s.textures);
    line("last frame: %u objects traced; left out: %u other camera, %u instanced, %u not triangles, %u no position, %u no vertex data, %u no camera", g_traced, g_lastFrame.otherCamera, g_lastFrame.instanced, g_lastFrame.notTriangles, g_lastFrame.noPosition, g_lastFrame.noShadow, g_lastFrame.unresolved);
  }
  std::vector<std::pair<uint64_t, const Program*>> busy;
  for (auto& [e, c] : g_contexts) for (auto& [id, p] : c.objects->programs) { uint64_t sum = 0; for (uint64_t n : p.outcomes) sum += n; if (sum) busy.push_back({ sum, &p }); }
  std::sort(busy.begin(), busy.end()); busy.erase(std::unique(busy.begin(), busy.end()), busy.end()); std::reverse(busy.begin(), busy.end());
  for (size_t i = 0; i < busy.size() && i < 12; ++i) {
    const Program& p = *busy[i].second; std::string sums; for (int o = 0; o < kOutcomes; ++o) if (p.outcomes[o]) sums += (sums.empty() ? "" : ", ") + std::to_string(p.outcomes[o]) + " " + kOutcomeNames[o];
    out += "shader: " + sums + "\n  " + p.about + (p.skinned ? "; skinned" : "") + (p.cutout ? "; cutout" : "") + "\n";
  }
  for (char& c : out) if (static_cast<unsigned char>(c) > 126) c = '?'; // Java's string function wants its own flavor of UTF-8
  if (out.size() > 12000) out.resize(12000);
  return out;
}

// Android finished a frame of one of its own windows. In a game that draws with Vulkan, this is all the wrapper gets to see.
void androidWindowSwap() {
  { Lock l(g_lock); if (g_androidFrames++) return; loadConfig(); }
  rpm_menu::startTouch();
}

bool vaoColorOn(Context& c, const Program& p) { return c.vaos[c.vao].a[p.color].on; }

// One scene is traced at a time. A larger window takes over from a smaller one, and any window from one that stopped drawing.
bool ownsScene(Context& c) {
  if (c.objects == g_scene) return true;
  EGLint w, h; surfaceSize(w, h);
  if (g_scene && w * h <= g_sceneArea && std::chrono::steady_clock::now() - g_sceneSeen < std::chrono::seconds(2)) return false;
  leaveScene(); g_scene = c.objects; g_sceneArea = w * h; g_sceneSeen = std::chrono::steady_clock::now();
  return true;
}

// Looks at one draw before it runs. Returns false when the game's own draw should be skipped.
bool onDraw(const DrawCall& d) {
  Lock l(g_lock); Context& c = ctx();
  if (c.drawFbo) if (auto f = c.fbos.find(c.drawFbo); f != c.fbos.end() && f->second.texture) allTextures()[f->second.texture].renderedFrame = g_frame;
  if ((g_injected && c.objects == g_scene) || d.count <= 0 || d.instances == 0 || !c.program || !startRuntime() || !g_config.rayTracing) return true;
  auto found = programs().find(c.program); if (found == programs().end() || !found->second.linked) return true;
  Program& p = found->second;
  auto textureAt = [&](int sampler) -> GLuint { auto u = p.units.find(sampler); return u != p.units.end() && u->second >= 0 && u->second < GLint(kUnits) ? c.tex2D[u->second] : 0; };
  auto left = [&](Outcome o) { p.outcomes[o] += uint64_t(d.count) / 3 * uint64_t(std::max(d.instances, 1)); };
  Record r; r.program = c.program; r.texture = p.sampler >= 0 ? textureAt(p.sampler) : 0;
  const auto tex = allTextures().find(r.texture); const bool uiTagged = tex != allTextures().end() && tex->second.hash && g_config.uiTextures.count(tex->second.hash);
  const bool perspective = !uiTagged && readMatrices(p, r) && !(!c.depthTest && c.blend);
  if (!perspective) {
    left(kFlat);
    if (c.drawFbo || c.objects != g_scene || g_records.empty()) return true;
    for (int s : p.samplers) if (auto t = allTextures().find(textureAt(s)); t != allTextures().end() && t->second.renderedFrame + 1 >= g_frame) return true; // the game's post-processing: its output goes below ours
    inject();                                                         // first UI draw: the scene is complete
    return true;
  }
  if (!c.colorMask || !ownsScene(c)) return true;                     // depth prepass, or another window's 3D
  if (c.cull && c.cullFace == GL_FRONT_AND_BACK) return true;         // draws nothing: some games hide the player's own body this way
  if (c.drawFbo) { auto f = c.fbos.find(c.drawFbo); if (f != c.fbos.end() && !f->second.color) return true; } // shadow map
  if (d.mode != GL_TRIANGLES && d.mode != GL_TRIANGLE_STRIP && d.mode != GL_TRIANGLE_FAN) { ++g_stats.notTriangles; left(kNotTriangles); return true; }
  if (d.instances > 1) { ++g_stats.instanced; left(kInstanced); return true; }
  if (p.position < 0) { ++g_stats.noPosition; left(kNoPosition); return true; }

  r.blend = c.blend && !(c.src == GL_ONE && c.dst == GL_ZERO); r.src = c.src; r.dst = c.dst; r.cutout = p.cutout; r.doubleSided = !c.cull; r.sky = g_config.autoSky && !c.depthMask && !r.blend;
  if (r.blend && c.dst == GL_ZERO) r.blend = false;
  r.front = c.front && c.clearedFbo == c.drawFbo;
  const float one[4] = { 1, 1, 1, 1 }, unit[4] = { 1, 1, 0, 0 };
  std::memcpy(r.tint, one, 16); if (p.tint >= 0) { int n = p.uniforms[p.tint].type == GL_FLOAT_VEC3 ? 3 : 4; readFloats(p, p.tint, n, r.tint); }
  std::memcpy(r.st, unit, 16); if (p.st >= 0) readFloats(p, p.st, 4, r.st);
  if (p.color >= 0 && g_config.vertexColors && !vaoColorOn(c, p)) { const float* k = c.current[p.color]; if (k[0] + k[1] + k[2] > 0) for (int i = 0; i < 4; ++i) r.tint[i] *= k[i]; } // a constant color attribute is a tint
  if (r.texture) { // a sampler object overrules the texture's own settings
    r.sampling = allTextures()[r.texture].sampling; const GLint unit = p.units[p.sampler];
    if (const GLuint s = unit >= 0 && unit < GLint(kUnits) ? c.sampler[unit] : 0) if (auto o = c.objects->samplers.find(s); o != c.objects->samplers.end()) r.sampling = o->second;
  }
  const bool flip = (c.frontFace == GL_CW) != (c.cull && c.cullFace == GL_FRONT); const Vao& vao = c.vaos[c.vao];

  if (p.skinned && p.capture) {
    Capture cap; uint32_t first = 0;
    if (!readGeometry(c, p, d, flip, cap.vertices, cap.indices, first)) { ++g_stats.noShadow; left(kNoData); return true; }
    cap.count = uint32_t(cap.vertices.size());
    if (captureSkinned(c, first, cap.count, cap.buffer)) { r.capture = int(g_captures.size()); r.triangles = uint32_t(cap.indices.size() / 3); g_captures.push_back(std::move(cap)); g_records.push_back(r); return !g_config.skipRaster; }
  }

  // A mesh is known by the buffers behind it and their version, so an unchanged draw costs a hash and no vertex reads.
  uint64_t key = hashValue(d.mode, flip); bool client = d.indexType && !vao.elements;
  const int64_t range[4] = { d.count, d.first, int64_t(d.indexType), d.baseVertex }; key = hashBytes(range, sizeof(range), key);
  if (d.indexType && vao.elements) { const uint64_t e[3] = { vao.elements, buffers()[vao.elements].version, reinterpret_cast<uint64_t>(d.indices) }; key = hashBytes(e, sizeof(e), key); }
  for (int loc : { p.position, p.normal, p.texcoord, p.color }) {
    if (loc < 0) { key = hashValue(loc, key); continue; }
    const Attrib& a = vao.a[loc]; client |= a.on && !a.buffer;
    const uint64_t e[9] = { a.on, a.buffer, a.buffer ? buffers()[a.buffer].version : 0, uint64_t(a.size), a.type, a.norm, uint64_t(a.stride), a.buffer ? reinterpret_cast<uint64_t>(a.ptr) : 0, a.divisor }; key = hashBytes(e, sizeof(e), key);
  }
  std::vector<remixapi_HardcodedVertex> vertices; std::vector<uint32_t> indices; uint32_t first = 0;
  if (client) { // client arrays carry no version, so the content is the key
    if (!readGeometry(c, p, d, flip, vertices, indices, first)) { ++g_stats.noShadow; left(kNoData); return true; }
    key = hashBytes(indices.data(), indices.size() * 4, hashBytes(vertices.data(), vertices.size() * sizeof(vertices[0]), key));
  }
  auto [it, fresh] = g_meshes.try_emplace(key);
  if (fresh) {
    if (!client && !readGeometry(c, p, d, flip, vertices, indices, first)) { ++g_stats.noShadow; left(kNoData); }
    else { it->second.handle = createMesh(key, vertices, indices); it->second.triangles = uint32_t(indices.size() / 3); for (auto& v : vertices) for (float x : v.position) it->second.radius = std::max(it->second.radius, std::fabs(x)); }
  }
  it->second.used = g_frame;
  if (!it->second.handle) return true;
  r.mesh = key; r.triangles = it->second.triangles; g_records.push_back(r);
  return !g_config.skipRaster;
}

// ---------------------------------------------------------------- hooks

BufferObj* boundBuffer(GLenum target) { Context& c = ctx(); GLuint id = target == GL_ELEMENT_ARRAY_BUFFER ? c.vaos[c.vao].elements : c.bound[target]; return id ? &buffers()[id] : nullptr; }

EGLBoolean hook_eglMakeCurrent(EGLDisplay d, EGLSurface dr, EGLSurface rd, EGLContext c) {
  EGLBoolean ok = next_eglMakeCurrent(d, dr, rd, c);
  if (ok) { Lock l(g_lock); for (const RemixHook& h : kHooks) if (!*h.next && g_resolve) *h.next = reinterpret_cast<RemixProc>(g_resolve(g_resolveUser, h.name)); loadConfig(); t_ctx = c == EGL_NO_CONTEXT ? nullptr : &g_contexts[c]; }
  return ok;
}
EGLContext hook_eglCreateContext(EGLDisplay d, EGLConfig config, EGLContext share, const EGLint* attributes) {
  EGLContext made = next_eglCreateContext(d, config, share, attributes); if (made == EGL_NO_CONTEXT) return made;
  Lock l(g_lock); Context fresh; if (auto it = g_contexts.find(share); share != EGL_NO_CONTEXT && it != g_contexts.end()) fresh.objects = it->second.objects;
  g_contexts[made] = std::move(fresh); return made;
}
EGLBoolean hook_eglDestroyContext(EGLDisplay d, EGLContext c) { EGLBoolean ok = next_eglDestroyContext(d, c); if (ok) { Lock l(g_lock); auto it = g_contexts.find(c); if (it != g_contexts.end() && t_ctx != &it->second) g_contexts.erase(it); } return ok; }
EGLBoolean hook_eglSwapBuffers(EGLDisplay d, EGLSurface s) { { Lock l(g_lock); endFrame(); } return next_eglSwapBuffers(d, s); }
EGLBoolean hook_eglSwapBuffersWithDamageKHR(EGLDisplay d, EGLSurface s, const EGLint* r, EGLint n) { { Lock l(g_lock); endFrame(); } return g_state == kRunning ? next_eglSwapBuffersWithDamageKHR(d, s, nullptr, 0) : next_eglSwapBuffersWithDamageKHR(d, s, r, n); }

void hook_glBindBuffer(GLenum t, GLuint b) { next_glBindBuffer(t, b); Lock l(g_lock); Context& c = ctx(); if (t == GL_ELEMENT_ARRAY_BUFFER) c.vaos[c.vao].elements = b; else c.bound[t] = b; }
void hook_glBindBufferBase(GLenum t, GLuint i, GLuint b) { next_glBindBufferBase(t, i, b); Lock l(g_lock); Context& c = ctx(); c.bound[t] = b; if (t == GL_UNIFORM_BUFFER) c.uniformBuffers[i] = { GLintptr(b), 0, 0 }; }
void hook_glBindBufferRange(GLenum t, GLuint i, GLuint b, GLintptr o, GLsizeiptr s) { next_glBindBufferRange(t, i, b, o, s); Lock l(g_lock); Context& c = ctx(); c.bound[t] = b; if (t == GL_UNIFORM_BUFFER) c.uniformBuffers[i] = { GLintptr(b), o, GLintptr(s) }; }
void hook_glBufferData(GLenum t, GLsizeiptr s, const void* d, GLenum u) { next_glBufferData(t, s, d, u); Lock l(g_lock); if (auto* b = boundBuffer(t); b && s >= 0) { if (d) b->data.assign(static_cast<const uint8_t*>(d), static_cast<const uint8_t*>(d) + s); else b->data.assign(size_t(s), 0); ++b->version; } }
void hook_glBufferSubData(GLenum t, GLintptr o, GLsizeiptr s, const void* d) { next_glBufferSubData(t, o, s, d); Lock l(g_lock); if (auto* b = boundBuffer(t); b && d && o >= 0 && s >= 0 && size_t(o + s) <= b->data.size()) { std::memcpy(b->data.data() + o, d, size_t(s)); ++b->version; } }
void hook_glCopyBufferSubData(GLenum rt, GLenum wt, GLintptr ro, GLintptr wo, GLsizeiptr s) {
  next_glCopyBufferSubData(rt, wt, ro, wo, s); Lock l(g_lock); auto *r = boundBuffer(rt), *w = boundBuffer(wt);
  if (r && w && ro >= 0 && wo >= 0 && s >= 0 && size_t(ro + s) <= r->data.size() && size_t(wo + s) <= w->data.size()) { std::memmove(w->data.data() + wo, r->data.data() + ro, size_t(s)); ++w->version; }
}
// Mapped memory may be write-only, so the game writes into our copy, and unmapping copies it to the driver's memory.
void* mapped(GLenum t, void* real, GLintptr o, GLsizeiptr s, GLbitfield a) {
  constexpr GLbitfield persistent = 0x0040;
  Lock l(g_lock); auto* b = boundBuffer(t);
  if (!real || !b || !(a & GL_MAP_WRITE_BIT) || (a & (GL_MAP_READ_BIT | persistent)) || size_t(o + s) > b->data.size()) return real;
  b->mapped = real; b->mapOffset = size_t(o); b->mapSize = size_t(s); b->access = a; return b->data.data() + o;
}
void* hook_glMapBufferRange(GLenum t, GLintptr o, GLsizeiptr s, GLbitfield a) { return mapped(t, next_glMapBufferRange(t, o, s, a), o, s, a); }
void* hook_glMapBufferOES(GLenum t, GLenum a) { void* real = next_glMapBufferOES(t, a); size_t size = 0; { Lock l(g_lock); if (auto* b = boundBuffer(t)) size = b->data.size(); } return mapped(t, real, 0, GLsizeiptr(size), GL_MAP_WRITE_BIT); }
void hook_glFlushMappedBufferRange(GLenum t, GLintptr o, GLsizeiptr s) { { Lock l(g_lock); if (auto* b = boundBuffer(t); b && b->mapped && o >= 0 && size_t(o + s) <= b->mapSize) std::memcpy(static_cast<uint8_t*>(b->mapped) + o, b->data.data() + b->mapOffset + o, size_t(s)); } next_glFlushMappedBufferRange(t, o, s); }
void unmapping(GLenum t) { Lock l(g_lock); if (auto* b = boundBuffer(t); b && b->mapped) { if (!(b->access & GL_MAP_FLUSH_EXPLICIT_BIT)) std::memcpy(b->mapped, b->data.data() + b->mapOffset, b->mapSize); b->mapped = nullptr; ++b->version; } }
GLboolean hook_glUnmapBuffer(GLenum t) { unmapping(t); return next_glUnmapBuffer(t); }
GLboolean hook_glUnmapBufferOES(GLenum t) { unmapping(t); return next_glUnmapBufferOES(t); }
void hook_glDeleteBuffers(GLsizei n, const GLuint* b) {
  next_glDeleteBuffers(n, b); Lock l(g_lock); Context& c = ctx();
  for (GLsizei i = 0; i < n; ++i) if (b[i]) { if (auto it = buffers().find(b[i]); it != buffers().end()) { uint32_t v = it->second.version + 1; it->second = {}; it->second.version = v; } for (auto& [t, id] : c.bound) if (id == b[i]) id = 0; Vao& v = c.vaos[c.vao]; if (v.elements == b[i]) v.elements = 0; }
}
void bindVao(GLuint a) { Lock l(g_lock); Context& c = ctx(); c.vao = a; c.vaos[a]; }
void hook_glBindVertexArray(GLuint a) { next_glBindVertexArray(a); bindVao(a); }
void hook_glBindVertexArrayOES(GLuint a) { next_glBindVertexArrayOES(a); bindVao(a); }
void hook_glDeleteVertexArrays(GLsizei n, const GLuint* a) { next_glDeleteVertexArrays(n, a); Lock l(g_lock); Context& c = ctx(); for (GLsizei i = 0; i < n; ++i) if (a[i]) { c.vaos.erase(a[i]); if (c.vao == a[i]) { c.vao = 0; c.vaos[0]; } } }
Attrib* attrib(GLuint i) { Context& c = ctx(); return i < kAttribs ? &c.vaos[c.vao].a[i] : nullptr; }
void hook_glEnableVertexAttribArray(GLuint i) { next_glEnableVertexAttribArray(i); Lock l(g_lock); if (auto* a = attrib(i)) a->on = true; }
void hook_glDisableVertexAttribArray(GLuint i) { next_glDisableVertexAttribArray(i); Lock l(g_lock); if (auto* a = attrib(i)) a->on = false; }
void hook_glVertexAttribPointer(GLuint i, GLint n, GLenum t, GLboolean nm, GLsizei s, const void* p) { next_glVertexAttribPointer(i, n, t, nm, s, p); Lock l(g_lock); if (auto* a = attrib(i)) { a->size = n; a->type = t; a->norm = nm; a->stride = s; a->ptr = p; a->buffer = ctx().bound[GL_ARRAY_BUFFER]; } }
void hook_glVertexAttribDivisor(GLuint i, GLuint d) { next_glVertexAttribDivisor(i, d); Lock l(g_lock); if (auto* a = attrib(i)) a->divisor = d; }
void hook_glVertexAttrib4f(GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { next_glVertexAttrib4f(i, x, y, z, w); Lock l(g_lock); if (i < kAttribs) { float* c = ctx().current[i]; c[0] = x; c[1] = y; c[2] = z; c[3] = w; } }
void hook_glVertexAttrib4fv(GLuint i, const GLfloat* v) { next_glVertexAttrib4fv(i, v); Lock l(g_lock); if (i < kAttribs) std::memcpy(ctx().current[i], v, 16); }

void hook_glShaderSource(GLuint s, GLsizei n, const GLchar* const* src, const GLint* len) {
  next_glShaderSource(s, n, src, len); bool discard = false; std::string text;
  for (GLsizei i = 0; i < n; ++i) text.append(src[i], len && len[i] >= 0 ? size_t(len[i]) : std::strlen(src[i]));
  for (size_t at = 0; (at = text.find("discard", at)) != std::string::npos; at += 7) { size_t line = text.rfind('\n', at); size_t comment = text.find("//", line == std::string::npos ? 0 : line); if (comment == std::string::npos || comment > at) { discard = true; break; } }
  Lock l(g_lock); discards()[s] = discard;
}
void hook_glAttachShader(GLuint p, GLuint s) { next_glAttachShader(p, s); Lock l(g_lock); programs()[p].shaders.push_back(s); }
void hook_glTransformFeedbackVaryings(GLuint p, GLsizei n, const GLchar* const* v, GLenum m) { next_glTransformFeedbackVaryings(p, n, v, m); Lock l(g_lock); programs()[p].appFeedback = n > 0; }
void hook_glLinkProgram(GLuint id) {
  next_glLinkProgram(id); Lock l(g_lock); Program& p = programs()[id]; p.capture = false; reflect(id, p);
  if (p.linked && p.skinned && !p.appFeedback && g_config.captureSkinned && ctx().version >= 3) { // relink so gl_Position can be read back
    const char* out = "gl_Position"; next_glTransformFeedbackVaryings(id, 1, &out, GL_INTERLEAVED_ATTRIBS); next_glLinkProgram(id);
    GLint ok = 0; GLR(glGetProgramiv)(id, GL_LINK_STATUS, &ok);
    if (ok) p.capture = true; else { next_glTransformFeedbackVaryings(id, 0, nullptr, GL_INTERLEAVED_ATTRIBS); next_glLinkProgram(id); }
    reflect(id, p);
  }
}
void hook_glProgramBinary(GLuint p, GLenum f, const void* b, GLsizei n) { next_glProgramBinary(p, f, b, n); Lock l(g_lock); reflect(p, programs()[p]); }
void hook_glUseProgram(GLuint p) { next_glUseProgram(p); Lock l(g_lock); ctx().program = p; }
void hook_glDeleteProgram(GLuint p) { next_glDeleteProgram(p); Lock l(g_lock); if (ctx().program != p) programs().erase(p); }
void hook_glUniformBlockBinding(GLuint p, GLuint i, GLuint b) { next_glUniformBlockBinding(p, i, b); Lock l(g_lock); auto& v = programs()[p].blockBinding; if (i < v.size()) v[i] = b; }

void storeUniform(GLuint program, GLint location, GLsizei n, const float* v, int components, bool transpose = false) {
  if (location < 0 || !v) return;
  Lock l(g_lock); auto it = programs().find(program); if (it == programs().end()) return;
  auto loc = it->second.locations.find(location); if (loc == it->second.locations.end()) return;
  Uniform& u = it->second.uniforms[size_t(loc->second.first)]; const size_t slot = components == 16 ? 16 : 4;
  for (GLsizei i = 0; i < n; ++i) { size_t at = size_t(loc->second.second + i) * slot; if (at + slot > u.value.size()) break; for (int k = 0; k < components; ++k) u.value[at + size_t(k)] = v[i * components + (transpose ? k % 4 * 4 + k / 4 : k)]; }
}
void storeSampler(GLint location, GLint v) { Lock l(g_lock); auto it = programs().find(ctx().program); if (it == programs().end()) return; auto loc = it->second.locations.find(location); if (loc != it->second.locations.end() && loc->second.second == 0) it->second.units[loc->second.first] = v; }
GLuint currentProgram() { return ctx().program; }
void hook_glUniform1i(GLint l, GLint v) { next_glUniform1i(l, v); storeSampler(l, v); }
void hook_glUniform1iv(GLint l, GLsizei n, const GLint* v) { next_glUniform1iv(l, n, v); if (n > 0 && v) storeSampler(l, v[0]); }
void hook_glUniform3f(GLint l, GLfloat x, GLfloat y, GLfloat z) { next_glUniform3f(l, x, y, z); const float v[3] = { x, y, z }; storeUniform(currentProgram(), l, 1, v, 3); }
void hook_glUniform3fv(GLint l, GLsizei n, const GLfloat* v) { next_glUniform3fv(l, n, v); storeUniform(currentProgram(), l, n, v, 3); }
void hook_glUniform4f(GLint l, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { next_glUniform4f(l, x, y, z, w); const float v[4] = { x, y, z, w }; storeUniform(currentProgram(), l, 1, v, 4); }
void hook_glUniform4fv(GLint l, GLsizei n, const GLfloat* v) { next_glUniform4fv(l, n, v); storeUniform(currentProgram(), l, n, v, 4); }
void hook_glUniformMatrix4fv(GLint l, GLsizei n, GLboolean t, const GLfloat* v) { next_glUniformMatrix4fv(l, n, t, v); storeUniform(currentProgram(), l, n, v, 16, t); }
void hook_glProgramUniform4fv(GLuint p, GLint l, GLsizei n, const GLfloat* v) { next_glProgramUniform4fv(p, l, n, v); storeUniform(p, l, n, v, 4); }
void hook_glProgramUniformMatrix4fv(GLuint p, GLint l, GLsizei n, GLboolean t, const GLfloat* v) { next_glProgramUniformMatrix4fv(p, l, n, t, v); storeUniform(p, l, n, v, 16, t); }

void hook_glActiveTexture(GLenum t) { next_glActiveTexture(t); Lock l(g_lock); ctx().unit = t - GL_TEXTURE0; }
void hook_glBindTexture(GLenum t, GLuint x) { next_glBindTexture(t, x); Lock l(g_lock); Context& c = ctx(); if (t == GL_TEXTURE_2D && c.unit < kUnits) { c.tex2D[c.unit] = x; if (x) allTextures()[x].is2D = true; } }
void setSampling(Sampling& s, GLenum name, GLint v) { if (name == GL_TEXTURE_MAG_FILTER) s.nearest = v == GL_NEAREST; else if (name == GL_TEXTURE_WRAP_S) s.clampU = v == GL_CLAMP_TO_EDGE; else if (name == GL_TEXTURE_WRAP_T) s.clampV = v == GL_CLAMP_TO_EDGE; }
void texParameter(GLenum t, GLenum n, GLint v) { Lock l(g_lock); Context& c = ctx(); if (t == GL_TEXTURE_2D && c.unit < kUnits && c.tex2D[c.unit]) setSampling(allTextures()[c.tex2D[c.unit]].sampling, n, v); }
void hook_glTexParameteri(GLenum t, GLenum n, GLint v) { next_glTexParameteri(t, n, v); texParameter(t, n, v); }
void hook_glTexParameterf(GLenum t, GLenum n, GLfloat v) { next_glTexParameterf(t, n, v); texParameter(t, n, GLint(v)); }
void hook_glTexParameteriv(GLenum t, GLenum n, const GLint* v) { next_glTexParameteriv(t, n, v); if (v) texParameter(t, n, v[0]); }
void hook_glBindSampler(GLuint u, GLuint s) { next_glBindSampler(u, s); Lock l(g_lock); if (u < kUnits) ctx().sampler[u] = s; }
void hook_glSamplerParameteri(GLuint s, GLenum n, GLint v) { next_glSamplerParameteri(s, n, v); Lock l(g_lock); setSampling(ctx().objects->samplers[s], n, v); }
void hook_glDeleteTextures(GLsizei n, const GLuint* t) { next_glDeleteTextures(n, t); Lock l(g_lock); Context& c = ctx(); for (GLsizei i = 0; i < n; ++i) if (t[i]) { allTextures().erase(t[i]); if (c.objects == g_scene) g_wanted.erase(t[i]); for (GLuint& b : c.tex2D) if (b == t[i]) b = 0; } }

size_t pixelBytes(GLenum f, GLenum t) {
  int n = 4; switch (f) { case GL_RED: case GL_ALPHA: case GL_LUMINANCE: case GL_DEPTH_COMPONENT: n = 1; break; case GL_RG: case GL_LUMINANCE_ALPHA: n = 2; break; case GL_RGB: n = 3; break; default: break; }
  switch (t) { case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_5_5_5_1: return 2; case GL_UNSIGNED_INT_2_10_10_10_REV: case GL_UNSIGNED_INT_10F_11F_11F_REV: case GL_UNSIGNED_INT_5_9_9_9_REV: case GL_UNSIGNED_INT_24_8: return 4; default: return size_t(n) * typeSize(t); }
}
// The hash comes from the uploaded bytes, so a texture keeps its hash across runs and can be tagged in the config file.
void touchTexture(GLenum target, GLint level, uint64_t region, const void* p, size_t size) {
  Context& c = ctx(); if (target != GL_TEXTURE_2D || level != 0 || c.unit >= kUnits || !c.tex2D[c.unit]) return;
  TextureObj& t = allTextures()[c.tex2D[c.unit]];
  if (GLuint unpack = c.version >= 3 ? c.bound[GL_PIXEL_UNPACK_BUFFER] : 0) { auto& b = buffers()[unpack]; size_t at = reinterpret_cast<size_t>(p); if (at + size > b.data.size()) return; p = b.data.data() + at; }
  else if (!p) return;
  t.hash = hashBytes(p, size, hashValue(region, t.hash)); t.failed = false;
}
size_t uploadBytes(GLsizei w, GLsizei h, GLenum f, GLenum ty) {
  GLint align = 4, row = 0; GLR(glGetIntegerv)(GL_UNPACK_ALIGNMENT, &align); if (ctx().version >= 3) GLR(glGetIntegerv)(GL_UNPACK_ROW_LENGTH, &row);
  size_t bpp = pixelBytes(f, ty), line = size_t(row > 0 ? row : w) * bpp; line = (line + size_t(align) - 1) / size_t(align) * size_t(align); return h > 0 ? line * size_t(h - 1) + size_t(w) * bpp : 0;
}
void defineTexture(GLenum target, GLint level, GLenum internal, GLsizei w, GLsizei h) { Context& c = ctx(); if (target != GL_TEXTURE_2D || level != 0 || c.unit >= kUnits || !c.tex2D[c.unit]) return; TextureObj& t = allTextures()[c.tex2D[c.unit]]; t.width = uint32_t(w); t.height = uint32_t(h); t.internal = internal; t.hash = 0; t.failed = false; t.is2D = true; }
uint64_t region(GLint x, GLint y, GLsizei w, GLsizei h) { return uint64_t(uint16_t(x)) | uint64_t(uint16_t(y)) << 16 | uint64_t(uint16_t(w)) << 32 | uint64_t(uint16_t(h)) << 48; }
void hook_glTexImage2D(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty, const void* p) { next_glTexImage2D(t, l, i, w, h, b, f, ty, p); Lock k(g_lock); defineTexture(t, l, GLenum(i), w, h); touchTexture(t, l, region(0, 0, w, h), p, uploadBytes(w, h, f, ty)); }
void hook_glTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const void* p) { next_glTexSubImage2D(t, l, x, y, w, h, f, ty, p); Lock k(g_lock); touchTexture(t, l, region(x, y, w, h), p, uploadBytes(w, h, f, ty)); }
void hook_glTexStorage2D(GLenum t, GLsizei l, GLenum i, GLsizei w, GLsizei h) { next_glTexStorage2D(t, l, i, w, h); Lock k(g_lock); defineTexture(t, 0, i, w, h); }
void hook_glCompressedTexImage2D(GLenum t, GLint l, GLenum i, GLsizei w, GLsizei h, GLint b, GLsizei s, const void* p) { next_glCompressedTexImage2D(t, l, i, w, h, b, s, p); Lock k(g_lock); defineTexture(t, l, i, w, h); touchTexture(t, l, region(0, 0, w, h), p, size_t(s)); }
void hook_glCompressedTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLsizei s, const void* p) { next_glCompressedTexSubImage2D(t, l, x, y, w, h, f, s, p); Lock k(g_lock); touchTexture(t, l, region(x, y, w, h), p, size_t(s)); }

void hook_glBindFramebuffer(GLenum t, GLuint f) { next_glBindFramebuffer(t, f); Lock l(g_lock); Context& c = ctx(); if (t != GL_READ_FRAMEBUFFER) c.drawFbo = f; if (t != GL_DRAW_FRAMEBUFFER) c.readFbo = f; }
void hook_glDeleteFramebuffers(GLsizei n, const GLuint* f) { next_glDeleteFramebuffers(n, f); Lock l(g_lock); Context& c = ctx(); for (GLsizei i = 0; i < n; ++i) if (f[i]) { c.fbos.erase(f[i]); if (c.drawFbo == f[i]) c.drawFbo = 0; if (c.readFbo == f[i]) c.readFbo = 0; } }
void attach(GLenum t, GLenum a, bool on, GLuint texture) { Lock l(g_lock); Context& c = ctx(); if (a == GL_COLOR_ATTACHMENT0) c.fbos[t == GL_READ_FRAMEBUFFER ? c.readFbo : c.drawFbo] = { on, texture }; }
void hook_glFramebufferTexture2D(GLenum t, GLenum a, GLenum tt, GLuint x, GLint lv) { next_glFramebufferTexture2D(t, a, tt, x, lv); attach(t, a, x != 0, tt == GL_TEXTURE_2D ? x : 0); }
void hook_glFramebufferRenderbuffer(GLenum t, GLenum a, GLenum rt, GLuint r) { next_glFramebufferRenderbuffer(t, a, rt, r); attach(t, a, r != 0, 0); }
void hook_glClear(GLbitfield m) { next_glClear(m); Lock l(g_lock); Context& c = ctx(); if ((m & GL_DEPTH_BUFFER_BIT) && !(m & GL_COLOR_BUFFER_BIT) && c.objects == g_scene && !g_records.empty()) { c.front = true; c.clearedFbo = c.drawFbo; } }
void hook_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { next_glViewport(x, y, w, h); Lock l(g_lock); Context& c = ctx(); c.viewport[0] = x; c.viewport[1] = y; c.viewport[2] = w; c.viewport[3] = h; }
void setCap(GLenum cap, bool on) { Lock l(g_lock); Context& c = ctx(); if (cap == GL_BLEND) c.blend = on; else if (cap == GL_DEPTH_TEST) c.depthTest = on; else if (cap == GL_CULL_FACE) c.cull = on; }
void hook_glEnable(GLenum c) { next_glEnable(c); setCap(c, true); }
void hook_glDisable(GLenum c) { next_glDisable(c); setCap(c, false); }
void hook_glBlendFunc(GLenum s, GLenum d) { next_glBlendFunc(s, d); Lock l(g_lock); ctx().src = s; ctx().dst = d; }
void hook_glBlendFuncSeparate(GLenum s, GLenum d, GLenum sa, GLenum da) { next_glBlendFuncSeparate(s, d, sa, da); Lock l(g_lock); ctx().src = s; ctx().dst = d; }
void hook_glCullFace(GLenum m) { next_glCullFace(m); Lock l(g_lock); ctx().cullFace = m; }
void hook_glFrontFace(GLenum m) { next_glFrontFace(m); Lock l(g_lock); ctx().frontFace = m; }
void hook_glDepthMask(GLboolean f) { next_glDepthMask(f); Lock l(g_lock); ctx().depthMask = f; }
void hook_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { next_glColorMask(r, g, b, a); Lock l(g_lock); ctx().colorMask = r || g || b; }

void hook_glDrawArrays(GLenum m, GLint f, GLsizei n) { if (onDraw({ m, n, f, 0, nullptr, 0, 1 })) next_glDrawArrays(m, f, n); }
void hook_glDrawElements(GLenum m, GLsizei n, GLenum t, const void* i) { if (onDraw({ m, n, 0, t, i, 0, 1 })) next_glDrawElements(m, n, t, i); }
void hook_glDrawRangeElements(GLenum m, GLuint s, GLuint e, GLsizei n, GLenum t, const void* i) { if (onDraw({ m, n, 0, t, i, 0, 1 })) next_glDrawRangeElements(m, s, e, n, t, i); }
void hook_glDrawElementsBaseVertex(GLenum m, GLsizei n, GLenum t, const void* i, GLint b) { if (onDraw({ m, n, 0, t, i, b, 1 })) next_glDrawElementsBaseVertex(m, n, t, i, b); }
void hook_glDrawArraysInstanced(GLenum m, GLint f, GLsizei n, GLsizei c) { if (onDraw({ m, n, f, 0, nullptr, 0, c })) next_glDrawArraysInstanced(m, f, n, c); }
void hook_glDrawElementsInstanced(GLenum m, GLsizei n, GLenum t, const void* i, GLsizei c) { if (onDraw({ m, n, 0, t, i, 0, c })) next_glDrawElementsInstanced(m, n, t, i, c); }

} // namespace

std::string rpm_menu::report() { return reportText(); }
#ifndef __ANDROID__
extern "C" __attribute__((visibility("default"))) const char* remix_test_report() { static std::string text; text = reportText(); return text.c_str(); } // for preload.cpp
#endif

extern "C" {
// Android's GLES layer interface (Android 10 and later). The loader calls Initialize once, then GetProcAddress for each entry point.
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_MenuTouch(uint32_t action, float x, float y) {
  if (action > 3 || !(x >= -1 && x <= 2) || !(y >= -1 && y <= 2)) return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  rpm_menu::touch(int(action), x, y); return REMIXAPI_ERROR_CODE_SUCCESS;
}
void AndroidGLESLayer_Initialize(void* layer, void* (*next)(void*, const char*)) { g_resolve = next; g_resolveUser = layer; logf("Remix Plus Mobile layer loaded"); }
void* AndroidGLESLayer_GetProcAddress(const char* name, RemixProc next) {
  for (const RemixHook& h : kHooks) if (!std::strcmp(h.name, name)) { if (!next) return nullptr; *h.next = next; return reinterpret_cast<void*>(h.replacement); }
  return reinterpret_cast<void*>(next);
}
}
