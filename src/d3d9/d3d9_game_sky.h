#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../util/util_vector.h"

namespace dxvk {

  // The sun, moon and clock a game sends in named shader constants (rtx.gameSky). The reader in D3D9Rtx collects
  // what each draw carries, and this file holds the parts that need no device. See
  // documentation/WorldSpaceShaderCapture.md, "Sun, moon and clock from the game's constants".

  // A constant named in a conf, as "Name" or "Name.x" for one of its components.
  struct GameSkyConstant {
    std::string name;
    // 0 to 3 for x, y, z or w.
    // -1 when the name has no component.
    int component = -1;
  };

  inline GameSkyConstant parseGameSkyConstant(const std::string& text) {
    GameSkyConstant constant;
    size_t begin = text.find_first_not_of(" \t");
    size_t end = text.find_last_not_of(" \t");
    if (begin == std::string::npos) {
      return constant;
    }
    std::string trimmed = text.substr(begin, end - begin + 1);
    const size_t dot = trimmed.rfind('.');
    if (dot != std::string::npos && dot + 2 == trimmed.size()) {
      const char c = trimmed[dot + 1];
      const int component = c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : c == 'w' ? 3 : -1;
      if (component >= 0) {
        constant.component = component;
        trimmed.resize(dot);
      }
    }
    constant.name = trimmed;
    return constant;
  }

  // The values one constant held across a frame's draws, each with the number of draws that carried it. A game can
  // leave an old value in one shader's registers for a few frames, so the frame's value is the one most draws
  // carried, and the stale copy loses the vote.
  class GameSkyVotes {
  public:
    void add(const Vector4& value) {
      ++m_draws;
      for (auto& [held, count] : m_values) {
        if (held.x == value.x && held.y == value.y && held.z == value.z && held.w == value.w) {
          ++count;
          return;
        }
      }
      if (m_values.size() < kMaxValues) {
        m_values.emplace_back(value, 1u);
      }
    }

    // Returns the value most draws carried; a tie goes to the value seen first.
    // Returns nothing when no draw carried the constant.
    std::optional<Vector4> winner() const {
      const std::pair<Vector4, uint32_t>* pBest = nullptr;
      for (const auto& entry : m_values) {
        if (pBest == nullptr || entry.second > pBest->second) {
          pBest = &entry;
        }
      }
      return pBest != nullptr ? std::optional<Vector4>(pBest->first) : std::nullopt;
    }

    uint32_t draws() const { return m_draws; }
    size_t distinctValues() const { return m_values.size(); }

    void clear() {
      m_values.clear();
      m_draws = 0;
    }

  private:
    static constexpr size_t kMaxValues = 32;
    std::vector<std::pair<Vector4, uint32_t>> m_values;
    uint32_t m_draws = 0;
  };

  // Where the sky's sun comes from.
  enum class GameSkySource {
    // No draw has carried the sun constant yet.
    None,
    // The game's sun constant this frame, or within the hold time.
    Game,
    // The sun constant has been missing from drawn frames for longer than the hold time.
    Lost,
  };

  // How long drawn frames may go without the sun constant before the game's sun counts as lost.
  constexpr float kGameSkyHoldSeconds = 5.f;
  // The value of the switch constant above which the game's moon is the night's light.
  constexpr float kGameSkyMoonSwitchAbove = 0.5f;

  // One frame's winners of the configured constants. Directions are the xyz of their constant. The switch and the
  // clock are the configured component, or x.
  struct GameSkyFrame {
    std::optional<Vector4> sun;
    std::optional<Vector4> moon;
    std::optional<Vector4> moonSwitch;
    int moonSwitchComponent = -1;
    std::optional<Vector4> clock;
    int clockComponent = -1;
    // The frame drew anything at all. Frames without draws, such as loading screens, hold every value.
    bool drew = false;
  };

  // The game's sky as the last frames gave it, held through frames that miss a constant.
  class GameSkyTracker {
  public:
    void update(const GameSkyFrame& frame, float seconds, float timeOfDayScale) {
      if (const std::optional<Vector3> sun = direction(frame.sun)) {
        m_sun = sun;
        m_missingSeconds = 0.f;
      } else if (frame.drew && m_sun.has_value()) {
        m_missingSeconds += seconds;
      }
      if (const std::optional<Vector3> moon = direction(frame.moon)) {
        m_moon = moon;
      }
      if (frame.moonSwitch.has_value()) {
        m_moonIsDominant = component(*frame.moonSwitch, frame.moonSwitchComponent) > kGameSkyMoonSwitchAbove;
      }
      if (frame.clock.has_value()) {
        const float hours = component(*frame.clock, frame.clockComponent) * timeOfDayScale;
        if (std::isfinite(hours)) {
          const float wrapped = std::fmod(std::fmod(hours, 24.f) + 24.f, 24.f);
          m_clockRunning = !m_timeOfDayHours.has_value() || wrapped != *m_timeOfDayHours;
          m_timeOfDayHours = wrapped;
        }
      }
      m_source = !m_sun.has_value() ? GameSkySource::None
        : m_missingSeconds > kGameSkyHoldSeconds ? GameSkySource::Lost
        : GameSkySource::Game;
    }

    GameSkySource source() const { return m_source; }
    // The last sun the game sent, also while it is lost.
    const std::optional<Vector3>& towardSun() const { return m_sun; }
    const std::optional<Vector3>& towardMoon() const { return m_moon; }
    // The game lights its night with its moon: the switch constant is above kGameSkyMoonSwitchAbove.
    bool moonIsDominant() const { return m_moonIsDominant && m_moon.has_value(); }
    const std::optional<float>& timeOfDayHours() const { return m_timeOfDayHours; }
    // The clock moved since its previous reading. A paused game holds its clock.
    bool clockRunning() const { return m_clockRunning; }

    void reset() {
      *this = GameSkyTracker();
    }

  private:
    static float component(const Vector4& value, int index) {
      return index == 1 ? value.y : index == 2 ? value.z : index == 3 ? value.w : value.x;
    }

    static std::optional<Vector3> direction(const std::optional<Vector4>& value) {
      if (!value.has_value()) {
        return std::nullopt;
      }
      const Vector3 v(value->x, value->y, value->z);
      const float length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
      if (!(length > 1e-6f) || !std::isfinite(length)) {
        return std::nullopt;
      }
      return v * (1.f / length);
    }

    std::optional<Vector3> m_sun;
    std::optional<Vector3> m_moon;
    bool m_moonIsDominant = false;
    std::optional<float> m_timeOfDayHours;
    bool m_clockRunning = false;
    float m_missingSeconds = 0.f;
    GameSkySource m_source = GameSkySource::None;
  };

  // What the sky's sun follows this frame, given the hook's source.
  enum class GameSkyRoute {
    // The game's sun constant.
    Game,
    // The game's last sun, held because the game sends none now.
    HeldGame,
    // The sky's own settings: the game has sent no sun yet.
    Settings,
  };

  inline GameSkyRoute gameSkyRoute(GameSkySource source) {
    if (source == GameSkySource::Game) {
      return GameSkyRoute::Game;
    }
    return source == GameSkySource::Lost ? GameSkyRoute::HeldGame : GameSkyRoute::Settings;
  }

}
