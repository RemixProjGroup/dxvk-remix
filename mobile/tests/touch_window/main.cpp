// Runs RemixTouch.java through touch_android.cpp's real JNI code in a desktop JVM with stand-in android.* classes.
#include "../../src/menu/menu.h"
#include <jni.h>
#include <cstdarg>
#include <cstdio>
static rpm_menu::Region g_region{}; static rpm_menu::Display g_display; static float g_touch[4]; static std::string g_report = "no-3d\n";
namespace rpm { void logf(const char* f, ...) { va_list a; va_start(a, f); std::vprintf(f, a); std::puts(""); va_end(a); } }
namespace rpm_menu { void touch(int a, float x, float y) { g_touch[0] = float(a); g_touch[1] = x; g_touch[2] = y; ++g_touch[3]; } Region region() { return g_region; } void display(const Display& d) { g_display = d; } std::string report() { return g_report; } }
static jfloatArray give(JNIEnv* e, const float* v, int n) { jfloatArray a = e->NewFloatArray(n); e->SetFloatArrayRegion(a, 0, n, v); return a; }
static void JNICALL setRegion(JNIEnv*, jclass, jboolean v, jfloat a, jfloat b, jfloat c, jfloat d) { g_region = { v != 0, a, b, c, d }; }
static void JNICALL setReport(JNIEnv* e, jclass, jstring t) { const char* c = e->GetStringUTFChars(t, nullptr); g_report = c; e->ReleaseStringUTFChars(t, c); }
static jfloatArray JNICALL lastTouch(JNIEnv* e, jclass) { return give(e, g_touch, 4); }
static jfloatArray JNICALL lastDisplay(JNIEnv* e, jclass) { return give(e, &g_display.dp, 5); }
int main(int, char** argv) {
  JavaVM* vm; void* raw; char path[4096]; std::snprintf(path, sizeof(path), "-Djava.class.path=%s", argv[1]); JavaVMOption o{ path, nullptr }; JavaVMInitArgs args{ JNI_VERSION_1_6, 1, &o, JNI_FALSE };
  if (JNI_CreateJavaVM(&vm, &raw, &args) != JNI_OK) return 2;
  auto* env = static_cast<JNIEnv*>(raw); jclass s = env->FindClass("Scenario");
  JNINativeMethod m[] = { { (char*) "region", (char*) "(ZFFFF)V", (void*) setRegion }, { (char*) "report", (char*) "(Ljava/lang/String;)V", (void*) setReport }, { (char*) "lastTouch", (char*) "()[F", (void*) lastTouch }, { (char*) "lastDisplay", (char*) "()[F", (void*) lastDisplay } }; env->RegisterNatives(s, m, 4);
  rpm_menu::startTouch(); int failed = env->CallStaticIntMethod(s, env->GetStaticMethodID(s, "run", "()I")); if (env->ExceptionCheck()) { env->ExceptionDescribe(); failed = 1; }
  std::printf(failed ? "%d failed\n" : "touch window: all checks passed\n", failed); std::fflush(stdout); return failed != 0;
}
