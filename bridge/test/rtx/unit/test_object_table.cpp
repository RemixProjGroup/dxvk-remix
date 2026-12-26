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

#include <iostream>
#include <random>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include "util_objecttable.h"

namespace {
  using bridge_util::ObjectTable;

  void check(const bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  void testReplacedAndRemoved() {
    ObjectTable<int, 4> table;
    int first = 0, second = 0, third = 0;
    check(table.empty() && table.find(0) == nullptr && table.find(5) == nullptr, "An empty table found an object.");
    table[5] = &first;
    check(table.find(5) == &first && table.find(5) == &first, "A new object was not found.");
    check(table.find(1) == nullptr && table.find(9) == nullptr, "A handle found the object of another one in its slot.");
    table[5] = &second;
    check(table.find(5) == &second, "A replaced object was still found.");
    table[9] = &third;
    check(table.find(9) == &third && table.find(5) == &second && table.find(9) == &third, "Two handles of one slot were mixed up.");
    table.erase(5);
    check(table.find(5) == nullptr && table.find(9) == &third, "Removing one handle of a slot went wrong.");
    table.erase(9);
    check(table.find(9) == nullptr && table.empty(), "A removed object was still found.");
    table[0] = &first;
    table[4] = nullptr;
    check(table.find(0) == &first && table.find(4) == nullptr && table.size() == 2, "The handle 0 or a null object went wrong.");
    table[4] = &second;
    check(table.find(4) == &second, "An object set after a null one was not found.");
  }

  void testAgainstMap() {
    ObjectTable<int, 64> table;
    std::unordered_map<uint32_t, int*> expected;
    std::vector<int> objects(512);
    std::mt19937 random(7);
    for (uint32_t step = 0; step < 200000; ++step) {
      const uint32_t handle = random() % 512;
      const uint32_t action = random() % 8;
      if (action == 0) {
        int* const pObject = &objects[random() % objects.size()];
        table[handle] = pObject;
        expected[handle] = pObject;
      } else if (action == 1) {
        table.erase(handle);
        expected.erase(handle);
      }
      const auto it = expected.find(handle);
      check(table.find(handle) == (it != expected.end() ? it->second : nullptr), "The table differs from a plain map.");
    }
    size_t count = 0;
    for (const auto& [handle, pObject] : table) {
      check(expected.at(handle) == pObject, "Listing the table found another object.");
      ++count;
    }
    check(count == expected.size() && table.size() == count, "Listing the table missed an object.");
  }
}

int main() {
  try {
    testReplacedAndRemoved();
    testAgainstMap();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Object table tests passed." << std::endl;
  return 0;
}
