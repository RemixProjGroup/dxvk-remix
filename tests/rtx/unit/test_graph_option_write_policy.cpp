// Tests the Remix Logic option write policy (rtx_graph_option_write_policy.h) and the catalogue's game value table.
// Self-contained: it needs no runtime, only the policy header and the docs.

#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "../../../src/dxvk/rtx_render/graph/rtx_graph_option_write_policy.h"

#ifndef BUILD_SOURCE_ROOT
#define BUILD_SOURCE_ROOT "./"
#endif

namespace {

  int g_failures = 0;

  void expect(bool condition, const std::string& what) {
    if (!condition) {
      std::printf("FAIL: %s\n", what.c_str());
      ++g_failures;
    }
  }

  using dxvk::OptionType;
  using dxvk::OptionWriteClass;
  using dxvk::classifyOptionWrite;

  void testTypes() {
    const OptionType blendTypes[] = { OptionType::Float, OptionType::Vector2, OptionType::Vector3, OptionType::Vector4 };
    for (OptionType type : blendTypes) {
      const auto verdict = classifyOptionWrite(type, 0, false, "rtx.test.value");
      expect(verdict.writeClass == OptionWriteClass::Blend && verdict.blends, "float types blend");
    }
    const OptionType stepTypes[] = { OptionType::Bool, OptionType::Int, OptionType::Vector2i };
    for (OptionType type : stepTypes) {
      const auto verdict = classifyOptionWrite(type, 0, false, "rtx.test.value");
      expect(verdict.writeClass == OptionWriteClass::Step && !verdict.blends, "bool and int types step");
    }
    const OptionType refusedTypes[] = { OptionType::String, OptionType::HashSet, OptionType::HashVector, OptionType::VirtualKeys };
    for (OptionType type : refusedTypes) {
      const auto verdict = classifyOptionWrite(type, 0, false, "rtx.test.value");
      expect(verdict.writeClass == OptionWriteClass::RefusedType, "strings and sets are refused");
      expect(!dxvk::isOptionWriteAllowed(verdict.writeClass), "a refused type is not allowed");
    }
  }

  void testFlagsAndOrder() {
    using dxvk::RtxOptionFlags;
    expect(classifyOptionWrite(OptionType::Float, RtxOptionFlags::NoSave, false, "rtx.test.value").writeClass == OptionWriteClass::RefusedNoSave, "NoSave is refused");
    expect(classifyOptionWrite(OptionType::Float, RtxOptionFlags::UserSetting, false, "rtx.test.value").writeClass == OptionWriteClass::RefusedUserSetting, "UserSetting is refused");
    expect(classifyOptionWrite(OptionType::Float, RtxOptionFlags::NoSave | RtxOptionFlags::UserSetting, false, "rtx.test.value").writeClass == OptionWriteClass::RefusedNoSave, "NoSave is reported before UserSetting");
    expect(classifyOptionWrite(OptionType::String, RtxOptionFlags::NoSave, false, "rtx.test.value").writeClass == OptionWriteClass::RefusedType, "the type is reported first");
    expect(classifyOptionWrite(OptionType::Float, RtxOptionFlags::NoReset, false, "rtx.test.value").writeClass == OptionWriteClass::Blend, "NoReset does not refuse");

    const auto onChange = classifyOptionWrite(OptionType::Float, 0, true, "rtx.test.value");
    expect(onChange.writeClass == OptionWriteClass::Costly && onChange.blends, "an onChange option is costly and still blends");
    const auto invalidates = classifyOptionWrite(OptionType::Bool, RtxOptionFlags::InvalidatesDrawcallTranslation, false, "rtx.test.value");
    expect(invalidates.writeClass == OptionWriteClass::Costly && !invalidates.blends, "a retranslating option is costly and steps");
    expect(dxvk::isOptionWriteAllowed(OptionWriteClass::Costly), "costly writes are allowed");
    expect(classifyOptionWrite(OptionType::Float, RtxOptionFlags::NoSave, true, "rtx.test.value").writeClass == OptionWriteClass::RefusedNoSave, "refusals come before costly");
  }

  void testDenyList() {
    expect(classifyOptionWrite(OptionType::Bool, 0, false, "rtx.graph.enable").writeClass == OptionWriteClass::RefusedNamed, "rtx.graph.* is refused");
    expect(classifyOptionWrite(OptionType::Bool, 0, false, "rtx.graph.enableOptionWrites").writeClass == OptionWriteClass::RefusedNamed, "the write switch is refused");
    expect(classifyOptionWrite(OptionType::Bool, 0, false, "rtx.graph").writeClass == OptionWriteClass::Step, "a prefix needs a name after the dot");
    expect(classifyOptionWrite(OptionType::Bool, 0, false, "rtx.graphicsPresetX").writeClass == OptionWriteClass::Step, "a prefix does not match a longer category");
    expect(classifyOptionWrite(OptionType::Int, 0, false, "rtx.present.queueGlobalPriority").writeClass == OptionWriteClass::RefusedNamed, "an exact entry is refused");
    expect(classifyOptionWrite(OptionType::Int, 0, false, "rtx.present.queueGlobalPriority2").writeClass == OptionWriteClass::Step, "an exact entry does not match a longer name");
    expect(classifyOptionWrite(OptionType::Bool, 0, false, "rtx.io.enabled").writeClass == OptionWriteClass::RefusedNamed, "rtx.io.* is refused");
    expect(!dxvk::findOptionWriteDenyEntry("rtx.graph.enable").empty(), "a deny entry has a reason");

    struct Entry {
      std::string_view name;
      std::string_view reason;
    };
    static constexpr Entry kEntries[] = {
#define X(name, reason) { name, reason },
#include "../../../src/dxvk/rtx_render/graph/rtx_graph_option_write_deny.inl"
#undef X
    };
    for (const Entry& entry : kEntries) {
      expect(entry.name.substr(0, 4) == "rtx.", "deny entry " + std::string(entry.name) + " starts with rtx.");
      expect(!entry.reason.empty() && entry.reason.back() == '.', "deny entry " + std::string(entry.name) + " has a sentence as its reason");
    }
  }

  std::set<std::string> documentedGameValueKeys() {
    std::ifstream file(BUILD_SOURCE_ROOT "docs/RemixApi.md");
    expect(file.is_open(), "docs/RemixApi.md opens");
    std::set<std::string> keys;
    std::string line;
    bool inSection = false;
    while (std::getline(file, line)) {
      if (line.rfind("## ", 0) == 0) {
        inSection = line.rfind("## Convention namespaces", 0) == 0;
        continue;
      }
      if (!inSection || line.empty() || line[0] != '|') {
        continue;
      }
      const size_t cellEnd = line.find('|', 1);
      const std::string cell = line.substr(1, cellEnd == std::string::npos ? std::string::npos : cellEnd - 1);
      size_t pos = 0;
      while ((pos = cell.find('`', pos)) != std::string::npos) {
        const size_t end = cell.find('`', pos + 1);
        if (end == std::string::npos) {
          break;
        }
        const std::string token = cell.substr(pos + 1, end - pos - 1);
        pos = end + 1;
        if (token.rfind("__", 0) != 0) {
          continue;
        }
        const size_t dot = token.rfind('.');
        const std::string base = token.substr(0, dot);
        std::stringstream parts(token.substr(dot + 1));
        std::string part;
        while (std::getline(parts, part, '/')) {
          keys.insert(base + "." + part);
        }
      }
    }
    return keys;
  }

  void testGameValueTable() {
    struct GameValue {
      const char* key;
      const char* type;
      const char* meaning;
      const char* reader;
      const char* enabledBy;
    };
    static constexpr GameValue kGameValues[] = {
#define X(key, type, meaning, reader, enabledBy) { key, type, meaning, reader, enabledBy },
#include "../../../src/dxvk/rtx_render/graph/rtx_graph_game_values.inl"
#undef X
    };
    std::set<std::string> tableKeys;
    for (const GameValue& value : kGameValues) {
      tableKeys.insert(value.key);
      const std::string type = value.type;
      expect(type == "number" || type == "bool" || type == "text", std::string("game value ") + value.key + " has a known type");
    }
    const std::set<std::string> documented = documentedGameValueKeys();
    expect(!documented.empty(), "the Convention namespaces table lists game values");
    for (const std::string& key : documented) {
      expect(tableKeys.count(key) == 1, "documented game value " + key + " is in rtx_graph_game_values.inl");
    }
  }

}  // namespace

int main() {
  testTypes();
  testFlagsAndOrder();
  testDenyList();
  testGameValueTable();
  if (g_failures) {
    std::printf("%d check(s) failed.\n", g_failures);
    return 1;
  }
  std::printf("All checks passed.\n");
  return 0;
}
