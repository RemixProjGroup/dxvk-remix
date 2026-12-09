#pragma once

// A Sense component that reads a game value, written through remixapi_SetGameValue or by a GameValueWrite*
// component, as text. See rtx_fork_game_state.h for the backing store.

#include <string>

#include "../rtx_graph_component_macros.h"
#include "game_value_utils.h"

namespace dxvk {
namespace components {

#define LIST_INPUTS(X) \
  X(RtComponentPropertyType::String, "", key, "Key", "The game-value key to read (e.g. 'logic.weatherName'). Plugins publish values under this key via remixapi_SetGameValue in remix_c.h.") \
  X(RtComponentPropertyType::String, "", defaultValue, "Default", "Value emitted when the key has not been set.")

#define LIST_STATES(X)

#define LIST_OUTPUTS(X) \
  X(RtComponentPropertyType::String, "", value, "Value", "The current text of the game value, unchanged.")

REMIX_COMPONENT( \
  /* the Component name */ GameValueReadString, \
  /* the UI name */        "Game Value Read String", \
  /* the UI categories */  "Sense", \
  /* the doc string */     "Reads a game value as text.\n\n" \
    "Plugins write values via remixapi_SetGameValue(key, value) in remix_c.h, and graphs with the Game Value Write components. " \
    "This component outputs the text under the given key, or the default when the key has not been set.", \
  /* the version number */ 1, \
  LIST_INPUTS, LIST_STATES, LIST_OUTPUTS);

#undef LIST_INPUTS
#undef LIST_STATES
#undef LIST_OUTPUTS

void GameValueReadString::updateRange(const Rc<DxvkContext>& context, const size_t start, const size_t end) {
  auto& store = fork_game_state::GameStateStore::get();

  for (size_t i = start; i < end; i++) {
    const std::string& key = m_key[i];
    if (key.empty() || !store.tryGet(key, m_value[i])) {
      m_value[i] = m_defaultValue[i];
    }
  }
}

}  // namespace components
}  // namespace dxvk
