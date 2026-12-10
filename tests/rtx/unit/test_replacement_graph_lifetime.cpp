/*
 * Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

// A graph of a replacement whose meshes are not drawn yet attaches to its own slot, so swapping the replacement's
// bucket or destroying the replacement detaches and removes it. Before the slots were allocated up front, such a graph
// kept a pointer to a replacement that map teardown had freed. Port of the CPU half of upstream 5367af62e4c's test.

#include <iostream>
#include <memory>
#include <stdexcept>

#include "rtx_render/graph/rtx_graph_manager.h"
#include "rtx_render/rtx_asset_replacer.h"
#include "rtx_render/rtx_option_layer.h"
#include "rtx_render/rtx_types.h"

namespace dxvk {
  Logger Logger::s_instance("", LogLevel::None);

  static void require(bool condition, const char* pMessage) {
    if (!condition) {
      throw std::runtime_error(pMessage);
    }
  }

  static std::shared_ptr<const ReplacementBucket> makeGraphBucket(const char* pPrimPath, size_t graphIndex) {
    auto pBucket = std::make_shared<ReplacementBucket>();
    for (size_t i = 0; i < graphIndex; i++) {
      pBucket->replacements.emplace_back("/Skipped");
    }
    auto& entry = pBucket->replacements.emplace_back(pPrimPath);
    entry.type = AssetReplacement::eGraph;
    auto pState = std::make_shared<RtGraphState>();
    pState->topology = std::make_shared<RtGraphTopology>();
    pState->primPath = pPrimPath;
    entry.graphState = pState;
    return pBucket;
  }

  static GraphInstance* attachGraph(GraphManager& graphs, ReplacementInstance& replacement, size_t index) {
    require(index < replacement.prims.size(), "A graph must have a slot even when the replacement has no mesh root");
    auto* pGraph = graphs.addInstance({}, replacement.activeReplacements->replacements[index].graphState);
    require(pGraph != nullptr, "Failed to create the graph instance");
    pGraph->getPrimInstanceOwner().setReplacementInstance(&replacement, index, pGraph, PrimInstance::Type::Graph);
    require(replacement.prims[index].getGraph() == pGraph, "The replacement cannot discover its graph");
    return pGraph;
  }

  static void run() {
    RtxOptionLayer::initializeSystemLayers();
    RtxOptionImpl::setInitialized(true);
    GraphManager graphs;
    const auto pOriginal = makeGraphBucket("/OriginalGraph", 1);
    const auto pUpdated = makeGraphBucket("/UpdatedGraph", 0);

    {
      ReplacementInstance replacement(ReplacementInstance::LookupKey {}, 1, 0);
      replacement.setup({}, pOriginal->replacements.size(), pOriginal);
      attachGraph(graphs, replacement, 1);

      replacement.setup({}, pUpdated->replacements.size(), pUpdated);
      require(graphs.getGraphInstances().empty(), "Swapping buckets left a graph attached to the old slots");
      attachGraph(graphs, replacement, 0);
      require(replacement.root.getUntyped() == nullptr, "A graph became the root of a replacement without meshes");
    }

    require(graphs.getGraphInstances().empty(), "Destroying a rootless replacement left a graph alive");
    graphs.clear();
  }
}

int main() try {
  dxvk::run();
  std::cout << "test_replacement_graph_lifetime: PASS" << std::endl;
  return 0;
} catch (const dxvk::DxvkError& e) {
  std::cerr << e.message() << '\n';
  return 1;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
