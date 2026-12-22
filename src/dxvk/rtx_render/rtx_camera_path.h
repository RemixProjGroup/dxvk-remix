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

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "rtx_camera_shot.h"

// Camera paths through keys. Nothing here needs a device, options or input, so the unit tests cover all of it.
// documentation/FreeCamera.md, "Camera paths" under "How it works", describes the curves.
namespace dxvk::free_camera {

  // How the camera comes from the key before.
  enum class Arrival : int {
    Smooth = 0,
    Straight,
    // The camera waits at the key before and jumps.
    Cut,
  };

  struct PathKey {
    double time = 0.0;
    CameraShot shot;
    Arrival arrival = Arrival::Smooth;
    // 0 passes the key at speed. 1 comes to rest there.
    double ease = 0.0;
    std::string name;
  };

  struct CameraPath {
    std::string name;
    // Sorted by time, with at least kMinKeyGap between two keys.
    std::vector<PathKey> keys;
    // The camera moves at one speed. The keys between two cuts then only keep their order, not their times.
    bool constantSpeed = false;
    bool loops = false;
  };

  constexpr double kMinKeyGap = 0.01;

  // Returns the rotation as an axis times an angle in radians, the short way around.
  inline Vector3d rotationVectorOf(const Quaternion& q) {
    const double sign = q.w < 0.0 ? -1.0 : 1.0;
    const Vector3d v { sign * q.x, sign * q.y, sign * q.z };
    const double sinHalf = std::sqrt(dot(v, v));
    return sinHalf > 1e-12 ? (2.0 * std::atan2(sinHalf, sign * q.w) / sinHalf) * v : 2.0 * v;
  }

  inline Quaternion quaternionFromRotationVector(const Vector3d& v) {
    const double angle = std::sqrt(dot(v, v));
    const Vector3d axis = angle > 1e-12 ? (std::sin(0.5 * angle) / angle) * v : 0.5 * v;
    return normalized(Quaternion { axis.x, axis.y, axis.z, std::cos(0.5 * angle) });
  }

  inline Quaternion conjugate(const Quaternion& q) {
    return Quaternion { -q.x, -q.y, -q.z, q.w };
  }

  // Returns the slope at a key between two segments with the given lengths in time and slopes.
  // A curve with these slopes never overshoots a key (Fritsch and Butland).
  inline double monotoneSlope(double timeBefore, double slopeBefore, double timeAfter, double slopeAfter) {
    if (slopeBefore * slopeAfter <= 0.0) {
      return 0.0;
    }
    const double weightBefore = timeBefore + 2.0 * timeAfter;
    const double weightAfter = 2.0 * timeBefore + timeAfter;
    return (weightBefore + weightAfter) / (weightBefore / slopeBefore + weightAfter / slopeAfter);
  }

  // Returns a cubic curve from a to b with the given changes over the whole segment at its ends. The part is 0 to 1.
  template<typename T>
  inline T hermite(const T& a, const T& b, const T& changeAtA, const T& changeAtB, double part) {
    const double s = part;
    const double s2 = s * s;
    const double s3 = s2 * s;
    return (2.0 * s3 - 3.0 * s2 + 1.0) * a + (3.0 * s2 - 2.0 * s3) * b + (s3 - 2.0 * s2 + s) * changeAtA + (s3 - s2) * changeAtB;
  }

  // Evaluates a path. It is built again whenever the path changes.
  class CameraPathSampler {
  public:
    CameraPathSampler() = default;

    CameraPathSampler(const CameraPath& path, const Vector3d& worldUp, const ViewConvention& convention)
      : m_keys { path.keys }
      , m_worldUp { worldUp }
      , m_convention { convention }
      , m_isConstantSpeed { path.constantSpeed } {
      const size_t count = m_keys.size();
      if (count == 0) {
        return;
      }
      m_segments.resize(count - 1);
      m_times.resize(count);
      for (size_t i = 0; i < count; i++) {
        m_times[i] = m_keys[i].time;
      }
      m_isClosed = path.loops && count > 2 && isSamePlace(m_keys.front(), m_keys.back()) &&
        std::none_of(m_keys.begin() + 1, m_keys.end(), [](const PathKey& key) { return key.arrival == Arrival::Cut; });

      for (size_t i = 0; i + 1 < count; i++) {
        buildCurve(i);
      }
      for (size_t first = 0; first < count;) {
        size_t last = first;
        while (last + 1 < count && m_keys[last + 1].arrival != Arrival::Cut) {
          ++last;
        }
        buildTiming(first, last);
        first = last + 1;
      }
      for (size_t i = 0; i < count; i++) {
        buildSlopes(i);
      }

      // Between keys without a lean, the shortest turn would lean the camera a little.
      m_isLevel = std::all_of(m_keys.begin(), m_keys.end(), [this](const PathKey& key) {
        const CameraAxes axes = axesOf(key.shot.pose, m_convention);
        return std::abs(levelAnglesOf(axes, m_worldUp).tilt) < kMaxTilt && std::abs(rollOf(axes, m_worldUp, m_convention)) < 1e-4;
      });
    }

    bool isEmpty() const { return m_keys.empty(); }
    double getStart() const { return isEmpty() ? 0.0 : m_keys.front().time; }
    double getEnd() const { return isEmpty() ? 0.0 : m_keys.back().time; }
    // The last key is at the place of the first one, and the camera passes it without a stop or a bend.
    bool isClosed() const { return m_isClosed; }

    // Returns when the camera passes a key. At constant speed this is not the key's own time.
    double getPassTime(size_t key) const {
      const Run& run = m_runs[m_runOfKey[key]];
      // The warped time rises steadily, so bisection finds its inverse.
      double low = run.start;
      double high = run.end;
      for (int i = 0; i < 60 && low < high; i++) {
        const double middle = 0.5 * (low + high);
        (warp(run, middle) < m_times[key] ? low : high) = middle;
      }
      return key == run.lastKey ? run.end : key == run.firstKey ? run.start : high;
    }

    // Returns the time that a new key needs for the camera to pass it at the given time.
    // At constant speed this is not the same time.
    double getKeyTime(double time) const {
      for (size_t i = 0; i + 1 < m_keys.size(); i++) {
        const double end = getPassTime(i + 1);
        if (time < end) {
          const double start = getPassTime(i);
          const double part = end > start ? std::clamp((time - start) / (end - start), 0.0, 1.0) : 0.0;
          return m_keys[i].time + part * (m_keys[i + 1].time - m_keys[i].time);
        }
      }
      return isEmpty() ? time : m_keys.back().time + std::max(time - getEnd(), 0.0);
    }

    // Returns true when the view jumps between the two times. The first one is already shown.
    bool hasCutBetween(double from, double to) const {
      const double low = std::min(from, to);
      const double high = std::max(from, to);
      return std::any_of(m_keys.begin(), m_keys.end(), [&](const PathKey& key) {
        return key.arrival == Arrival::Cut && &key != &m_keys.front() && key.time > low && key.time <= high;
      });
    }

    CameraShot at(double time) const {
      if (isEmpty()) {
        return CameraShot {};
      }
      if (time >= getEnd()) {
        return m_keys.back().shot;
      }
      if (time <= getStart()) {
        return m_keys.front().shot;
      }

      const auto nextRun = std::upper_bound(m_runs.begin(), m_runs.end(), time, [](double t, const Run& run) { return t < run.start; });
      const Run& run = *(nextRun - 1);
      const double runTime = warp(run, time);
      const auto nextKey = std::upper_bound(m_times.begin() + run.firstKey, m_times.begin() + run.lastKey + 1, runTime);
      const size_t key = static_cast<size_t>(nextKey - m_times.begin()) - 1;
      if (key >= run.lastKey) {
        // The camera waits for the cut.
        return m_keys[run.lastKey].shot;
      }

      const Segment& segment = m_segments[key];
      const double duration = m_times[key + 1] - m_times[key];
      const double part = (runTime - m_times[key]) / duration;

      CameraShot shot;
      const double length = hermite(0.0, segment.lengths.back(), segment.speedAtStart * duration, segment.speedAtEnd * duration, part);
      shot.pose.position = pointOf(segment, partOfLength(segment, length));
      shot.pose.orientation = orientationAt(key, part);
      if (m_isLevel) {
        levelHorizon(shot.pose, m_worldUp, m_convention);
      }

      const PathKey& a = m_keys[key];
      const PathKey& b = m_keys[key + 1];
      shot.lens = a.shot.lens;
      const auto channel = [&](size_t index) {
        return std::exp(hermite(channelOf(a, index), channelOf(b, index), m_slopes[key].channels[index] * duration,
                                m_slopes[key + 1].channels[index] * duration, part));
      };
      shot.lens.fieldOfView = fieldOfViewOf(channel(0));
      if (a.shot.lens.hasFocus && b.shot.lens.hasFocus) {
        shot.lens.focusMeters = channel(1);
        shot.lens.fNumber = channel(2);
      }
      return shot;
    }

  private:
    static constexpr size_t kLengthSteps = 64;
    static constexpr size_t kLensChannels = 3;
    // The longest part of a path at constant speed that each end takes to gain or lose its speed.
    static constexpr double kMaxRampPart = 0.5;

    struct Segment {
      Vector3d start { 0.0, 0.0, 0.0 };
      Vector3d end { 0.0, 0.0, 0.0 };
      Vector3d directionAtStart { 0.0, 0.0, 0.0 };
      Vector3d directionAtEnd { 0.0, 0.0, 0.0 };
      // The length of the curve up to each of the evenly spaced steps.
      std::array<double, kLengthSteps + 1> lengths {};
      double speedAtStart = 0.0;
      double speedAtEnd = 0.0;
    };

    // The keys between two cuts.
    struct Run {
      size_t firstKey = 0;
      size_t lastKey = 0;
      double start = 0.0;
      double end = 0.0;
      double rampAtStart = 0.0;
      double rampAtEnd = 0.0;
    };

    struct KeySlopes {
      Vector3d turn { 0.0, 0.0, 0.0 };
      std::array<double, kLensChannels> channels {};
    };

    static bool isSamePlace(const PathKey& a, const PathKey& b) {
      const Vector3d difference = a.shot.pose.position - b.shot.pose.position;
      const double size = 1.0 + std::sqrt(dot(a.shot.pose.position, a.shot.pose.position));
      const Vector3d turn = rotationVectorOf(conjugate(a.shot.pose.orientation) * b.shot.pose.orientation);
      return std::sqrt(dot(difference, difference)) < 1e-6 * size && std::sqrt(dot(turn, turn)) < 1e-5;
    }

    static double channelOf(const PathKey& key, size_t channel) {
      const CameraLens& lens = key.shot.lens;
      return std::log(channel == 0 ? focalLengthOf(lens.fieldOfView) : channel == 1 ? lens.focusMeters : lens.fNumber);
    }

    // Returns the segment that ends at a key, or no segment at a cut or at the start of an open path.
    static constexpr size_t kNoSegment = size_t(-1);
    size_t segmentBefore(size_t key) const {
      if (key == 0) {
        return m_isClosed ? m_segments.size() - 1 : kNoSegment;
      }
      return m_keys[key].arrival != Arrival::Cut ? key - 1 : kNoSegment;
    }
    size_t segmentAfter(size_t key) const {
      if (key + 1 == m_keys.size()) {
        return m_isClosed ? 0 : kNoSegment;
      }
      return m_keys[key + 1].arrival != Arrival::Cut ? key : kNoSegment;
    }

    Vector3d keyPosition(size_t key) const { return m_keys[key].shot.pose.position; }

    Vector3d chordOf(size_t segment) const { return keyPosition(segment + 1) - keyPosition(segment); }

    // A centripetal Catmull-Rom curve passes every key and does not loop or overshoot where keys are unevenly spaced.
    void buildCurve(size_t index) {
      Segment& segment = m_segments[index];
      if (m_keys[index + 1].arrival == Arrival::Cut) {
        return;
      }
      const Vector3d chord = chordOf(index);
      const double chordLength = std::sqrt(dot(chord, chord));
      segment.start = keyPosition(index);
      segment.end = keyPosition(index + 1);
      segment.directionAtStart = chord;
      segment.directionAtEnd = chord;

      if (m_keys[index + 1].arrival == Arrival::Smooth && chordLength > 0.0) {
        // Returns the direction at the end of this segment that the neighbor shares.
        const auto directionBeside = [&](size_t neighbor) {
          if (neighbor == kNoSegment) {
            return chord;
          }
          const Vector3d other = chordOf(neighbor);
          const double otherLength = std::sqrt(dot(other, other));
          if (otherLength < 1e-9 * chordLength) {
            return chord;
          }
          if (m_keys[neighbor + 1].arrival == Arrival::Straight) {
            return (chordLength / otherLength) * other;
          }
          const double knot = std::sqrt(chordLength);
          const double otherKnot = std::sqrt(otherLength);
          return knot * (other / otherKnot - (other + chord) / (otherKnot + knot) + chord / knot);
        };
        segment.directionAtStart = directionBeside(segmentBefore(index));
        segment.directionAtEnd = directionBeside(segmentAfter(index + 1));
      }

      for (size_t step = 0; step < kLengthSteps; step++) {
        segment.lengths[step + 1] = segment.lengths[step] + lengthBetween(segment, stepStart(step), stepStart(step + 1));
      }
    }

    static Vector3d pointOf(const Segment& segment, double part) {
      return hermite(segment.start, segment.end, segment.directionAtStart, segment.directionAtEnd, part);
    }

    // Returns how fast the point moves along the segment when the part grows evenly.
    static double partSpeedOf(const Segment& segment, double s) {
      const Vector3d derivative = (6.0 * s * (1.0 - s)) * (segment.end - segment.start) +
        ((1.0 - s) * (1.0 - 3.0 * s)) * segment.directionAtStart + (s * (3.0 * s - 2.0)) * segment.directionAtEnd;
      return std::sqrt(dot(derivative, derivative));
    }

    static double stepStart(size_t step) { return double(step) / double(kLengthSteps); }

    // Measures a short piece of a segment (Gauss and Legendre, three points).
    static double lengthBetween(const Segment& segment, double from, double to) {
      const double middle = 0.5 * (from + to);
      const double reach = 0.5 * (to - from);
      const double offset = 0.7745966692414834 * reach;
      return reach / 9.0 * (5.0 * partSpeedOf(segment, middle - offset) + 8.0 * partSpeedOf(segment, middle) + 5.0 * partSpeedOf(segment, middle + offset));
    }

    static double partOfLength(const Segment& segment, double length) {
      if (length <= 0.0) {
        return 0.0;
      }
      if (length >= segment.lengths.back()) {
        return 1.0;
      }
      const auto next = std::upper_bound(segment.lengths.begin(), segment.lengths.end(), length);
      const size_t step = static_cast<size_t>(next - segment.lengths.begin()) - 1;
      double low = stepStart(step);
      double high = stepStart(step + 1);
      const double start = low;
      const double rest = length - segment.lengths[step];
      double part = low + (high - low) * rest / (segment.lengths[step + 1] - segment.lengths[step]);
      // Newton's method, held between the ends of the step.
      for (int i = 0; i < 8; i++) {
        const double error = lengthBetween(segment, start, part) - rest;
        (error > 0.0 ? high : low) = part;
        const double speed = partSpeedOf(segment, part);
        const double better = speed > 0.0 ? part - error / speed : low;
        part = better >= low && better <= high ? better : 0.5 * (low + high);
      }
      return part;
    }

    // Sets when the camera passes the keys between two cuts.
    void buildTiming(size_t first, size_t last) {
      Run run;
      run.firstKey = first;
      run.lastKey = last;
      run.start = m_keys[first].time;
      run.end = m_keys[last].time;
      if (m_isConstantSpeed) {
        double length = 0.0;
        double movingTime = 0.0;
        for (size_t i = first; i < last; i++) {
          // A segment that only turns keeps its own time.
          if (m_segments[i].lengths.back() > 0.0) {
            length += m_segments[i].lengths.back();
            movingTime += m_keys[i + 1].time - m_keys[i].time;
          }
        }
        for (size_t i = first; i < last; i++) {
          const double segmentLength = m_segments[i].lengths.back();
          // Two keys that almost touch still need some time for the turn between them.
          const double duration = segmentLength > 0.0
            ? std::max(movingTime * segmentLength / length, 1e-9)
            : m_keys[i + 1].time - m_keys[i].time;
          m_times[i + 1] = m_times[i] + duration;
        }
        run.rampAtStart = kMaxRampPart * m_keys[first].ease * (run.end - run.start);
        run.rampAtEnd = kMaxRampPart * m_keys[last].ease * (run.end - run.start);
      }
      m_runs.push_back(run);
      m_runOfKey.resize(last + 1, m_runs.size() - 1);
    }

    // Returns the time in a run after its speed is ramped up and down at the ends.
    static double warp(const Run& run, double time) {
      if (run.rampAtStart + run.rampAtEnd <= 0.0) {
        return time;
      }
      const double duration = run.end - run.start;
      const double speed = duration / (duration - 0.5 * (run.rampAtStart + run.rampAtEnd));
      // The speed follows a smooth step, whose integral is x^3 - x^4 / 2.
      const auto ramped = [speed](double t, double ramp) {
        const double x = t / ramp;
        return speed * ramp * x * x * x * (1.0 - 0.5 * x);
      };
      const double t = std::clamp(time - run.start, 0.0, duration);
      if (t < run.rampAtStart) {
        return run.start + ramped(t, run.rampAtStart);
      }
      if (duration - t < run.rampAtEnd) {
        return run.end - ramped(duration - t, run.rampAtEnd);
      }
      return run.start + speed * (t - 0.5 * run.rampAtStart);
    }

    Vector3d turnOf(size_t segment) const {
      return rotationVectorOf(conjugate(m_keys[segment].shot.pose.orientation) * m_keys[segment + 1].shot.pose.orientation);
    }

    double durationOf(size_t segment) const { return m_times[segment + 1] - m_times[segment]; }

    // Sets how fast the camera moves, turns and zooms when it passes a key.
    void buildSlopes(size_t key) {
      m_slopes.resize(m_keys.size());
      const size_t before = segmentBefore(key);
      const size_t after = segmentAfter(key);
      // At constant speed, the ends of the run ease the whole movement.
      const double pass = m_isConstantSpeed ? 1.0 : 1.0 - m_keys[key].ease;

      const auto slopeOf = [&](double changeBefore, bool hasBefore, double changeAfter, bool hasAfter) {
        if (hasBefore && hasAfter) {
          return pass * monotoneSlope(durationOf(before), changeBefore / durationOf(before), durationOf(after), changeAfter / durationOf(after));
        }
        return hasBefore ? pass * changeBefore / durationOf(before) : hasAfter ? pass * changeAfter / durationOf(after) : 0.0;
      };
      const bool hasBefore = before != kNoSegment;
      const bool hasAfter = after != kNoSegment;

      const double speed = slopeOf(hasBefore ? m_segments[before].lengths.back() : 0.0, hasBefore,
                                   hasAfter ? m_segments[after].lengths.back() : 0.0, hasAfter);
      if (hasBefore) {
        m_segments[before].speedAtEnd = speed;
      }
      if (hasAfter) {
        m_segments[after].speedAtStart = speed;
      }

      KeySlopes& slopes = m_slopes[key];
      const Vector3d turnBefore = hasBefore ? turnOf(before) : Vector3d { 0.0, 0.0, 0.0 };
      const Vector3d turnAfter = hasAfter ? turnOf(after) : Vector3d { 0.0, 0.0, 0.0 };
      for (size_t axis = 0; axis < 3; axis++) {
        slopes.turn[axis] = slopeOf(turnBefore[axis], hasBefore, turnAfter[axis], hasAfter);
      }

      for (size_t channel = 0; channel < kLensChannels; channel++) {
        // A focus changes only between two keys that both have one.
        const auto isSet = [&](size_t segment) {
          return segment != kNoSegment &&
            (channel == 0 || (m_keys[segment].shot.lens.hasFocus && m_keys[segment + 1].shot.lens.hasFocus));
        };
        const auto changeOf = [&](size_t segment) {
          return isSet(segment) ? channelOf(m_keys[segment + 1], channel) - channelOf(m_keys[segment], channel) : 0.0;
        };
        slopes.channels[channel] = slopeOf(changeOf(before), isSet(before), changeOf(after), isSet(after));
      }
    }

    // A Bezier curve on the sphere of rotations. Its turning speeds at both ends are those of the keys, whatever the
    // segments' lengths in time are.
    Quaternion orientationAt(size_t segment, double part) const {
      const Quaternion& a = m_keys[segment].shot.pose.orientation;
      const Quaternion& d = m_keys[segment + 1].shot.pose.orientation;
      const double third = durationOf(segment) / 3.0;
      Vector3d turnAtStart = m_slopes[segment].turn;
      Vector3d turnAtEnd = m_slopes[segment + 1].turn;
      if (m_keys[segment + 1].arrival == Arrival::Straight) {
        const double passStart = m_isConstantSpeed ? 1.0 : 1.0 - m_keys[segment].ease;
        const double passEnd = m_isConstantSpeed ? 1.0 : 1.0 - m_keys[segment + 1].ease;
        turnAtStart = (passStart / durationOf(segment)) * turnOf(segment);
        turnAtEnd = (passEnd / durationOf(segment)) * turnOf(segment);
      }
      const Quaternion b = a * quaternionFromRotationVector(third * turnAtStart);
      const Quaternion c = d * quaternionFromRotationVector(-third * turnAtEnd);
      const Quaternion ab = slerp(a, b, part);
      const Quaternion bc = slerp(b, c, part);
      const Quaternion cd = slerp(c, d, part);
      return slerp(slerp(ab, bc, part), slerp(bc, cd, part), part);
    }

    std::vector<PathKey> m_keys;
    Vector3d m_worldUp { 0.0, 0.0, 1.0 };
    ViewConvention m_convention;
    bool m_isConstantSpeed = false;
    bool m_isClosed = false;
    bool m_isLevel = false;
    std::vector<Segment> m_segments;
    // When the camera passes each key, before the ramps at the ends of a run.
    std::vector<double> m_times;
    std::vector<Run> m_runs;
    std::vector<size_t> m_runOfKey;
    std::vector<KeySlopes> m_slopes;
  };

  // Adds a key and returns its place in the list. A key at the same time gets the new view and keeps the rest.
  inline size_t insertKey(CameraPath& path, const PathKey& key) {
    const auto next = std::lower_bound(path.keys.begin(), path.keys.end(), key.time, [](const PathKey& a, double time) { return a.time < time; });
    for (const auto neighbor : { next, next == path.keys.begin() ? next : next - 1 }) {
      if (neighbor != path.keys.end() && std::abs(neighbor->time - key.time) < kMinKeyGap) {
        neighbor->shot = key.shot;
        return static_cast<size_t>(neighbor - path.keys.begin());
      }
    }
    return static_cast<size_t>(path.keys.insert(next, key) - path.keys.begin());
  }

  // Returns the time for a new key: the given one, or a later one when a key is there already.
  inline double timeForNewKey(const CameraPath& path, double time, double secondsBetweenKeys) {
    if (path.keys.empty()) {
      return 0.0;
    }
    if (time > path.keys.back().time - kMinKeyGap) {
      return path.keys.back().time + std::max(secondsBetweenKeys, kMinKeyGap);
    }
    for (size_t i = 0; i + 1 < path.keys.size(); i++) {
      if (std::abs(path.keys[i].time - time) < kMinKeyGap) {
        return 0.5 * (path.keys[i].time + path.keys[i + 1].time);
      }
    }
    return time;
  }

  // Moves a key in time, at most up to its neighbors. With movesLater, all later keys move along.
  inline void moveKey(CameraPath& path, size_t index, double time, bool movesLater) {
    std::vector<PathKey>& keys = path.keys;
    const double low = index > 0 ? keys[index - 1].time + kMinKeyGap : 0.0;
    double target = std::max(time, low);
    if (!movesLater && index + 1 < keys.size()) {
      target = std::max(std::min(target, keys[index + 1].time - kMinKeyGap), low);
    }
    const double offset = target - keys[index].time;
    for (size_t i = index; i < (movesLater ? keys.size() : index + 1); i++) {
      keys[i].time += offset;
    }
  }

  // Makes the whole path longer or shorter. The keys keep their shares of it.
  inline void setPathLength(CameraPath& path, double seconds) {
    if (path.keys.size() < 2) {
      return;
    }
    const double start = path.keys.front().time;
    const double length = path.keys.back().time - start;
    double shortestGap = length;
    for (size_t i = 0; i + 1 < path.keys.size(); i++) {
      shortestGap = std::min(shortestGap, path.keys[i + 1].time - path.keys[i].time);
    }
    const double scale = std::max(seconds / length, kMinKeyGap / shortestGap);
    for (PathKey& key : path.keys) {
      key.time = start + (key.time - start) * scale;
    }
  }

  // How far a recorded movement may be off when keys are left out.
  struct ThinningLimits {
    double distance = 1.0;
    double angle = 0.5 * kDegreesToRadians;
    double zoomRatio = 0.005;
  };

  // Leaves out the keys of a recorded movement that the path through the remaining ones replaces.
  inline std::vector<PathKey> thinKeys(const std::vector<PathKey>& keys, const ThinningLimits& limits, const Vector3d& worldUp,
                                       const ViewConvention& convention) {
    if (keys.size() < 3) {
      return keys;
    }
    // Each round adds the worst key between two kept ones, until the path through the kept keys is close enough.
    std::vector<size_t> kept { 0, keys.size() - 1 };
    while (true) {
      CameraPath path;
      for (const size_t index : kept) {
        path.keys.push_back(keys[index]);
      }
      const CameraPathSampler sampler { path, worldUp, convention };
      std::vector<size_t> added;
      for (size_t i = 0; i + 1 < kept.size(); i++) {
        double worst = 1.0;
        size_t worstKey = kept[i];
        for (size_t key = kept[i] + 1; key < kept[i + 1]; key++) {
          const CameraShot shot = sampler.at(keys[key].time);
          const Vector3d distance = shot.pose.position - keys[key].shot.pose.position;
          const Vector3d turn = rotationVectorOf(conjugate(shot.pose.orientation) * keys[key].shot.pose.orientation);
          const double zoom = std::log(focalLengthOf(shot.lens.fieldOfView) / focalLengthOf(keys[key].shot.lens.fieldOfView));
          const double error = std::max({ std::sqrt(dot(distance, distance)) / limits.distance, std::sqrt(dot(turn, turn)) / limits.angle,
                                          std::abs(zoom) / limits.zoomRatio });
          if (error > worst) {
            worst = error;
            worstKey = key;
          }
        }
        if (worstKey != kept[i]) {
          added.push_back(worstKey);
        }
      }
      if (added.empty()) {
        return path.keys;
      }
      kept.insert(kept.end(), added.begin(), added.end());
      std::sort(kept.begin(), kept.end());
    }
  }

  // Keeps the path before each change.
  class PathHistory {
  public:
    // Call it before a change.
    void store(const CameraPath& path) {
      m_undo.push_back(path);
      if (m_undo.size() > kMaxSteps) {
        m_undo.erase(m_undo.begin());
      }
      m_redo.clear();
    }

    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }

    void undo(CameraPath& path) { swapStep(m_undo, m_redo, path); }
    void redo(CameraPath& path) { swapStep(m_redo, m_undo, path); }

  private:
    static constexpr size_t kMaxSteps = 100;

    static void swapStep(std::vector<CameraPath>& from, std::vector<CameraPath>& to, CameraPath& path) {
      if (!from.empty()) {
        to.push_back(std::move(path));
        path = std::move(from.back());
        from.pop_back();
      }
    }

    std::vector<CameraPath> m_undo;
    std::vector<CameraPath> m_redo;
  };

  constexpr std::string_view kCameraPathKind = "camera_path";

  inline std::string writeCameraPath(const CameraPath& path, const WorldInfo& world) {
    std::string text;
    camera_text::addHeader(text, kCameraPathKind, world);
    text.append("path");
    camera_text::addQuoted(text, "name", path.name);
    text.append(path.constantSpeed ? "\nconstant_speed on\n" : "\nconstant_speed off\n");
    text.append(path.loops ? "loop on\n" : "loop off\n");
    text.append("# key  seconds  x y z  qx qy qz qw  field of view in degrees  smooth|straight|cut  ease from 0 to 1\n");
    for (const PathKey& key : path.keys) {
      text.append("key");
      camera_text::addNumber(text, key.time);
      camera_text::addShot(text, key.shot);
      text.append(key.arrival == Arrival::Smooth ? " smooth" : key.arrival == Arrival::Straight ? " straight" : " cut");
      camera_text::addNumber(text, key.ease);
      camera_text::addFocus(text, key.shot.lens);
      if (!key.name.empty()) {
        camera_text::addQuoted(text, "name", key.name);
      }
      text.push_back('\n');
    }
    return text;
  }

  // Returns an empty text, or a sentence that says what is wrong with the file. The path is then left alone.
  inline std::string readCameraPath(std::string_view text, CameraPath& path, WorldInfo& world) {
    CameraPath result;
    const std::string problem = camera_text::readStatements(
      text, kCameraPathKind, world, [&result](const std::vector<std::string>& tokens) {
        std::string_view value;
        if (tokens[0] == "path") {
          for (const std::string& token : tokens) {
            if (camera_text::readNamed(token, "name", value)) {
              result.name = std::string(value);
            }
          }
        } else if (tokens[0] == "constant_speed" && tokens.size() > 1) {
          result.constantSpeed = tokens[1] == "on";
        } else if (tokens[0] == "loop" && tokens.size() > 1) {
          result.loops = tokens[1] == "on";
        } else if (tokens[0] == "key") {
          constexpr size_t kArrivalToken = 2 + camera_text::kShotTokens;
          PathKey key;
          if (tokens.size() < kArrivalToken + 2 || !camera_text::readNumber(tokens[1], key.time) ||
              !camera_text::readShot(tokens, 2, key.shot) || !camera_text::readNumber(tokens[kArrivalToken + 1], key.ease) ||
              !camera_text::readShotDetails(tokens, kArrivalToken + 2, key.shot.lens, key.name)) {
            return false;
          }
          const std::string& arrival = tokens[kArrivalToken];
          if (arrival != "smooth" && arrival != "straight" && arrival != "cut") {
            return false;
          }
          key.arrival = arrival == "smooth" ? Arrival::Smooth : arrival == "straight" ? Arrival::Straight : Arrival::Cut;
          key.ease = std::clamp(key.ease, 0.0, 1.0);
          // Half of the gap leaves room for the rounding of times that were typed by hand.
          if (key.time < 0.0 || (!result.keys.empty() && key.time < result.keys.back().time + 0.5 * kMinKeyGap)) {
            return false;
          }
          result.keys.push_back(std::move(key));
        }
        return true;
      });
    if (problem.empty()) {
      path = std::move(result);
    }
    return problem;
  }

}
