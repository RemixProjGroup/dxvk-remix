/*
* Copyright (c) 2021-2023, NVIDIA CORPORATION. All rights reserved.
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

#include <atomic>
#include "../../util/rc/util_rc.h"
#include "../../util/rc/util_rc_ptr.h"
#include "rtx_common_object.h"
#include "rtx_option.h"

namespace dxvk {

// Declared here so GameOverlay can befriend the hook, which uses m_hwnd.
class GameOverlay;
namespace fork_hooks {
  void overlayInputForward(
    GameOverlay& overlay, HWND gameHwnd, UINT msg, WPARAM wParam, LPARAM lParam);
}

  class GameOverlay : public RcObject {
    friend void fork_hooks::overlayInputForward(
      GameOverlay&, HWND, UINT, WPARAM, LPARAM);
  public:
    RTX_OPTION("rtx", bool, holdGameInputInNativeHosts, false,
               "Holds the game's mouse and keyboard input while the Remix menu is open or the free camera is being moved, in games that load Remix in their own process "
               "(64-bit games and Remix API hosts). "
               "The game sees a still cursor and no pressed keys, and its window gets no key presses, mouse moves, clicks or raw input. "
               "Key and button releases still reach it, so no key stays stuck. "
               "Games that read input through DirectInput or buffered raw input are not held. "
               "On, the game also gets its own keyboard messages the rest of the time, which the menu's raw input otherwise suppresses. "
               "Needs rtx.blockInputToGameInUI for the menu and rtx.freeCam.holdGameInput for the free camera. Has no effect with the bridge. Read when the game starts.");

    GameOverlay() = delete;

    GameOverlay(const char* className, class ImGUI* pImgui);
    ~GameOverlay();

    HWND hwnd() const {  return m_hwnd; }

    void update(HWND gameHwnd);

    void gameWndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT overlayWndProc(HWND, UINT, WPARAM, LPARAM);

    // Returns rtx.holdGameInputInNativeHosts as read at start, since the hooks and the overlay's raw input registration
    // are set up once. Always false with the bridge.
    static bool holdsNativeGameInput();

    // Any thread. Adds a mouse movement that came as raw input, in this window or in the game's.
    void addRawMouseMovement(const RAWMOUSE& mouse);
    // Returns the movement since the last call.
    // Returns false when the mouse has not moved as raw input for a while.
    bool takeRawMouseMovement(double& right, double& down);

    bool isOurForeground() const;

    // Whether raw input (Path B, WM_INPUT on the overlay window) arrived within kRawInputRecencyMs.
    // overlayInputForward skips keyboard and mouse on the game WndProc fallback (Path A) while it did, so
    // ImGui never gets an event twice. When raw input goes silent, such as when the plugin HUD takes focus,
    // Path A picks up.
    bool isRawInputRecent() const {
      const uint64_t last = m_lastRawInputTickMs.load(std::memory_order_relaxed);
      if (last == 0) {
        return false;
      }
      return (GetTickCount64() - last) < kRawInputRecencyMs;
    }

    void setDebugDraw(bool enable, BYTE alpha = 96) {
      m_debugDraw = enable;
      m_debugAlpha = alpha;
      if (m_hwnd) {
        // Make it visible if debugging; invisible if not.
        SetLayeredWindowAttributes(m_hwnd, 0, m_debugAlpha, ULW_ALPHA);
        InvalidateRect(m_hwnd, nullptr, TRUE);
      }
    }

  private:
    void windowThreadMain();

    void show();
    void hide();

    HWND m_gameHwnd = nullptr;

    std::atomic<HWND> m_hwnd { 0 };
    std::atomic<bool> m_running { true };
    std::thread m_thread;
    const char* m_className;

    ImGUI* m_pImgui = nullptr;
    UINT m_w = 1, m_h = 1;

    bool  m_mouseInsideOverlay = false;

    bool  m_debugDraw = false;
    BYTE  m_debugAlpha = 96;
    RECT  m_lastRect { 0,0,0,0 };

    // Raw-input liveness gate (see isRawInputRecent() above).
    static constexpr uint64_t kRawInputRecencyMs = 100;
    std::atomic<uint64_t> m_lastRawInputTickMs { 0 };

    static constexpr uint64_t kRawMouseRecencyMs = 1000;
    std::atomic<uint64_t> m_lastRawMouseTickMs { 0 };
    std::atomic<int32_t> m_rawMouseRight { 0 };
    std::atomic<int32_t> m_rawMouseDown { 0 };
  };
}