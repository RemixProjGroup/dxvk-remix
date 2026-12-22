#include "constant_table.h"

#include <cstring>

namespace proxy {

  namespace {
    constexpr uint32_t kEndToken = 0x0000ffff;
    constexpr uint32_t kCommentOpcode = 0xfffe;
    constexpr uint32_t kDefOpcode = 0x51;
    constexpr uint32_t kTableTag = 0x42415443; // "CTAB"
    // A comment token has 15 bits for the length of the comment.
    constexpr size_t kMaxCommentTokens = 0x7fff;

    // The sizes of D3DXSHADER_CONSTANTTABLE, D3DXSHADER_CONSTANTINFO and D3DXSHADER_TYPEINFO.
    constexpr uint32_t kHeaderSize = 28;
    constexpr uint32_t kConstantInfoSize = 20;
    constexpr uint32_t kTypeInfoSize = 16;

    bool isComment(uint32_t token) {
      return (token & 0xffff) == kCommentOpcode;
    }

    uint32_t getCommentLength(uint32_t token) {
      return (token >> 16) & 0x7fff;
    }

    uint32_t getMajorVersion(const uint32_t* pCode) {
      return (pCode[0] >> 8) & 0xff;
    }

    uint32_t packWords(uint32_t low, uint32_t high) {
      return low | (high << 16);
    }

    void write(std::vector<uint8_t>& table, size_t offset, uint32_t value) {
      std::memcpy(table.data() + offset, &value, sizeof(value));
    }

    // Returns the offset of the string in the table.
    uint32_t appendString(std::vector<uint8_t>& table, const std::string& text) {
      const uint32_t offset = static_cast<uint32_t>(table.size());
      table.insert(table.end(), text.begin(), text.end());
      table.push_back(0);
      return offset;
    }

    // Every offset in the table counts from its start, behind the "CTAB" tag.
    std::vector<uint8_t> makeTable(uint32_t versionToken, const std::vector<ShaderConstant>& constants) {
      const uint32_t count = static_cast<uint32_t>(constants.size());
      const uint32_t typeInfoOffset = kHeaderSize + count * kConstantInfoSize;
      std::vector<uint8_t> table(typeInfoOffset + count * kTypeInfoSize, 0);

      const bool pixelShader = (versionToken >> 16) == 0xffff;
      const std::string target = std::string(pixelShader ? "ps_" : "vs_") +
        std::to_string((versionToken >> 8) & 0xff) + "_" + std::to_string(versionToken & 0xff);

      write(table, 0, kHeaderSize);
      write(table, 4, appendString(table, "d3d9 proxy"));
      write(table, 8, versionToken);
      write(table, 12, count);
      write(table, 16, kHeaderSize);
      write(table, 24, appendString(table, target));

      for (uint32_t i = 0; i < count; ++i) {
        const ShaderConstant& constant = constants[i];
        const uint32_t constantInfo = kHeaderSize + i * kConstantInfoSize;
        const uint32_t typeInfo = typeInfoOffset + i * kTypeInfoSize;

        write(table, constantInfo, appendString(table, constant.name));
        write(table, constantInfo + 4, packWords(static_cast<uint32_t>(constant.registerSet), constant.firstRegister));
        write(table, constantInfo + 8, constant.registerCount);
        write(table, constantInfo + 12, typeInfo);

        write(table, typeInfo, packWords(static_cast<uint32_t>(constant.parameterClass), static_cast<uint32_t>(constant.type)));
        write(table, typeInfo + 4, packWords(constant.rows, constant.columns));
        write(table, typeInfo + 8, constant.elements);
      }

      while (table.size() % sizeof(uint32_t) != 0) {
        table.push_back(0);
      }
      return table;
    }
  }

  size_t getShaderLength(const uint32_t* pCode, size_t maxTokens) {
    if (maxTokens == 0) {
      return 0;
    }

    const uint32_t major = getMajorVersion(pCode);
    size_t i = 1;

    while (i < maxTokens) {
      const uint32_t token = pCode[i];

      if (token == kEndToken) {
        return i + 1;
      }

      if (isComment(token)) {
        i += 1 + getCommentLength(token);
      } else if (major >= 2) {
        // Shader model 2 and 3 instructions carry their length.
        i += 1 + ((token >> 24) & 0xf);
      } else if ((token & 0xffff) == kDefOpcode) {
        // The four numbers of a def can look like any other token.
        i += 6;
      } else {
        // The parameters of a shader model 1 instruction are marked by their highest bit.
        ++i;
        while (i < maxTokens && (pCode[i] & 0x80000000)) {
          ++i;
        }
      }
    }

    return 0;
  }

  bool hasConstantTable(const uint32_t* pCode, size_t tokenCount) {
    // The compiler writes its comments before the first instruction.
    size_t i = 1;
    while (i + 1 < tokenCount && isComment(pCode[i])) {
      if (pCode[i + 1] == kTableTag) {
        return true;
      }
      i += 1 + getCommentLength(pCode[i]);
    }
    return false;
  }

  std::vector<uint32_t> addConstantTable(const uint32_t* pCode, size_t tokenCount, const std::vector<ShaderConstant>& constants) {
    const size_t length = getShaderLength(pCode, tokenCount);
    if (length == 0 || hasConstantTable(pCode, length)) {
      return {};
    }

    const uint32_t major = getMajorVersion(pCode);
    if (major < 2 || major > 3) {
      return {};
    }

    const std::vector<uint8_t> table = makeTable(pCode[0], constants);
    const size_t commentTokens = 1 + table.size() / sizeof(uint32_t);
    if (commentTokens > kMaxCommentTokens) {
      return {};
    }

    std::vector<uint32_t> code(1 + 1 + commentTokens);
    code[0] = pCode[0];
    code[1] = packWords(kCommentOpcode, static_cast<uint32_t>(commentTokens));
    code[2] = kTableTag;
    std::memcpy(code.data() + 3, table.data(), table.size());
    code.insert(code.end(), pCode + 1, pCode + length);
    return code;
  }

}
