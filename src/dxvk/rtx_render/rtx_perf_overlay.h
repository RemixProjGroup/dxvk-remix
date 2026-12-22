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
#pragma once

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

#include "rtx_common_object.h"
#include "rtx_option.h"
#include "rtx_perf_overlay_data.h"

struct ImFont;

namespace dxvk {

  enum class PerfOverlayCorner : int {
    TopLeft = 0,
    TopRight,
    BottomLeft,
    BottomRight
  };

  // Shows on top of the game, without an open menu, how fast it runs: the frame rate, a graph of the frame times, the
  // GPU time and the video memory (documentation/PerformanceTools.md, "The performance overlay").
  // The full version adds the most expensive GPU passes. They come from the timestamps that RtxContext takes in every
  // 30th frame for the [Perf] log line in any case, so the overlay adds no GPU timer.
  class RtxPerfOverlay : public CommonDeviceObject {
  public:
    RTX_OPTION_ARGS("rtx.perfOverlay", bool, enable, false,
                    "Shows how fast the game runs on top of the picture, also while no menu is open: frames per second, a "
                    "graph of the last 10 seconds with the slowest frame, the graphics card's time per frame and the video "
                    "memory. With frame generation on, it shows the rendered and the shown frame rate.",
                    args.flags = RtxOptionFlags::UserSetting);
    // Alt + F has no other use in Remix, and none in the overlays of the graphics drivers.
    inline static const VirtualKeys kDefaultPerfOverlayHotkey { VirtualKey { VK_MENU }, VirtualKey { 'F' } };
    RTX_OPTION_ARGS("rtx.perfOverlay", VirtualKeys, hotkey, kDefaultPerfOverlayHotkey,
                    "Shows or hides the performance overlay.\n"
                    "Example override: 'rtx.perfOverlay.hotkey = CTRL, SHIFT, F'. Key names are listed in "
                    "src/util/util_keybind.h.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx.perfOverlay", PerfOverlayCorner, corner, PerfOverlayCorner::TopLeft,
                    "The corner of the picture the performance overlay is in. 0: Top left, 1: Top right, 2: Bottom left, "
                    "3: Bottom right.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx.perfOverlay", float, scale, 1.0f,
                    "The size of the performance overlay, from 0.5 to 3. It also grows with the output resolution.",
                    args.minValue = 0.5f, args.maxValue = 3.0f, args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx.perfOverlay", bool, showPasses, false,
                    "Adds the parts of the picture that take the graphics card the most time to the performance overlay. "
                    "They are measured in every 30th frame, which the runtime does with the overlay off as well.",
                    args.flags = RtxOptionFlags::UserSetting);

    explicit RtxPerfOverlay(DxvkDevice* device);

    // Turns the overlay on or off when its keys are pressed.
    static void processHotkeys();
    // Draws the overlay's settings.
    static void showImguiSettings();

    // Counts a presented frame. Call it once per frame while the overlay is on.
    // Returns true when the numbers changed, which they do twice per second so that they can be read.
    bool onFrame();
    // Sets the video memory that the overlay shows. A total of 0 hides that line.
    void setVideoMemory(float usedMiB, float freeMiB);
    // Draws the overlay over the picture, scaling font to fontSize pixels.
    // The insets keep it clear of a menu at the left or right edge of the picture.
    void draw(ImFont* font, float fontSize, float leftInset, float rightInset) const;

    // Takes the pass times of a measured frame, on the render thread.
    void onGpuSample(const char* const* labels, const double* ms, uint32_t count);
    // Counts the frames that frame generation adds to a rendered frame, on the render thread.
    void onFramesGenerated(uint32_t count);

  private:
    struct Numbers {
      float renderedFps = 0.0f;
      float shownFps = 0.0f;  // 0 without frame generation.
      float frameMs = 0.0f;
      float gpuMs = 0.0f;
      float gpuBusy = 0.0f;   // The share of the time in which the GPU had work, from 0 to 1.
      float usedGiB = 0.0f;
      float freeGiB = 0.0f;
    };

    void restart(std::chrono::steady_clock::time_point now);
    void drawGraph() const;
    void drawPasses() const;

    // The frame that was counted last. A gap after it means that the overlay was off.
    uint32_t m_lastFrameId = UINT32_MAX;
    std::chrono::steady_clock::time_point m_lastFrame;
    std::chrono::steady_clock::time_point m_numbersStart;
    uint32_t m_numbersFrames = 0;
    uint64_t m_gpuIdleStart = 0;
    Numbers m_numbers;
    PerfOverlayFrameHistory m_history;

    std::atomic<uint32_t> m_generatedFrames { 0 };
    mutable std::mutex m_passMutex;
    PerfOverlayPassTimes m_passTimes;
  };

}
