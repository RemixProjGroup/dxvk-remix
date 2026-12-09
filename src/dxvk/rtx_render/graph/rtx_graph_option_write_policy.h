#pragma once

// Which RTX options a Remix Logic graph may write, decided from metadata every option already has.
// documentation/RemixLogic.md, "Which options a graph can write", describes the classes.
// This header only depends on the option constants, so unit tests can include it without the runtime.

#include <cstdint>
#include <string_view>

#include "../rtx_option_constants.h"

namespace dxvk {

  enum class OptionWriteClass : uint32_t {
    Blend,               // Float and float vectors: the written value blends over the layers below by strength.
    Step,                // Bool, int and int2: the written value applies once the strength reaches the step threshold.
    Costly,              // Allowed, but a change runs a change handler or retranslates draw calls.
    RefusedNoSave,       // The value would land in the Derived layer and outlive the graph.
    RefusedUserSetting,  // The player's setting. The user and quality layers outrank graphs anyway.
    RefusedType,         // String, hash set, hash vector and virtual keys have no typed write component.
    RefusedNamed,        // On the deny list in rtx_graph_option_write_deny.inl.
  };

  struct OptionWriteVerdict {
    OptionWriteClass writeClass = OptionWriteClass::RefusedType;
    // True when the written value blends by strength. False when it steps at the threshold.
    bool blends = false;
    std::string_view reason;
  };

  // The blend threshold of a write to a non-float option: the value applies from this strength up.
  static constexpr float kOptionWriteStepThreshold = 0.5f;

  inline bool isOptionWriteAllowed(OptionWriteClass writeClass) {
    return writeClass == OptionWriteClass::Blend || writeClass == OptionWriteClass::Step || writeClass == OptionWriteClass::Costly;
  }

  // Returns the name the catalogue and the log use for a class.
  inline std::string_view optionWriteClassName(OptionWriteClass writeClass) {
    switch (writeClass) {
    case OptionWriteClass::Blend: return "blend";
    case OptionWriteClass::Step: return "step";
    case OptionWriteClass::Costly: return "costly";
    case OptionWriteClass::RefusedNoSave:
    case OptionWriteClass::RefusedUserSetting:
    case OptionWriteClass::RefusedType:
    case OptionWriteClass::RefusedNamed:
      return "refused";
    }
    return "refused";
  }

  // Returns the deny list entry's reason when fullName is on the deny list.
  // Returns an empty view otherwise.
  inline std::string_view findOptionWriteDenyEntry(std::string_view fullName) {
    struct Entry {
      std::string_view name;
      std::string_view reason;
    };
    static constexpr Entry kEntries[] = {
#define X(name, reason) { name, reason },
#include "rtx_graph_option_write_deny.inl"
#undef X
    };
    for (const Entry& entry : kEntries) {
      const bool isPrefix = !entry.name.empty() && entry.name.back() == '.';
      const bool matches = isPrefix
        ? fullName.size() > entry.name.size() && fullName.substr(0, entry.name.size()) == entry.name
        : fullName == entry.name;
      if (matches) {
        return entry.reason;
      }
    }
    return {};
  }

  // Classifies a write to one option. Refusals are checked first, in the order of OptionWriteClass.
  // flags may include InvalidatesDrawcallTranslation bits that the runtime tags while running, which only moves an
  // allowed option between the allowed classes.
  inline OptionWriteVerdict classifyOptionWrite(OptionType type, uint32_t flags, bool hasOnChange, std::string_view fullName) {
    bool blends = false;
    switch (type) {
    case OptionType::Float:
    case OptionType::Vector2:
    case OptionType::Vector3:
    case OptionType::Vector4:
      blends = true;
      break;
    case OptionType::Bool:
    case OptionType::Int:
    case OptionType::Vector2i:
      blends = false;
      break;
    case OptionType::String:
    case OptionType::HashSet:
    case OptionType::HashVector:
    case OptionType::VirtualKeys:
    default:
      return { OptionWriteClass::RefusedType, false, "Strings, hash sets, hash vectors and key bindings cannot be written by a graph." };
    }

    if ((flags & RtxOptionFlags::NoSave) != 0) {
      return { OptionWriteClass::RefusedNoSave, blends, "A run-time-only option. A write would land in the Derived layer and outlive the graph." };
    }
    if ((flags & RtxOptionFlags::UserSetting) != 0) {
      return { OptionWriteClass::RefusedUserSetting, blends, "A player setting. The user and quality layers outrank graphs." };
    }
    const std::string_view denyReason = findOptionWriteDenyEntry(fullName);
    if (!denyReason.empty()) {
      return { OptionWriteClass::RefusedNamed, blends, denyReason };
    }
    if (hasOnChange || (flags & RtxOptionFlags::InvalidatesDrawcallTranslation) != 0) {
      return { OptionWriteClass::Costly, blends, "Each change runs a change handler or retranslates draw calls. Avoid changing it every frame." };
    }
    if (blends) {
      return { OptionWriteClass::Blend, true, "Blends over the layers below by strength." };
    }
    return { OptionWriteClass::Step, false, "Applies once the strength reaches 0.5." };
  }

}  // namespace dxvk
