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
        levelHorizon(pose, game.up(), convention);
        const Quaternion start = pose.orientation;
        const double startTilt = levelAnglesOf(axesOf(pose, convention), game.up()).tilt;
        expect(std::abs(startTilt + 40.0 * kDegreesToRadians) < 1e-9, "leveling keeps the tilt: " + game.name());

        double worstRoll = 0.0;
        double worstTilt = 0.0;
        double worstOldRoll = 0.0;
        for (int degrees = 1; degrees <= 360; degrees++) {
          turnLevel(pose, kDegreesToRadians, 0.0, 0.0, game.up(), convention);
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
            turnLevel(pose, 0.0, direction * kDegreesToRadians, 0.0, game.up(), convention);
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
          turnLevel(pose, 0.1, 0.0, 0.0, game.up(), convention);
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

        for (const bool keepLevel : { true, false }) {
          const MoveRules rules { keepLevel, false };
          const auto after = [&](const CameraMotion& motion) {
            CameraPose pose = start;
            moveCamera(pose, motion, rules, game.up(), convention);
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
          motion = {};
          motion.rollRight = 0.1;
          CameraPose rolled = start;
          moveCamera(rolled, motion, rules, game.up(), convention);
          const Vector3d above = onScreen(viewToWorldFromPose(rolled, convention), game, target + 50.0 * axesOf(start, convention).up);
          expect(above.x < -0.02, "leaning right turns the picture left: " + game.name());
          expect(std::abs(rollOf(axesOf(rolled, convention), game.up(), convention) - 0.1) < 1e-9, "the roll is read back: " + game.name());
        }
      });
    }

    void testFrameRates() {
      const Game game { true, true, 1.0, 1.0, 1.0 };
      const Matrix4d view = game.camera(-0.3, 0.0);
      const ViewConvention convention = readConvention(view, game.isLHS);

      // The keys are held for one second and released for another.
      const auto fly = [&](int stepsPerSecond, const MoveRules& rules, double smoothing) {
        CameraPose pose = poseFromViewToWorld(view, convention);
        SmoothedSpeed forward, right;
        SmoothedTurn turn, tilt;
        const double seconds = 1.0 / stepsPerSecond;
        for (int step = 0; step < 2 * stepsPerSecond; step++) {
          const double held = step < stepsPerSecond ? 1.0 : 0.0;
          CameraMotion motion;
          motion.moveForward = forward.advance(held * 200.0, seconds, smoothing);
          motion.moveRight = right.advance(held * 50.0, seconds, smoothing);
          motion.turnRight = turn.advance(0.0, held * 1.0, seconds, smoothing);
          motion.tiltUp = tilt.advance(0.0, held * 0.2, seconds, smoothing);
          moveCamera(pose, motion, rules, game.up(), convention);
        }
        return pose;
      };
      const double pathLength = std::sqrt(200.0 * 200.0 + 50.0 * 50.0);
      for (const bool keepLevel : { true, false }) {
        for (const double smoothing : { 0.0, 0.08, 0.5 }) {
          const MoveRules rules { keepLevel, false };
          const CameraPose reference = fly(50000, rules, smoothing);
          for (const int rate : { 30, 60, 144, 1000 }) {
            const CameraPose pose = fly(rate, rules, smoothing);
            const std::string name = std::to_string(rate) + " frames per second, smoothing " + std::to_string(smoothing) +
              (keepLevel ? ", level" : ", free");
            expect(length3(pose.position - reference.position) < 0.001 * pathLength, "the path is the same at " + name);
            const double cosAngle = std::min(dot(axesOf(pose, convention).forward, axesOf(reference, convention).forward), 1.0);
            expect(std::acos(cosAngle) < 0.001, "the direction is the same at " + name);
          }
        }
      }
    }

    void testSmoothing() {
      // A mouse movement ends up as the full turn, whatever the smoothing.
      SmoothedTurn turn;
      double turned = turn.advance(0.5, 0.0, 0.01, 0.2);
      expect(turned > 0.0 && turned < 0.05, "a smoothed turn starts slowly");
      for (int step = 0; step < 1000; step++) {
        turned += turn.advance(0.0, 0.0, 0.01, 0.2);
      }
      expect(std::abs(turned - 0.5) < 1e-9, "a smoothed turn reaches the full angle");
      expect(SmoothedTurn {}.advance(0.5, 0.0, 0.01, 0.0) == 0.5, "a turn without smoothing happens at once");

      SmoothedSpeed speed;
      expect(speed.advance(10.0, 0.5, 0.0) == 5.0 && speed.speed == 10.0, "a speed without smoothing applies at once");
      speed.advance(0.0, 10.0, 0.1);
      expect(std::abs(speed.speed) < 1e-9, "a smoothed speed settles");
    }

    void testRoll() {
      forEachGame([](const Game& game) {
        const Matrix4d view = game.camera(-0.5, 0.0);
        const ViewConvention convention = readConvention(view, game.isLHS);
        CameraPose pose = poseFromViewToWorld(view, convention);
        const Vector3d forward = axesOf(pose, convention).forward;
        turnLevel(pose, 0.0, 0.0, 0.4, game.up(), convention);
        expect(dot(axesOf(pose, convention).forward, forward) > 1.0 - 1e-12, "a roll keeps the view direction: " + game.name());
        for (int step = 0; step < 1000; step++) {
          turnLevel(pose, 0.01, step % 2 == 0 ? 0.3 : -0.3, 0.0, game.up(), convention);
        }
        expect(std::abs(rollOf(axesOf(pose, convention), game.up(), convention) - 0.4) < 1e-9, "turning keeps the roll: " + game.name());
        const Vector3d turned = axesOf(pose, convention).forward;
        levelHorizon(pose, game.up(), convention);
        expect(std::abs(dot(axesOf(pose, convention).right, game.up())) < 1e-12, "the horizon levels again: " + game.name());
        expect(dot(axesOf(pose, convention).forward, turned) > 1.0 - 1e-12, "leveling keeps the view direction: " + game.name());
      });
    }

    void testFreeRotation() {
      forEachGame([](const Game& game) {
        const Matrix4d view = game.camera(0.0, 0.0);
        const ViewConvention convention = readConvention(view, game.isLHS);
        const CameraPose start = poseFromViewToWorld(view, convention);
        CameraPose pose = start;
        bool wasUpsideDown = false;
        for (int degrees = 0; degrees < 360; degrees++) {
          turnFree(pose, 0.0, kDegreesToRadians, 0.0, convention);
          wasUpsideDown = wasUpsideDown || dot(axesOf(pose, convention).up, game.up()) < -0.99;
        }
        expect(wasUpsideDown, "free rotation loops over: " + game.name());
        expect(maxDifference(viewToWorldFromPose(pose, convention), viewToWorldFromPose(start, convention)) < 1e-9,
               "a full loop ends where it started: " + game.name());

        // A turn of a leaned camera follows the camera's own axes.
        turnFree(pose, 0.0, 0.0, 0.5 * kPi, convention);
        turnFree(pose, 0.5 * kPi, 0.0, 0.0, convention);
        expect(dot(axesOf(pose, convention).forward, game.up()) < -0.999999, "free turns follow the camera's axes: " + game.name());
      });
    }

    void testLevelMovement() {
      forEachGame([](const Game& game) {
        const Matrix4d view = game.camera(-0.9, 0.0);
        const ViewConvention convention = readConvention(view, game.isLHS);
        CameraPose pose = poseFromViewToWorld(view, convention);
        turnLevel(pose, 0.0, 0.0, 0.6, game.up(), convention);
        const Vector3d start = pose.position;
        CameraMotion motion;
        motion.moveForward = 10.0;
        motion.moveRight = 5.0;
        moveCamera(pose, motion, MoveRules { true, true }, game.up(), convention);
        expect(std::abs(dot(pose.position - start, game.up())) < 1e-9, "level movement keeps the height: " + game.name());
        expect(std::abs(length3(pose.position - start) - std::sqrt(125.0)) < 1e-9, "level movement keeps the speed: " + game.name());
      });
    }

    void testBlend() {
      forEachGame([](const Game& game) {
        const Matrix4d gameView = game.camera(0.2, 0.1);
        const ViewConvention convention = readConvention(gameView, game.isLHS);
        const CameraPose target = poseFromViewToWorld(gameView, convention);
        CameraPose start = target;
        turnLevel(start, 2.5, -0.4, 0.2, game.up(), convention);
        start.position += Vector3d { 300.0, 20.0, -50.0 };

        expect(maxDifference(viewToWorldFromPose(blendPose(start, target, easeInOut(0.0)), convention), viewToWorldFromPose(start, convention)) < 1e-9,
               "a blend starts at the free camera: " + game.name());
        expect(maxDifference(viewToWorldFromPose(blendPose(start, target, easeInOut(1.0)), convention), gameView) < 1e-9,
               "a blend ends at the game's camera: " + game.name());
        double lastPart = 0.0;
        for (int step = 1; step <= 100; step++) {
          const Quaternion q = blendPose(start, target, step / 100.0).orientation;
          expect(std::abs(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w - 1.0) < 1e-12, "a blend keeps the rotation's length");
          const double part = dot(rotate(q, Vector3d { 0.0, 0.0, 1.0 }), axesOf(target, convention).forward);
          lastPart = part;
        }
        expect(lastPart > 1.0 - 1e-9, "a blend turns to the game's view: " + game.name());

        // The same rotation with the opposite sign must not go the long way around.
        Quaternion flipped = target.orientation;
        flipped = { -flipped.x, -flipped.y, -flipped.z, -flipped.w };
        const Quaternion half = slerp(target.orientation, flipped, 0.5);
        expect(dot(rotate(half, Vector3d { 0.0, 0.0, 1.0 }), axesOf(target, convention).forward) > 1.0 - 1e-12,
               "a blend takes the short way around: " + game.name());
      });
      expect(easeInOut(-1.0) == 0.0 && easeInOut(2.0) == 1.0 && easeInOut(0.5) == 0.5, "the ease stays between its ends");
    }

    void testLens() {
      expect(std::abs(focalLengthOf(2.0 * std::atan(12.0 / 50.0)) - 50.0) < 1e-9, "a 50 mm lens is recognized");
      const double gameFov = 60.0 * kDegreesToRadians;
      for (const double degrees : { 5.0, 30.0, 60.0, 90.0, 150.0 }) {
        const double fov = degrees * kDegreesToRadians;
        Matrix4d projection;
        projection[0] = Vector4d { 1.0 / (std::tan(0.5 * gameFov) * 16.0 / 9.0), 0.0, 0.0, 0.0 };
        projection[1] = Vector4d { 0.0, -1.0 / std::tan(0.5 * gameFov), 0.0, 0.0 };
        projection[2] = Vector4d { 0.01, 0.02, 1.001, 1.0 };
        projection[3] = Vector4d { 0.0, 0.0, -0.1, 0.0 };
        const Matrix4d result = scaleProjection(projection, projectionScaleFor(gameFov, fov));
        expect(std::abs(std::abs(result[1][1]) - 1.0 / std::tan(0.5 * fov)) < 1e-12, "the projection gets the new field of view");
        expect(result[1][1] < 0.0, "a flipped projection stays flipped");
        expect(std::abs(result[0][0] / result[1][1] - projection[0][0] / projection[1][1]) < 1e-12, "the projection keeps its aspect ratio");
        expect(result[2][2] == projection[2][2] && result[3][2] == projection[3][2] && result[2][0] == projection[2][0],
               "the projection keeps its depth range and offset");
      }
    }

    void testHeadingNumbers() {
      for (const bool zUp : { false, true }) {
        for (const double mirror : { 1.0, -1.0 }) {
          const Vector3d up = zUp ? Vector3d { 0.0, 0.0, 1.0 } : Vector3d { 0.0, 1.0, 0.0 };
          const ViewConvention convention { 1.0, mirror };
          bool isSame = true;
          for (int degrees = -179; degrees < 180; degrees += 7) {
            const double angle = degrees * kDegreesToRadians;
            const Vector3d heading = headingFromAngle(angle, up, convention);
            isSame &= std::abs(headingAngleOf(heading, up, convention) - angle) < 1e-12 && std::abs(dot(heading, up)) < 1e-12;
          }
          expect(isSame, "a typed heading is read back");

          CameraPose pose;
          setLevelAngles(pose, { headingFromAngle(0.5, up, convention), 0.2 }, 0.3, up, convention);
          turnLevel(pose, 0.25, 0.0, 0.0, up, convention);
          const LevelAngles angles = levelAnglesOf(axesOf(pose, convention), up);
          expect(std::abs(headingAngleOf(angles.heading, up, convention) - 0.75) < 1e-9 && std::abs(angles.tilt - 0.2) < 1e-9 &&
                 std::abs(rollOf(axesOf(pose, convention), up, convention) - 0.3) < 1e-9, "turning right adds to the heading");
        }
      }
    }

    void testFraming() {
      // The subject's height on the screen is its size over distance and the tangent of half the field of view.
      const auto heightOnScreen = [](double distance, double fieldOfView) { return 1.0 / (distance * std::tan(0.5 * fieldOfView)); };
      double distance = 3.0;
      double fieldOfView = 1.0;
      const double height = heightOnScreen(distance, fieldOfView);
      for (const double next : { 0.5, 0.2, 2.0, 1.0 }) {
        distance = sameSizeDistance(distance, fieldOfView, next);
        fieldOfView = next;
        expect(std::abs(heightOnScreen(distance, fieldOfView) / height - 1.0) < 1e-12, "the subject keeps its size while zooming");
      }
      expect(std::abs(distance - 3.0) < 1e-12, "zooming back brings the camera back");

      const ScreenRect wide = fitFrame(1920.0, 1080.0, 2.0);
      expect(wide.left == 0.0 && wide.right == 1920.0 && wide.top == 60.0 && wide.bottom == 1020.0, "a wider picture has bars above and below");
      const ScreenRect square = fitFrame(1920.0, 1080.0, 1.0);
      expect(square.left == 420.0 && square.right == 1500.0 && square.top == 0.0 && square.bottom == 1080.0, "a narrower picture has bars at the sides");
    }

    void testStick() {
      expect(stickResponse(0.1, -0.1).x == 0.0 && stickResponse(0.1, -0.1).y == 0.0 && stickResponse(0.0, 0.0).x == 0.0, "a stick near its middle does nothing");
      expect(std::abs(stickResponse(1.0, 0.0).x - 1.0) < 1e-12 && std::abs(stickResponse(0.0, -1.0).y + 1.0) < 1e-12, "a stick at its end gives full speed");
      const StickPosition corner = stickResponse(1.0, 1.0);
      expect(std::abs(std::sqrt(corner.x * corner.x + corner.y * corner.y) - 1.0) < 1e-12, "a corner is not faster");
      const StickPosition half = stickResponse(0.3, 0.4);
      expect(std::abs(half.y / half.x - 4.0 / 3.0) < 1e-12 && half.y < 0.2, "a small movement is precise and keeps its direction");
      double last = 0.0;
      bool rises = true;
      for (int i = 16; i <= 100; i++) {
        const double value = stickResponse(i / 100.0, 0.0).x;
        rises &= value > last;
        last = value;
      }
      expect(rises && stickResponse(0.16, 0.0).x < 0.001, "the steering starts softly and only rises");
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
        moveCamera(still, motion, MoveRules {}, game.up(), convention);
        moveCamera(shifted, motion, MoveRules {}, game.up(), convention);
      }
      expect(length3(shifted.position + origin - still.position) < 1e-6, "an origin move keeps the place in the world");
    }

    void testFollowedMovement() {
      // The camera follows a character that walks one unit per frame while the host moves its render origin.
      TrackedMovement tracked;
      Vector3d character { 10.0, 0.0, 0.0 };
      Vector3d origin { 0.0, 0.0, 0.0 };
      Vector3d camera { 12.0, 3.0, 0.0 };
      tracked.lastPosition = character - origin;
      for (int frame = 0; frame < 100; frame++) {
        if (frame % 10 == 5) {
          const Vector3d offset { -4096.0, 512.0, 0.0 };
          origin -= offset;
          camera += offset;
          tracked.lastPosition += offset;
        }
        character += Vector3d { 1.0, 0.0, 0.0 };
        camera += tracked.movedTo(character - origin);
      }
      expect(length3(camera + origin - Vector3d { 112.0, 3.0, 0.0 }) < 1e-9,
             "a camera that follows the game's camera moves once when the origin moves");
    }

    void run() {
      testRoundTrip();
      testWorldUp();
      testLevelTurn();
      testTiltLimit();
      testScreenDirections();
      testFrameRates();
      testSmoothing();
      testRoll();
      testFreeRotation();
      testLevelMovement();
      testBlend();
      testLens();
      testHeadingNumbers();
      testFraming();
      testStick();
      testStartOffset();
      testOriginShift();
      testFollowedMovement();
    }
  }
}

int main() {
  dxvk::run();
  std::printf("%d of %d checks passed\n", dxvk::g_checks - dxvk::g_failures, dxvk::g_checks);
  return dxvk::g_failures > 0 ? 1 : 0;
}
