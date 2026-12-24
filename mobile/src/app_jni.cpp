// Lets the installer app ask this library what the phone's GPU can do.
#ifdef __ANDROID__
#include "remix_mobile.h"

#include <jni.h>

extern "C" __attribute__((visibility("default"))) jobjectArray JNICALL Java_remixplus_mobile_app_Phone_gpu(JNIEnv* env, jclass) {
  remixapi_MobileCaps caps{};
  caps.structSize = sizeof(caps);
  if (remixapi_mobile_GetCaps(&caps) != REMIXAPI_ERROR_CODE_SUCCESS) {
    return nullptr;
  }
  jobjectArray out = env->NewObjectArray(2, env->FindClass("java/lang/String"), nullptr);
  env->SetObjectArrayElement(out, 0, env->NewStringUTF(caps.deviceName));
  env->SetObjectArrayElement(out, 1, env->NewStringUTF(caps.missing));
  return out;
}
#endif
