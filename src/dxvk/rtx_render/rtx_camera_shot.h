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
#include <charconv>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "rtx_free_camera_math.h"

// A place of the camera with its lens, and the text files that hold them. Nothing here needs a device, options or
// input, so the unit tests cover all of it.
// documentation/FreeCamera.md, "Files", describes the format.
namespace dxvk::free_camera {

  struct CameraLens {
    // The vertical field of view in radians.
    double fieldOfView = 1.0;
    // Without a focus of its own, the depth of field settings of the menu apply.
    bool hasFocus = false;
    double focusMeters = 5.0;
    double fNumber = 2.8;
  };

  struct CameraShot {
    // The position is in the world, not around the host's render origin.
    CameraPose pose;
    CameraLens lens;
  };

  inline double fieldOfViewOf(double focalLength) {
    return 2.0 * std::atan(12.0 / focalLength);
  }

  // Blends two positive values by their ratio, so that a zoom or a change of focus looks even.
  inline double blendRatio(double a, double b, double t) {
    return a * std::pow(b / a, t);
  }

  inline CameraLens blendLens(const CameraLens& a, const CameraLens& b, double t) {
    CameraLens lens = t < 1.0 ? a : b;
    lens.fieldOfView = fieldOfViewOf(blendRatio(focalLengthOf(a.fieldOfView), focalLengthOf(b.fieldOfView), t));
    if (a.hasFocus && b.hasFocus) {
      lens.focusMeters = blendRatio(a.focusMeters, b.focusMeters, t);
      lens.fNumber = blendRatio(a.fNumber, b.fNumber, t);
    }
    return lens;
  }

  inline CameraShot blendShot(const CameraShot& a, const CameraShot& b, double t) {
    return CameraShot { blendPose(a.pose, b.pose, t), blendLens(a.lens, b.lens, t) };
  }

  // What a file says about the game it was saved in.
  struct WorldInfo {
    bool zUp = true;
    double mirror = 1.0;
    double sceneScale = 1.0;
  };

  namespace camera_text {

    constexpr double kMaxNumber = 1e15;

    inline void addNumber(std::string& text, double value) {
      // This is the shortest text that reads back as the same number, whatever the language of the system is.
      char buffer[64];
      const std::to_chars_result result = std::to_chars(buffer, buffer + sizeof(buffer), value);
      text.push_back(' ');
      text.append(buffer, result.ptr);
    }

    inline void addQuoted(std::string& text, std::string_view key, std::string_view value) {
      text.push_back(' ');
      text.append(key);
      text.append("=\"");
      for (const char c : value) {
        if (c == '"' || c == '\\') {
          text.push_back('\\');
        }
        // A line break would end the statement.
        text.push_back(static_cast<unsigned char>(c) < 32 ? ' ' : c);
      }
      text.push_back('"');
    }

    inline bool readNumber(std::string_view token, double& value) {
      double result = 0.0;
      const char* pEnd = token.data() + token.size();
      const std::from_chars_result parsed = std::from_chars(token.data(), pEnd, result);
      if (parsed.ec != std::errc() || parsed.ptr != pEnd || !std::isfinite(result) || std::abs(result) > kMaxNumber) {
        return false;
      }
      value = result;
      return true;
    }

    // Splits a line at its spaces, except inside quotes, whose marks are removed. A # outside of quotes starts a comment.
    // Returns false when a quote does not end.
    inline bool splitLine(std::string_view line, std::vector<std::string>& tokens) {
      tokens.clear();
      bool isInToken = false;
      bool isInQuotes = false;
      for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (!isInQuotes && (c == ' ' || c == '\t' || c == '\r')) {
          isInToken = false;
          continue;
        }
        if (!isInQuotes && c == '#') {
          break;
        }
        if (!isInToken) {
          tokens.emplace_back();
          isInToken = true;
        }
        if (c == '"') {
          isInQuotes = !isInQuotes;
          continue;
        }
        if (isInQuotes && c == '\\' && i + 1 < line.size()) {
          c = line[++i];
        }
        tokens.back().push_back(c);
      }
      return !isInQuotes;
    }

    // Returns the value of a token such as name=value.
    // Returns nothing when the token has another name.
    inline bool readNamed(const std::string& token, std::string_view name, std::string_view& value) {
      if (token.size() <= name.size() || token[name.size()] != '=' || std::string_view(token).substr(0, name.size()) != name) {
        return false;
      }
      value = std::string_view(token).substr(name.size() + 1);
      return true;
    }

    inline void addShot(std::string& text, const CameraShot& shot) {
      const Quaternion& q = shot.pose.orientation;
      for (const double value : { shot.pose.position.x, shot.pose.position.y, shot.pose.position.z, q.x, q.y, q.z, q.w,
                                  shot.lens.fieldOfView / kDegreesToRadians }) {
        addNumber(text, value);
      }
    }

    inline void addFocus(std::string& text, const CameraLens& lens) {
      if (lens.hasFocus) {
        text.append(" focus=");
        std::string number;
        addNumber(number, lens.focusMeters);
        text.append(number, 1);
        text.append(" f=");
        number.clear();
        addNumber(number, lens.fNumber);
        text.append(number, 1);
      }
    }

    constexpr size_t kShotTokens = 8;

    // Reads the tokens that addShot wrote.
    inline bool readShot(const std::vector<std::string>& tokens, size_t first, CameraShot& shot) {
      double values[kShotTokens];
      if (tokens.size() < first + kShotTokens) {
        return false;
      }
      for (size_t i = 0; i < kShotTokens; i++) {
        if (!readNumber(tokens[first + i], values[i])) {
          return false;
        }
      }
      const Quaternion q { values[3], values[4], values[5], values[6] };
      if (q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w < 1e-6) {
        return false;
      }
      shot.pose.position = Vector3d { values[0], values[1], values[2] };
      shot.pose.orientation = normalized(q);
      shot.lens.fieldOfView = std::clamp(values[7] * kDegreesToRadians, kMinFieldOfView, kMaxFieldOfView);
      return true;
    }

    // Reads focus=, f= and name=.
    // Returns false when a value is not valid. Other tokens are left to later versions of the format.
    inline bool readShotDetails(const std::vector<std::string>& tokens, size_t first, CameraLens& lens, std::string& name) {
      for (size_t i = first; i < tokens.size(); i++) {
        std::string_view value;
        double number = 0.0;
        if (readNamed(tokens[i], "name", value)) {
          name = std::string(value);
        } else if (readNamed(tokens[i], "focus", value)) {
          if (!readNumber(value, number) || number <= 0.0) {
            return false;
          }
          lens.focusMeters = number;
          lens.hasFocus = true;
        } else if (readNamed(tokens[i], "f", value)) {
          if (!readNumber(value, number) || number <= 0.0) {
            return false;
          }
          lens.fNumber = number;
        }
      }
      return true;
    }

    inline void addHeader(std::string& text, std::string_view kind, const WorldInfo& world) {
      text.append(kind);
      text.append(" 1\n");
      text.append(world.zUp ? "up z\n" : "up y\n");
      text.append("mirror");
      addNumber(text, world.mirror);
      text.append("\nscene_scale");
      addNumber(text, world.sceneScale);
      text.push_back('\n');
    }

    // Reads a file line by line. The first statement has to name the kind of the file.
    // readStatement returns false for a statement whose values are not valid.
    // Returns an empty text, or a sentence that says what is wrong with the file.
    inline std::string readStatements(std::string_view text, std::string_view kind, WorldInfo& world,
                                      const std::function<bool(const std::vector<std::string>&)>& readStatement) {
      std::vector<std::string> tokens;
      bool hasKind = false;
      uint32_t lineNumber = 0;
      while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        ++lineNumber;

        bool isValid = splitLine(line, tokens);
        if (isValid && tokens.empty()) {
          continue;
        }
        if (!hasKind) {
          if (!isValid || tokens[0] != kind) {
            return "This file is of another kind.";
          }
          hasKind = true;
          continue;
        }
        if (isValid) {
          if (tokens[0] == "up" && tokens.size() > 1) {
            world.zUp = tokens[1] == "z";
          } else if (tokens[0] == "mirror" && tokens.size() > 1) {
            isValid = readNumber(tokens[1], world.mirror);
          } else if (tokens[0] == "scene_scale" && tokens.size() > 1) {
            isValid = readNumber(tokens[1], world.sceneScale);
          } else {
            isValid = readStatement(tokens);
          }
        }
        if (!isValid) {
          return "Line " + std::to_string(lineNumber) + " of the file cannot be read.";
        }
      }
      return hasKind ? std::string() : std::string("The file is empty.");
    }
  }

  struct SavedPosition {
    std::string name;
    CameraShot shot;
  };

  constexpr std::string_view kSavedPositionsKind = "camera_positions";

  inline std::string writeSavedPositions(const std::vector<SavedPosition>& positions, const WorldInfo& world) {
    std::string text;
    camera_text::addHeader(text, kSavedPositionsKind, world);
    text.append("# position  x y z  qx qy qz qw  field of view in degrees\n");
    for (const SavedPosition& position : positions) {
      text.append("position");
      camera_text::addShot(text, position.shot);
      camera_text::addFocus(text, position.shot.lens);
      camera_text::addQuoted(text, "name", position.name);
      text.push_back('\n');
    }
    return text;
  }

  // Returns an empty text, or a sentence that says what is wrong with the file. The positions are then left alone.
  inline std::string readSavedPositions(std::string_view text, std::vector<SavedPosition>& positions, WorldInfo& world) {
    std::vector<SavedPosition> result;
    const std::string problem = camera_text::readStatements(
      text, kSavedPositionsKind, world, [&result](const std::vector<std::string>& tokens) {
        if (tokens[0] != "position") {
          return true;
        }
        SavedPosition position;
        if (!camera_text::readShot(tokens, 1, position.shot) ||
            !camera_text::readShotDetails(tokens, 1 + camera_text::kShotTokens, position.shot.lens, position.name)) {
          return false;
        }
        result.push_back(std::move(position));
        return true;
      });
    if (problem.empty()) {
      positions = std::move(result);
    }
    return problem;
  }

}
