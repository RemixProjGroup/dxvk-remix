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
// The free camera's saved positions and camera paths, and their files (documentation/FreeCamera.md, "Files").

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_camera_path.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_camera_path.log");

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

    // Returns the angle between two orientations in radians.
    double angleBetween(const Quaternion& a, const Quaternion& b) {
      const Quaternion d = Quaternion { -a.x, -a.y, -a.z, a.w } * b;
      return 2.0 * std::atan2(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), std::abs(d.w));
    }

    Quaternion turned(const Vector3d& axis, double angle) {
      const Vector3d v = std::sin(0.5 * angle) * normalizedOr(axis, Vector3d { 0.0, 0.0, 1.0 });
      return Quaternion { v.x, v.y, v.z, std::cos(0.5 * angle) };
    }

    bool isSameShot(const CameraShot& a, const CameraShot& b) {
      const Vector3d difference = a.pose.position - b.pose.position;
      return difference.x == 0.0 && difference.y == 0.0 && difference.z == 0.0 &&
        angleBetween(a.pose.orientation, b.pose.orientation) < 1e-12 &&
        std::abs(a.lens.fieldOfView - b.lens.fieldOfView) < 1e-12 &&
        a.lens.hasFocus == b.lens.hasFocus &&
        (!a.lens.hasFocus || (a.lens.focusMeters == b.lens.focusMeters && a.lens.fNumber == b.lens.fNumber));
    }

    void testSavedPositions() {
      std::vector<SavedPosition> positions;
      positions.push_back({ "Bridge, \"west\" side \\ #1", { { Vector3d { -78740.123456789, 89130.0, 0.1 }, turned(Vector3d { 1.0, 2.0, 3.0 }, 1.2) }, { 1.1, false } } });
      positions.push_back({ "", { { Vector3d { 1e-9, -3.0, 1e9 }, turned(Vector3d { 0.0, 0.0, 1.0 }, -3.0) }, { 0.4, true, 3.2, 2.8 } } });
      positions.push_back({ "Line\nbreak", { { Vector3d { 0.0, 0.0, 0.0 }, Quaternion {} }, { 0.9, true, 0.1, 22.0 } } });

      const std::string text = writeSavedPositions(positions, { false, -1.0, 0.0142875 });
      std::vector<SavedPosition> result;
      WorldInfo world;
      expect(readSavedPositions(text, result, world).empty(), "saved positions can be read back");
      expect(!world.zUp && world.mirror == -1.0 && world.sceneScale == 0.0142875, "the world is read back");
      expect(result.size() == positions.size(), "every position is read back");
      for (size_t i = 0; i < std::min(result.size(), positions.size()); i++) {
        expect(isSameShot(result[i].shot, positions[i].shot), "a position keeps its place and lens");
      }
      expect(result[0].name == positions[0].name, "a name keeps its quotes, backslashes and number signs");
      expect(result[2].name == "Line break", "a name stays on one line");

      std::string windowsText;
      for (const char c : text) {
        windowsText += c == '\n' ? "\r\n" : std::string(1, c);
      }
      expect(readSavedPositions(windowsText, result, world).empty() && result[0].name == positions[0].name, "Windows line ends are read");
    }

    void testDamagedFiles() {
      const std::string good = "position 1 2 3 0 0 0 1 55 name=\"a\"\n";
      const auto problemOf = [](const std::string& text) {
        std::vector<SavedPosition> positions { SavedPosition { "kept", {} } };
        WorldInfo world;
        const std::string problem = readSavedPositions(text, positions, world);
        expect(problem.empty() || (positions.size() == 1 && positions[0].name == "kept"), "a damaged file changes nothing");
        return problem;
      };
      expect(problemOf("camera_positions 1\n" + good).empty(), "a short file is read");
      expect(problemOf("camera_positions 2\nnew_statement 5 x=\"y\"\n" + good).empty(), "unknown statements are skipped");
      expect(problemOf("camera_positions 1\n\n# comment \" with a quote\n  " + good).empty(), "comments and empty lines are skipped");
      expect(problemOf("camera_positions 1\nposition 1 2 3 0 0 0 1 55 new=5\n").empty(), "unknown details are skipped");
      expect(!problemOf("").empty(), "an empty file is refused");
      expect(!problemOf("campath 1\n").empty(), "a file of another kind is refused");
      for (const char* line : { "position 1 2 3", "position 1 2 x 0 0 0 1 55", "position 1 2 nan 0 0 0 1 55", "position 1 2 inf 0 0 0 1 55",
                                "position 1 2 1e300 0 0 0 1 55", "position 1 2 3 0 0 0 0 55", "position 1 2 3 0 0 0 1 55 focus=0",
                                "position 1 2 3 0 0 0 1 55 focus=-2", "position 1 2 3 0 0 0 1 55 f=x", "position 1 2 3 0 0 0 1 55 name=\"a" }) {
        expect(problemOf("camera_positions 1\n" + std::string(line) + "\n").find("Line 2") == 0, std::string("a damaged line is named: ") + line);
      }
    }

    void testBlendShot() {
      const CameraShot a { { Vector3d { 0.0, 0.0, 0.0 }, Quaternion {} }, { fieldOfViewOf(20.0), true, 1.0, 2.0 } };
      const CameraShot b { { Vector3d { 10.0, 0.0, 0.0 }, turned(Vector3d { 0.0, 0.0, 1.0 }, 1.0) }, { fieldOfViewOf(80.0), true, 100.0, 8.0 } };
      expect(isSameShot(blendShot(a, b, 1.0), b) || length3(blendShot(a, b, 1.0).pose.position - b.pose.position) < 1e-12, "a glide ends at its target");
      const CameraShot middle = blendShot(a, b, 0.5);
      expect(std::abs(focalLengthOf(middle.lens.fieldOfView) - 40.0) < 1e-9, "a zoom is even in its ratio");
      expect(std::abs(middle.lens.focusMeters - 10.0) < 1e-9 && std::abs(middle.lens.fNumber - 4.0) < 1e-9, "focus and aperture change evenly");
      CameraShot unfocused = b;
      unfocused.lens.hasFocus = false;
      expect(blendShot(a, unfocused, 0.5).lens.hasFocus && !blendShot(a, unfocused, 1.0).lens.hasFocus, "a focus is not blended with none");
    }

    const Vector3d kUp { 0.0, 0.0, 1.0 };
    const ViewConvention kConvention {};

    // Returns a level view after its heading and tilt in degrees.
    Quaternion lookingAt(double heading, double tilt) {
      CameraPose pose;
      pose.orientation = quaternionFromAxes(Vector3d { 1.0, 0.0, 0.0 }, Vector3d { 0.0, 0.0, 1.0 }, Vector3d { 0.0, -1.0, 0.0 });
      CameraMotion motion;
      motion.turnRight = heading * kDegreesToRadians;
      motion.tiltUp = tilt * kDegreesToRadians;
      moveCamera(pose, motion, MoveRules {}, kUp, kConvention);
      return pose.orientation;
    }

    PathKey makeKey(double time, const Vector3d& position, double heading = 0.0, double tilt = 0.0, double focalLength = 24.0) {
      PathKey key;
      key.time = time;
      key.shot = { { position, lookingAt(heading, tilt) }, { fieldOfViewOf(focalLength) } };
      return key;
    }

    CameraPath makeWindingPath() {
      CameraPath path;
      path.name = "Winding \"path\"";
      path.keys = { makeKey(0.0, Vector3d { 0.0, 0.0, 0.0 }, 0.0, 0.0, 20.0), makeKey(1.0, Vector3d { 100.0, 0.0, 20.0 }, 170.0, 30.0, 85.0),
                    makeKey(1.2, Vector3d { 110.0, 40.0, 20.0 }, 200.0, -40.0, 85.0), makeKey(6.0, Vector3d { -500.0, 300.0, 0.0 }, 350.0, 10.0, 24.0),
                    makeKey(8.0, Vector3d { -500.0, 300.0, 0.0 }, 20.0, 0.0, 30.0) };
      return path;
    }

    CameraPathSampler samplerOf(const CameraPath& path) {
      return CameraPathSampler { path, kUp, kConvention };
    }

    double speedAt(const CameraPathSampler& sampler, double time, double step = 1e-5) {
      return length3(sampler.at(time + step).pose.position - sampler.at(time - step).pose.position) / (2.0 * step);
    }

    Vector3d turnRateAt(const CameraPathSampler& sampler, double from, double to) {
      return rotationVectorOf(conjugate(sampler.at(from).pose.orientation) * sampler.at(to).pose.orientation) / (to - from);
    }

    double leanOf(const CameraShot& shot) {
      return rollOf(axesOf(shot.pose, kConvention), kUp, kConvention);
    }

    void testPathPassesKeys() {
      for (const bool constantSpeed : { false, true }) {
        CameraPath path = makeWindingPath();
        path.constantSpeed = constantSpeed;
        path.keys[2].ease = 1.0;
        path.keys[0].ease = 0.5;
        const CameraPathSampler sampler = samplerOf(path);
        double last = -1.0;
        for (size_t i = 0; i < path.keys.size(); i++) {
          const double time = sampler.getPassTime(i);
          expect(constantSpeed || std::abs(time - path.keys[i].time) < 1e-9, "a key is passed at its time");
          expect(time > last, "the keys are passed in order");
          last = time;
          const CameraShot shot = sampler.at(time);
          expect(length3(shot.pose.position - path.keys[i].shot.pose.position) < 2e-4, "the path passes the place of every key");
          expect(angleBetween(shot.pose.orientation, path.keys[i].shot.pose.orientation) < 1e-6, "the path passes the view direction of every key");
          expect(std::abs(shot.lens.fieldOfView - path.keys[i].shot.lens.fieldOfView) < 1e-6, "the path passes the lens of every key");
        }
        expect(isSameShot(sampler.at(-5.0), path.keys.front().shot) && isSameShot(sampler.at(50.0), path.keys.back().shot), "the path holds its ends");
      }
    }

    void testPathDoesNotOvershoot() {
      CameraPath path;
      path.keys = { makeKey(0.0, Vector3d { 0.0, 0.0, 0.0 }, 0.0, 0.0, 24.0), makeKey(1.0, Vector3d { 1.0, 0.0, 0.0 }, 5.0, 0.0, 50.0),
                    makeKey(2.0, Vector3d { 1000.0, 0.0, 0.0 }, 90.0, 0.0, 50.0), makeKey(2.1, Vector3d { 1001.0, 0.0, 0.0 }, 95.0, 0.0, 35.0),
                    makeKey(9.0, Vector3d { 1500.0, 0.0, 0.0 }, 100.0, 0.0, 35.0) };
      const CameraPathSampler sampler = samplerOf(path);
      double lastX = -1e-9;
      bool staysInside = true;
      bool movesForward = true;
      bool keepsLens = true;
      for (int i = 0; i <= 9000; i++) {
        const CameraShot shot = sampler.at(i / 1000.0);
        staysInside &= std::abs(shot.pose.position.y) < 1e-9 && std::abs(shot.pose.position.z) < 1e-9 && shot.pose.position.x < 1500.0 + 1e-6;
        movesForward &= shot.pose.position.x >= lastX - 1e-6;
        lastX = shot.pose.position.x;
        const double focalLength = focalLengthOf(shot.lens.fieldOfView);
        keepsLens &= focalLength > 24.0 - 1e-6 && focalLength < 50.0 + 1e-6 && (i < 1000 || i > 2000 || std::abs(focalLength - 50.0) < 1e-6);
      }
      expect(staysInside, "keys in a line give a straight line");
      expect(movesForward, "unevenly spaced keys do not make the camera go back");
      expect(keepsLens, "the lens stays between its keys");
    }

    void testPathIsSmooth() {
      const CameraPath path = makeWindingPath();
      const CameraPathSampler sampler = samplerOf(path);
      for (size_t i = 1; i + 1 < path.keys.size(); i++) {
        const double time = path.keys[i].time;
        const double h = 1e-5;
        const Vector3d before = (sampler.at(time).pose.position - sampler.at(time - h).pose.position) / h;
        const Vector3d after = (sampler.at(time + h).pose.position - sampler.at(time).pose.position) / h;
        expect(length3(after - before) < 0.02 * (1.0 + length3(before)), str::format("the camera's speed and direction do not jump at key ", i, ": ", length3(before), " and ", length3(after)));
        const Vector3d turnBefore = turnRateAt(sampler, time - h, time);
        const Vector3d turnAfter = turnRateAt(sampler, time, time + h);
        expect(length3(turnAfter - turnBefore) < 0.01 * (1.0 + length3(turnBefore)), "the turning speed does not jump at a key");
      }
      bool isUnit = true;
      bool isLevel = true;
      double largestStep = 0.0;
      for (int i = 0; i < 8000; i++) {
        const Quaternion q = sampler.at(i / 1000.0).pose.orientation;
        isUnit &= std::abs(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w - 1.0) < 1e-12;
        isLevel &= std::abs(leanOf(sampler.at(i / 1000.0))) < 1e-9;
        largestStep = std::max(largestStep, angleBetween(q, sampler.at((i + 1) / 1000.0).pose.orientation));
      }
      expect(isUnit, "every view direction is a unit quaternion");
      expect(isLevel, "a path through level keys does not lean");
      expect(largestStep < 0.02, "the view direction never jumps");

      // The same direction can be stored with either sign.
      CameraPath flipped = path;
      for (size_t i = 1; i < flipped.keys.size(); i += 2) {
        Quaternion& q = flipped.keys[i].shot.pose.orientation;
        q = Quaternion { -q.x, -q.y, -q.z, -q.w };
      }
      const CameraPathSampler flippedSampler = samplerOf(flipped);
      bool isSame = true;
      for (int i = 0; i <= 80; i++) {
        isSame &= angleBetween(sampler.at(i / 10.0).pose.orientation, flippedSampler.at(i / 10.0).pose.orientation) < 1e-7;
      }
      expect(isSame, "the camera turns the short way");

      CameraPath leaning = path;
      leaning.keys[1].shot.pose.orientation = leaning.keys[1].shot.pose.orientation * turned(Vector3d { 0.0, 0.0, 1.0 }, 0.5);
      const CameraPathSampler leaningSampler = samplerOf(leaning);
      expect(std::abs(std::abs(leanOf(leaningSampler.at(1.0))) - 0.5) < 1e-6 && std::abs(leanOf(leaningSampler.at(0.5))) > 0.01, "a key can lean");
    }

    void testConstantSpeed() {
      CameraPath path;
      path.constantSpeed = true;
      path.keys = { makeKey(0.0, Vector3d { 0.0, 0.0, 0.0 }), makeKey(3.0, Vector3d { 0.01, 0.0, 0.0 }), makeKey(4.0, Vector3d { 100.0, 5.0, 0.0 }),
                    makeKey(9.0, Vector3d { 100.0, 105.0, 10.0 }), makeKey(10.0, Vector3d { 60.0, 150.0, 10.0 }) };
      const CameraPathSampler sampler = samplerOf(path);
      double lowest = 1e30;
      double highest = 0.0;
      for (int i = 1; i < 1000; i++) {
        const double speed = speedAt(sampler, i / 100.0, 1e-3);
        lowest = std::min(lowest, speed);
        highest = std::max(highest, speed);
      }
      std::printf("constant speed: %.4f to %.4f\n", lowest, highest);
      expect(highest / lowest < 1.01, "the speed changes by less than 1 percent");
      expect(sampler.getEnd() == 10.0, "the path keeps its length in time");

      path.keys.front().ease = 1.0;
      path.keys.back().ease = 1.0;
      const CameraPathSampler eased = samplerOf(path);
      expect(speedAt(eased, 0.001, 1e-4) < 0.1 && speedAt(eased, 9.999, 1e-4) < 0.1, "a path at constant speed can start and end at rest");
      double lastSpeed = 0.0;
      bool speedsUp = true;
      for (int i = 1; i < 50; i++) {
        const double speed = speedAt(eased, i / 10.0, 1e-3);
        speedsUp &= speed > lastSpeed * 0.99;
        lastSpeed = speed;
      }
      expect(speedsUp, "the start at rest speeds up steadily");

      // Keys at one place only turn the camera.
      CameraPath turning;
      turning.constantSpeed = true;
      turning.keys = { makeKey(0.0, Vector3d { 1.0, 2.0, 3.0 }, 0.0), makeKey(2.0, Vector3d { 1.0, 2.0, 3.0 }, 90.0), makeKey(3.0, Vector3d { 11.0, 2.0, 3.0 }, 90.0) };
      const CameraPathSampler turningSampler = samplerOf(turning);
      expect(length3(turningSampler.at(1.0).pose.position - Vector3d { 1.0, 2.0, 3.0 }) < 1e-9 &&
             std::abs(angleBetween(turningSampler.at(1.0).pose.orientation, turning.keys[0].shot.pose.orientation) - 0.25 * kPi) < 0.3, "a turn on the spot takes its time");
    }

    void testRestAndArrival() {
      CameraPath path = makeWindingPath();
      path.keys[1].ease = 1.0;
      const CameraPathSampler sampler = samplerOf(path);
      expect(speedAt(sampler, 1.0) < 0.05 * speedAt(sampler, 0.5), "the camera comes to rest at a key");
      expect(length3(turnRateAt(sampler, 1.0 - 1e-5, 1.0 + 1e-5)) < 0.01, "the camera stops turning at a key");

      path = makeWindingPath();
      path.keys[1].arrival = Arrival::Straight;
      const CameraPathSampler straight = samplerOf(path);
      bool isStraight = true;
      for (int i = 0; i <= 100; i++) {
        const Vector3d point = straight.at(i / 100.0).pose.position;
        isStraight &= std::abs(point.y) < 1e-9 && std::abs(point.z - 0.2 * point.x) < 1e-9;
      }
      expect(isStraight, "a straight arrival follows a line");

      path = makeWindingPath();
      path.keys[2].arrival = Arrival::Cut;
      for (const bool constantSpeed : { false, true }) {
        path.constantSpeed = constantSpeed;
        const CameraPathSampler cut = samplerOf(path);
        expect(isSameShot(cut.at(1.199), path.keys[1].shot), "the camera waits for a cut");
        expect(length3(cut.at(1.2).pose.position - path.keys[2].shot.pose.position) < 1e-9, "a cut jumps to its key");
        expect(cut.hasCutBetween(1.19, 1.2) && cut.hasCutBetween(1.21, 1.1) && !cut.hasCutBetween(1.2, 1.3) && !cut.hasCutBetween(0.0, 1.19), "a cut is found between two frames");
      }
      path.keys.front().arrival = Arrival::Cut;
      expect(!samplerOf(path).hasCutBetween(-1.0, 0.5), "the first key has nothing to cut from");
    }

    void testLoop() {
      CameraPath path = makeWindingPath();
      path.loops = true;
      expect(!samplerOf(path).isClosed(), "a path with two different ends is open");
      path.keys.back().shot = path.keys.front().shot;
      const CameraPathSampler sampler = samplerOf(path);
      expect(sampler.isClosed(), "a path that ends at its start is closed");
      const double h = 1e-5;
      const Vector3d last = (sampler.at(8.0).pose.position - sampler.at(8.0 - h).pose.position) / h;
      const Vector3d first = (sampler.at(h).pose.position - sampler.at(0.0).pose.position) / h;
      expect(length3(first) > 1.0 && length3(last - first) < 0.02 * length3(first), "a closed path passes its start without a stop or a bend");
      expect(length3(turnRateAt(sampler, 8.0 - h, 8.0) - turnRateAt(sampler, 0.0, h)) < 0.01, "a closed path keeps turning at its start");
      path.loops = false;
      expect(!samplerOf(path).isClosed(), "a path that does not repeat is open");
    }

    void testSmallPaths() {
      CameraPath path;
      const CameraPathSampler empty = samplerOf(path);
      expect(empty.isEmpty() && empty.getEnd() == 0.0 && !empty.hasCutBetween(0.0, 1.0), "a path may be empty");
      path.keys = { makeKey(2.0, Vector3d { 1.0, 2.0, 3.0 }) };
      for (const bool constantSpeed : { false, true }) {
        path.constantSpeed = constantSpeed;
        const CameraPathSampler single = samplerOf(path);
        expect(isSameShot(single.at(2.0), path.keys[0].shot) && single.getPassTime(0) == 2.0, "a path may have one key");
      }
      path.keys.push_back(makeKey(4.0, Vector3d { 1.0, 2.0, 3.0 }));
      for (const bool constantSpeed : { false, true }) {
        path.constantSpeed = constantSpeed;
        path.keys[0].ease = 1.0;
        path.keys[1].ease = 1.0;
        const CameraShot shot = samplerOf(path).at(3.0);
        expect(std::isfinite(shot.pose.position.x) && length3(shot.pose.position - Vector3d { 1.0, 2.0, 3.0 }) < 1e-9 && std::isfinite(shot.pose.orientation.w),
               "two keys at one place hold the view");
      }
    }

    void testFocusOnPath() {
      CameraPath path = makeWindingPath();
      for (size_t i : { 1, 2, 3 }) {
        path.keys[i].shot.lens.hasFocus = true;
        path.keys[i].shot.lens.focusMeters = std::pow(10.0, double(i));
      }
      const CameraPathSampler sampler = samplerOf(path);
      expect(!sampler.at(0.5).lens.hasFocus && sampler.at(1.1).lens.hasFocus && sampler.at(5.0).lens.hasFocus, "a focus lasts from a key that has one");
      expect(std::abs(sampler.at(1.2).lens.focusMeters - 100.0) < 1e-6 && sampler.at(1.1).lens.focusMeters > 10.0 && sampler.at(1.1).lens.focusMeters < 100.0,
             "the focus moves between keys");
    }

    void testFixedStep() {
      CameraPath path = makeWindingPath();
      path.keys.back().time = 10000.0 / 60.0;
      const CameraPathSampler sampler = samplerOf(path);
      expect(isSameShot(sampler.at(10000.0 / 60.0), path.keys.back().shot), "10000 steps of 1/60 second end at the last key");
      expect(isSameShot(sampler.at(5000.0 / 60.0), samplerOf(path).at(5000.0 / 60.0)), "a path is the same in every run");
    }

    void testKeyEditing() {
      CameraPath path;
      expect(timeForNewKey(path, 7.0, 2.0) == 0.0, "the first key starts the path");
      expect(insertKey(path, makeKey(0.0, Vector3d { 0.0, 0.0, 0.0 })) == 0, "insert the first key");
      expect(timeForNewKey(path, 0.0, 2.0) == 2.0, "a key at the end makes the path longer");
      expect(insertKey(path, makeKey(2.0, Vector3d { 2.0, 0.0, 0.0 })) == 1 && insertKey(path, makeKey(1.0, Vector3d { 1.0, 0.0, 0.0 })) == 1, "keys are sorted by time");
      expect(timeForNewKey(path, 0.5, 2.0) == 0.5 && timeForNewKey(path, 1.0, 2.0) == 1.5, "a new key never takes the place of another");
      path.keys[1].name = "kept";
      expect(insertKey(path, makeKey(1.001, Vector3d { 9.0, 0.0, 0.0 })) == 1 && path.keys.size() == 3 && path.keys[1].name == "kept" &&
             path.keys[1].shot.pose.position.x == 9.0 && path.keys[1].time == 1.0, "a key at the same time gets the new view");
      expect(insertKey(path, makeKey(2.004, Vector3d { 8.0, 0.0, 0.0 })) == 2 && path.keys.size() == 3, "the last key can be replaced");

      moveKey(path, 1, 5.0, false);
      expect(std::abs(path.keys[1].time - (2.0 - kMinKeyGap)) < 1e-12, "a key stops before the next one");
      moveKey(path, 1, -5.0, false);
      expect(std::abs(path.keys[1].time - kMinKeyGap) < 1e-12, "a key stops after the one before");
      moveKey(path, 1, 5.0, true);
      expect(path.keys[1].time == 5.0 && std::abs(path.keys[2].time - (7.0 - kMinKeyGap)) < 1e-12, "later keys can move along");
      moveKey(path, 0, -5.0, true);
      expect(path.keys[0].time == 0.0, "no key comes before the start");

      setPathLength(path, 2.0 * path.keys[2].time);
      expect(std::abs(path.keys[1].time - 10.0) < 1e-9, "a longer path keeps the shares of its keys");
      setPathLength(path, 0.0);
      expect(path.keys[1].time - path.keys[0].time >= kMinKeyGap - 1e-12 && path.keys[2].time - path.keys[1].time >= kMinKeyGap - 1e-12, "a short path keeps its keys apart");
    }

    void testHistory() {
      PathHistory history;
      CameraPath path;
      expect(!history.canUndo() && !history.canRedo(), "a new history is empty");
      for (int i = 0; i < 3; i++) {
        history.store(path);
        path.keys.push_back(makeKey(i, Vector3d { double(i), 0.0, 0.0 }));
      }
      history.undo(path);
      history.undo(path);
      expect(path.keys.size() == 1 && history.canUndo() && history.canRedo(), "two steps back");
      history.redo(path);
      expect(path.keys.size() == 2, "one step forward");
      history.store(path);
      path.keys.clear();
      expect(!history.canRedo(), "a new change drops the steps forward");
      history.undo(path);
      expect(path.keys.size() == 2, "undo brings deleted keys back");
      for (int i = 0; i < 500; i++) {
        history.store(path);
      }
      int steps = 0;
      for (; history.canUndo(); steps++) {
        history.undo(path);
      }
      expect(steps == 100, "the history has a limit");
    }

    void testThinning() {
      // Ten recorded views per second, along a line with one turn and then at rest.
      std::vector<PathKey> recorded;
      for (int i = 0; i <= 100; i++) {
        const double t = i / 10.0;
        recorded.push_back(makeKey(t, Vector3d { std::min(t, 6.0) * 50.0, 30.0 * std::sin(std::min(t, 6.0)), 0.0 }, 20.0 * std::min(t, 6.0)));
      }
      ThinningLimits limits;
      limits.distance = 1.0;
      CameraPath path;
      path.keys = thinKeys(recorded, limits, kUp, kConvention);
      std::printf("recorded keys: %zu, kept: %zu\n", recorded.size(), path.keys.size());
      expect(path.keys.size() < recorded.size() / 3 && path.keys.size() > 3, "a recording keeps only the keys that it needs");
      expect(path.keys.front().time == 0.0 && path.keys.back().time == 10.0, "a recording keeps its length");
      const CameraPathSampler sampler = samplerOf(path);
      double worst = 0.0;
      for (const PathKey& key : recorded) {
        worst = std::max(worst, length3(sampler.at(key.time).pose.position - key.shot.pose.position));
      }
      std::printf("recorded movement: off by up to %.3f\n", worst);
      expect(worst <= limits.distance, "the path follows the recorded movement");
      expect(thinKeys({ recorded[0], recorded[1] }, limits, kUp, kConvention).size() == 2, "two keys stay");
    }

    void testKeyTimes() {
      CameraPath path = makeWindingPath();
      expect(std::abs(samplerOf(path).getKeyTime(3.25) - 3.25) < 1e-9 && samplerOf(path).getKeyTime(9.0) == 9.0, "a key is passed at its own time");
      path.constantSpeed = true;
      path.keys.back().ease = 1.0;
      const CameraPathSampler sampler = samplerOf(path);
      double last = -1.0;
      bool isSteady = true;
      for (int i = 0; i <= 80; i++) {
        const double time = sampler.getKeyTime(i / 10.0);
        isSteady &= time > last;
        last = time;
      }
      expect(isSteady && last == 8.0 && sampler.getKeyTime(0.0) == 0.0, "later places on the path give later keys");
      const double middle = 0.5 * (sampler.getPassTime(2) + sampler.getPassTime(3));
      expect(sampler.getKeyTime(middle) > path.keys[2].time && sampler.getKeyTime(middle) < path.keys[3].time, "a key goes between its neighbors");
    }

    void testScreenProjection() {
      const CameraPose pose { Vector3d { 10.0, 20.0, 30.0 }, lookingAt(0.0, 0.0) };
      const CameraAxes axes = axesOf(pose, kConvention);
      const double fieldOfView = 60.0 * kDegreesToRadians;
      const ScreenProjection projection { pose, kConvention, fieldOfView, 2.0, 0.1 };
      ScreenProjection::Line line;
      const double top = 5.0 * std::tan(0.5 * fieldOfView);
      const Vector3d center = pose.position + 5.0 * axes.forward;
      expect(projection.project(center, center + top * axes.up + 2.0 * top * axes.right, line) && std::abs(line.startX - 0.5) < 1e-9 && std::abs(line.startY - 0.5) < 1e-9 &&
             std::abs(line.endX - 1.0) < 1e-9 && std::abs(line.endY) < 1e-9, "the upper right corner of the view is that of the screen");
      expect(!projection.project(pose.position - axes.forward, pose.position - 2.0 * axes.forward, line), "nothing behind the camera is drawn");
      expect(projection.project(pose.position - axes.forward + axes.up, center + axes.up, line) && line.startY < -1.0 && std::abs(line.endY - (0.5 - 0.5 / top)) < 1e-9,
             "a line from behind the camera starts in front of it");
      expect(projection.project(center + axes.up, pose.position - axes.forward + axes.up, line) && line.endY < -1.0 && std::isfinite(line.endY), "a line may end behind the camera");
    }

    void testPathFiles() {
      CameraPath path = makeWindingPath();
      path.constantSpeed = true;
      path.loops = true;
      path.keys[1].arrival = Arrival::Straight;
      path.keys[2].arrival = Arrival::Cut;
      path.keys[2].ease = 1.0 / 3.0;
      path.keys[2].name = "Second shot #2";
      path.keys[3].shot.lens.hasFocus = true;
      const std::string text = writeCameraPath(path, { false, -1.0, 0.5 });
      CameraPath result;
      WorldInfo world;
      expect(readCameraPath(text, result, world).empty(), "a path can be read back");
      expect(!world.zUp && world.mirror == -1.0 && world.sceneScale == 0.5, "the path's world is read back");
      expect(result.name == path.name && result.constantSpeed && result.loops && result.keys.size() == path.keys.size(), "the path's settings are read back");
      for (size_t i = 0; i < std::min(result.keys.size(), path.keys.size()); i++) {
        const PathKey& a = result.keys[i];
        const PathKey& b = path.keys[i];
        expect(a.time == b.time && a.arrival == b.arrival && a.ease == b.ease && a.name == b.name && isSameShot(a.shot, b.shot), "a key is read back");
      }

      // This file stays readable in every later version.
      const std::string firstVersion =
        "camera_path 1\nup z\nmirror 1\nscene_scale 0.0142875\npath name=\"Bridge\"\nconstant_speed on\nloop off\n"
        "key 0 -78740 89130 7932 0 0 0.3827 0.9239 55 smooth 1\n"
        "key 4.5 -79130 89435 7948 0 0 0.5 0.866 50 straight 0 focus=3.2 f=2.8\n"
        "curve_handles 1 2 3\n"
        "key 8 -79460 89695 7942 0 0 0.6088 0.7934 45 cut 1 name=\"end\" exposure=1\n";
      expect(readCameraPath(firstVersion, result, world).empty(), "a file of the first version is read");
      expect(result.name == "Bridge" && result.constantSpeed && !result.loops && result.keys.size() == 3 && result.keys[1].time == 4.5 &&
             result.keys[1].arrival == Arrival::Straight && result.keys[1].shot.lens.focusMeters == 3.2 && result.keys[2].arrival == Arrival::Cut &&
             result.keys[2].name == "end" && result.keys[2].ease == 1.0 && result.keys[0].shot.pose.position.y == 89130.0, "its values are right");

      for (const char* line : { "key 1 0 0 0 0 0 0 1 55", "key 1 0 0 0 0 0 0 1 55 sideways 0", "key -1 0 0 0 0 0 0 1 55 smooth 0", "key nan 0 0 0 0 0 0 1 55 smooth 0",
                                "key 1 0 0 0 0 0 0 1 55 smooth x", "key 1 0 0 0 0 0 0 1 55 smooth 0 focus=0" }) {
        const size_t keys = result.keys.size();
        expect(readCameraPath("camera_path 1\n" + std::string(line) + "\n", result, world) == "Line 2 of the file cannot be read." && result.keys.size() == keys,
               std::string("a damaged key is named: ") + line);
      }
      expect(!readCameraPath("camera_path 1\nkey 2 0 0 0 0 0 0 1 55 smooth 0\nkey 1 0 0 0 0 0 0 1 55 smooth 0\n", result, world).empty(), "keys have to be in order");
      expect(!readCameraPath("camera_positions 1\n", result, world).empty(), "saved positions are not a path");
    }

    void run() {
      testPathPassesKeys();
      testPathDoesNotOvershoot();
      testPathIsSmooth();
      testConstantSpeed();
      testRestAndArrival();
      testLoop();
      testSmallPaths();
      testFocusOnPath();
      testFixedStep();
      testKeyEditing();
      testHistory();
      testThinning();
      testKeyTimes();
      testScreenProjection();
      testPathFiles();
      testSavedPositions();
      testDamagedFiles();
      testBlendShot();
    }
  }
}

int main() {
  dxvk::run();
  std::printf("%d of %d checks passed\n", dxvk::g_checks - dxvk::g_failures, dxvk::g_checks);
  return dxvk::g_failures > 0 ? 1 : 0;
}
