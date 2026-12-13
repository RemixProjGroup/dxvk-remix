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
#include <cmath>

#include "../../util/util_matrix.h"
#include "../../util/util_vector.h"

// The free camera's maths, without a device, options or input, so that the unit tests cover all of it.
// documentation/FreeCamera.md, "How it works", describes the conventions.
namespace dxvk::free_camera {

  constexpr double kPi = 3.14159265358979323846;
  constexpr double kDegreesToRadians = kPi / 180.0;
  // The camera never looks straight up or down while the horizon is kept level, so it cannot flip over.
  constexpr double kMaxTilt = 89.5 * kDegreesToRadians;

  // A unit quaternion.
  struct Quaternion {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    double w = 1.0;
  };

  // The camera's axes in world space, each of unit length.
  struct CameraAxes {
    Vector3d right { 1.0, 0.0, 0.0 };
    Vector3d up { 0.0, 1.0, 0.0 };
    Vector3d forward { 0.0, 0.0, 1.0 };
  };

  struct CameraPose {
    Vector3d position { 0.0, 0.0, 0.0 };
    // Rotates the x, y and z axes onto (mirror * right, up, forward).
    Quaternion orientation;
  };

  // How a game's view-to-world matrix relates to the camera's axes.
  struct ViewConvention {
    // 1 when the projection looks along +z of view space.
    // -1 when it looks along -z.
    double forwardSign = 1.0;
    // 1 when (right, up, forward) is a right-handed triple.
    // -1 when it is a left-handed one.
    double mirror = 1.0;
    // The lengths of the matrix's axes.
    Vector3d scale { 1.0, 1.0, 1.0 };
  };

  // How far the camera moves and turns in one step.
  struct CameraMotion {
    // Distances in world units.
    double moveRight = 0.0;
    double moveUp = 0.0;
    double moveForward = 0.0;

    // Angles in radians.
    double turnRight = 0.0;
    double tiltUp = 0.0;
    double rollRight = 0.0;
  };

  struct MoveRules {
    // Turns around the world's up direction and keeps the roll, so the horizon does not tilt by itself.
    // Otherwise the camera turns around its own axes.
    bool keepLevel = true;
    // Forward and back stay at the same height, wherever the camera looks.
    bool levelForward = false;
  };

  inline Vector3d normalizedOr(const Vector3d& v, const Vector3d& fallback) {
    const double len = std::sqrt(dot(v, v));
    return len > 1e-12 ? v / len : fallback;
  }

  inline Quaternion normalized(const Quaternion& q) {
    const double len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return len > 1e-12 ? Quaternion { q.x / len, q.y / len, q.z / len, q.w / len } : Quaternion {};
  }

  // Returns the rotation whose columns are the given right-handed orthonormal axes.
  inline Quaternion quaternionFromAxes(const Vector3d& x, const Vector3d& y, const Vector3d& z) {
    Quaternion q;
    const double trace = x.x + y.y + z.z;
    if (trace > 0.0) {
      const double s = 2.0 * std::sqrt(1.0 + trace);
      q = { (y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, 0.25 * s };
    } else if (x.x > y.y && x.x > z.z) {
      const double s = 2.0 * std::sqrt(1.0 + x.x - y.y - z.z);
      q = { 0.25 * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s };
    } else if (y.y > z.z) {
      const double s = 2.0 * std::sqrt(1.0 + y.y - x.x - z.z);
      q = { (y.x + x.y) / s, 0.25 * s, (z.y + y.z) / s, (z.x - x.z) / s };
    } else {
      const double s = 2.0 * std::sqrt(1.0 + z.z - x.x - y.y);
      q = { (z.x + x.z) / s, (z.y + y.z) / s, 0.25 * s, (x.y - y.x) / s };
    }
    return normalized(q);
  }

  // Returns the rotation that applies b first and a second.
  inline Quaternion operator*(const Quaternion& a, const Quaternion& b) {
    return Quaternion {
      a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
      a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
      a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
      a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
  }

  inline Vector3d rotate(const Quaternion& q, const Vector3d& v) {
    const Vector3d axis { q.x, q.y, q.z };
    const Vector3d t = 2.0 * cross(axis, v);
    return v + q.w * t + cross(axis, t);
  }

  inline ViewConvention readConvention(const Matrix4d& viewToWorld, bool isLHS) {
    const Vector3d x { viewToWorld[0].xyz() };
    const Vector3d y { viewToWorld[1].xyz() };
    const Vector3d z { viewToWorld[2].xyz() };
    ViewConvention convention;
    convention.forwardSign = isLHS ? 1.0 : -1.0;
    convention.mirror = dot(cross(x, y), z) * convention.forwardSign < 0.0 ? -1.0 : 1.0;
    convention.scale = Vector3d { std::sqrt(dot(x, x)), std::sqrt(dot(y, y)), std::sqrt(dot(z, z)) };
    return convention;
  }

  inline CameraAxes axesOf(const CameraPose& pose, const ViewConvention& convention) {
    CameraAxes axes;
    axes.right = convention.mirror * rotate(pose.orientation, Vector3d { 1.0, 0.0, 0.0 });
    axes.up = rotate(pose.orientation, Vector3d { 0.0, 1.0, 0.0 });
    axes.forward = rotate(pose.orientation, Vector3d { 0.0, 0.0, 1.0 });
    return axes;
  }

  inline Quaternion orientationFromAxes(const CameraAxes& axes, const ViewConvention& convention) {
    // The forward axis is kept exactly and the others are made perpendicular to it, since a game's matrix is only
    // orthogonal to float precision.
    const Vector3d z = normalizedOr(axes.forward, Vector3d { 0.0, 0.0, 1.0 });
    const Vector3d y = normalizedOr(axes.up - dot(axes.up, z) * z, convention.mirror * cross(z, axes.right));
    return quaternionFromAxes(cross(y, z), y, z);
  }

  inline CameraPose poseFromViewToWorld(const Matrix4d& viewToWorld, const ViewConvention& convention) {
    CameraAxes axes;
    axes.right = Vector3d { viewToWorld[0].xyz() };
    axes.up = Vector3d { viewToWorld[1].xyz() };
    axes.forward = convention.forwardSign * Vector3d { viewToWorld[2].xyz() };
    CameraPose pose;
    pose.position = Vector3d { viewToWorld[3].xyz() };
    pose.orientation = orientationFromAxes(axes, convention);
    return pose;
  }

  inline Matrix4d viewToWorldFromPose(const CameraPose& pose, const ViewConvention& convention) {
    const CameraAxes axes = axesOf(pose, convention);
    return Matrix4d {
      Vector4d { convention.scale.x * axes.right, 0.0 },
      Vector4d { convention.scale.y * axes.up, 0.0 },
      Vector4d { convention.scale.z * convention.forwardSign * axes.forward, 0.0 },
      Vector4d { pose.position, 1.0 }
    };
  }

  // Returns the world's up direction. Some games have a world whose up axis points down, which the game camera's own
  // up direction shows.
  inline Vector3d worldUpFor(bool zUp, const Vector3d& gameCameraUp) {
    const Vector3d axis = zUp ? Vector3d { 0.0, 0.0, 1.0 } : Vector3d { 0.0, 1.0, 0.0 };
    return dot(gameCameraUp, axis) < -1e-3 ? -axis : axis;
  }

  // An orientation described against the horizon.
  struct LevelAngles {
    // The horizontal direction the camera faces.
    Vector3d heading { 1.0, 0.0, 0.0 };
    double tilt = 0.0;
  };

  inline LevelAngles levelAnglesOf(const CameraAxes& axes, const Vector3d& worldUp) {
    LevelAngles angles;
    const double sinTilt = std::clamp(dot(axes.forward, worldUp), -1.0, 1.0);
    const Vector3d horizontal = axes.forward - sinTilt * worldUp;
    angles.tilt = std::atan2(sinTilt, std::sqrt(dot(horizontal, horizontal)));
    // A camera that looks straight down faces where its up direction points, and one that looks straight up faces
    // the opposite way.
    const Vector3d upHorizontal = axes.up - dot(axes.up, worldUp) * worldUp;
    const Vector3d anyHorizontal = std::abs(worldUp.x) < 0.5 ? Vector3d { 1.0, 0.0, 0.0 } : Vector3d { 0.0, 1.0, 0.0 };
    angles.heading = dot(horizontal, horizontal) > 1e-12
      ? normalizedOr(horizontal, anyHorizontal)
      : normalizedOr(sinTilt > 0.0 ? -upHorizontal : upHorizontal, anyHorizontal);
    return angles;
  }

  inline CameraAxes axesFromLevelAngles(const LevelAngles& angles, const Vector3d& worldUp, const ViewConvention& convention) {
    CameraAxes axes;
    axes.forward = std::cos(angles.tilt) * angles.heading + std::sin(angles.tilt) * worldUp;
    axes.right = convention.mirror * cross(worldUp, angles.heading);
    axes.up = std::cos(angles.tilt) * worldUp - std::sin(angles.tilt) * angles.heading;
    return axes;
  }

  // Returns how far the camera is rolled from a level horizon. A positive roll leans the camera to the right.
  inline double rollOf(const CameraAxes& axes, const Vector3d& worldUp, const ViewConvention& convention) {
    const CameraAxes level = axesFromLevelAngles(levelAnglesOf(axes, worldUp), worldUp, convention);
    return std::atan2(dot(axes.up, level.right), dot(axes.up, level.up));
  }

  inline void setLevelAngles(CameraPose& pose, const LevelAngles& angles, double roll, const Vector3d& worldUp, const ViewConvention& convention) {
    CameraAxes axes = axesFromLevelAngles({ angles.heading, std::clamp(angles.tilt, -kMaxTilt, kMaxTilt) }, worldUp, convention);
    axes.up = std::cos(roll) * axes.up + std::sin(roll) * axes.right;
    axes.right = convention.mirror * cross(axes.up, axes.forward);
    pose.orientation = orientationFromAxes(axes, convention);
  }

  // The heading as a number, for people to read and type: 0 looks along the world's x axis, and turning right adds.
  inline double headingAngleOf(const Vector3d& heading, const Vector3d& worldUp, const ViewConvention& convention) {
    const Vector3d zero { 1.0, 0.0, 0.0 };
    return std::atan2(dot(heading, convention.mirror * cross(worldUp, zero)), heading.x);
  }

  inline Vector3d headingFromAngle(double angle, const Vector3d& worldUp, const ViewConvention& convention) {
    const Vector3d zero { 1.0, 0.0, 0.0 };
    return std::cos(angle) * zero + (std::sin(angle) * convention.mirror) * cross(worldUp, zero);
  }

  // Removes the roll. The camera keeps looking where it looks.
  inline void levelHorizon(CameraPose& pose, const Vector3d& worldUp, const ViewConvention& convention) {
    setLevelAngles(pose, levelAnglesOf(axesOf(pose, convention), worldUp), 0.0, worldUp, convention);
  }

  // Turns around the world's up direction, tilts around the camera's horizontal right axis, and then rolls around the
  // view direction. Turning and tilting do not change the roll.
  inline void turnLevel(CameraPose& pose, double turnRight, double tiltUp, double rollRight, const Vector3d& worldUp, const ViewConvention& convention) {
    const CameraAxes axes = axesOf(pose, convention);
    LevelAngles angles = levelAnglesOf(axes, worldUp);
    const Vector3d right = convention.mirror * cross(worldUp, angles.heading);
    angles.heading = normalizedOr(std::cos(turnRight) * angles.heading + std::sin(turnRight) * right, angles.heading);
    angles.tilt += tiltUp;
    setLevelAngles(pose, angles, rollOf(axes, worldUp, convention) + rollRight, worldUp, convention);
  }

  // Turns, tilts and rolls around the camera's own axes at the same time, without limits.
  inline void turnFree(CameraPose& pose, double turnRight, double tiltUp, double rollRight, const ViewConvention& convention) {
    const Vector3d rotation { -tiltUp, convention.mirror * turnRight, -convention.mirror * rollRight };
    const double angle = std::sqrt(dot(rotation, rotation));
    if (angle < 1e-15) {
      return;
    }
    const Vector3d axis = (std::sin(0.5 * angle) / angle) * rotation;
    pose.orientation = normalized(pose.orientation * Quaternion { axis.x, axis.y, axis.z, std::cos(0.5 * angle) });
  }

  // Moves and turns the camera by one step.
  // Half of the turn comes before the move and half after it, so a curve has the same shape at any frame rate.
  inline void moveCamera(CameraPose& pose, const CameraMotion& motion, const MoveRules& rules, const Vector3d& worldUp, const ViewConvention& convention) {
    const auto halfTurn = [&] {
      if (rules.keepLevel) {
        turnLevel(pose, 0.5 * motion.turnRight, 0.5 * motion.tiltUp, 0.5 * motion.rollRight, worldUp, convention);
      } else {
        turnFree(pose, 0.5 * motion.turnRight, 0.5 * motion.tiltUp, 0.5 * motion.rollRight, convention);
      }
    };

    halfTurn();
    const CameraAxes axes = axesOf(pose, convention);
    const Vector3d heading = levelAnglesOf(axes, worldUp).heading;
    // A rolled camera still moves sideways along the horizon.
    const Vector3d right = rules.keepLevel ? convention.mirror * cross(worldUp, heading) : axes.right;
    const Vector3d up = rules.keepLevel ? worldUp : axes.up;
    const Vector3d forward = rules.levelForward ? heading : axes.forward;
    pose.position += motion.moveRight * right + motion.moveUp * up + motion.moveForward * forward;
    halfTurn();
  }

  // Follows a target speed with a delay, with the same result at any frame rate.
  struct SmoothedSpeed {
    double speed = 0.0;

    // Returns the distance covered in this step. A smoothing time of zero follows at once.
    double advance(double targetSpeed, double seconds, double smoothingSeconds) {
      const double left = smoothingSeconds > 0.0 ? std::exp(-seconds / smoothingSeconds) : 0.0;
      const double difference = speed - targetSpeed;
      speed = targetSpeed + difference * left;
      return targetSpeed * seconds + difference * std::max(smoothingSeconds, 0.0) * (1.0 - left);
    }
  };

  // Spreads turns over time, with the same result at any frame rate. The camera ends up turned by the full angle.
  struct SmoothedTurn {
    // The part of the angle that is still to be turned.
    double remaining = 0.0;

    // The angle is added at once, as the mouse gives it. The speed applies during the whole step, as a held key does.
    // Returns the angle to turn in this step.
    double advance(double angle, double speed, double seconds, double smoothingSeconds) {
      const double start = remaining + angle;
      if (smoothingSeconds <= 0.0) {
        remaining = 0.0;
        return start + speed * seconds;
      }
      const double settled = speed * smoothingSeconds;
      remaining = settled + (start - settled) * std::exp(-seconds / smoothingSeconds);
      return start + speed * seconds - remaining;
    }
  };

  struct StickPosition {
    double x = 0.0;
    double y = 0.0;
  };

  // Turns a gamepad stick's raw position, from -1 to 1 on each axis, into how hard it steers.
  // A stick near its middle does nothing, and the square gives small movements more precision. The direction stays.
  inline StickPosition stickResponse(double x, double y) {
    constexpr double kDeadZone = 0.15;
    const double reach = std::sqrt(x * x + y * y);
    if (!(reach > kDeadZone)) {
      return StickPosition {};
    }
    const double part = (std::min(reach, 1.0) - kDeadZone) / (1.0 - kDeadZone);
    const double scale = part * part / reach;
    return StickPosition { x * scale, y * scale };
  }

  // Follows something that moves in the world while the host can move its render origin.
  // An origin move has to reach lastPosition before the first position around the new origin does.
  // Otherwise it counts as a movement.
  struct TrackedMovement {
    Vector3d lastPosition { 0.0, 0.0, 0.0 };

    Vector3d movedTo(const Vector3d& position) {
      const Vector3d movement = position - lastPosition;
      lastPosition = position;
      return movement;
    }
  };

  inline double easeInOut(double t) {
    const double x = std::clamp(t, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
  }

  // Returns the rotation between a and b on the shorter way around.
  inline Quaternion slerp(const Quaternion& a, const Quaternion& b, double t) {
    double cosAngle = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    const double sign = cosAngle < 0.0 ? -1.0 : 1.0;
    cosAngle = std::min(std::abs(cosAngle), 1.0);
    const double angle = std::acos(cosAngle);
    double weightA = 1.0 - t;
    double weightB = t;
    if (angle > 1e-6) {
      weightA = std::sin((1.0 - t) * angle) / std::sin(angle);
      weightB = std::sin(t * angle) / std::sin(angle);
    }
    weightB *= sign;
    return normalized(Quaternion {
      weightA * a.x + weightB * b.x, weightA * a.y + weightB * b.y,
      weightA * a.z + weightB * b.z, weightA * a.w + weightB * b.w
    });
  }

  inline CameraPose blendPose(const CameraPose& a, const CameraPose& b, double t) {
    return CameraPose { a.position + t * (b.position - a.position), slerp(a.orientation, b.orientation, t) };
  }

  // Lenses are described by their vertical field of view in radians. The focal length is the one of a full-frame
  // camera, whose sensor is 24 mm high.
  constexpr double kMinFieldOfView = 5.0 * kDegreesToRadians;
  constexpr double kMaxFieldOfView = 150.0 * kDegreesToRadians;

  inline double focalLengthOf(double fieldOfView) {
    return 12.0 / std::tan(0.5 * fieldOfView);
  }

  // Returns the factor for the projection matrix's x and y scale that turns one field of view into another.
  inline double projectionScaleFor(double fromFieldOfView, double toFieldOfView) {
    return std::tan(0.5 * fromFieldOfView) / std::tan(0.5 * toFieldOfView);
  }

  // Returns the distance at which something looks as large with the new field of view as it did at the old distance.
  inline double sameSizeDistance(double distance, double fromFieldOfView, double toFieldOfView) {
    return distance * projectionScaleFor(fromFieldOfView, toFieldOfView);
  }

  // A part of the screen, in the units of its width and height.
  struct ScreenRect {
    double left = 0.0;
    double top = 0.0;
    double right = 0.0;
    double bottom = 0.0;
  };

  // Returns the largest part in the middle of the screen with the given width to height.
  inline ScreenRect fitFrame(double width, double height, double aspectRatio) {
    const double frameWidth = std::min(width, height * aspectRatio);
    const double frameHeight = std::min(height, width / aspectRatio);
    return { 0.5 * (width - frameWidth), 0.5 * (height - frameHeight), 0.5 * (width + frameWidth), 0.5 * (height + frameHeight) };
  }

  inline Matrix4d scaleProjection(const Matrix4d& viewToProjection, double scale) {
    Matrix4d result = viewToProjection;
    result[0][0] *= scale;
    result[1][1] *= scale;
    return result;
  }

  // Finds where points of the world are on the screen, for lines that are drawn over the picture.
  class ScreenProjection {
  public:
    struct Line {
      // 0 to 1 from the left to the right and from the top to the bottom of the screen.
      double startX = 0.0;
      double startY = 0.0;
      double endX = 0.0;
      double endY = 0.0;
    };

    // Nothing that is nearer to the camera than nearDistance is drawn.
    ScreenProjection(const CameraPose& pose, const ViewConvention& convention, double fieldOfView, double aspectRatio, double nearDistance)
      : m_position { pose.position }
      , m_axes { axesOf(pose, convention) }
      , m_scaleY { 0.5 / std::tan(0.5 * fieldOfView) }
      , m_scaleX { m_scaleY / aspectRatio }
      , m_nearDistance { nearDistance } { }

    // Returns false when nothing of the line is in front of the camera.
    bool project(const Vector3d& start, const Vector3d& end, Line& line) const {
      Vector3d a = toView(start);
      Vector3d b = toView(end);
      if (a.z < m_nearDistance && b.z < m_nearDistance) {
        return false;
      }
      if (a.z < m_nearDistance) {
        a = a + ((m_nearDistance - a.z) / (b.z - a.z)) * (b - a);
      } else if (b.z < m_nearDistance) {
        b = b + ((m_nearDistance - b.z) / (a.z - b.z)) * (a - b);
      }
      line = { 0.5 + m_scaleX * a.x / a.z, 0.5 - m_scaleY * a.y / a.z, 0.5 + m_scaleX * b.x / b.z, 0.5 - m_scaleY * b.y / b.z };
      return true;
    }

  private:
    Vector3d toView(const Vector3d& point) const {
      const Vector3d offset = point - m_position;
      return Vector3d { dot(offset, m_axes.right), dot(offset, m_axes.up), dot(offset, m_axes.forward) };
    }

    Vector3d m_position;
    CameraAxes m_axes;
    double m_scaleY;
    double m_scaleX;
    double m_nearDistance;
  };

  // Applies a saved start offset (rtx.camera.freeCameraPosition, freeCameraYaw and freeCameraPitch).
  // The position is along the world's axes. The signs of the angles depend on the projection's handedness, as they
  // always have for these options.
  inline void applyStartOffset(CameraPose& pose, const Vector3d& position, double yaw, double pitch,
                               const Vector3d& worldUp, const ViewConvention& convention) {
    const double upSign = worldUp.x + worldUp.y + worldUp.z < 0.0 ? -1.0 : 1.0;
    turnLevel(pose, convention.forwardSign * yaw, -convention.forwardSign * upSign * pitch, 0.0, worldUp, convention);
    pose.position += position;
  }

  inline Matrix4d yawPitchRotation(double yaw, double pitch) {
    const double cosPitch = std::cos(pitch);
    const double sinPitch = std::sin(pitch);
    const double cosYaw = std::cos(yaw);
    const double sinYaw = std::sin(yaw);
    return Matrix4d {
      Vector4d { cosYaw, 0.0, -sinYaw, 0.0 },
      Vector4d { sinYaw * sinPitch, cosPitch, cosYaw * sinPitch, 0.0 },
      Vector4d { sinYaw * cosPitch, -sinPitch, cosPitch * cosYaw, 0.0 },
      Vector4d { 0.0, 0.0, 0.0, 1.0 }
    };
  }

  // Returns the free camera of a camera sequence file, which stores it as a turn in the game camera's own frame and an
  // offset from the game camera. It rolls the horizon whenever the game camera is not level.
  inline Matrix4d sequenceViewToWorld(const Matrix4d& gameViewToWorld, const Vector3d& position, double yaw, double pitch, bool zUp) {
    const double gameUp = zUp ? gameViewToWorld[1].z : gameViewToWorld[1].y;
    Matrix4d result = gameViewToWorld;
    result[3] = Vector4d(0.0);
    result *= yawPitchRotation(yaw, gameUp < 0.0 ? -pitch : pitch);
    result[3] = gameViewToWorld[3] + Vector4d { position, 0.0 };
    return result;
  }

}
