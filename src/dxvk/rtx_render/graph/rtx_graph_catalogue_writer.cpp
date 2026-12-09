#include "rtx_graph_catalogue_writer.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "rtx_graph_ogn_writer.h"
#include "rtx_graph_option_write_policy.h"
#include "rtx_graph_types.h"
#include "../rtx_option.h"
#include "../rtx_option_layer.h"
#include "../util/log/log.h"
#include "../util/util_filesys.h"
#include "../util/util_string.h"

namespace dxvk {
  namespace {

    // Escapes text the way Python's json.dumps(text, ensure_ascii=False) does, so scripts/gen_logic_catalogue.py
    // writes the same bytes.
    std::string jsonString(std::string_view text) {
      std::string out;
      out.reserve(text.size() + 2);
      out.push_back('"');
      for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
          if (static_cast<unsigned char>(c) < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned int>(static_cast<unsigned char>(c)));
            out += buffer;
          } else {
            out.push_back(c);
          }
          break;
        }
      }
      out.push_back('"');
      return out;
    }

    std::string jsonStringOrNull(const char* text) {
      return (text == nullptr || text[0] == '\0') ? std::string("null") : jsonString(text);
    }

    std::string flagList(uint32_t flags) {
      std::string out = "[";
      bool first = true;
      auto add = [&](RtxOptionFlags flag, const char* name) {
        if ((flags & flag) != 0) {
          out += first ? "" : ", ";
          out += jsonString(name);
          first = false;
        }
      };
      add(RtxOptionFlags::NoSave, "NoSave");
      add(RtxOptionFlags::NoReset, "NoReset");
      add(RtxOptionFlags::UserSetting, "UserSetting");
      add(RtxOptionFlags::InvalidatesDrawcallTranslation, "InvalidatesDrawcallTranslation");
      out += "]";
      return out;
    }

    void writeMeta(std::ostream& out) {
      struct Feature {
        const char* name;
        bool present;
      };
      static constexpr Feature kFeatures[] = {
#define X(name, present) { name, present },
#include "rtx_graph_features.inl"
#undef X
      };
      out << "  \"meta\": {\n";
      out << "    \"schemaVersion\": 1,\n";
      out << "    \"componentPrefix\": " << jsonString(RtComponentPropertySpec::kUsdNamePrefix) << ",\n";
      out << "    \"features\": {\n";
      for (size_t i = 0; i < std::size(kFeatures); ++i) {
        out << "      " << jsonString(kFeatures[i].name) << ": " << (kFeatures[i].present ? "true" : "false");
        out << (i + 1 < std::size(kFeatures) ? ",\n" : "\n");
      }
      out << "    }\n";
      out << "  },\n";
    }

    // Each component is its .ogn document, indented to sit in the array.
    void writeComponents(std::ostream& out) {
      const std::vector<const RtComponentSpec*> specs = getRegisteredComponentSpecs();
      out << "  \"components\": [\n";
      for (size_t i = 0; i < specs.size(); ++i) {
        std::ostringstream ogn;
        writeOGNSchemaText(ogn, specs[i], getAllComponentSpecVariants(specs[i]->componentType));
        std::istringstream lines(ogn.str());
        std::string line;
        bool firstLine = true;
        while (std::getline(lines, line)) {
          out << (firstLine ? "" : "\n") << "    " << line;
          firstLine = false;
        }
        out << (i + 1 < specs.size() ? ",\n" : "\n");
      }
      out << "  ],\n";
    }

    void writeOptions(std::ostream& out) {
      std::vector<const RtxOptionImpl*> options;
      for (const auto& [hash, option] : RtxOptionImpl::getGlobalOptionMap()) {
        options.push_back(option);
      }
      std::sort(options.begin(), options.end(), [](const RtxOptionImpl* a, const RtxOptionImpl* b) {
        return a->getFullName() < b->getFullName();
      });

      out << "  \"options\": [\n";
      for (size_t i = 0; i < options.size(); ++i) {
        const RtxOptionImpl& option = *options[i];
        const std::string fullName = option.getFullName();
        const GenericValue* defaultValue = option.getGenericValue(RtxOptionLayer::getDefaultLayer());
        const std::string defaultText = defaultValue ? option.genericValueToString(*defaultValue) : "";
        const std::string minText = option.minValue.has_value() ? jsonString(option.genericValueToString(*option.minValue)) : "null";
        const std::string maxText = option.maxValue.has_value() ? jsonString(option.genericValueToString(*option.maxValue)) : "null";
        const OptionWriteVerdict verdict = classifyOptionWrite(option.getType(), option.getFlags(), option.hasOnChangeCallback(), fullName);

        out << "    {\"name\": " << jsonString(fullName)
            << ", \"type\": " << jsonString(option.getTypeString())
            << ", \"default\": " << jsonString(defaultText)
            << ", \"min\": " << minText
            << ", \"max\": " << maxText
            << ", \"flags\": " << flagList(option.getFlags())
            << ", \"hasOnChange\": " << (option.hasOnChangeCallback() ? "true" : "false")
            << ", \"environment\": " << jsonStringOrNull(option.getEnvironmentVariable())
            << ", \"writeClass\": " << jsonString(optionWriteClassName(verdict.writeClass))
            << ", \"blends\": " << (verdict.blends ? "true" : "false")
            << ", \"writeReason\": " << jsonString(verdict.reason)
            << ", \"description\": " << jsonString(option.getDescription() ? option.getDescription() : "")
            << "}" << (i + 1 < options.size() ? ",\n" : "\n");
      }
      out << "  ],\n";
    }

    void writeGameValues(std::ostream& out) {
      struct GameValue {
        const char* key;
        const char* type;
        const char* meaning;
        const char* reader;
        const char* enabledBy;
      };
      static constexpr GameValue kGameValues[] = {
#define X(key, type, meaning, reader, enabledBy) { key, type, meaning, reader, enabledBy },
#include "rtx_graph_game_values.inl"
#undef X
      };
      out << "  \"gameValues\": [\n";
      for (size_t i = 0; i < std::size(kGameValues); ++i) {
        const GameValue& value = kGameValues[i];
        out << "    {\"key\": " << jsonString(value.key)
            << ", \"type\": " << jsonString(value.type)
            << ", \"meaning\": " << jsonString(value.meaning)
            << ", \"reader\": " << jsonString(value.reader)
            << ", \"enabledBy\": " << jsonStringOrNull(value.enabledBy)
            << "}" << (i + 1 < std::size(kGameValues) ? ",\n" : "\n");
      }
      out << "  ]\n";
    }

  }  // namespace

  void writeLogicCatalogueText(std::ostream& out) {
    out << "{\n";
    writeMeta(out);
    writeComponents(out);
    writeOptions(out);
    writeGameValues(out);
    out << "}\n";
  }

  bool writeLogicCatalogue(const char* filePath) {
    std::optional<std::ofstream> file = util::createDirectoriesAndOpenFile(std::filesystem::path(filePath));
    if (!file) {
      Logger::err(str::format("Remix Logic: failed to open ", filePath, " for the catalogue."));
      return false;
    }
    writeLogicCatalogueText(*file);
    file->close();
    Logger::info(str::format("Remix Logic: wrote the catalogue to ", filePath));
    return true;
  }

}  // namespace dxvk

bool writeLogicCatalogue(const char* filePath) {
  return dxvk::writeLogicCatalogue(filePath);
}
