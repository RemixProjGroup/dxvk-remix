/*
 * Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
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
#include "pch.h"
#include "display_mode.h"

#include "util_monitor.h"
#include "log/log.h"

#include <mutex>

using namespace bridge_util;

namespace {
  // How long an answer from Windows is used while the primary monitor keeps its size.
  // Only a change of nothing but the refresh rate is noticed this late.
  constexpr ULONGLONG kRefreshMs = 250;

  struct CachedMode {
    std::mutex mutex;
    bool valid = false;
    ULONGLONG tick = 0;
    int screenWidth = 0;
    int screenHeight = 0;
    D3DDISPLAYMODEEX mode = { };
  };

  CachedMode gCachedMode;
}

HRESULT getPrimaryDisplayMode(D3DDISPLAYMODEEX* pMode, D3DDISPLAYROTATION* pRotation) {
  if (pMode == nullptr && pRotation == nullptr) {
    return D3DERR_INVALIDCALL;
  }

  if (pRotation != nullptr) {
    *pRotation = D3DDISPLAYROTATION_IDENTITY;
  }

  if (pMode == nullptr) {
    return D3D_OK;
  }

  // The screen size is read from memory that Windows shares with every process. Asking for the mode takes far longer.
  const ULONGLONG now = GetTickCount64();
  const int screenWidth = GetSystemMetrics(SM_CXSCREEN);
  const int screenHeight = GetSystemMetrics(SM_CYSCREEN);

  std::lock_guard lock(gCachedMode.mutex);
  if (!gCachedMode.valid || now - gCachedMode.tick >= kRefreshMs ||
      gCachedMode.screenWidth != screenWidth || gCachedMode.screenHeight != screenHeight) {
    DEVMODEW devMode = { };
    devMode.dmSize = sizeof(devMode);
    if (!GetMonitorDisplayMode(GetDefaultMonitor(), ENUM_CURRENT_SETTINGS, &devMode)) {
      Logger::err("Failed to read the display mode of the primary monitor.");
      return D3DERR_INVALIDCALL;
    }

    gCachedMode.mode.Size = sizeof(D3DDISPLAYMODEEX);
    gCachedMode.mode.Width = devMode.dmPelsWidth;
    gCachedMode.mode.Height = devMode.dmPelsHeight;
    gCachedMode.mode.RefreshRate = devMode.dmDisplayFrequency;
    gCachedMode.mode.Format = D3DFMT_X8R8G8B8;
    gCachedMode.mode.ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    gCachedMode.screenWidth = screenWidth;
    gCachedMode.screenHeight = screenHeight;
    gCachedMode.tick = now;
    gCachedMode.valid = true;
  }

  *pMode = gCachedMode.mode;
  return D3D_OK;
}

HRESULT getPrimaryDisplayMode(D3DDISPLAYMODE* pMode) {
  if (pMode == nullptr) {
    return D3DERR_INVALIDCALL;
  }

  D3DDISPLAYMODEEX mode = { };
  const HRESULT hresult = getPrimaryDisplayMode(&mode, nullptr);
  if (SUCCEEDED(hresult)) {
    pMode->Width = mode.Width;
    pMode->Height = mode.Height;
    pMode->RefreshRate = mode.RefreshRate;
    pMode->Format = mode.Format;
  }
  return hresult;
}
