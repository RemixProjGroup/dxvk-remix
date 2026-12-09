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

// The shared logic of the RtxOptionWrite* components. documentation/RemixLogic.md, "Option Writes", describes the
// rules.
//
// All write nodes of one priority share one in-memory option layer named kOptionWriteLayerName, acquired when a node
// first needs it and released in cleanup, as RtxOptionLayerAction holds its layer. Each node writes its option into
// that layer with its own per-value blend strength (RtxOptionImpl::writeLayerValue), and removes the value when it is
// disabled, when writes are turned off, and when its instance is destroyed. Nothing is ever saved to a .conf file.
//
// Two nodes writing the same option at the same priority: the higher strength wins, a tie keeps the value that was
// written first. A node recognises its own value by the value and strength it last wrote. Each node retries every
// frame, so the other node's value takes over when the winner stops.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "../rtx_graph_manager.h"
#include "../rtx_graph_option_write_policy.h"
#include "../../rtx_option.h"
#include "../../rtx_option_manager.h"
#include "../../../../util/xxHash/xxhash.h"

namespace dxvk {
namespace option_write {

  // The name of the shared layers. It contains a '/', which isValidHostLayerName refuses, so no host layer can share
  // a key with them.
  inline constexpr const char* kOptionWriteLayerName = "Remix Logic/Option Writes";

  // The value socket of a write component, and the option types it can write.
  enum class SocketKind {
    Bool,     // Bool
    Number,   // Float, or Int rounded to the nearest integer
    Vector2,  // Vector2, or Vector2i rounded per component
    Vector3,  // Vector3 (also the Color3 component)
    Vector4,  // Vector4 (the Color4 component)
  };

  inline bool socketAcceptsType(SocketKind socket, OptionType type) {
    switch (socket) {
    case SocketKind::Bool: return type == OptionType::Bool;
    case SocketKind::Number: return type == OptionType::Float || type == OptionType::Int;
    case SocketKind::Vector2: return type == OptionType::Vector2 || type == OptionType::Vector2i;
    case SocketKind::Vector3: return type == OptionType::Vector3;
    case SocketKind::Vector4: return type == OptionType::Vector4;
    }
    return false;
  }

  inline int roundToInt(float v) {
    if (!std::isfinite(v)) {
      return 0;
    }
    const double r = std::round(static_cast<double>(v));
    return static_cast<int>(std::clamp(r, -2147483648.0, 2147483647.0));
  }

  // Holds the storage of a GenericValue for one write, so vector values need no heap allocation.
  struct GenericValueStorage {
    Vector2 v2;
    Vector3 v3;
    Vector4 v4;
    Vector2i v2i;
    GenericValue value;

    GenericValueStorage() {
      std::memset(&value, 0, sizeof(value));
    }

    // Fills value for an option of the given type from the socket value, held as a Vector4 (Bool and Number use x).
    // Returns false for a type no socket writes.
    bool set(OptionType type, const Vector4& in) {
      std::memset(&value, 0, sizeof(value));
      switch (type) {
      case OptionType::Bool: value.b = in.x != 0.0f; return true;
      case OptionType::Int: value.i = roundToInt(in.x); return true;
      case OptionType::Float: value.f = in.x; return true;
      case OptionType::Vector2: v2 = Vector2(in.x, in.y); value.v2 = &v2; return true;
      case OptionType::Vector2i: v2i = Vector2i(roundToInt(in.x), roundToInt(in.y)); value.v2i = &v2i; return true;
      case OptionType::Vector3: v3 = Vector3(in.x, in.y, in.z); value.v3 = &v3; return true;
      case OptionType::Vector4: v4 = in; value.v4 = &v4; return true;
      default: return false;
      }
    }

    // Reads value back as the socket value, after the option clamped it.
    Vector4 get(OptionType type) const {
      switch (type) {
      case OptionType::Bool: return Vector4(value.b ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
      case OptionType::Int: return Vector4(static_cast<float>(value.i), 0.0f, 0.0f, 0.0f);
      case OptionType::Float: return Vector4(value.f, 0.0f, 0.0f, 0.0f);
      case OptionType::Vector2: return Vector4(v2.x, v2.y, 0.0f, 0.0f);
      case OptionType::Vector2i: return Vector4(static_cast<float>(v2i.x), static_cast<float>(v2i.y), 0.0f, 0.0f);
      case OptionType::Vector3: return Vector4(v3.x, v3.y, v3.z, 0.0f);
      case OptionType::Vector4: return v4;
      default: return Vector4(0.0f);
      }
    }
  };

  // The state one write component instance keeps between frames.
  struct State {
    std::string& cachedOptionName;  // The option name resolvedOption was looked up for.
    uint64_t& resolvedOption;       // The RtxOptionImpl* bits of the option, or 0 when the name was refused.
    uint32_t& holdsLayer;           // Nonzero while the instance holds a reference to the layer of heldPriority.
    float& heldPriority;            // The priority input the held layer was acquired for.
    uint32_t& hasWritten;           // Nonzero while lastValue is the instance's value in the layer.
    Vector4& lastValue;             // The clamped value the instance last wrote, as a socket value.
    float& lastStrength;            // The strength the instance last wrote lastValue with.
    uint32_t& logged;               // Nonzero once the refusal of cachedOptionName was logged.
  };

  struct Inputs {
    const std::string& optionName;
    Vector4 value;
    bool enabled;
    float strength;
    float priority;
  };

  inline RtxOptionImpl* optionFromState(const State& state) {
    return reinterpret_cast<RtxOptionImpl*>(static_cast<uintptr_t>(state.resolvedOption));
  }

  inline const RtxOptionLayer* heldLayer(const State& state) {
    if (!state.holdsLayer) {
      return nullptr;
    }
    return RtxOptionManager::getLayer({ clampComponentLayerPriority(state.heldPriority), kOptionWriteLayerName });
  }

  // Removes the instance's value from its layer, if the layer still holds it.
  inline void removeValue(const State& state) {
    if (!state.hasWritten) {
      return;
    }
    state.hasWritten = 0;
    RtxOptionImpl* option = optionFromState(state);
    const RtxOptionLayer* layer = heldLayer(state);
    if (option == nullptr || layer == nullptr) {
      return;
    }
    GenericValueStorage expected;
    if (expected.set(option->getType(), state.lastValue)) {
      option->removeLayerValueIfEqual(expected.value, state.lastStrength, layer);
    }
  }

  inline void releaseLayer(const State& state) {
    if (!state.holdsLayer) {
      return;
    }
    RtxOptionManager::releaseLayer(heldLayer(state));
    state.holdsLayer = 0;
  }

  // Looks the option up and decides whether this socket may write it. Logs a refusal once per name.
  inline RtxOptionImpl* resolveOption(const char* componentName, SocketKind socket, const std::string& name,
                                      const State& state) {
    if (name.empty()) {
      return nullptr;
    }
    auto& options = RtxOptionImpl::getGlobalOptionMap();
    auto it = options.find(StringToXXH64(name, 0));
    const auto logOnce = [&](const std::string& message) {
      if (!state.logged) {
        Logger::warn(str::format(componentName, ": option '", name, "' ", message));
        state.logged = 1;
      }
    };
    if (it == options.end()) {
      logOnce("not found. Nothing is written.");
      return nullptr;
    }
    RtxOptionImpl* option = it->second;
    if (!socketAcceptsType(socket, option->getType())) {
      logOnce(str::format("has type ", option->getTypeString(), ", which this component cannot write. Nothing is written."));
      return nullptr;
    }
    const OptionWriteVerdict verdict =
      classifyOptionWrite(option->getType(), option->getFlags(), option->hasOnChangeCallback(), name);
    if (!isOptionWriteAllowed(verdict.writeClass)) {
      logOnce(str::format("cannot be written by a graph: ", verdict.reason, ". Nothing is written."));
      return nullptr;
    }
    return option;
  }

  // Runs one frame of one instance. Returns the `applied` output: true while the layer holds this instance's value.
  inline bool update(const char* componentName, SocketKind socket, const Inputs& in, const State& state) {
    // A changed priority moves the instance to another layer.
    if (state.holdsLayer && clampComponentLayerPriority(in.priority) != clampComponentLayerPriority(state.heldPriority)) {
      removeValue(state);
      releaseLayer(state);
    }
    // A changed option name is looked up again.
    if (in.optionName != state.cachedOptionName) {
      removeValue(state);
      state.cachedOptionName = in.optionName;
      state.logged = 0;
      state.resolvedOption = reinterpret_cast<uintptr_t>(resolveOption(componentName, socket, in.optionName, state));
    }

    RtxOptionImpl* option = optionFromState(state);
    if (!GraphManager::enableOptionWrites() || !in.enabled || option == nullptr) {
      removeValue(state);
      return false;
    }

    if (!state.holdsLayer) {
      const RtxOptionLayerKey key = { clampComponentLayerPriority(in.priority), kOptionWriteLayerName };
      if (RtxOptionManager::acquireLayer(std::string(), key) == nullptr) {
        if (!state.logged) {
          Logger::err(str::format(componentName, ": failed to acquire the option layer '", key.toString(), "'."));
          state.logged = 1;
        }
        return false;
      }
      state.holdsLayer = 1;
      state.heldPriority = in.priority;
    }
    const RtxOptionLayer* layer = heldLayer(state);
    if (layer == nullptr) {
      state.holdsLayer = 0;
      state.hasWritten = 0;
      return false;
    }

    GenericValueStorage previous;
    const bool hasPrevious = state.hasWritten && previous.set(option->getType(), state.lastValue);
    GenericValueStorage next;
    if (!next.set(option->getType(), in.value)) {
      return false;
    }
    const float strength = std::isfinite(in.strength) ? std::clamp(in.strength, 0.0f, 1.0f) : 0.0f;
    const RtxOptionImpl::LayerWriteResult result = option->writeLayerValue(
      next.value, strength, kOptionWriteStepThreshold, hasPrevious ? &previous.value : nullptr, state.lastStrength, layer);
    if (result == RtxOptionImpl::LayerWriteResult::Blocked) {
      state.hasWritten = 0;
      return false;
    }
    state.lastValue = next.get(option->getType());
    state.lastStrength = strength;
    state.hasWritten = 1;
    return true;
  }

  // Removes the instance's value and releases its layer before the instance is destroyed.
  inline void cleanup(const State& state) {
    removeValue(state);
    releaseLayer(state);
    state.cachedOptionName.clear();
    state.resolvedOption = 0;
    state.logged = 0;
  }

}  // namespace option_write
}  // namespace dxvk
