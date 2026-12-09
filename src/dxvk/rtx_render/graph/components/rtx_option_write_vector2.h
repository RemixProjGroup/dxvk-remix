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
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

#pragma once

#include "../rtx_graph_component_macros.h"
#include "rtx_option_write_utils.h"

namespace dxvk {
namespace components {

#define LIST_INPUTS(X) \
  X(RtComponentPropertyType::String, "", optionName, "Option Name", "The full name of the RTX option to write (e.g., 'rtx.someOption').") \
  X(RtComponentPropertyType::Float2, Vector2(0.0f), value, "Value", "The value to write. It is rounded per component for a Vector2i option, and clamped to the option's limits.") \
  X(RtComponentPropertyType::Bool, true, enabled, "Enabled", "If false, the component's value is removed and the option returns to what the other layers set.", property.optional = true) \
  X(RtComponentPropertyType::Float, 1.0f, strength, "Strength", "The blend strength of the value (0.0 = no effect, 1.0 = full effect). " \
      "Float and vector options blend with the layers below; Bool, Int and Vector2i options apply when it reaches 0.5. " \
      "If two components write the same option at the same priority, the higher strength wins.", \
      property.hardMin = 0.0f, property.hardMax = 1.0f, property.optional = true) \
  X(RtComponentPropertyType::Float, kDefaultDynamicRtxOptionLayerPriority, priority, "Priority", \
      "The priority of the option layer the value is written to. Numbers are rounded to the nearest positive integer. " \
      "Higher values are blended on top of lower values, including the layers of Rtx Option Layer Action components.", \
      property.hardMin = kMinDynamicRtxOptionLayerPriority, property.hardMax = kMaxDynamicRtxOptionLayerPriority, \
      property.softMin = kDefaultDynamicRtxOptionLayerPriority / 10, property.softMax = kDefaultDynamicRtxOptionLayerPriority * 2, \
      property.uiStep = kDefaultDynamicRtxOptionLayerPriority / 100, property.optional = true)

#define LIST_STATES(X) \
  X(RtComponentPropertyType::String, "", cachedOptionName, "", "The option name the option was looked up for.") \
  X(RtComponentPropertyType::Hash, 0x0, resolvedOption, "", "The option that was looked up, or 0 when the name was refused.") \
  X(RtComponentPropertyType::Bool, false, holdsLayer, "", "True while the component holds a reference to its option layer.") \
  X(RtComponentPropertyType::Float, 0.0f, heldPriority, "", "The priority the held option layer was acquired for.") \
  X(RtComponentPropertyType::Bool, false, hasWritten, "", "True while the layer holds the component's value.") \
  X(RtComponentPropertyType::Float4, Vector4(0.0f), lastValue, "", "The clamped value the component last wrote.") \
  X(RtComponentPropertyType::Float, 0.0f, lastStrength, "", "The strength the component last wrote its value with.") \
  X(RtComponentPropertyType::Bool, false, logged, "", "True once a refusal of the option name was logged.")

#define LIST_OUTPUTS(X) \
  X(RtComponentPropertyType::Bool, false, applied, "Applied", "True while the component's value is in its option layer. " \
      "False when writes are off (rtx.graph.enableOptionWrites), the component is disabled, the option was refused, " \
      "or a stronger component writes the same option at the same priority.")

// Declared manually for the cleanup callback.
class RtxOptionWriteVector2 : public RtRegisteredComponentBatch<RtxOptionWriteVector2> {
private:
  REMIX_COMPONENT_GENERATE_PROP_TYPES(LIST_INPUTS, LIST_STATES, LIST_OUTPUTS)
  REMIX_COMPONENT_BODY(
    /* the Component class name */ RtxOptionWriteVector2,
    /* the UI name */        "Rtx Option Write Vector2",
    /* the UI categories */  "Act",
    /* the doc string */     "Writes a Vector2 or Vector2i option while the graph runs.\n\n"
      "The value goes into an in-memory option layer for Remix Logic at the given priority. It is never saved, and it is "
      "removed when the component is disabled or the graph is destroyed. Vector2 options blend with the layers below by Strength. Vector2i options apply when Strength reaches 0.5.\n\n"
      "Writes happen only while rtx.graph.enableOptionWrites is on. Options a graph cannot write (user settings, "
      "options without a saved value, and options read only at start-up) are refused and logged once.",
    /* the version number */ 1,
    LIST_INPUTS, LIST_STATES, LIST_OUTPUTS,
    /* optional arguments: */
    spec.cleanup = cleanup;
  )
  void updateRange(const Rc<DxvkContext>& context, const size_t start, const size_t end) final;

  static void cleanup(RtComponentBatch& batch, const size_t index) {
    static_cast<RtxOptionWriteVector2&>(batch).cleanupInstance(index);
  }
  void cleanupInstance(const size_t index) {
    option_write::cleanup(writeState(index));
  }
  option_write::State writeState(const size_t index) {
    return { m_cachedOptionName[index], m_resolvedOption[index], m_holdsLayer[index], m_heldPriority[index],
             m_hasWritten[index], m_lastValue[index], m_lastStrength[index], m_logged[index] };
  }
};

#undef LIST_INPUTS
#undef LIST_STATES
#undef LIST_OUTPUTS

void RtxOptionWriteVector2::updateRange(const Rc<DxvkContext>& context, const size_t start, const size_t end) {
  for (size_t i = start; i < end; i++) {
    const option_write::Inputs inputs = { m_optionName[i], Vector4(m_value[i].x, m_value[i].y, 0.0f, 0.0f), m_enabled[i] != 0, m_strength[i], m_priority[i] };
    m_applied[i] = option_write::update("RtxOptionWriteVector2", option_write::SocketKind::Vector2, inputs, writeState(i));
  }
}

}  // namespace components
}  // namespace dxvk
