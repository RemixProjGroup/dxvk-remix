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

  // Turns around the world's up direction and tilts around the camera's horizontal right axis.
  // The result has a level horizon, whatever the pose had.
  inline void turnLevel(CameraPose& pose, double turnRight, double tiltUp, const Vector3d& worldUp, const ViewConvention& convention) {
    LevelAngles angles = levelAnglesOf(axesOf(pose, convention), worldUp);
    const Vector3d right = convention.mirror * cross(worldUp, angles.heading);
    angles.heading = normalizedOr(std::cos(turnRight) * angles.heading + std::sin(turnRight) * right, angles.heading);
    angles.tilt = std::clamp(angles.tilt + tiltUp, -kMaxTilt, kMaxTilt);
    pose.orientation = orientationFromAxes(axesFromLevelAngles(angles, worldUp, convention), convention);
  }

  // Moves and turns the camera with a level horizon. Up and down follow the world's up direction.
  // Half of the turn comes before the move and half after it, so a curve has the same shape at any frame rate.
  inline void moveLevel(CameraPose& pose, const CameraMotion& motion, const Vector3d& worldUp, const ViewConvention& convention) {
    turnLevel(pose, 0.5 * motion.turnRight, 0.5 * motion.tiltUp, worldUp, convention);
    const CameraAxes axes = axesOf(pose, convention);
    pose.position += motion.moveRight * axes.right + motion.moveUp * worldUp + motion.moveForward * axes.forward;
    turnLevel(pose, 0.5 * motion.turnRight, 0.5 * motion.tiltUp, worldUp, convention);
  }

  // Applies a saved start offset (rtx.camera.freeCameraPosition, freeCameraYaw and freeCameraPitch).
  // The position is along the world's axes. The signs of the angles depend on the projection's handedness, as they
  // always have for these options.
  inline void applyStartOffset(CameraPose& pose, const Vector3d& position, double yaw, double pitch,
                               const Vector3d& worldUp, const ViewConvention& convention) {
    const double upSign = worldUp.x + worldUp.y + worldUp.z < 0.0 ? -1.0 : 1.0;
    turnLevel(pose, convention.forwardSign * yaw, -convention.forwardSign * upSign * pitch, worldUp, convention);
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
