#pragma once

#include <cstdint>
#include <istream>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "constant_table.h"

namespace proxy {

  // The names of a game's shader constants, read from a text file. README.md describes the format.
  // This is the part to replace for a game that ships the names itself, in a shader database or in effect files.
  class ShaderNames {
  public:
    // Adds the names in the file.
    // Returns one message for each line it cannot read. Those lines are left out.
    std::vector<std::string> load(std::istream& file);

    // Returns the constants of a shader, by the hash of the bytecode the game passes in.
    // Returns the constants listed under "*" for a shader the file does not have.
    // Returns nullptr if there are none.
    const std::vector<ShaderConstant>* find(bool pixelShader, uint64_t hash) const;

  private:
    struct Stage {
      std::unordered_map<uint64_t, std::vector<ShaderConstant>> shaders;
      std::optional<std::vector<ShaderConstant>> otherShaders;
    };

    Stage m_vertexShaders;
    Stage m_pixelShaders;
  };

}
