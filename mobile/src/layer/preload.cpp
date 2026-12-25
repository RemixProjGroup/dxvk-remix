// Desktop Linux: plays the part of Android's layer loader. It exports the hooked gl* and egl* names, so LD_PRELOAD puts the
// layer in front of Mesa through the same two entry points Android calls. Tests only.
#include "gles_layer.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>
#include <dlfcn.h>
#include <EGL/egl.h>
#include <GLES3/gl32.h>

// REMIX_TEST_SCRIPT names a file of "FRAME touch ACTION X Y", "FRAME shot FILE.ppm" and "FRAME report" lines, the finger and the eye of the tests.
extern "C" int remixapi_mobile_MenuTouch(unsigned action, float x, float y);
extern "C" const char* remix_test_report();
static void* driver(void*, const char* name);
static EGLBoolean scriptedSwap(EGLDisplay d, EGLSurface s) {
  static int frame = 0; static const std::vector<std::string> script = [] { std::vector<std::string> v; if (FILE* f = std::fopen(std::getenv("REMIX_TEST_SCRIPT"), "r")) { char b[512]; while (std::fgets(b, sizeof(b), f)) v.push_back(b); std::fclose(f); } return v; }();
  for (auto& line : script) {
    int at; unsigned action; float x, y; char path[400];
    if (std::sscanf(line.c_str(), "%d touch %u %f %f", &at, &action, &x, &y) == 4) { if (at == frame) remixapi_mobile_MenuTouch(action, x, y); }
    else if (std::sscanf(line.c_str(), "%d shot %399s", &at, path) == 2 && at == frame) {
      EGLint w = 0, h = 0; eglQuerySurface(d, s, EGL_WIDTH, &w); eglQuerySurface(d, s, EGL_HEIGHT, &h); std::vector<unsigned char> p(size_t(w) * size_t(h) * 4); glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, p.data());
      if (FILE* f = std::fopen(path, "wb")) { std::fprintf(f, "P6 %d %d 255\n", w, h); for (int r = h - 1; r >= 0; --r) for (int c = 0; c < w; ++c) std::fwrite(&p[size_t(r * w + c) * 4], 1, 3, f); std::fclose(f); }
    }
  }
  for (auto& line : script) { int at; char word[8] = {}; if (std::sscanf(line.c_str(), "%d %7s", &at, word) == 2 && at == frame && !std::strcmp(word, "report")) std::printf("%s", remix_test_report()); }
  ++frame; static auto next = reinterpret_cast<EGLBoolean (*)(EGLDisplay, EGLSurface)>(dlsym(dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL), "eglSwapBuffers"));
  return next(d, s);
}
static void* driver(void*, const char* name) {
  if (!std::strcmp(name, "eglSwapBuffers") && std::getenv("REMIX_TEST_SCRIPT")) return reinterpret_cast<void*>(scriptedSwap);
  static void* egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
  static void* gles = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_LOCAL);
  void* p = dlsym(egl, name);
  return p ? p : dlsym(gles, name);
}
static void* layered(const char* name) {
  static const std::map<std::string, void*> table = [] {
    std::map<std::string, void*> t; AndroidGLESLayer_Initialize(nullptr, driver);
#define FORWARD(ret, fn, params, args) t[#fn] = AndroidGLESLayer_GetProcAddress(#fn, reinterpret_cast<RemixProc>(driver(nullptr, #fn)));
#include "hooks.inl"
#undef FORWARD
    return t;
  }();
  auto it = table.find(name);
  return it == table.end() ? nullptr : it->second;
}

#define EXPORT extern "C" __attribute__((visibility("default")))
#define FORWARD(ret, name, params, args) EXPORT ret name params { static auto hook_ = reinterpret_cast<ret (*) params>(layered(#name)); return hook_ args; }
#include "hooks.inl"

EXPORT __eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* name) {
  if (void* p = layered(name)) return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(p);
  static auto next = reinterpret_cast<__eglMustCastToProperFunctionPointerType (*)(const char*)>(driver(nullptr, "eglGetProcAddress"));
  return next(name);
}
