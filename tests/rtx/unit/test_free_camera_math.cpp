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
// The free camera's maths (documentation/FreeCamera.md, "How it works").

#include <cmath>
#include <cstdio>
#include <string>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_free_camera_math.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_free_camera_math.log");

  namespace {
    using namespace free_camera;

    int g_checks = 0;
    int g_failures = 0;

    void expect(bool condition, const std::string& what) {
      ++g_checks;
      if (!condition) {
        std::printf("FAILED: %s\n", what.c_str());
        ++g_failures;
      }
    }

    double length3(const Vector3d& v) {
      return std::sqrt(dot(v, v));
    }

    double maxDifference(const Matrix4d& a, const Matrix4d& b) {
      double result = 0.0;
      for (uint32_t i = 0; i < 4; i++) {
        for (uint32_t j = 0; j < 4; j++) {
          result = std::max(result, std::abs(a[i][j] - b[i][j]));
        }
      }
      return result;
    }

    // A kind of game: its world, its projection and its view matrix.
    struct Game {
      bool zUp;
      bool isLHS;
      double mirror;
      double scale;
      double upSign;

      Vector3d up() const {
        return upSign * (zUp ? Vector3d { 0.0, 0.0, 1.0 } : Vector3d { 0.0, 1.0, 0.0 });
      }

      Vector3d someHeading() const {
        return normalizedOr(zUp ? Vector3d { 0.6, 0.8, 0.0 } : Vector3d { 0.6, 0.0, 0.8 }, up());
      }

      std::string name() const {
        return std::string(zUp ? "z up" : "y up") + (isLHS ? ", left-handed" : ", right-handed") +
          (mirror < 0.0 ? ", mirrored" : "") + (scale != 1.0 ? ", scaled" : "") + (upSign < 0.0 ? ", upside down" : "");
      }

      // The view-to-world matrix of a game camera with the given tilt and roll, in radians.
      Matrix4d camera(double tiltUp, double rollRight) const {
        const ViewConvention convention { isLHS ? 1.0 : -1.0, mirror, Vector3d { scale, scale, scale } };
        const CameraAxes level = axesFromLevelAngles({ someHeading(), tiltUp }, up(), convention);
        CameraAxes axes = level;
        axes.up = std::cos(rollRight) * level.up + std::sin(rollRight) * level.right;
        axes.right = std::cos(rollRight) * level.right - std::sin(rollRight) * level.up;
        return Matrix4d {
          Vector4d { scale * axes.right, 0.0 },
          Vector4d { scale * axes.up, 0.0 },
          Vector4d { scale * convention.forwardSign * axes.forward, 0.0 },
          Vector4d { 1234.5, -678.25, 90.125, 1.0 }
        };
      }
    };

    template<typename F>
    void forEachGame(F&& f) {
      for (const bool zUp : { false, true }) {
        for (const bool isLHS : { false, true }) {
          for (const double mirror : { 1.0, -1.0 }) {
            for (const double scale : { 1.0, 0.0254 }) {
              for (const double upSign : { 1.0, -1.0 }) {
                f(Game { zUp, isLHS, mirror, scale, upSign });
              }
            }
          }
        }
      }
    }

    void testRoundTrip() {
      forEachGame([](const Game& game) {
        for (const double tilt : { -1.5, -0.7, 0.0, 0.3, 1.5 }) {
          for (const double roll : { 0.0, 0.2, 3.0, -2.0 }) {
            const Matrix4d view = game.camera(tilt, roll);
            const ViewConvention convention = readConvention(view, game.isLHS);
            expect(convention.mirror == game.mirror, "the mirrored view is recognized: " + game.name());
            const Matrix4d result = viewToWorldFromPose(poseFromViewToWorld(view, convention), convention);
            expect(maxDifference(view, result) < 1e-9, "a view survives the round trip: " + game.name());
            expect(determinant(view) * determinant(result) > 0.0, "the round trip keeps the handedness: " + game.name());
          }
        }
      });
    }

    void testWorldUp() {
      forEachGame([](const Game& game) {
        const Matrix4d view = game.camera(-0.7, 0.1);
        const Vector3d up = worldUpFor(game.zUp, Vector3d { view[1].xyz() });
        expect(length3(up - game.up()) < 1e-12, "the world's up direction is found: " + game.name());
      });
    }

    // Turns by 360 degrees from a game camera that looks down and is rolled, and checks the horizon at each step.
    void testLevelTurn() {
      forEachGame([](const Game& game) {
        const Matrix4d view = game.camera(-40.0 * kDegreesToRadians, 10.0 * kDegreesToRadians);
        const ViewConvention convention = readConvention(view, game.isLHS);
        CameraPose pose = poseFromViewToWorld(view, convention);
        turnLevel(pose, 0.0, 0.0, game.up(), convention);
        const Quaternion start = pose.orientation;
        const double startTilt = levelAnglesOf(axesOf(pose, convention), game.up()).tilt;
        expect(std::abs(startTilt + 40.0 * kDegreesToRadians) < 1e-9, "leveling keeps the tilt: " + game.name());

        double worstRoll = 0.0;
        double worstTilt = 0.0;
        double worstOldRoll = 0.0;
        for (int degrees = 1; degrees <= 360; degrees++) {
          turnLevel(pose, kDegreesToRadians, 0.0, game.up(), convention);
          const CameraAxes axes = axesOf(pose, convention);
          worstRoll = std::max(worstRoll, std::abs(dot(axes.right, game.up())));
          worstTilt = std::max(worstTilt, std::abs(levelAnglesOf(axes, game.up()).tilt - startTilt));
          expect(dot(axes.up, game.up()) > 0.0, "the camera stays upright: " + game.name());

          // The formula of camera sequence files turns in the frame of the same camera without roll.
          const Matrix4d levelView = game.camera(-40.0 * kDegreesToRadians, 0.0);
          const Matrix4d old = sequenceViewToWorld(levelView, Vector3d { 0.0, 0.0, 0.0 }, degrees * kDegreesToRadians, 0.0, game.zUp);
          worstOldRoll = std::max(worstOldRoll, std::abs(dot(normalizedOr(Vector3d { old[0].xyz() }, game.up()), game.up())));
        }
        expect(worstRoll < 1e-9, "turning keeps the horizon level: " + game.name());
        expect(worstTilt < 1e-9, "turning keeps the tilt: " + game.name());
        expect(worstOldRoll > 0.6, "the formula of camera sequence files rolls the horizon: " + game.name());

        const double sameTurn = std::abs(start.x * pose.orientation.x + start.y * pose.orientation.y +
                                         start.z * pose.orientation.z + start.w * pose.orientation.w);
        expect(std::abs(sameTurn - 1.0) < 1e-9, "a full turn ends where it started: " + game.name());
      });
    }

    void testTiltLimit() {
      forEachGame([](const Game& game) {
        const Matrix4d view = game.camera(0.0, 0.0);
        const ViewConvention convention = readConvention(view, game.isLHS);
        for (const double direction : { 1.0, -1.0 }) {
          CameraPose pose = poseFromViewToWorld(view, convention);
          for (int step = 0; step < 400; step++) {
            turnLevel(pose, 0.0, direction * kDegreesToRadians, game.up(), convention);
          }
          const CameraAxes axes = axesOf(pose, convention);
          const LevelAngles angles = levelAnglesOf(axes, game.up());
          expect(std::abs(angles.tilt - direction * kMaxTilt) < 1e-9, "the tilt stops at its limit: " + game.name());
          expect(dot(axes.up, game.up()) > 0.0, "the camera does not flip over: " + game.name());
          expect(dot(angles.heading, game.someHeading()) > 0.999999, "the heading survives the limit: " + game.name());
        }

        // A game camera can look straight up or down, which has no heading of its own.
        for (const double tilt : { 0.5 * kPi, -0.5 * kPi }) {
          const Matrix4d vertical = game.camera(tilt, 0.0);
          CameraPose pose = poseFromViewToWorld(vertical, convention);
          turnLevel(pose, 0.1, 0.0, game.up(), convention);
          const Matrix4d result = viewToWorldFromPose(pose, convention);
          expect(maxDifference(result, result) == 0.0, "a vertical view gives no NaN: " + game.name());
          expect(dot(levelAnglesOf(axesOf(pose, convention), game.up()).heading, game.someHeading()) > 0.99,
                 "a vertical view keeps its heading: " + game.name());
        }
      });
    }

    // Returns where a world position appears on the screen, with right and up positive.
    Vector3d onScreen(const Matrix4d& viewToWorld, const Game& game, const Vector3d& position) {
      const Vector4d view = inverse(viewToWorld) * Vector4d { position, 1.0 };
      const double depth = (game.isLHS ? 1.0 : -1.0) * view.z;
      return Vector3d { view.x / depth, view.y / depth, depth };
    }

    void testScreenDirections() {
      forEachGame([](const Game& game) {
        const Matrix4d view = game.camera(0.2, 0.0);
        const ViewConvention convention = readConvention(view, game.isLHS);
        const CameraPose start = poseFromViewToWorld(view, convention);
        const Vector3d target = start.position + 100.0 * axesOf(start, convention).forward;

        const auto after = [&](const CameraMotion& motion) {
          CameraPose pose = start;
          moveLevel(pose, motion, game.up(), convention);
          return onScreen(viewToWorldFromPose(pose, convention), game, target);
        };
        CameraMotion motion;
        motion.turnRight = 0.1;
        expect(after(motion).x < -0.05, "turning right moves the picture left: " + game.name());
        motion = {};
        motion.tiltUp = 0.1;
        expect(after(motion).y < -0.05, "looking up moves the picture down: " + game.name());
        motion = {};
        motion.moveRight = 10.0;
        expect(after(motion).x < -0.05, "moving right moves the picture left: " + game.name());
        motion = {};
        motion.moveUp = 10.0;
        expect(after(motion).y < -0.05, "moving up moves the picture down: " + game.name());
        motion = {};
        motion.moveForward = 10.0;
        expect(after(motion).z < onScreen(view, game, target).z, "moving forward comes closer: " + game.name());
      });
    }

    void testFrameRates() {
      const Game game { true, true, 1.0, 1.0, 1.0 };
      const Matrix4d view = game.camera(-0.3, 0.0);
      const ViewConvention convention = readConvention(view, game.isLHS);
      constexpr double kSeconds = 2.0;
      const auto fly = [&](int stepsPerSecond) {
        CameraPose pose = poseFromViewToWorld(view, convention);
        const int steps = static_cast<int>(kSeconds) * stepsPerSecond;
        for (int step = 0; step < steps; step++) {
          CameraMotion motion;
          motion.moveForward = 200.0 / stepsPerSecond;
          motion.moveRight = 50.0 / stepsPerSecond;
          motion.turnRight = 1.0 / stepsPerSecond;
          motion.tiltUp = 0.2 / stepsPerSecond;
          moveLevel(pose, motion, game.up(), convention);
        }
        return pose;
      };
      const CameraPose reference = fly(100000);
      const double pathLength = std::sqrt(200.0 * 200.0 + 50.0 * 50.0) * kSeconds;
      for (const int rate : { 30, 60, 144, 1000 }) {
        const CameraPose pose = fly(rate);
        expect(length3(pose.position - reference.position) < 0.001 * pathLength, "the path is the same at " + std::to_string(rate) + " frames per second");
        expect(dot(axesOf(pose, convention).forward, axesOf(reference, convention).forward) > 1.0 - 1e-9,
               "the direction is the same at " + std::to_string(rate) + " frames per second");
      }
    }

    void testStartOffset() {
      forEachGame([](const Game& game) {
        const Matrix4d view = game.camera(0.0, 0.0);
        const ViewConvention convention = readConvention(view, game.isLHS);
        const Vector3d position { 10.0, -20.0, 30.0 };

        // The formula of camera sequence files turns by the same angles in the same directions. Its result is scaled
        // and mirrored like the view, which the angles do not depend on.
        for (const auto& angles : { Vector3d { 0.5, 0.0, 0.0 }, Vector3d { 0.0, 0.3, 0.0 }, Vector3d { -0.8, 0.25, 0.0 } }) {
          CameraPose pose = poseFromViewToWorld(view, convention);
          applyStartOffset(pose, position, angles.x, angles.y, game.up(), convention);
          const Matrix4d expected = sequenceViewToWorld(view, position, angles.x, angles.y, game.zUp);
          expect(maxDifference(viewToWorldFromPose(pose, convention), expected) < 1e-9,
                 "a start offset matches the formula of camera sequence files: " + game.name());
        }
      });
    }

    void testOriginShift() {
      const Game game { true, false, 1.0, 1.0, 1.0 };
      const Matrix4d view = game.camera(0.0, 0.0);
      const ViewConvention convention = readConvention(view, game.isLHS);
      CameraMotion motion;
      motion.moveForward = 3.0;
      motion.turnRight = 0.01;

      CameraPose still = poseFromViewToWorld(view, convention);
      CameraPose shifted = still;
      Vector3d origin { 0.0, 0.0, 0.0 };
      for (int step = 0; step < 100; step++) {
        if (step % 10 == 5) {
          const Vector3d move { 4096.0, -2048.0, 128.0 };
          origin += move;
          shifted.position -= move;
        }
        moveLevel(still, motion, game.up(), convention);
        moveLevel(shifted, motion, game.up(), convention);
      }
      expect(length3(shifted.position + origin - still.position) < 1e-6, "an origin move keeps the place in the world");
    }

    void run() {
      testRoundTrip();
      testWorldUp();
      testLevelTurn();
      testTiltLimit();
      testScreenDirections();
      testFrameRates();
      testStartOffset();
      testOriginShift();
    }
  }
}

int main() {
  dxvk::run();
  std::printf("%d of %d checks passed\n", dxvk::g_checks - dxvk::g_failures, dxvk::g_checks);
  return dxvk::g_failures > 0 ? 1 : 0;
}
