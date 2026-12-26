// Stands in for src/dxso/dxso_include.h, which pulls in the renderer and Windows: only what reading and analysing bytecode
// needs, so that the analysis compiles on its own.
#pragma once

#include <vulkan/vulkan.h>
#include "../../include/spirv/spirv.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace dxvk {

  namespace str {
    template<typename... T>
    std::string format(const T&... parts) {
      std::ostringstream out;
      (out << ... << parts);
      return out.str();
    }
  }

  namespace bit {
    inline uint32_t popcnt(uint32_t n) { return uint32_t(std::popcount(n)); }
    inline uint32_t tzcnt(uint32_t n) { return uint32_t(std::countr_zero(n)); }
  }

  struct Logger {
    static void info(const std::string&) { }
    static void warn(const std::string& text) { std::cerr << "warning: " << text << '\n'; }
    static void err(const std::string& text) { std::cerr << "error: " << text << '\n'; }
    static void debug(const std::string&) { }
  };

  struct DxvkError {
    explicit DxvkError(std::string text) : m_text(std::move(text)) { }
    const std::string& message() const { return m_text; }
    std::string m_text;
  };

}
