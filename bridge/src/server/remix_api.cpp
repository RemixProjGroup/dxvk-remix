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

#include "remix_api.h"

#include "log/log.h"

namespace remixapi {
  remixapi_Interface g_remix = {};
  remixapi_ErrorCode g_initStatus = REMIXAPI_ERROR_CODE_NOT_INITIALIZED;
  HMODULE g_remix_dll = nullptr;
  IDirect3DDevice9Ex* g_device = nullptr;
  std::mutex g_device_mutex;

  namespace {
    template<typename... Args>
    remixapi_ErrorCode REMIXAPI_CALL notInitialized(Args...) {
      return REMIXAPI_ERROR_CODE_NOT_INITIALIZED;
    }
  }

  void setUnavailableInterface() {
    g_remix = {};
    g_remix.dxvk_RegisterD3D9Device = notInitialized;
    g_remix.CreateMaterial = notInitialized;
    g_remix.DestroyMaterial = notInitialized;
    g_remix.CreateMesh = notInitialized;
    g_remix.DestroyMesh = notInitialized;
    g_remix.DrawInstance = notInitialized;
    g_remix.CreateLight = notInitialized;
    g_remix.DestroyLight = notInitialized;
    g_remix.DrawLightInstance = notInitialized;
    g_remix.SetConfigVariable = notInitialized;
  }

  IDirect3DDevice9Ex* getDevice() {
    std::scoped_lock device_lock(g_device_mutex);
    if (g_device) {
      bridge_util::Logger::info("[RemixApi] getDevice(): success");
      return g_device;
    }

    bridge_util::Logger::info("[RemixApi] getDevice(): failed");
    return nullptr;
  }
}
