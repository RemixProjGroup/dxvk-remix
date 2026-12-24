// Android's GLES layer interface (developer.android.com/ndk/guides/rootless-debug-gles), the wrapper's only way in.
#pragma once
typedef void (*RemixProc)();

extern "C" {
__attribute__((visibility("default"))) void AndroidGLESLayer_Initialize(void* layer, void* (*next)(void* layer, const char* name));
__attribute__((visibility("default"))) void* AndroidGLESLayer_GetProcAddress(const char* name, RemixProc next);
}
