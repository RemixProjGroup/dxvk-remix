// Starts RemixTouch.java inside the game. Its bytecode travels in this library, so nothing has to be added to the game's APK.
#include "menu.h"
#if defined(__ANDROID__) || defined(REMIX_MOBILE_JNI_TEST)
#include <jni.h>
#include <dlfcn.h>
#include <atomic>
#include <cstdint>

namespace rpm { void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2))); }
namespace {
const unsigned char kDex[] = {
#include "RemixTouch.dex.inc"
};
std::atomic<JavaVM*> g_vm{ nullptr };

void JNICALL nativeTouch(JNIEnv*, jclass, jint action, jfloat x, jfloat y) { rpm_menu::touch(action, x, y); }
jboolean JNICALL nativeRegion(JNIEnv* env, jclass, jfloatArray out) { const rpm_menu::Region r = rpm_menu::region(); const jfloat v[4] = { r.x0, r.y0, r.x1, r.y1 }; env->SetFloatArrayRegion(out, 0, 4, v); return r.visible; }
void JNICALL nativeDisplay(JNIEnv*, jclass, jfloat dp, jfloat l, jfloat t, jfloat r, jfloat b) { rpm_menu::display({ dp, l, t, r, b }); }

jstring JNICALL nativeReport(JNIEnv* env, jclass) { return env->NewStringUTF(rpm_menu::report().c_str()); }

JavaVM* findVm() {
  if (g_vm) return g_vm;
  using Get = jint (*)(JavaVM**, jsize, jsize*);
  void* helper = dlopen("libnativehelper.so", RTLD_NOW); // public since Android 12
  auto get = reinterpret_cast<Get>(dlsym(helper ? helper : RTLD_DEFAULT, "JNI_GetCreatedJavaVMs"));
  JavaVM* vm = nullptr; jsize n = 0;
  return get && get(&vm, 1, &n) == JNI_OK && n > 0 ? vm : nullptr;
}

const char* startJava(JNIEnv* env) {
  jclass buffer = env->FindClass("java/nio/ByteBuffer"), loader = env->FindClass("java/lang/ClassLoader"), memory = buffer && loader ? env->FindClass("dalvik/system/InMemoryDexClassLoader") : nullptr;
  if (!memory) return "InMemoryDexClassLoader";
  jobject parent = env->CallStaticObjectMethod(loader, env->GetStaticMethodID(loader, "getSystemClassLoader", "()Ljava/lang/ClassLoader;")); if (env->ExceptionCheck()) return "system class loader";
  jobject bytes = env->NewDirectByteBuffer(const_cast<unsigned char*>(kDex), sizeof(kDex));
  jobject own = env->NewObject(memory, env->GetMethodID(memory, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V"), bytes, parent); if (env->ExceptionCheck() || !own) return "loading the menu class";
  auto touch = static_cast<jclass>(env->CallObjectMethod(own, env->GetMethodID(loader, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;"), env->NewStringUTF("remixplus.mobile.RemixTouch"))); if (env->ExceptionCheck() || !touch) return "finding the menu class";
  const JNINativeMethod methods[] = { { const_cast<char*>("nativeTouch"), const_cast<char*>("(IFF)V"), reinterpret_cast<void*>(nativeTouch) }, { const_cast<char*>("nativeRegion"), const_cast<char*>("([F)Z"), reinterpret_cast<void*>(nativeRegion) }, { const_cast<char*>("nativeDisplay"), const_cast<char*>("(FFFFF)V"), reinterpret_cast<void*>(nativeDisplay) },
    { const_cast<char*>("nativeReport"), const_cast<char*>("()Ljava/lang/String;"), reinterpret_cast<void*>(nativeReport) } };
  if (env->RegisterNatives(touch, methods, 4) != JNI_OK) return "native methods";
  env->CallStaticVoidMethod(touch, env->GetStaticMethodID(touch, "start", "()V")); if (env->ExceptionCheck()) return "starting";
  env->NewGlobalRef(touch); // stays loaded with the library
  return nullptr;
}
} // namespace

extern "C" __attribute__((visibility("default"))) jint JNICALL JNI_OnLoad(JavaVM* vm, void*) { g_vm = vm; return JNI_VERSION_1_6; } // only when the game loads the library itself

namespace rpm_menu {
void startTouch() {
  static std::atomic<bool> done{ false }; if (done.exchange(true)) return; // the game and Android's windows both get here
  JavaVM* vm = findVm(); if (!vm) { rpm::logf("the menu gets no touches: no Java VM found (needs Android 12)"); return; }
  void* raw = nullptr; const bool attach = vm->GetEnv(&raw, JNI_VERSION_1_6) == JNI_EDETACHED;
#ifdef __ANDROID__
  if (attach) { JNIEnv* e = nullptr; if (vm->AttachCurrentThread(&e, nullptr) != JNI_OK) return; raw = e; }
#else
  if (attach && vm->AttachCurrentThread(&raw, nullptr) != JNI_OK) return;
#endif
  auto* env = static_cast<JNIEnv*>(raw); if (!env) return;
  const char* failed = env->PushLocalFrame(16) == JNI_OK ? startJava(env) : "local frame";
  if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
  env->PopLocalFrame(nullptr);
  if (failed) rpm::logf("the menu gets no touches: %s failed", failed);
  if (attach) vm->DetachCurrentThread();
}
} // namespace rpm_menu
#else
namespace rpm_menu { void startTouch() {} }
#endif
