#include "shader_names.h"

#include <cstdlib>
#include <sstream>

namespace proxy {

  namespace {
    // Reads a whole string as an unsigned number.
    bool parseNumber(const std::string& text, int base, uint64_t& value) {
      if (text.empty() || text.find_first_not_of(base == 16 ? "0123456789abcdefABCDEF" : "0123456789") != std::string::npos) {
        return false;
      }
      value = std::strtoull(text.c_str(), nullptr, base);
      return true;
    }

    // Reads the HLSL type "sampler", "float", "float4", "float4x3" or an array of them such as "float4x3[60]".
    bool parseType(std::string text, ShaderConstant& constant) {
      const size_t bracket = text.find('[');
      if (bracket != std::string::npos) {
        uint64_t elements = 0;
        if (text.back() != ']' || !parseNumber(text.substr(bracket + 1, text.size() - bracket - 2), 10, elements) ||
            elements == 0 || elements > 256) {
          return false;
        }
        constant.elements = static_cast<uint16_t>(elements);
        text.resize(bracket);
      }

      if (text == "sampler") {
        constant.registerSet = RegisterSet::Sampler;
        constant.parameterClass = ParameterClass::Object;
        constant.type = ParameterType::Sampler;
        constant.columns = 1;
        constant.registerCount = constant.elements;
        return true;
      }

      if (text.compare(0, 5, "float") != 0) {
        return false;
      }
      const std::string size = text.substr(5);
      const auto isSize = [](char c) { return c >= '1' && c <= '4'; };

      if (size.empty()) {
        constant.parameterClass = ParameterClass::Scalar;
        constant.columns = 1;
        constant.registerCount = constant.elements;
        return true;
      }
      if (size.size() == 1 && isSize(size[0])) {
        constant.columns = static_cast<uint16_t>(size[0] - '0');
        constant.registerCount = constant.elements;
        return true;
      }
      if (size.size() == 3 && isSize(size[0]) && size[1] == 'x' && isSize(size[2])) {
        constant.parameterClass = ParameterClass::MatrixColumns;
        constant.rows = static_cast<uint16_t>(size[0] - '0');
        constant.columns = static_cast<uint16_t>(size[2] - '0');
        constant.registerCount = constant.columns * constant.elements;
        return true;
      }
      return false;
    }

    // Reads a register such as "c12" or "s0".
    bool parseRegister(const std::string& text, ShaderConstant& constant) {
      const char prefix = constant.registerSet == RegisterSet::Sampler ? 's' : 'c';
      const uint64_t limit = constant.registerSet == RegisterSet::Sampler ? 16 : 256;
      uint64_t index = 0;
      if (text.empty() || text[0] != prefix || !parseNumber(text.substr(1), 10, index) || index + constant.registerCount > limit) {
        return false;
      }
      constant.firstRegister = static_cast<uint16_t>(index);
      return true;
    }
  }

  std::vector<std::string> ShaderNames::load(std::istream& file) {
    std::vector<std::string> messages;
    std::vector<ShaderConstant>* pConstants = nullptr;
    std::string line;

    for (uint32_t lineNumber = 1; std::getline(file, line); ++lineNumber) {
      std::istringstream words(line.substr(0, line.find('#')));
      std::string first;
      if (!(words >> first)) {
        continue;
      }

      std::string second, third, rest;
      words >> second >> third >> rest;
      const std::string where = "line " + std::to_string(lineNumber) + ": ";

      if (third.empty()) {
        pConstants = nullptr;
        Stage& stage = first == "ps" ? m_pixelShaders : m_vertexShaders;
        uint64_t hash = 0;
        if (first != "vs" && first != "ps") {
          messages.push_back(where + "expected \"vs <hash>\", \"ps <hash>\" or \"<type> <name> <register>\"");
        } else if (second == "*") {
          pConstants = &stage.otherShaders.emplace();
        } else if (second.size() == 16 && parseNumber(second, 16, hash)) {
          pConstants = &stage.shaders[hash];
        } else {
          messages.push_back(where + "a shader is named by the 16 hexadecimal digits of its hash, or by *");
        }
        continue;
      }

      ShaderConstant constant;
      constant.name = second;
      if (pConstants == nullptr) {
        messages.push_back(where + "this constant belongs to no shader");
      } else if (!rest.empty()) {
        messages.push_back(where + "there is something behind the register");
      } else if (!parseType(first, constant)) {
        messages.push_back(where + "unknown type " + first);
      } else if (!parseRegister(third, constant)) {
        messages.push_back(where + "register " + third + " does not fit " + first);
      } else {
        pConstants->push_back(constant);
      }
    }

    return messages;
  }

  const std::vector<ShaderConstant>* ShaderNames::find(bool pixelShader, uint64_t hash) const {
    const Stage& stage = pixelShader ? m_pixelShaders : m_vertexShaders;
    const auto entry = stage.shaders.find(hash);
    if (entry != stage.shaders.end()) {
      return &entry->second;
    }
    return stage.otherShaders ? &*stage.otherShaders : nullptr;
  }

}
