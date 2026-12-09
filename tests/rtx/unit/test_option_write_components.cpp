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

// Tests the logic of the RtxOptionWrite* components (graph/components/rtx_option_write_utils.h) and the type-erased
// layer write it uses (RtxOptionImpl::writeLayerValue / removeLayerValueIfEqual). Each component is a thin wrapper
// that passes its inputs and state to option_write::update and option_write::cleanup, so the tests drive those with
// the same state a component instance keeps.

#include "../../../src/dxvk/rtx_render/rtx_option.h"
#include "../../../src/dxvk/rtx_render/rtx_option_layer.h"
#include "../../../src/dxvk/rtx_render/rtx_option_manager.h"
#include "../../../src/dxvk/rtx_render/graph/components/rtx_option_write_utils.h"

#include "../../test_utils.h"

#include <cmath>
#include <iostream>
#include <sstream>
#include <string>

namespace dxvk {
  // Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_option_write_components.log");

namespace option_write_test {

  #define TEST_ASSERT(condition, message) \
    do { \
      if (!(condition)) { \
        std::ostringstream oss; \
        oss << "FAILED: " << __FUNCTION__ << " line " << __LINE__ << ": " << message; \
        throw DxvkError(oss.str()); \
      } \
    } while(0)

  #define TEST_ASSERT_FLOAT_EQ(a, b, message) TEST_ASSERT(std::abs((a) - (b)) < 1e-5f, message)

  class TestOptions {
  public:
    RTX_OPTION_ARGS("rtx.optionWriteTest", float, testFloat, 1.0f, "Float written by the tests.",
      args.minValue = 0.0f;
      args.maxValue = 10.0f);
    RTX_OPTION_ARGS("rtx.optionWriteTest", int32_t, testInt, 5, "Int written by the tests.",
      args.minValue = 0;
      args.maxValue = 100);
    RTX_OPTION("rtx.optionWriteTest", bool, testBool, false, "Bool written by the tests.");
    RTX_OPTION("rtx.optionWriteTest", Vector2i, testVector2i, Vector2i(1, 2), "Vector2i written by the tests.");
    RTX_OPTION("rtx.optionWriteTest", Vector3, testVector3, Vector3(1.0f, 2.0f, 3.0f), "Vector3 written by the tests.");
    RTX_OPTION("rtx.optionWriteTest", Vector4, testVector4, Vector4(1.0f, 2.0f, 3.0f, 4.0f), "Vector4 written by the tests.");
    RTX_OPTION("rtx.optionWriteTest", float, testFloatTwoWriters, 0.0f, "Float two nodes write.");
    RTX_OPTION("rtx.optionWriteTest", std::string, testString, "text", "String, a type no component writes.");
    RTX_OPTION_ARGS("rtx.optionWriteTest", int32_t, testNoSave, 1, "NoSave option, refused.",
      args.flags = RtxOptionFlags::NoSave);
    RTX_OPTION_ARGS("rtx.optionWriteTest", int32_t, testUserSetting, 1, "UserSetting option, refused.",
      args.flags = RtxOptionFlags::UserSetting);
  };

  // The state one component instance keeps, as the component's state properties hold it.
  struct Node {
    std::string cachedOptionName;
    uint64_t resolvedOption = 0;
    uint32_t holdsLayer = 0;
    float heldPriority = 0.0f;
    uint32_t hasWritten = 0;
    Vector4 lastValue = Vector4(0.0f);
    float lastStrength = 0.0f;
    uint32_t logged = 0;

    option_write::State state() {
      return { cachedOptionName, resolvedOption, holdsLayer, heldPriority, hasWritten, lastValue, lastStrength, logged };
    }

    bool update(option_write::SocketKind socket, const std::string& name, const Vector4& value, bool enabled = true,
                float strength = 1.0f, float priority = static_cast<float>(kDefaultDynamicRtxOptionLayerPriority)) {
      const option_write::Inputs inputs = { name, value, enabled, strength, priority };
      return option_write::update("Test", socket, inputs, state());
    }

    void cleanup() {
      option_write::cleanup(state());
    }
  };

  Vector4 x(float v) {
    return Vector4(v, 0.0f, 0.0f, 0.0f);
  }

  const RtxOptionLayer* logicLayer(uint32_t priority = kDefaultDynamicRtxOptionLayerPriority) {
    return RtxOptionManager::getLayer({ priority, option_write::kOptionWriteLayerName });
  }

  void apply() {
    RtxOptionManager::applyPendingValues(nullptr, false);
  }

  void setWritesEnabled(bool enabled) {
    GraphManager::enableOptionWritesObject().setDeferred(enabled);
    apply();
  }

  void test_writesOffWritesNothing() {
    setWritesEnabled(false);
    Node node;
    TEST_ASSERT(!node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(3.0f)),
                "nothing is applied while rtx.graph.enableOptionWrites is off");
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 1.0f, "the option keeps its default");
    TEST_ASSERT(logicLayer() == nullptr, "no layer is created while writes are off");
    node.cleanup();
    setWritesEnabled(true);
  }

  void test_valueLandsInLogicLayerOnly() {
    Node node;
    TEST_ASSERT(node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(3.0f)), "the write is applied");
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 3.0f, "the option resolves to the written value");
    const RtxOptionLayer* layer = logicLayer();
    TEST_ASSERT(layer != nullptr, "the logic layer exists");
    TEST_ASSERT(TestOptions::testFloatObject().hasValueInLayer(layer), "the value is in the logic layer");
    TEST_ASSERT(!TestOptions::testFloatObject().hasValueInLayer(RtxOptionLayer::getUserLayer()), "nothing is in the user layer");
    TEST_ASSERT(!TestOptions::testFloatObject().hasValueInLayer(RtxOptionLayer::getRtxConfLayer()), "nothing is in the rtx.conf layer");
    TEST_ASSERT(!TestOptions::testFloatObject().hasValueInLayer(RtxOptionLayer::getDerivedLayer()), "nothing is in the derived layer");
    node.cleanup();
    apply();
  }

  void test_disableAndCleanupRemove() {
    Node node;
    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(4.0f));
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 4.0f, "the value is applied");

    TEST_ASSERT(!node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(4.0f), false),
                "a disabled node applies nothing");
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 1.0f, "disabling removes the value");
    TEST_ASSERT(!TestOptions::testFloatObject().hasValueInLayer(logicLayer()), "the layer holds no value");

    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(4.0f));
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 4.0f, "re-enabling writes again");

    setWritesEnabled(false);
    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(4.0f));
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 1.0f, "turning writes off removes the value");
    setWritesEnabled(true);

    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(4.0f));
    apply();
    node.cleanup();
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 1.0f, "cleanup removes the value");
    TEST_ASSERT(logicLayer() == nullptr, "cleanup releases the last reference to the layer");
  }

  void test_clamping() {
    Node node;
    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(50.0f));
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 10.0f, "the value is clamped to the option's maximum");
    TEST_ASSERT_FLOAT_EQ(node.lastValue.x, 10.0f, "the node remembers the clamped value");
    node.cleanup();

    Node intNode;
    intNode.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testInt", x(-7.6f));
    apply();
    TEST_ASSERT(TestOptions::testInt() == 0, "an int is clamped to the option's minimum");
    intNode.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testInt", x(41.6f));
    apply();
    TEST_ASSERT(TestOptions::testInt() == 42, "an int is rounded to the nearest integer");
    intNode.cleanup();

    Node vecNode;
    vecNode.update(option_write::SocketKind::Vector2, "rtx.optionWriteTest.testVector2i", Vector4(3.4f, -2.5f, 0.0f, 0.0f));
    apply();
    TEST_ASSERT(TestOptions::testVector2i().x == 3 && TestOptions::testVector2i().y == -3,
                "a Vector2i is rounded per component");
    vecNode.cleanup();
    apply();
  }

  void test_typesAndSockets() {
    Node boolNode;
    TEST_ASSERT(boolNode.update(option_write::SocketKind::Bool, "rtx.optionWriteTest.testBool", x(1.0f)), "a bool is written");
    Node v3Node;
    TEST_ASSERT(v3Node.update(option_write::SocketKind::Vector3, "rtx.optionWriteTest.testVector3", Vector4(4.0f, 5.0f, 6.0f, 0.0f)),
                "a Vector3 is written");
    Node v4Node;
    TEST_ASSERT(v4Node.update(option_write::SocketKind::Vector4, "rtx.optionWriteTest.testVector4", Vector4(5.0f, 6.0f, 7.0f, 8.0f)),
                "a Vector4 is written");
    apply();
    TEST_ASSERT(TestOptions::testBool(), "the bool applies");
    TEST_ASSERT_FLOAT_EQ(TestOptions::testVector3().z, 6.0f, "the Vector3 applies");
    TEST_ASSERT_FLOAT_EQ(TestOptions::testVector4().w, 8.0f, "the Vector4 applies");
    boolNode.cleanup();
    v3Node.cleanup();
    v4Node.cleanup();
    apply();
    TEST_ASSERT(!TestOptions::testBool(), "the bool returns to its default");
    TEST_ASSERT_FLOAT_EQ(TestOptions::testVector4().w, 4.0f, "the Vector4 returns to its default");
  }

  void test_refusedOptions() {
    struct Case { option_write::SocketKind socket; const char* name; const char* why; };
    const Case cases[] = {
      { option_write::SocketKind::Number, "rtx.optionWriteTest.testNoSave", "a NoSave option is refused" },
      { option_write::SocketKind::Number, "rtx.optionWriteTest.testUserSetting", "a user setting is refused" },
      { option_write::SocketKind::Bool, "rtx.graph.enable", "an option on the deny list is refused" },
      { option_write::SocketKind::Bool, "rtx.graph.enableOptionWrites", "the gate itself is refused" },
      { option_write::SocketKind::Number, "rtx.optionWriteTest.testString", "a string option is refused" },
      { option_write::SocketKind::Bool, "rtx.optionWriteTest.testFloat", "a socket of the wrong type is refused" },
      { option_write::SocketKind::Number, "rtx.optionWriteTest.noSuchOption", "an unknown option is refused" },
      { option_write::SocketKind::Number, "", "an empty name writes nothing" },
    };
    for (const Case& c : cases) {
      Node node;
      TEST_ASSERT(!node.update(c.socket, c.name, x(1.0f)), c.why);
      TEST_ASSERT(node.resolvedOption == 0 && !node.hasWritten, c.why);
      node.cleanup();
    }
    apply();
    TEST_ASSERT(TestOptions::testNoSave() == 1 && TestOptions::testUserSetting() == 1, "refused options keep their values");
    TEST_ASSERT(GraphManager::enable(), "rtx.graph.enable keeps its value");
  }

  void test_steadyInputsDirtyNothing() {
    Node node;
    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(2.0f), true, 0.75f);
    apply();
    TEST_ASSERT(!TestOptions::testFloatObject().isDirty(), "the option is clean after the write resolved");
    for (int frame = 0; frame < 3; frame++) {
      TEST_ASSERT(node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(2.0f), true, 0.75f),
                  "a steady node stays applied");
      TEST_ASSERT(!TestOptions::testFloatObject().isDirty(), "a steady node does not dirty the option");
    }
    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(2.0f), true, 0.5f);
    TEST_ASSERT(TestOptions::testFloatObject().isDirty(), "a changed strength dirties the option");
    node.cleanup();
    apply();
  }

  void test_strengthBlends() {
    Node node;
    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(3.0f), true, 0.5f);
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 2.0f, "a float blends with the layers below by strength");
    node.cleanup();

    Node intNode;
    intNode.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testInt", x(9.0f), true, 0.4f);
    apply();
    TEST_ASSERT(TestOptions::testInt() == 5, "an int below the 0.5 step threshold does not apply");
    intNode.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testInt", x(9.0f), true, 0.6f);
    apply();
    TEST_ASSERT(TestOptions::testInt() == 9, "an int at or above the step threshold applies");
    intNode.cleanup();
    apply();
  }

  void test_twoWriters() {
    const std::string name = "rtx.optionWriteTest.testFloatTwoWriters";
    Node strong;
    Node weak;
    TEST_ASSERT(weak.update(option_write::SocketKind::Number, name, x(3.0f), true, 0.5f), "the first writer applies");
    TEST_ASSERT(strong.update(option_write::SocketKind::Number, name, x(8.0f), true, 1.0f), "a stronger writer takes over");
    TEST_ASSERT(!weak.update(option_write::SocketKind::Number, name, x(3.0f), true, 0.5f), "the weaker writer is blocked");
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloatTwoWriters(), 8.0f, "the stronger value wins");

    // The order of the frame does not matter.
    TEST_ASSERT(!weak.update(option_write::SocketKind::Number, name, x(3.0f), true, 0.5f), "the weaker writer stays blocked");
    TEST_ASSERT(strong.update(option_write::SocketKind::Number, name, x(8.0f), true, 1.0f), "the stronger writer stays applied");
    TEST_ASSERT(!TestOptions::testFloatTwoWritersObject().isDirty(), "neither writer dirties the option while steady");

    // A tie keeps the first writer.
    Node tie;
    TEST_ASSERT(!tie.update(option_write::SocketKind::Number, name, x(6.0f), true, 1.0f), "a writer of equal strength is blocked");
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloatTwoWriters(), 8.0f, "a tie keeps the first writer's value");

    // When the winner stops, the other writers take over on their next frame.
    strong.update(option_write::SocketKind::Number, name, x(8.0f), false, 1.0f);
    TEST_ASSERT(tie.update(option_write::SocketKind::Number, name, x(6.0f), true, 1.0f), "the next writer takes over");
    TEST_ASSERT(!weak.update(option_write::SocketKind::Number, name, x(3.0f), true, 0.5f), "the weaker writer stays blocked");
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloatTwoWriters(), 6.0f, "the remaining stronger value applies");

    // A node fading its own value out keeps writing it, below the strength it wrote before.
    TEST_ASSERT(tie.update(option_write::SocketKind::Number, name, x(6.0f), true, 0.8f), "a node can lower its own strength");
    TEST_ASSERT(tie.update(option_write::SocketKind::Number, name, x(6.0f), true, 0.6f), "and lower it again");
    TEST_ASSERT(!weak.update(option_write::SocketKind::Number, name, x(3.0f), true, 0.5f), "the weaker writer stays blocked");
    apply();
    TEST_ASSERT(tie.update(option_write::SocketKind::Number, name, x(6.0f), true, 0.6f), "the fading node stays applied");
    TEST_ASSERT(!TestOptions::testFloatTwoWritersObject().isDirty(), "a steady fading node dirties nothing");

    // Cleaning up a blocked writer leaves the winner's value alone.
    weak.cleanup();
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloatTwoWriters(), 6.0f * 0.6f, "a blocked writer's cleanup removes nothing");

    tie.cleanup();
    strong.cleanup();
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloatTwoWriters(), 0.0f, "the option returns to its default");
    TEST_ASSERT(logicLayer() == nullptr, "the layer is released");

    // Two writers of the same value with different strengths: the stronger one holds it, and neither takes it back
    // every frame.
    Node low;
    Node high;
    TEST_ASSERT(low.update(option_write::SocketKind::Number, name, x(4.0f), true, 0.3f), "the first writer applies");
    TEST_ASSERT(high.update(option_write::SocketKind::Number, name, x(4.0f), true, 0.9f), "a stronger writer of the same value takes over");
    apply();
    for (int frame = 0; frame < 3; frame++) {
      TEST_ASSERT(!low.update(option_write::SocketKind::Number, name, x(4.0f), true, 0.3f), "the weaker writer does not take its value back");
      TEST_ASSERT(high.update(option_write::SocketKind::Number, name, x(4.0f), true, 0.9f), "the stronger writer stays applied");
      TEST_ASSERT(!TestOptions::testFloatTwoWritersObject().isDirty(), "two writers of one value do not dirty the option every frame");
    }
    low.cleanup();
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloatTwoWriters(), 4.0f * 0.9f, "the blocked writer's cleanup keeps the stronger value");
    high.cleanup();
    apply();
  }

  void test_priorityAndNameChanges() {
    Node node;
    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(3.0f), true, 1.0f, 20000.0f);
    apply();
    TEST_ASSERT(logicLayer(20000) != nullptr, "the node holds the layer of its priority");
    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testFloat", x(3.0f), true, 1.0f, 30000.0f);
    apply();
    TEST_ASSERT(logicLayer(20000) == nullptr, "a priority change releases the old layer");
    TEST_ASSERT(TestOptions::testFloatObject().hasValueInLayer(logicLayer(30000)), "the value moves to the new layer");
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 3.0f, "the value still applies");

    node.update(option_write::SocketKind::Number, "rtx.optionWriteTest.testInt", x(7.0f), true, 1.0f, 30000.0f);
    apply();
    TEST_ASSERT_FLOAT_EQ(TestOptions::testFloat(), 1.0f, "a name change removes the old option's value");
    TEST_ASSERT(TestOptions::testInt() == 7, "the new option is written");
    node.cleanup();
    apply();
    TEST_ASSERT(logicLayer(30000) == nullptr, "cleanup releases the layer");
  }

  void runAllTests() {
    RtxOptionLayer::initializeSystemLayers();
    RtxOptionImpl::setInitialized(true);
    RtxOptionManager::markOptionsWithCallbacksDirty();
    RtxOptionManager::applyPendingValues(nullptr, true);

    test_writesOffWritesNothing();
    test_valueLandsInLogicLayerOnly();
    test_disableAndCleanupRemove();
    test_clamping();
    test_typesAndSockets();
    test_refusedOptions();
    test_steadyInputsDirtyNothing();
    test_strengthBlends();
    test_twoWriters();
    test_priorityAndNameChanges();
    std::cout << "All option write component tests passed." << std::endl;
  }

}  // namespace option_write_test
}  // namespace dxvk

int main() {
  try {
    dxvk::option_write_test::runAllTests();
  } catch (const dxvk::DxvkError& error) {
    std::cerr << "TEST FAILED: " << error.message() << std::endl;
    return -1;
  } catch (const std::exception& e) {
    std::cerr << "TEST FAILED with exception: " << e.what() << std::endl;
    return -1;
  }
  return 0;
}
