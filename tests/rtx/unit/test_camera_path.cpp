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
#include "../../../src/dxvk/rtx_render/rtx_camera_shot.h"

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

    void run() {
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
