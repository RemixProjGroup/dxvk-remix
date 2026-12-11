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

// This file includes Microsoft Detours (submodules/Detours, MIT) the way the bridge client does, and only Win32
// headers otherwise, so that Detours' windows.h does not meet the runtime's headers.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <atomic>
#include <cstring>
#include <mutex>

#include <intrin.h>

#pragma warning(push, 0)
#include "detours.cpp"
#include "creatwth.cpp"
#include "disasm.cpp"
#include "image.cpp"
#include "modules.cpp"
#pragma warning(pop)

#include "d3d9_input_hooks.h"

namespace dxvk {

  namespace {
    decltype(&::GetCursorPos) g_origGetCursorPos = ::GetCursorPos;
    decltype(&::SetCursorPos) g_origSetCursorPos = ::SetCursorPos;
    decltype(&::GetAsyncKeyState) g_origGetAsyncKeyState = ::GetAsyncKeyState;
    decltype(&::GetKeyState) g_origGetKeyState = ::GetKeyState;
    decltype(&::GetKeyboardState) g_origGetKeyboardState = ::GetKeyboardState;

    HMODULE g_runtimeModule = nullptr;
    std::atomic<bool> g_held { false };
    std::mutex g_installMutex;
    bool g_installed = false;

    // The cursor position the game last read or set while its input was not held.
    std::mutex g_cursorMutex;
    POINT g_lastGameCursor {};
    bool g_lastGameCursorValid = false;
    // The cursor position echoed to the game while its input is held, which follows the game's own SetCursorPos.
    POINT g_heldCursor {};
    bool g_heldCursorValid = false;

    // The game's input is held from every caller outside the runtime, so the Remix menu keeps reading the real state.
    bool heldFrom(void* returnAddress) {
      if (!g_held.load(std::memory_order_relaxed)) {
        return false;
      }
      HMODULE caller = nullptr;
      GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<LPCWSTR>(returnAddress), &caller);
      return caller != g_runtimeModule;
    }

    BOOL WINAPI hookedGetCursorPos(LPPOINT pPoint) {
      if (pPoint == nullptr) {
        return g_origGetCursorPos(pPoint);
      }
      if (heldFrom(_ReturnAddress())) {
        std::lock_guard lock(g_cursorMutex);
        if (g_heldCursorValid) {
          *pPoint = g_heldCursor;
          return TRUE;
        }
      }
      const BOOL result = g_origGetCursorPos(pPoint);
      if (result && !g_held.load(std::memory_order_relaxed)) {
        std::lock_guard lock(g_cursorMutex);
        g_lastGameCursor = *pPoint;
        g_lastGameCursorValid = true;
      }
      return result;
    }

    BOOL WINAPI hookedSetCursorPos(int x, int y) {
      if (heldFrom(_ReturnAddress())) {
        // The game recenters its cursor for mouse look. Only its echo moves, so the menu keeps the real cursor.
        std::lock_guard lock(g_cursorMutex);
        g_heldCursor = { x, y };
        g_heldCursorValid = true;
        return TRUE;
      }
      const BOOL result = g_origSetCursorPos(x, y);
      if (result && !g_held.load(std::memory_order_relaxed)) {
        std::lock_guard lock(g_cursorMutex);
        g_lastGameCursor = { x, y };
        g_lastGameCursorValid = true;
      }
      return result;
    }

    SHORT WINAPI hookedGetAsyncKeyState(int key) {
      return heldFrom(_ReturnAddress()) ? 0 : g_origGetAsyncKeyState(key);
    }

    SHORT WINAPI hookedGetKeyState(int key) {
      return heldFrom(_ReturnAddress()) ? 0 : g_origGetKeyState(key);
    }

    BOOL WINAPI hookedGetKeyboardState(PBYTE pKeyState) {
      if (pKeyState != nullptr && heldFrom(_ReturnAddress())) {
        std::memset(pKeyState, 0, 256);
        return TRUE;
      }
      return g_origGetKeyboardState(pKeyState);
    }
  }

  bool installInputHooks() {
    std::lock_guard lock(g_installMutex);
    if (g_installed) {
      return true;
    }
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&installInputHooks), &g_runtimeModule);
    if (DetourTransactionBegin() != NO_ERROR) {
      return false;
    }
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(&reinterpret_cast<PVOID&>(g_origGetCursorPos), reinterpret_cast<PVOID>(hookedGetCursorPos));
    DetourAttach(&reinterpret_cast<PVOID&>(g_origSetCursorPos), reinterpret_cast<PVOID>(hookedSetCursorPos));
    DetourAttach(&reinterpret_cast<PVOID&>(g_origGetAsyncKeyState), reinterpret_cast<PVOID>(hookedGetAsyncKeyState));
    DetourAttach(&reinterpret_cast<PVOID&>(g_origGetKeyState), reinterpret_cast<PVOID>(hookedGetKeyState));
    DetourAttach(&reinterpret_cast<PVOID&>(g_origGetKeyboardState), reinterpret_cast<PVOID>(hookedGetKeyboardState));
    g_installed = DetourTransactionCommit() == NO_ERROR;
    return g_installed;
  }

  void uninstallInputHooks() {
    std::lock_guard lock(g_installMutex);
    if (!g_installed) {
      return;
    }
    holdGameInput(false);
    if (DetourTransactionBegin() != NO_ERROR) {
      return;
    }
    DetourUpdateThread(GetCurrentThread());
    DetourDetach(&reinterpret_cast<PVOID&>(g_origGetCursorPos), reinterpret_cast<PVOID>(hookedGetCursorPos));
    DetourDetach(&reinterpret_cast<PVOID&>(g_origSetCursorPos), reinterpret_cast<PVOID>(hookedSetCursorPos));
    DetourDetach(&reinterpret_cast<PVOID&>(g_origGetAsyncKeyState), reinterpret_cast<PVOID>(hookedGetAsyncKeyState));
    DetourDetach(&reinterpret_cast<PVOID&>(g_origGetKeyState), reinterpret_cast<PVOID>(hookedGetKeyState));
    DetourDetach(&reinterpret_cast<PVOID&>(g_origGetKeyboardState), reinterpret_cast<PVOID>(hookedGetKeyboardState));
    g_installed = DetourTransactionCommit() != NO_ERROR;
  }

  void holdGameInput(bool held) {
    if (!g_installed || g_held.load(std::memory_order_relaxed) == held) {
      return;
    }
    std::lock_guard lock(g_cursorMutex);
    if (held) {
      // The game's next reads return where it last saw the cursor, so it sees no movement while the menu is open.
      if (!g_lastGameCursorValid) {
        g_lastGameCursorValid = g_origGetCursorPos(&g_lastGameCursor) != FALSE;
      }
      g_heldCursor = g_lastGameCursor;
      g_heldCursorValid = g_lastGameCursorValid;
    } else if (g_heldCursorValid) {
      // The cursor goes back to what the game was last told, so its first delta after the menu is zero.
      g_origSetCursorPos(g_heldCursor.x, g_heldCursor.y);
    }
    g_held.store(held, std::memory_order_relaxed);
  }

  namespace {
    // Returns true while the process exits, when the other threads are already gone and may have left a lock held.
    // It runs on DLL_PROCESS_DETACH, so it holds no function-local static.
    // The thread-safe initialization of one reads this module's thread-local storage, which can fault there.
    bool processExiting() {
      typedef BOOLEAN(NTAPI* PFN_RtlDllShutdownInProgress)();
      const auto shutdownInProgress = reinterpret_cast<PFN_RtlDllShutdownInProgress>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress"));
      return shutdownInProgress != nullptr && shutdownInProgress();
    }

    // The hooks point into this module, so they are removed when a host unloads it, as
    // remixapi_lib_shutdownAndUnloadRemixDll does. The CRT runs this destructor on DLL_PROCESS_DETACH.
    // A host that never held its input never installed the hooks, and then nothing runs here.
    struct InputHookUnloadGuard {
      ~InputHookUnloadGuard() {
        if (g_installed && !processExiting()) {
          uninstallInputHooks();
        }
      }
    } g_unloadGuard;
  }

}
