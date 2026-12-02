#include "dxso_ctab.h"

#include <algorithm>
#include <cstring>

namespace dxvk {

  namespace {
    constexpr uint16_t kClassMatrixColumns = 3;
  }

  DxsoCtab::DxsoCtab(DxsoReader& reader, uint32_t commentTokenCount) {
    const char* pStart = reader.currentPtr();
    // The comment holds the CTAB fourcc token and then the table.
    const size_t dataSize = commentTokenCount > 0 ? (commentTokenCount - 1) * sizeof(uint32_t) : 0;

    m_size          = reader.readu32();

    if (m_size != ctabHeaderSize)
      throw DxvkError("DxsoCtab: ctab size invalid");

    m_creator       = reader.readu32();
    m_version       = reader.readu32();
    m_constants     = reader.readu32();
    m_constantInfo  = reader.readu32();
    m_flags         = reader.readu32();
    m_target        = reader.readu32();

    reader.skip(m_constantInfo - ctabHeaderSize);

    struct ConstantInfo {
      uint32_t Name;             // LPCSTR offset
      uint16_t RegisterSet;      // D3DXREGISTER_SET
      uint16_t RegisterIndex;    // register number
      uint16_t RegisterCount;    // number of registers
      uint16_t Reserved;         // reserved
      uint32_t TypeInfo;         // D3DXSHADER_TYPEINFO offset
      uint32_t DefaultValue;     // offset of default value
    };

    struct TypeInfo {
      uint16_t Class;            // D3DXPARAMETER_CLASS
      uint16_t Type;             // D3DXPARAMETER_TYPE
      uint16_t Rows;             // number of rows (matrices)
      uint16_t Columns;          // number of columns (vectors and matrices)
      uint16_t Elements;         // array dimension
      uint16_t StructMembers;    // number of struct members
      uint32_t StructMemberInfo; // D3DXSHADER_STRUCTMEMBERINFO[Members] offset
    };

    for (uint32_t j = 0; j < m_constants; j++) {
      ConstantInfo info;
      info.Name = reader.readu32();
      info.RegisterSet = reader.readu16();
      info.RegisterIndex = reader.readu16();
      info.RegisterCount = reader.readu16();
      info.Reserved = reader.readu16();
      info.TypeInfo = reader.readu32();
      info.DefaultValue = reader.readu32();

      Constant constant;
      constant.name = std::string(pStart + info.Name);
      constant.registerSet = info.RegisterSet;
      constant.registerIndex = info.RegisterIndex;
      constant.registerCount = info.RegisterCount;
      TypeInfo type{};
      if (info.TypeInfo != 0 && size_t(info.TypeInfo) + sizeof(type) <= dataSize) {
        std::memcpy(&type, pStart + info.TypeInfo, sizeof(type));
        constant.transposed = type.Class == kClassMatrixColumns;
        constant.matrix = (type.Class == 2 || type.Class == kClassMatrixColumns) && type.Elements <= 1;
      }

      m_constantData.push_back(constant);

      // A struct's members are listed too, each under its own name and at its own registers, so options can name a
      // matrix an engine keeps inside a struct. Only the registers the shader uses are listed.
      addStructMembers(pStart, dataSize, info.TypeInfo, constant, constant.name);
    }
  }

  namespace {
    constexpr uint16_t kClassMatrixRows = 2;
    constexpr uint16_t kClassStruct = 5;
    // Bounds for walking a struct's members, so a damaged table whose types refer to each other cannot keep the
    // walk going: HLSL structs in shader constants are a few levels deep with a few dozen members.
    constexpr uint32_t kMaxStructDepth = 4;
    constexpr uint32_t kMaxStructMembers = 64;

    struct CtabTypeInfo {
      uint16_t classId;
      uint16_t type;
      uint16_t rows;
      uint16_t columns;
      uint16_t elements;
      uint16_t structMembers;
      uint32_t structMemberInfo;
    };

    bool readTypeInfo(const char* pStart, size_t dataSize, uint32_t offset, CtabTypeInfo& typeInfo) {
      if (offset == 0 || size_t(offset) + sizeof(CtabTypeInfo) > dataSize) {
        return false;
      }
      std::memcpy(&typeInfo, pStart + offset, sizeof(CtabTypeInfo));
      return true;
    }

    // Returns the number of registers a value of the type takes.
    uint32_t registerSize(const char* pStart, size_t dataSize, const CtabTypeInfo& typeInfo, uint32_t depth) {
      const uint32_t elements = std::max<uint32_t>(typeInfo.elements, 1);
      if (typeInfo.classId == kClassStruct) {
        if (depth > kMaxStructDepth || typeInfo.structMembers > kMaxStructMembers ||
            size_t(typeInfo.structMemberInfo) + typeInfo.structMembers * 8ull > dataSize) {
          return 0;
        }
        uint32_t size = 0;
        for (uint32_t m = 0; m < typeInfo.structMembers; ++m) {
          uint32_t memberType = 0;
          std::memcpy(&memberType, pStart + typeInfo.structMemberInfo + m * 8 + 4, sizeof(memberType));
          CtabTypeInfo member;
          if (readTypeInfo(pStart, dataSize, memberType, member)) {
            size += registerSize(pStart, dataSize, member, depth + 1);
          }
        }
        return size * elements;
      }
      const uint32_t perElement = typeInfo.classId == kClassMatrixRows ? typeInfo.rows
                                : typeInfo.classId == kClassMatrixColumns ? typeInfo.columns : 1;
      return perElement * elements;
    }
  }

  void DxsoCtab::addStructMembers(const char* pStart, size_t dataSize, uint32_t typeOffset, const Constant& parent,
                                  const std::string& prefix, uint32_t depth) {
    CtabTypeInfo typeInfo;
    if (depth > kMaxStructDepth || !readTypeInfo(pStart, dataSize, typeOffset, typeInfo) || typeInfo.classId != kClassStruct ||
        typeInfo.elements > 1 || typeInfo.structMembers > kMaxStructMembers ||
        size_t(typeInfo.structMemberInfo) + typeInfo.structMembers * 8ull > dataSize) {
      return;
    }
    uint32_t offset = 0;
    for (uint32_t m = 0; m < typeInfo.structMembers; ++m) {
      uint32_t member[2] = {};
      std::memcpy(member, pStart + typeInfo.structMemberInfo + m * 8, sizeof(member));
      CtabTypeInfo memberType;
      if (member[0] >= dataSize || !readTypeInfo(pStart, dataSize, member[1], memberType)) {
        return;
      }
      const uint32_t size = registerSize(pStart, dataSize, memberType, depth + 1);
      if (offset >= parent.registerCount || size == 0) {
        return;
      }
      const std::string name(pStart + member[0], strnlen(pStart + member[0], dataSize - member[0]));
      Constant constant;
      constant.registerSet = parent.registerSet;
      constant.registerIndex = parent.registerIndex + offset;
      constant.registerCount = std::min(size, parent.registerCount - offset);
      constant.transposed = memberType.classId == kClassMatrixColumns;
      constant.matrix = (memberType.classId == kClassMatrixRows || memberType.classId == kClassMatrixColumns) && memberType.elements <= 1;
      constant.name = name;
      m_constantData.push_back(constant);
      constant.name = prefix + "." + name;
      m_constantData.push_back(constant);
      addStructMembers(pStart, dataSize, member[1], constant, constant.name, depth + 1);
      offset += size;
    }
  }
}
