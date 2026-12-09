// Tests the game value text formats and the write-on-change logic of the GameValueWrite* components
// (graph/components/game_value_utils.h). Self-contained: it needs no runtime.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

#include "../../../src/dxvk/rtx_render/graph/components/game_value_utils.h"

namespace {

  int g_failures = 0;

  void expect(bool condition, const char* what) {
    if (!condition) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  using dxvk::fork_game_state::GameStateStore;
  namespace gv = dxvk::game_value;

  std::string get(const std::string& key) {
    std::string out;
    return GameStateStore::get().tryGet(key, out) ? out : std::string("<unset>");
  }

  struct Instance {
    std::string writtenKey;
    std::string writtenText;
    uint32_t isCurrent = 0;
    gv::WriteState state() { return { writtenKey, writtenText, isCurrent }; }
  };

  void testNumberFormat() {
    const float values[] = { 0.0f, -0.0f, 1.0f, 0.1f, 1.0f / 3.0f, 123456.789f, -1e-30f, 3.4028235e38f, 1.17549435e-38f };
    for (float v : values) {
      std::string text;
      float back = 12345.0f;
      expect(gv::formatNumber(v, text), "a finite number formats");
      expect(gv::parseNumber(text, back), "a formatted number parses");
      expect(std::memcmp(&v, &back, sizeof(float)) == 0, "a formatted number reads back to the same float");
    }
    std::string text = "unchanged";
    expect(!gv::formatNumber(std::numeric_limits<float>::infinity(), text), "infinity is not formatted");
    expect(!gv::formatNumber(std::numeric_limits<float>::quiet_NaN(), text), "NaN is not formatted");
    expect(text == "unchanged", "a refused number leaves the text alone");
  }

  void testParseRules() {
    float f = 7.0f;
    expect(gv::parseNumber("2.5  ", f) && f == 2.5f, "trailing white space is accepted");
    f = 7.0f;
    expect(!gv::parseNumber("2.5x", f) && f == 7.0f, "trailing text is refused");
    expect(!gv::parseNumber("", f), "empty text is not a number");
    expect(!gv::parseNumber("abc", f), "a word is not a number");
    expect(!gv::parseNumber("1e999", f), "an out-of-range number is refused");

    bool b = false;
    expect(gv::parseBool("TRUE", b) && b, "TRUE parses");
    expect(gv::parseBool("0", b) && !b, "0 parses");
    b = true;
    expect(!gv::parseBool("yes", b) && b, "yes is refused and leaves the value alone");
    expect(gv::parseBool(gv::formatBool(true), b) && b, "a formatted true reads back");
    expect(gv::parseBool(gv::formatBool(false), b) && !b, "a formatted false reads back");
  }

  void testWriteOnChange() {
    auto& store = GameStateStore::get();
    Instance a;
    expect(gv::write(store, "test.a", "1", true, true, a.state()), "the first write writes");
    expect(get("test.a") == "1", "the value is in the store");

    store.set("test.a", "plugin");
    expect(!gv::write(store, "test.a", "1", true, true, a.state()), "a steady input does not write");
    expect(get("test.a") == "plugin", "another writer's value survives a steady input");

    expect(gv::write(store, "test.a", "2", true, true, a.state()), "a changed input writes");
    expect(get("test.a") == "2", "the changed value is in the store");

    expect(!gv::write(store, "test.a", "3", false, true, a.state()), "a disabled instance does not write");
    expect(get("test.a") == "2", "disabling keeps the last value");
    expect(gv::write(store, "test.a", "2", true, true, a.state()), "re-enabling writes again");

    expect(!gv::write(store, "", "2", true, true, a.state()), "an empty key writes nothing");
  }

  void testKeyChangeAndCleanup() {
    auto& store = GameStateStore::get();
    Instance a;
    gv::write(store, "test.k1", "5", true, true, a.state());
    gv::write(store, "test.k2", "5", true, true, a.state());
    expect(get("test.k1") == "<unset>", "a key change clears the old key");
    expect(get("test.k2") == "5", "the new key holds the value");

    Instance b;
    gv::write(store, "test.k3", "5", true, false, b.state());
    gv::write(store, "test.k4", "5", true, false, b.state());
    expect(get("test.k3") == "5", "without clear on cleanup the old key stays");

    gv::cleanup(store, true, a.state());
    expect(get("test.k2") == "<unset>", "cleanup clears the instance's key");
    expect(a.writtenKey.empty() && !a.isCurrent, "cleanup resets the state");

    Instance c;
    gv::write(store, "test.k5", "5", true, true, c.state());
    store.set("test.k5", "plugin");
    gv::cleanup(store, true, c.state());
    expect(get("test.k5") == "plugin", "cleanup keeps a value another writer set since");

    Instance d;
    gv::write(store, "test.k6", "5", true, false, d.state());
    gv::cleanup(store, false, d.state());
    expect(get("test.k6") == "5", "without clear on cleanup the key stays after cleanup");

    Instance e;
    gv::cleanup(store, true, e.state());
    expect(true, "cleanup of an instance that never wrote is harmless");
  }

  void testStoreErase() {
    auto& store = GameStateStore::get();
    store.set("test.e", "x");
    expect(!store.eraseIfEqual("test.e", "y"), "eraseIfEqual refuses another value");
    expect(store.eraseIfEqual("test.e", "x"), "eraseIfEqual removes the expected value");
    expect(!store.eraseIfEqual("test.e", "x"), "eraseIfEqual of a missing key returns false");
    store.set("test.e", "x");
    store.erase("test.e");
    expect(get("test.e") == "<unset>", "erase removes the key");
  }

}  // namespace

int main() {
  testNumberFormat();
  testParseRules();
  testWriteOnChange();
  testKeyChangeAndCleanup();
  testStoreErase();
  if (g_failures) {
    std::printf("%d check(s) failed.\n", g_failures);
    return 1;
  }
  std::printf("All checks passed.\n");
  return 0;
}
