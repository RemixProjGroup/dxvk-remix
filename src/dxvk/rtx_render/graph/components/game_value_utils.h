#pragma once

// The text formats of game values (remixapi_SetGameValue) shared by the GameValueRead* and GameValueWrite*
// components, and the write-on-change logic of the write components. It depends only on the game state store, so
// unit tests can include it without the runtime. documentation/RemixLogic.md, "Game Values", describes the rules.

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "../../rtx_fork_game_state.h"

namespace dxvk {
namespace game_value {

  // Parses a number as GameValueReadNumber reads one: a C floating-point literal, optionally followed by white space.
  // Returns false and leaves out unchanged otherwise.
  inline bool parseNumber(const std::string& text, float& out) {
    char* endPtr = nullptr;
    errno = 0;
    const float parsed = std::strtof(text.c_str(), &endPtr);
    if (endPtr == text.c_str() || errno != 0) {
      return false;
    }
    const char* tail = endPtr;
    while (*tail != '\0' && std::isspace(static_cast<unsigned char>(*tail))) {
      ++tail;
    }
    if (*tail != '\0') {
      return false;
    }
    out = parsed;
    return true;
  }

  // Parses a bool as GameValueReadBool reads one: 1, 0, true or false, in any case.
  // Returns false and leaves out unchanged otherwise.
  inline bool parseBool(const std::string& text, bool& out) {
    std::string lower;
    lower.reserve(text.size());
    for (char c : text) {
      lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (lower == "1" || lower == "true") {
      out = true;
      return true;
    }
    if (lower == "0" || lower == "false") {
      out = false;
      return true;
    }
    return false;
  }

  // Formats a number with 9 significant digits, which parseNumber reads back as the same float.
  // Returns false for a non-finite value, which is never written.
  inline bool formatNumber(float value, std::string& out) {
    if (!std::isfinite(value)) {
      return false;
    }
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(value));
    out = buffer;
    return true;
  }

  inline std::string formatBool(bool value) {
    return value ? "1" : "0";
  }

  // The state one write component instance keeps between frames.
  struct WriteState {
    std::string& writtenKey;   // The key this instance last wrote. Empty when it never wrote.
    std::string& writtenText;  // The text it last wrote under writtenKey.
    uint32_t& isCurrent;       // Nonzero while writtenText is the instance's value in the store.
  };

  // Writes text under key when it differs from what this instance last wrote, so steady inputs never touch the store.
  // A disabled instance or an empty key writes nothing, and the next enabled frame writes again.
  // When the key changes, the old key is erased if clearOnCleanup is set and it still holds this instance's value.
  // Returns true when the store was written.
  inline bool write(fork_game_state::GameStateStore& store, const std::string& key, const std::string& text,
                    bool enabled, bool clearOnCleanup, const WriteState& state) {
    if (!enabled || key.empty()) {
      state.isCurrent = 0;
      return false;
    }
    if (state.writtenKey != key) {
      if (!state.writtenKey.empty() && clearOnCleanup) {
        store.eraseIfEqual(state.writtenKey, state.writtenText);
      }
      state.isCurrent = 0;
    }
    if (state.isCurrent && state.writtenText == text) {
      return false;
    }
    store.set(key, text);
    state.writtenKey = key;
    state.writtenText = text;
    state.isCurrent = 1;
    return true;
  }

  // Erases the instance's key before the instance is destroyed, if clearOnCleanup is set and the key still holds the
  // instance's value.
  inline void cleanup(fork_game_state::GameStateStore& store, bool clearOnCleanup, const WriteState& state) {
    if (clearOnCleanup && !state.writtenKey.empty()) {
      store.eraseIfEqual(state.writtenKey, state.writtenText);
    }
    state.writtenKey.clear();
    state.writtenText.clear();
    state.isCurrent = 0;
  }

}  // namespace game_value
}  // namespace dxvk
