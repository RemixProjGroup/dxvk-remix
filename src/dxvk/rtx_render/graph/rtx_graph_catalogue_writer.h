#pragma once

// The Remix Logic catalogue: one JSON document listing every graph component, every RTX option with the class of
// write a graph may make to it, and the game values the runtime reads. documentation/RemixLogic.md, "The catalogue",
// describes the format. The golden copy is src/ogn/remix-logic-catalogue.json.

#include <ostream>

namespace dxvk {

  void writeLogicCatalogueText(std::ostream& out);
  bool writeLogicCatalogue(const char* filePath);

}  // namespace dxvk

// Export function for unit testing.
#ifdef _WIN32
extern "C" __declspec(dllexport) bool writeLogicCatalogue(const char* filePath);
#else
extern "C" __attribute__((visibility("default"))) bool writeLogicCatalogue(const char* filePath);
#endif
