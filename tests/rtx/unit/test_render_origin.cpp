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

// The arithmetic of the render origin (rtx_render_origin.h): the ways to tell it, shifts and rebasing, for origins on a
// 4096 grid and on a grid that is not a power of two (4096 * 1.428571).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../../../src/util/log/log.h"
#include "../../../src/dxvk/rtx_render/rtx_render_origin.h"

namespace dxvk {
  // Logger needed by shared code used in this unit test.
  Logger Logger::s_instance("test_render_origin.log");
}

namespace {
  using namespace dxvk;
  using Source = RenderOrigin::Source;
  using Result = RenderOrigin::Result;

  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  bool sameBits(const Matrix4& a, const Matrix4& b) {
    return std::memcmp(&a, &b, sizeof(Matrix4)) == 0;
  }

  // True when the positions differ by at most one float step at their magnitude on every axis.
  bool withinOneStep(const Vector3& a, const Vector3& b) {
    for (uint32_t axis = 0; axis < 3; ++axis) {
      const float magnitude = std::max(std::abs(a[axis]), std::abs(b[axis]));
      if (std::abs(a[axis] - b[axis]) > std::nextafter(magnitude, INFINITY) - magnitude) {
        return false;
      }
    }
    return true;
  }

  // Origins one grid step apart on each axis, around a point far from the world's zero.
  std::vector<Vector3d> origins(double grid) {
    std::vector<Vector3d> list;
    for (int step = -3; step <= 3; ++step) {
      const double x = std::round(-114688.0 / grid + step) * grid;
      const double y = std::round(126976.0 / grid - step) * grid;
      const double z = std::round(12288.0 / grid + step) * grid;
      list.push_back(Vector3d { Vector3(float(x), float(y), float(z)) });
    }
    return list;
  }

  void testDeclare(double grid) {
    const std::vector<Vector3d> list = origins(grid);
    RenderOrigin origin;
    uint32_t frame = 10;
    expect(!origin.known() && origin.renderToCacheOffset() == Vector3d(0.0), "a host without an origin has no offset");
    expect(origin.declare(list[0], Source::GameValue, frame, false) == Result::None, "the first origin moves nothing");
    expect(origin.known() && origin.origin() == list[0], "the first origin is the current one");
    expect(origin.renderToCacheOffset() == Vector3d(0.0), "the first origin does not move the caches");
    for (size_t i = 1; i < list.size(); ++i) {
      ++frame;
      const Vector3d previous = origin.origin();
      const Vector3d cachePoint = Vector3d(5.0, 6.0, 7.0) + origin.renderToCacheOffset();
      expect(origin.declare(list[i], Source::GameValue, frame, false) == Result::Shift, "a new origin is a shift");
      expect(origin.lastShiftDelta() == previous - list[i], "the delta is the previous minus the current origin");
      expect(Vector3d(5.0, 6.0, 7.0) + origin.lastShiftDelta() + origin.renderToCacheOffset() == cachePoint,
             "a point keeps its place in cache space");
      expect(origin.declare(list[i], Source::RetainedDraw, frame, true) == Result::None,
             "the same origin told twice in a frame is one shift");
      expect(origin.declareShift(previous - list[i], frame) == Result::None,
             "the matching shift event in the same frame is no second shift");
      expect(origin.declare(list[0] + Vector3d(100.0), Source::RetainedDraw, frame, true) == Result::Conflict,
             "another origin in the same frame is a conflict");
      expect(origin.declareShift(Vector3d(100.0), frame) == Result::Conflict,
             "a shift event that does not match the frame's origin is a conflict");
      expect(origin.origin() == list[i], "a conflict changes nothing");
    }

    // The Main camera is already set, so the game value is the next frame's.
    ++frame;
    const Vector3d current = origin.origin();
    expect(origin.declare(list[0], Source::GameValue, frame, true) == Result::None && origin.origin() == current,
           "a game value after the Main camera waits");
    ++frame;
    expect(origin.declare(list[0], Source::GameValue, frame, false) == Result::Shift, "and shifts in the next frame");
    // A retained draw carries the current frame's origin, so it counts even after the Main camera.
    ++frame;
    expect(origin.declare(list[1], Source::RetainedDraw, frame, true) == Result::Shift,
           "a retained draw after the Main camera shifts at once");
    // One way may still tell the old origin when the other already tells the new one.
    ++frame;
    expect(origin.declare(list[1], Source::RetainedDraw, frame, false) == Result::None, "an origin that stays is no shift");
    expect(origin.declare(list[2], Source::GameValue, frame, false) == Result::Shift, "and holds back no move");
    expect(origin.declare(list[1], Source::RetainedDraw, frame, true) == Result::Conflict, "the old origin does not return");
  }

  void testShiftEvent(double grid) {
    const std::vector<Vector3d> list = origins(grid);
    RenderOrigin origin;
    uint32_t frame = 1;
    expect(origin.declareShift(Vector3d(0.0), frame) == Result::None, "an event without a move is no shift");
    expect(origin.declareShift(Vector3d(4096.0, 0.0, 0.0), frame) == Result::Shift, "a first event is a shift");
    expect(origin.renderToCacheOffset() == Vector3d(-4096.0, 0.0, 0.0), "it moves the render space, not the caches");
    expect(!origin.known(), "an event alone does not tell the origin");

    // The first origin after events names the current one.
    ++frame;
    expect(origin.declare(list[0], Source::RetainedDraw, frame, true) == Result::None && origin.known(),
           "the first origin after events moves nothing");
    expect(origin.renderToCacheOffset() == Vector3d(-4096.0, 0.0, 0.0), "and leaves the caches where they are");
    ++frame;
    expect(origin.declare(list[0], Source::RetainedDraw, frame, true) == Result::None, "it stays the current one");

    for (size_t i = 1; i < list.size(); ++i) {
      ++frame;
      // The host sends the move of its render positions as a float.
      const Vector3d renderDelta { Vector3 { origin.origin() - list[i] } };
      expect(origin.declareShift(renderDelta, frame) == Result::Shift, "an event shifts");
      expect(withinOneStep(Vector3 { origin.lastShiftDelta() }, Vector3 { renderDelta }), "by the move it tells");
      expect(origin.declareShift(renderDelta, frame) == Result::None, "a repeated event in the frame is the same shift");
      expect(origin.declare(list[i], Source::GameValue, frame, false) == Result::None,
             "an event and the matching origin are one shift");
      ++frame;
      expect(origin.declare(list[i], Source::GameValue, frame, false) == Result::None && origin.origin() == list[i],
             "the next frame finds the origin the host told");
    }
  }

  void testEventRounding() {
    // Origins that are no floats, whose difference rounds when it is sent.
    RenderOrigin origin;
    const Vector3d from(-114688.123, 126976.777, 12288.4);
    const Vector3d to(-110592.921, 122880.015, 8192.303);
    origin.declare(from, Source::GameValue, 1, false);
    expect(origin.declareShift(Vector3d { Vector3 { from - to } }, 2) == Result::Shift, "a rounded event shifts");
    expect(origin.declare(to, Source::GameValue, 2, false) == Result::None, "the exact origin is no second shift");
    expect(origin.declare(Vector3d { Vector3 { to } }, Source::RetainedDraw, 2, true) == Result::None,
           "the same origin as a float is no conflict");
    expect(origin.declare(to, Source::GameValue, 3, false) == Result::None, "nor is it a shift in the next frame");
    // Moves far below a float step of the origin still add up.
    RenderOrigin moving;
    moving.adopt(from);
    bool allShift = true;
    for (uint32_t frame = 1; frame <= 1000; ++frame) {
      allShift = allShift && moving.declareShift(Vector3d(0.001, 0.0, 0.0), frame) == Result::Shift;
    }
    expect(allShift, "small events shift");
    expect(std::abs(moving.origin().x - (from.x - 1.0)) < 1e-6, "small events add up");
  }

  void testAdopt() {
    // A host that drew at origin zero before it tells an origin really moves.
    RenderOrigin origin;
    origin.adopt(Vector3d(0.0));
    expect(origin.declare(Vector3d(4096.0, 0.0, 0.0), Source::RetainedDraw, 5, true) == Result::Shift,
           "an origin after an adopted one is a shift");
    expect(origin.lastShiftDelta() == Vector3d(-4096.0, 0.0, 0.0), "from the adopted one");
    origin.adopt(Vector3d(1.0));
    expect(origin.origin() == Vector3d(4096.0, 0.0, 0.0), "a known origin is not adopted again");
    // An origin after a time without one is adopted, and cache space stays relative to the positions of now.
    const Vector3d offset = origin.renderToCacheOffset();
    origin.forget();
    expect(origin.declare(Vector3d(9000.0, 0.0, 0.0), Source::GameValue, 9, false) == Result::None &&
           origin.renderToCacheOffset() == offset, "an origin after a forgotten one moves nothing");
    // An origin that is told, instead of adopted, is the one of its frame.
    RenderOrigin told;
    told.declare(Vector3d(0.0), Source::RetainedDraw, 5, true);
    expect(told.declare(Vector3d(4096.0, 0.0, 0.0), Source::RetainedDraw, 5, true) == Result::Conflict,
           "an origin after the first one of the same frame is a conflict");
    // The frame's origin after its shift event only names it.
    RenderOrigin afterEvent;
    afterEvent.declareShift(Vector3d(4096.0, 0.0, 0.0), 5);
    expect(afterEvent.declare(Vector3d(9000.0, 0.0, 0.0), Source::RetainedDraw, 5, true) == Result::None,
           "the first origin in the frame of an event is no second shift");
    expect(afterEvent.declareShift(Vector3d(4096.0, 0.0, 0.0), 5) == Result::None, "the event still counts once");
    expect(afterEvent.renderToCacheOffset() == Vector3d(-4096.0, 0.0, 0.0), "the caches moved by the event only");
    // The other order: the first origin, then the event of the move that led to it.
    RenderOrigin beforeEvent;
    beforeEvent.declare(Vector3d(9000.0, 0.0, 0.0), Source::GameValue, 5, false);
    expect(beforeEvent.declareShift(Vector3d(4096.0, 0.0, 0.0), 5) == Result::Shift, "the event after the first origin shifts");
    expect(beforeEvent.lastShiftDelta() == Vector3d(4096.0, 0.0, 0.0) &&
           beforeEvent.renderToCacheOffset() == Vector3d(-4096.0, 0.0, 0.0), "by the move it tells");
    expect(beforeEvent.origin() == Vector3d(9000.0, 0.0, 0.0), "the origin stays the one told");
    expect(beforeEvent.declareShift(Vector3d(4096.0, 0.0, 0.0), 5) == Result::None, "a repeated event is the same shift");
    expect(beforeEvent.declare(Vector3d(9000.0, 0.0, 0.0), Source::GameValue, 6, false) == Result::None,
           "the next frame finds the same origin");
  }

  void testBase() {
    render_origin::Base base { Vector3d(1.0), 7 };
    base.onShift(Vector3d(2.0), 8);
    expect(base.origin == Vector3d(1.0), "a transform from an earlier frame keeps its base");
    base.onShift(Vector3d(2.0), 7);
    expect(base.origin == Vector3d(2.0), "a transform sent ahead of the shift in its frame is around the new origin");
  }

  void testRebase(double grid) {
    const std::vector<Vector3d> list = origins(grid);
    Matrix4 absolute;
    absolute[0] = Vector4(0.8f, 0.6f, 0.f, 0.f);
    absolute[1] = Vector4(-0.6f, 0.8f, 0.f, 0.f);
    absolute[3] = Vector4(float(list[0].x + 1234.567), float(list[0].y - 987.25), float(list[0].z + 3.125), 1.f);
    const Matrix4 sent = render_origin::rebase(absolute, Vector3d(0.0), list[0]);
    expect(sameBits(render_origin::rebase(sent, list[0], list[0]), sent),
           "at the origin it was sent around, a transform is the one sent");
    for (const Vector3d& origin : list) {
      const Matrix4 fromAbsolute = render_origin::rebase(absolute, Vector3d(0.0), origin);
      const Matrix4 fromSent = render_origin::rebase(sent, list[0], origin);
      expect(withinOneStep(fromAbsolute[3].xyz(), fromSent[3].xyz()),
             "a transform sent relative to an earlier origin lands where the absolute one does");
      expect(std::memcmp(&fromAbsolute[0], &absolute[0], 3 * sizeof(Vector4)) == 0, "rebasing keeps the linear part");
    }
  }

  void testShift() {
    const Vector3 exact = render_origin::shift(Vector3(1234.5f, -77.25f, 3.0f), Vector3d(4096.0, -8192.0, 4096.0));
    expect(exact == Vector3(5330.5f, -8269.25f, 4099.0f), "a shift of a small position by whole units is exact");
    Matrix4 transform;
    transform[0] = Vector4(2.f, 0.f, 0.f, 0.f);
    transform[3] = Vector4(1.f, 2.f, 3.f, 1.f);
    const Matrix4 moved = render_origin::shift(transform, Vector3d(10.0, 20.0, 30.0));
    expect(moved[3] == Vector4(11.f, 22.f, 33.f, 1.f) && std::memcmp(&moved, &transform, 3 * sizeof(Vector4)) == 0,
           "a shifted transform only changes its translation");
  }
}

int main() {
  for (const double grid : { 4096.0, 4096.0 * 1.428571 }) {
    testDeclare(grid);
    testShiftEvent(grid);
    testRebase(grid);
  }
  testShift();
  testEventRounding();
  testAdopt();
  testBase();
  if (g_failures != 0) {
    std::printf("test_render_origin: %d failures\n", g_failures);
    return 1;
  }
  std::printf("test_render_origin: passed\n");
  return 0;
}
