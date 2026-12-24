/*
 * Copyright (c) 2024, NVIDIA CORPORATION. All rights reserved.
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
#pragma once

#include <remixapi/bridge_remix_api.h>

#include "util_devicecommand.h"
#include "util_remixapi.h"

#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace remixapi {
  extern remixapi_Interface g_remix;
  // The result of the runtime API's initialization when the server started.
  extern remixapi_ErrorCode g_initStatus;
  extern HMODULE g_remix_dll;

  // Returns the runtime's export of that name, looked up once per name.
  // Returns null when the runtime has no such export, and logs it the first time.
  template<typename Pfn>
  Pfn runtimeExport(const char* name) {
    static std::unordered_map<std::string, Pfn> exports;
    if (g_remix_dll == nullptr) {
      return nullptr;
    }
    const auto found = exports.find(name);
    if (found != exports.end()) {
      return found->second;
    }
    const Pfn fn = reinterpret_cast<Pfn>(GetProcAddress(g_remix_dll, name));
    if (fn == nullptr) {
      Logger::err(std::string("[RemixApi] the runtime has no ") + name + " export");
    }
    exports.emplace(name, fn);
    return fn;
  }

  // The grade from the 16 floats the client sends: the matrix, the balance, saturation, contrast, anchor and shoulder.
  inline remixapi_ColorGradeEXT colorGradeFromFields(const float* f) {
    remixapi_ColorGradeEXT grade = {};
    grade.sType = REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT;
    grade.version = REMIXAPI_COLOR_GRADE_VERSION;
    memcpy(grade.matrix, f, sizeof(float) * 9);
    memcpy(grade.balance, f + 9, sizeof(float) * 3);
    grade.saturation = f[12];
    grade.contrast = f[13];
    grade.anchor = f[14];
    grade.shoulder = f[15];
    return grade;
  }
  // Fills the functions that the server calls without a null check, for a runtime that did not initialize its API.
  void setUnavailableInterface();

  extern IDirect3DDevice9Ex* g_device;
  extern std::mutex g_device_mutex;
  extern IDirect3DDevice9Ex* getDevice();
  
  static inline remixapi_StructType pullSType() {
    return (remixapi_StructType) DeviceBridge::get_data();
  }
  
  static inline bool pullBool() {
    const auto boolVal = (Bool)DeviceBridge::get_data();
    // Since standalone values are pushed/pulled at a DWORD resolution
    // we must mask out the lowest-most byte
    bool b = (bool)((uint32_t)boolVal & 0x00ff);
    return b;
  }
}
