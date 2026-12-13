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

#include "rtx_free_camera_math.h"
#include "rtx_option.h"
#include "../../util/util_keybind.h"

namespace dxvk {

  // A camera of its own in world space, which the user flies through the scene.
  // It starts where the game's camera is and does not follow it afterwards.
  // Input is read once per menu frame and applied once per rendered frame, both on the render thread.
  // See documentation/FreeCamera.md.
  class RtFreeCamera {
  public:
    enum class WorldUp : int {
      GameSettings = 0,
      Y,
      Z,
    };

    RTX_OPTION("rtx.freeCam", float, mouseSensitivity, 0.1f,
               "How far the free camera turns when the mouse moves, in degrees per pixel.\n"
               "It does not depend on the frame rate.");
    RTX_OPTION("rtx.freeCam", WorldUp, worldUp, WorldUp::GameSettings,
               "Which way is up for the free camera. Change it when turning left and right tilts the horizon.\n"
               "0: From the game settings (rtx.zUp), 1: Y, 2: Z.");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyJumpToGameCamera, {VirtualKey{VK_HOME}},
               "Moves the free camera to where the game's camera is now.\nExample override: 'rtx.freeCam.keyJumpToGameCamera = P'");

    struct View {
      bool active = false;
      // The view jumped, so the images of earlier frames are of no use.
      bool cut = false;
      Matrix4d viewToWorld;
    };

    // Reads the keyboard and mouse from the menu's input state.
    void readInput();

    // Advances the camera by one rendered frame and returns its view.
    View update(const Matrix4d& gameViewToWorld, bool isLHS);

    // Moves the camera with the host's render origin.
    void shiftOrigin(const Vector3& offset);

    void showImguiSettings();

  private:
    struct Input {
      // Held keys, from -1 to 1.
      Vector3d move { 0.0, 0.0, 0.0 };  // Right, up and forward.
      double turnRight = 0.0;
      double tiltUp = 0.0;
      bool fast = false;

      // Mouse movement since the last rendered frame, in pixels.
      double mouseRight = 0.0;
      double mouseDown = 0.0;
    };

    void start(const Matrix4d& gameViewToWorld, const free_camera::ViewConvention& convention);
    free_camera::CameraMotion takeMotion();
    Vector3d getWorldUp() const;

    bool m_active = false;
    bool m_jumpToGameCamera = false;
    free_camera::CameraPose m_pose;
    // The game camera's up direction when the free camera started.
    Vector3d m_startUp { 0.0, 0.0, 1.0 };
    Input m_input;
  };

}
