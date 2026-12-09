#pragma once

// An Act component that writes a game value, the store remixapi_SetGameValue writes and the GameValueRead*
// components read. documentation/RemixLogic.md, "Game Values", describes the rules.

#include <string>

#include "../rtx_graph_component_macros.h"
#include "game_value_utils.h"

namespace dxvk {
namespace components {

#define LIST_INPUTS(X) \
  X(RtComponentPropertyType::String, "", key, "Key", "The game-value key to write. Use the prefix 'logic.' for values only graphs use, such as a value one graph writes and another reads.") \
  X(RtComponentPropertyType::Float, 0.0f, value, "Value", "A number. It is written with 9 significant digits, which Game Value Read Number reads back unchanged. Infinity and NaN are never written.") \
  X(RtComponentPropertyType::Bool, true, enabled, "Enabled", "If false, nothing is written and the key keeps its last value.", property.optional = true) \
  X(RtComponentPropertyType::Bool, true, clearOnCleanup, "Clear On Cleanup", "If true, the key is removed when the graph is unloaded or the key input changes, unless something else has written the key since.", property.optional = true)

#define LIST_STATES(X) \
  X(RtComponentPropertyType::String, "", writtenKey, "", "The key this component last wrote.") \
  X(RtComponentPropertyType::String, "", writtenText, "", "The text this component last wrote.") \
  X(RtComponentPropertyType::Bool, false, isCurrent, "", "True while the last written text is this component's value.")

#define LIST_OUTPUTS(X)

// Declared manually for the cleanup callback.
class GameValueWriteNumber : public RtRegisteredComponentBatch<GameValueWriteNumber> {
private:
  REMIX_COMPONENT_GENERATE_PROP_TYPES(LIST_INPUTS, LIST_STATES, LIST_OUTPUTS)
  REMIX_COMPONENT_BODY(
    /* the Component class name */ GameValueWriteNumber,
    /* the UI name */        "Game Value Write Number",
    /* the UI categories */  "Act",
    /* the doc string */     "Writes a number to a game value (remixapi_SetGameValue).\n\n"
      "Writes the value under the key only when it changes, so other writers of the same key, such as the game's plugin, "
      "are not overwritten every frame. The last writer wins.",
    /* the version number */ 1,
    LIST_INPUTS, LIST_STATES, LIST_OUTPUTS,
    /* optional arguments: */
    spec.cleanup = cleanup;
  )
  void updateRange(const Rc<DxvkContext>& context, const size_t start, const size_t end) final;

  static void cleanup(RtComponentBatch& batch, const size_t index) {
    static_cast<GameValueWriteNumber&>(batch).cleanupInstance(index);
  }
  void cleanupInstance(const size_t index) {
    game_value::cleanup(fork_game_state::GameStateStore::get(), m_clearOnCleanup[index], writeState(index));
  }
  game_value::WriteState writeState(const size_t index) {
    return { m_writtenKey[index], m_writtenText[index], m_isCurrent[index] };
  }
};

#undef LIST_INPUTS
#undef LIST_STATES
#undef LIST_OUTPUTS

void GameValueWriteNumber::updateRange(const Rc<DxvkContext>& context, const size_t start, const size_t end) {
  auto& store = fork_game_state::GameStateStore::get();
  std::string text;
  for (size_t i = start; i < end; i++) {
    if (!game_value::formatNumber(m_value[i], text)) {
      ONCE(Logger::warn(str::format("GameValueWriteNumber: the value for key '", m_key[i], "' is not finite and was not written.")));
      continue;
    }
    game_value::write(store, m_key[i], text, m_enabled[i], m_clearOnCleanup[i], writeState(i));
  }
}

}  // namespace components
}  // namespace dxvk
