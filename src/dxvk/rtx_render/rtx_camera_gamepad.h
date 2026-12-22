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

#include <chrono>

#include "rtx_free_camera_math.h"

namespace dxvk {

  // Reads a gamepad for the free camera through XInput, which Windows and Wine bring along.
  class CameraGamepad {
  public:
    struct State {
      // To the right and up, from -1 to 1, without the dead zone.
      free_camera::StickPosition leftStick;
      free_camera::StickPosition rightStick;
      // From 0 to 1.
      double leftTrigger = 0.0;
      double rightTrigger = 0.0;
      // -1, 0 or 1. Right and up count as 1.
      double shoulders = 0.0;
      double dpadX = 0.0;
      double dpadY = 0.0;
    };

    // Returns the first connected gamepad's state, which is all zero without one.
    State read();
    // Whether the last read found a gamepad.
    bool isConnected() const { return m_isConnected; }

  private:
    bool m_isConnected = false;
    unsigned long m_index = 0;
    // Asking for a missing gamepad is slow, so it happens only now and then.
    std::chrono::steady_clock::time_point m_nextSearch;
  };

}
