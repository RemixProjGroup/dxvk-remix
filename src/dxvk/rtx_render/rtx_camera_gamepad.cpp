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

#include <windows.h>
#include <xinput.h>

#include "rtx_camera_gamepad.h"

namespace dxvk {

  namespace {
    constexpr std::chrono::seconds kSearchInterval { 2 };

    using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

    GetState loadGetState() {
      for (const wchar_t* name : { L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll" }) {
        // The library stays loaded until the process ends.
        if (const HMODULE library = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
          if (const FARPROC function = GetProcAddress(library, "XInputGetState")) {
            return reinterpret_cast<GetState>(reinterpret_cast<void*>(function));
          }
          FreeLibrary(library);
        }
      }
      return nullptr;
    }

    double triggerOf(BYTE value) {
      return value > XINPUT_GAMEPAD_TRIGGER_THRESHOLD
        ? double(value - XINPUT_GAMEPAD_TRIGGER_THRESHOLD) / double(255 - XINPUT_GAMEPAD_TRIGGER_THRESHOLD)
        : 0.0;
    }
  }

  CameraGamepad::State CameraGamepad::read() {
    static const GetState s_getState = loadGetState();
    XINPUT_STATE input {};
    if (m_isConnected) {
      m_isConnected = s_getState(m_index, &input) == ERROR_SUCCESS;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!m_isConnected && s_getState != nullptr && now >= m_nextSearch) {
      m_nextSearch = now + kSearchInterval;
      for (DWORD index = 0; index < XUSER_MAX_COUNT && !m_isConnected; index++) {
        m_isConnected = s_getState(index, &input) == ERROR_SUCCESS;
        m_index = index;
      }
    }

    State state;
    if (!m_isConnected) {
      return state;
    }
    const XINPUT_GAMEPAD& pad = input.Gamepad;
    const auto isDown = [&pad](WORD button) { return (pad.wButtons & button) != 0 ? 1.0 : 0.0; };
    state.leftStick = free_camera::stickResponse(pad.sThumbLX / 32767.0, pad.sThumbLY / 32767.0);
    state.rightStick = free_camera::stickResponse(pad.sThumbRX / 32767.0, pad.sThumbRY / 32767.0);
    state.leftTrigger = triggerOf(pad.bLeftTrigger);
    state.rightTrigger = triggerOf(pad.bRightTrigger);
    state.shoulders = isDown(XINPUT_GAMEPAD_RIGHT_SHOULDER) - isDown(XINPUT_GAMEPAD_LEFT_SHOULDER);
    state.dpadX = isDown(XINPUT_GAMEPAD_DPAD_RIGHT) - isDown(XINPUT_GAMEPAD_DPAD_LEFT);
    state.dpadY = isDown(XINPUT_GAMEPAD_DPAD_UP) - isDown(XINPUT_GAMEPAD_DPAD_DOWN);
    return state;
  }

}
