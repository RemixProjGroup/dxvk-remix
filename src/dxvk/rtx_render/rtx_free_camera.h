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
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "rtx_camera_gamepad.h"
#include "rtx_camera_path_editor.h"
#include "rtx_camera_shot.h"
#include "rtx_free_camera_math.h"
#include "rtx_option.h"
#include "../../util/util_keybind.h"

namespace dxvk {

  struct DofLens;
  class RtxScreenshot;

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

    // The shape of the finished picture, which the guides show.
    enum class FrameShape : int {
      Screen = 0,
      Wide,
      Cinema,
      CinemaWide,
      Classic,
      Square,
      Upright,
    };

    RTX_OPTION("rtx.freeCam", float, mouseSensitivity, 0.1f,
               "How far the free camera turns when the mouse moves, in degrees per mouse step, which is about one pixel.\n"
               "It does not depend on the frame rate. The camera turns slower while it is zoomed in.");
    RTX_OPTION("rtx.freeCam", WorldUp, worldUp, WorldUp::GameSettings,
               "Which way is up for the free camera. Change it when turning left and right tilts the horizon.\n"
               "0: From the game settings (rtx.zUp), 1: Y, 2: Z.");
    RTX_OPTION("rtx.freeCam", bool, keepHorizonLevel, true,
               "Keeps the horizon level while the free camera turns, and stops it before it looks straight up or down.\n"
               "Off, the camera turns around its own axes without limits, so it can loop over and fly upside down.");
    RTX_OPTION("rtx.freeCam", bool, moveForwardLevel, false,
               "Moves the free camera forward and back at the same height, wherever it looks.");
    RTX_OPTION("rtx.freeCam", float, movementSmoothing, 0.08f,
               "How softly the free camera starts and stops moving, in seconds. 0 moves and stops at once.\n"
               "Higher values suit slow, filmic moves.");
    RTX_OPTION("rtx.freeCam", float, turnSmoothing, 0.f,
               "How softly the free camera follows the mouse and the look keys, in seconds. 0 turns at once.");
    RTX_OPTION("rtx.freeCam", bool, followGameCamera, false,
               "Moves the free camera along when the game's camera moves, so it stays with a walking character.\n"
               "It keeps its own view direction.");
    RTX_OPTION("rtx.freeCam", float, blendBackSeconds, 0.f,
               "How long the view takes to glide back to the game's camera when the free camera is turned off, in seconds.\n"
               "Range 0 to 3. 0 cuts back at once.");
    RTX_OPTION("rtx.freeCam", float, glideSeconds, 1.5f,
               "How long the free camera takes to glide to a saved position, in seconds. Range 0 to 60.");
    RTX_OPTION("rtx.freeCam", std::string, folder, std::string(""),
               "The folder for the free camera's saved positions and paths. A relative path is relative to the game's executable. "
               "Empty = a CameraPaths folder next to the game's executable.");
    RTX_OPTION("rtx.freeCam", bool, hideViewModel, true,
               "Hides the first-person weapon and hands while the free camera is on.\n"
               "It needs Remix's view model support (rtx.viewModel.enable) to know them.");
    RTX_OPTION("rtx.freeCam", bool, holdGameInput, true,
               "Holds back the game's keyboard and mouse input while they move the free camera.\n"
               "It works in games that run through the bridge. Games that load Remix in their own process also need "
               "rtx.holdGameInputInNativeHosts.");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyJumpToGameCamera, {VirtualKey{VK_HOME}},
               "Moves the free camera to where the game's camera is now.\nExample override: 'rtx.freeCam.keyJumpToGameCamera = P'");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keySwitchControls, {VirtualKey{VK_MBUTTON}},
               "Hands the keyboard and mouse to the game while the free camera stays where it is, and back to the free camera.\n"
               "Example override: 'rtx.freeCam.keySwitchControls = P'");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyMoveSlower, {VirtualKey{'C'}},
               "Moves the free camera at a quarter of the speed while held.\nExample override: 'rtx.freeCam.keyMoveSlower = P'");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyRollLeft, {VirtualKey{'U'}},
               "Leans the free camera to the left.\nExample override: 'rtx.freeCam.keyRollLeft = P'");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyRollRight, {VirtualKey{'O'}},
               "Leans the free camera to the right.\nExample override: 'rtx.freeCam.keyRollRight = P'");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyLevelHorizon, {VirtualKey{'R'}},
               "Levels the free camera's horizon again.\nExample override: 'rtx.freeCam.keyLevelHorizon = P'");

    inline static const VirtualKeys kDefaultWindowKeys { VirtualKey { VK_CONTROL }, VirtualKey { VK_MENU }, VirtualKey { 'C' } };
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyToggleWindow, kDefaultWindowKeys,
               "Opens and closes the camera window, which holds all controls of the free camera.\n"
               "Example override: 'rtx.freeCam.keyToggleWindow = CTRL, F9'");

    RTX_OPTION("rtx.freeCam", VirtualKeys, keyPlayPath, {VirtualKey{'P'}},
               "Plays the camera path from the marker in the timeline, and stops it.\nExample override: 'rtx.freeCam.keyPlayPath = F8'");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyAddPathKey, {VirtualKey{'N'}},
               "Adds the free camera's view as a key to the camera path.\nExample override: 'rtx.freeCam.keyAddPathKey = F8'");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyRecordPath, {VirtualKey{'M'}},
               "Starts and stops recording the free camera's movement as a camera path.\nExample override: 'rtx.freeCam.keyRecordPath = F8'");
    RTX_OPTION("rtx.freeCam", float, secondsBetweenKeys, 3.f,
               "How long the camera takes from the last key of a path to a new one, in seconds. Range 0.1 to 60.");
    RTX_OPTION("rtx.freeCam", bool, showPathInWorld, true,
               "Draws the camera path over the picture while the camera window is open and the path does not play.\n"
               "Screenshots do not show it.");

    RTX_OPTION("rtx.freeCam", bool, guideThirds, false,
               "Draws lines at the thirds of the picture while the free camera is on. Screenshots do not show them.");
    RTX_OPTION("rtx.freeCam", bool, guideCenter, false,
               "Marks the center of the picture while the free camera is on. Screenshots do not show it.");
    RTX_OPTION("rtx.freeCam", bool, guideSafeArea, false,
               "Draws frames around 90 and 80 percent of the picture while the free camera is on, for actions and titles that "
               "every screen should show. Screenshots do not show them.");
    RTX_OPTION("rtx.freeCam", FrameShape, guideFrameShape, FrameShape::Screen,
               "Darkens what is outside of a picture of another shape while the free camera is on. Screenshots do not show it.\n"
               "0: Off, 1: 16:9, 2: 1.85:1, 3: 2.39:1, 4: 4:3, 5: 1:1, 6: 9:16.");
    RTX_OPTION("rtx.freeCam", bool, useGamepad, false,
               "Moves the free camera with a gamepad, too. The game also gets the gamepad's input, which Remix cannot hold back.");
    RTX_OPTION("rtx.freeCam", VirtualKeys, keyHideInterface, {VirtualKey{'H'}},
               "Hides everything that Remix draws over the picture while the free camera is on, and brings it back.\n"
               "Example override: 'rtx.freeCam.keyHideInterface = F8'");

    struct View {
      bool active = false;
      // The view jumped, so the images of earlier frames are of no use.
      bool cut = false;
      Matrix4d viewToWorld;
      // The vertical field of view in radians.
      float fieldOfView = 0.f;
      // The factor for the x and y scale of the game's projection that gives this field of view.
      double projectionScale = 1.0;
    };

    // What the menu knows about the window and the mouse in this frame.
    struct WindowInput {
      // The Remix menu is open. The camera window does not count.
      bool menuOpen = false;
      bool gameInForeground = false;
      // A wait screen covers the game.
      bool paused = false;
      // The mouse movement comes from the mouse itself and not from the cursor.
      bool hasRawMouse = false;
      double rawMouseRight = 0.0;
      double rawMouseDown = 0.0;
    };

    // Reads the keyboard and mouse from the menu's input state.
    void readInput(const WindowInput& window);

    // Whether the cursor is hidden and held, because the mouse turns the camera.
    bool holdsMouse() const { return m_holdsMouse; }
    // Whether the mouse turns the camera only until its right button is released.
    bool isLooking() const { return m_isLooking; }
    // Whether the game must not get keyboard and mouse input.
    bool holdsGameInput() const { return m_holdsGameInput; }

    // Advances the camera by one rendered frame and returns its view.
    View update(const Matrix4d& gameViewToWorld, bool isLHS, float gameFieldOfView);

    // Moves the camera with the host's render origin.
    // gameCameraMoved: this frame's view of the game was already around the new origin.
    void shiftOrigin(const Vector3d& shift, bool gameCameraMoved);
    // Whether the last update put the camera beside the game's camera.
    bool isPlacedByGameCamera() const { return m_isPlacedByGameCamera; }
    // Tells where the host's render origin is in the world. A host that only reports its moves starts at zero.
    void setWorldOrigin(const Vector3d& origin) { m_worldOrigin = origin; }

    // Returns the lens for the depth of field effect.
    // Returns nothing while the effect keeps its own settings.
    std::optional<DofLens> getDofLens() const;

    // The camera window shows the cursor and keeps the keyboard and mouse from the game, as the menu does.
    // So it is never open while the user plays the game.
    bool isWindowOpen() const { return m_isWindowOpen; }
    void openWindow();
    void closeWindow();

    // Whether nothing of Remix may cover the picture.
    bool isInterfaceHidden() const { return m_isInterfaceHidden; }
    void showInterface();

    // Draws the guides that are turned on over the picture.
    void showGuides() const;

    enum class MenuRequest {
      None,
      Show,
      Hide,
    };

    // Draws the camera window and returns what it asks of the Remix menu.
    MenuRequest showWindow(bool isMenuOpen, RtxScreenshot& screenshot);

    // Draws the free camera's part of the Remix menu.
    // Returns true when the user asks for the camera window.
    bool showMenuSection() const;

    // Returns whether a key of the free camera is pressed. A key that also takes a screenshot only does that.
    static bool isKeyPressed(const VirtualKeys& keys, bool isHeld = false);

    // Returns true while a short note about the camera is on the screen.
    bool getHudMessage(std::string& text, std::string& subText) const;

  private:
    static constexpr float kMaxBlendBackSeconds = 3.f;
    static constexpr float kMaxGlideSeconds = 60.f;

    enum class State {
      Off,
      Flying,
      BlendingBack,
    };

    struct Input {
      // Held keys, from -1 to 1.
      Vector3d move { 0.0, 0.0, 0.0 };  // Right, up and forward.
      double turnRight = 0.0;
      double tiltUp = 0.0;
      double rollRight = 0.0;
      double speed = 1.0;
      // Changes of the lens and the movement speed. Held buttons, from -1 to 1.
      double zoomIn = 0.0;
      double speedUp = 0.0;

      // Mouse movement since the last rendered frame.
      double mouseRight = 0.0;
      double mouseDown = 0.0;
    };

    void start(const Matrix4d& gameViewToWorld);
    void stop();
    void stopMotion();
    void fly(double seconds);
    void jumpTo(const Matrix4d& gameViewToWorld);
    Vector3d getWorldUp() const;
    double getFieldOfView() const;
    double getProjectionScale() const;
    void switchControls();
    void hideInterface();
    void addGamepadInput();
    void showSpeedMessage();
    // Zooms. With m_keepsSubjectSize, the camera moves so that the subject keeps its size.
    void setFieldOfView(double fieldOfView);
    void showControlsMessage();

    free_camera::WorldInfo getWorldInfo() const;
    free_camera::CameraLens getLens() const;
    void setLens(const free_camera::CameraLens& lens);
    // The view with its place in the world, as files and lists hold it.
    free_camera::CameraShot getShot() const;
    void setShot(const free_camera::CameraShot& shot);
    // Moves the view to a place in the world at the next rendered frame, at once or as a glide.
    void goTo(const free_camera::CameraShot& shot, double glideSeconds);
    // Returns true when the view jumped.
    bool advanceGlide(double seconds);

    void loadSavedPositions();
    void storeSavedPositions();
    void setHudMessage(const std::string& text, const std::string& subText);
    CameraPathEditor::Camera getCameraForPath() const;

    static bool hasStartOffset();
    // Whether pressing all keys of a combination presses the other combination as well.
    static bool includesKeys(const VirtualKeys& pressed, const VirtualKeys& other);
    static bool canHoldGameInput();
    static std::string describeKeys(const VirtualKeys& keys);

    // The window's parts (rtx_free_camera_window.cpp).
    std::string describeState() const;
    MenuRequest showWindowHeader(bool isMenuOpen, RtxScreenshot& screenshot);
    void showMoveTab();
    void showLensTab();
    void showViewTab();
    void showGameInputSettings();
    void showGamepadSettings();
    void showSavedPositions();
    void showExactNumbers();
    void showPathTab();
    static void showKeySettings();

    State m_state = State::Off;
    free_camera::CameraPose m_pose;
    free_camera::ViewConvention m_convention;
    // The game camera's up direction when the free camera started.
    Vector3d m_startUp { 0.0, 0.0, 1.0 };
    free_camera::TrackedMovement m_gameMovement;
    bool m_wasLevel = true;
    bool m_jumpToGameCamera = false;

    Input m_input;
    CameraGamepad m_gamepad;
    free_camera::SmoothedSpeed m_moveRight;
    free_camera::SmoothedSpeed m_moveUp;
    free_camera::SmoothedSpeed m_moveForward;
    free_camera::SmoothedTurn m_turnRight;
    free_camera::SmoothedTurn m_tiltUp;
    free_camera::SmoothedTurn m_rollRight;
    // The mouse wheel's changes to the movement speed.
    double m_speedFactor = 1.0;

    // The user gave the keyboard and mouse to the game.
    bool m_playsGame = false;
    uint32_t m_framesWithoutView = 0;
    bool m_holdsMouse = false;
    bool m_isLooking = false;
    bool m_holdsGameInput = false;

    bool m_isWindowOpen = false;
    // The window closed because the user plays the game, and opens again afterwards.
    bool m_reopensWindow = false;

    bool m_isInterfaceHidden = false;
    // The window was open when the interface was hidden.
    bool m_reopensAfterHiding = false;
    // The number in the field that the user types in. It applies once the field is left.
    double m_typedNumber = 0.0;

    // The blend back to the game's camera.
    free_camera::CameraPose m_blendStart;
    double m_blendStartFieldOfView = 0.0;
    double m_blendSeconds = 0.0;
    double m_blendTime = 0.0;

    double m_lastStepSeconds = 0.0;
    // Where the host's render origin is in the world.
    Vector3d m_worldOrigin { 0.0, 0.0, 0.0 };
    bool m_isPlacedByGameCamera = false;

    // A glide to another place. The places are in the world.
    struct Glide {
      free_camera::CameraShot start;
      free_camera::CameraShot end;
      double seconds = 0.0;
      double time = 0.0;
    };
    std::optional<Glide> m_glide;

    CameraPathEditor m_pathEditor;

    std::vector<free_camera::SavedPosition> m_savedPositions;
    bool m_hasLoadedPositions = false;
    // The last position that the user deleted, and its place in the list.
    std::optional<std::pair<size_t, free_camera::SavedPosition>> m_deletedPosition;
    std::string m_newPositionName;
    // Says what went wrong with the file of saved positions.
    std::string m_positionsProblem;

    // The lens. Without a field of view of its own, the camera uses the game's.
    std::optional<double> m_fieldOfView;
    double m_gameFieldOfView = 1.0;
    bool m_keepsSubjectSize = false;
    float m_subjectMeters = 3.f;
    bool m_hasOwnFocus = false;
    float m_focusMeters = 5.f;
    float m_fNumber = 2.8f;
    // The number of the last focus measurement that the depth of field effect holds.
    // Zero uses m_focusMeters.
    uint32_t m_heldFocus = 0;
    uint32_t m_focusMeasurements = 0;

    std::string m_hudText;
    std::string m_hudSubText;
    std::chrono::steady_clock::time_point m_hudMessageEnd;
  };

}
