// The run-based surface tables (rtx_slot_ranges.h) against plain tables with one entry per slot: random sequences of
// layouts, with a simulated GPU buffer whose bytes are compared after every frame.

#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_slot_ranges.h"

using namespace dxvk::slot_ranges;

namespace {

  constexpr size_t kRecordSize = 16;
  constexpr uint32_t kFillValue = 0x1FFFFF;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  // An object of the simulated scene: an ordinary surface (copies == 1) or an instancer.
  struct Object {
    uint32_t id = 0;
    uint32_t copies = 1;
    uint32_t version = 0;
    uint32_t primitives = 0;
  };

  struct Scene {
    std::mt19937 rng;
    std::vector<Object> objects;
    uint32_t nextId = 1;

    explicit Scene(uint32_t seed) : rng(seed) { }

    uint32_t below(uint32_t n) { return uint32_t(rng() % n); }

    Object make() {
      Object o;
      o.id = nextId++;
      const uint32_t kind = below(4);
      o.copies = kind == 0 ? 1 + below(200) : kind == 1 ? 1 + below(6) : 1;
      o.primitives = below(5) * 7;
      return o;
    }

    void change() {
      switch (below(8)) {
      case 0: // nothing changes
      case 1:
        break;
      case 2:
        for (uint32_t i = 0, n = 1 + below(4); i < n; ++i) {
          objects.insert(objects.begin() + below(uint32_t(objects.size()) + 1), make());
        }
        break;
      case 3:
        for (uint32_t i = 0, n = 1 + below(4); i < n && !objects.empty(); ++i) {
          objects.erase(objects.begin() + below(uint32_t(objects.size())));
        }
        break;
      case 4:
        if (!objects.empty()) {
          objects[below(uint32_t(objects.size()))].version++;
        }
        break;
      case 5:
        if (!objects.empty()) {
          objects[below(uint32_t(objects.size()))].copies = 1 + below(100);
        }
        break;
      case 6:
        if (objects.size() > 1) {
          std::swap(objects[below(uint32_t(objects.size()))], objects[below(uint32_t(objects.size()))]);
        }
        break;
      case 7:
        std::shuffle(objects.begin(), objects.end(), rng);
        break;
      }
      if (below(60) == 0) {
        objects.clear();
      }
    }
  };

  void fillRecord(unsigned char* out, const Object& o) {
    uint32_t words[kRecordSize / 4] = { o.id, o.version, o.copies, 0x12345678 };
    std::memcpy(out, words, kRecordSize);
  }

  struct SimulatedBuffer {
    std::vector<unsigned char> bytes;
    size_t writes = 0;

    void write(size_t offset, size_t size, const void* data) {
      require(size != 0 && offset + size <= bytes.size(), "write outside the buffer");
      std::memcpy(bytes.data() + offset, data, size);
      ++writes;
    }
  };

  void runSequence(uint32_t seed, bool mirror) {
    Scene scene(seed);
    for (uint32_t i = 0, n = scene.below(20); i < n; ++i) {
      scene.objects.push_back(scene.make());
    }

    SlotRecordTable surfaces(kRecordSize, CopySlots::WrittenByGpu);
    SlotRecordTable materials(kRecordSize, CopySlots::RepeatTemplate);
    SlotValueTable prefix(kFillValue);
    SlotValueTable mapping(kFillValue);
    surfaces.setMirror(mirror);
    materials.setMirror(mirror);
    prefix.setMirror(mirror);
    mapping.setMirror(mirror);
    SimulatedBuffer surfaceBuffer, materialBuffer, prefixBuffer, mappingBuffer;
    SlotLayout layout;
    uint32_t hint = 0;

    for (uint32_t frame = 0; frame < 60; ++frame) {
      const std::vector<Object> before = scene.objects;
      const size_t capacityBefore = materialBuffer.bytes.size();
      scene.change();
      bool same = frame > 0 && before.size() == scene.objects.size();
      for (size_t i = 0; same && i < before.size(); ++i) {
        same = before[i].id == scene.objects[i].id && before[i].version == scene.objects[i].version &&
          before[i].copies == scene.objects[i].copies;
      }

      layout.clear();
      std::vector<uint32_t> ownerOf;
      for (size_t i = 0; i < scene.objects.size(); ++i) {
        require(layout.append(scene.objects[i].copies) == ownerOf.size(), "first slot");
        ownerOf.insert(ownerOf.end(), scene.objects[i].copies, uint32_t(i));
      }
      const uint32_t slotCount = layout.slotCount();
      require(slotCount == ownerOf.size(), "slot count");
      for (uint32_t i = 0; i < 50 && slotCount != 0; ++i) {
        const uint32_t slot = scene.below(slotCount);
        require(layout.findRun(slot, hint) == ownerOf[slot], "findRun");
      }
      require(layout.findRun(slotCount, hint) == kNoRun, "findRun past the end");

      // One slot after the table, as the material table has for the medium around the camera.
      const uint32_t tableSlots = slotCount + 1;

      const auto grow = [&](SimulatedBuffer& buffer, size_t size, auto& table) {
        if (buffer.bytes.size() < size) {
          buffer.bytes.assign(size + 640, 0xCC);
          table.forget();
        }
        buffer.writes = 0;
      };
      grow(surfaceBuffer, size_t(tableSlots) * kRecordSize, surfaces);
      grow(materialBuffer, size_t(tableSlots) * kRecordSize, materials);
      grow(prefixBuffer, size_t(slotCount + 1) * 4, prefix);
      grow(mappingBuffer, size_t(slotCount + 1) * 4, mapping);

      Object medium;
      medium.id = 0xFFFFFFFF;
      for (SlotRecordTable* table : { &surfaces, &materials }) {
        table->begin(layout.runs());
        table->appendSlot();
        for (size_t i = 0; i < scene.objects.size(); ++i) {
          fillRecord(table->record(i), scene.objects[i]);
        }
        fillRecord(table->record(scene.objects.size()), medium);
      }
      for (size_t i = 0; i <= scene.objects.size(); ++i) {
        surfaces.noteRecord(i);
      }
      surfaces.upload([&](size_t o, size_t s, const void* d) { surfaceBuffer.write(o, s, d); });
      materials.upload([&](size_t o, size_t s, const void* d) { materialBuffer.write(o, s, d); });

      // The prefix sum rises by the primitive count per slot. The mapping holds single entries, added in any order.
      std::vector<uint32_t> expectedPrefix, expectedMapping(slotCount + 1, kFillValue);
      uint32_t sum = 0;
      prefix.begin();
      for (size_t i = 0; i < scene.objects.size(); ++i) {
        const Object& o = scene.objects[i];
        prefix.add(layout.runs()[i].first, o.copies, sum, o.primitives);
        for (uint32_t c = 0; c < o.copies; ++c, sum += o.primitives) {
          expectedPrefix.push_back(sum);
        }
      }
      prefix.add(slotCount, 1, sum);
      expectedPrefix.push_back(sum);
      mapping.begin();
      for (size_t i = scene.objects.size(); i-- > 0;) {
        if (scene.objects[i].id % 3 != 0) {
          const uint32_t first = layout.runs()[i].first;
          mapping.add(first, 1, scene.objects[i].id);
          expectedMapping[first] = scene.objects[i].id;
        }
      }
      prefix.upload(slotCount + 1, [&](size_t o, size_t s, const void* d) { prefixBuffer.write(o, s, d); });
      mapping.upload(slotCount + 1, [&](size_t o, size_t s, const void* d) { mappingBuffer.write(o, s, d); });

      // Compare every slot with what a table per slot would hold.
      unsigned char expected[kRecordSize];
      for (uint32_t slot = 0; slot < tableSlots; ++slot) {
        const bool isMedium = slot == slotCount;
        const Object& o = isMedium ? medium : scene.objects[ownerOf[slot]];
        fillRecord(expected, o);
        const std::string where = " at slot " + std::to_string(slot) + ", frame " + std::to_string(frame) + ", seed " + std::to_string(seed);
        require(std::memcmp(expected, materialBuffer.bytes.data() + size_t(slot) * kRecordSize, kRecordSize) == 0, "material record" + where);
        if (isMedium || slot == layout.runs()[ownerOf[slot]].first) {
          require(std::memcmp(expected, surfaceBuffer.bytes.data() + size_t(slot) * kRecordSize, kRecordSize) == 0, "surface record" + where);
        }
      }
      require(std::memcmp(expectedPrefix.data(), prefixBuffer.bytes.data(), expectedPrefix.size() * 4) == 0, "prefix sum");
      require(std::memcmp(expectedMapping.data(), mappingBuffer.bytes.data(), expectedMapping.size() * 4) == 0, "mapping");
      require(prefix.uploadedEntries() == expectedPrefix, "uploadedEntries");
      require(surfaces.countMirrorMismatches() + materials.countMirrorMismatches() + prefix.countMirrorMismatches() +
                mapping.countMirrorMismatches() == 0, "mirror");

      if (same && materialBuffer.bytes.size() == capacityBefore) {
        require(surfaceBuffer.writes + materialBuffer.writes + prefixBuffer.writes + mappingBuffer.writes == 0,
                "an unchanged frame writes nothing");
      }

      // The culling pass writes the copies of every instancer.
      for (const SlotRun& run : layout.runs()) {
        for (uint32_t slot = run.first + 1; slot < run.end(); ++slot) {
          std::memset(surfaceBuffer.bytes.data() + size_t(slot) * kRecordSize, 0x77, kRecordSize);
        }
      }
    }
  }

  // A slot the GPU wrote must be written again when an ordinary surface with the bytes from before lands on it.
  void testOwnerChange() {
    SlotRecordTable table(kRecordSize, CopySlots::WrittenByGpu);
    const std::vector<SlotRun> ordinary = { { 0, 1 }, { 1, 1 }, { 2, 1 } };
    const std::vector<SlotRun> instancer = { { 0, 3 } };
    size_t written = 0;
    const auto frame = [&](const std::vector<SlotRun>& runs) {
      table.begin(runs);
      for (size_t r = 0; r < runs.size(); ++r) {
        std::memset(table.record(r), int(1 + r), kRecordSize);
        table.noteRecord(r);
      }
      written = table.upload([](size_t, size_t, const void*) { });
    };
    frame(ordinary);
    require(written == 3 * kRecordSize, "the first frame writes all");
    frame(ordinary);
    require(written == 0, "the second frame writes nothing");
    frame(instancer);
    require(written == 0, "the template has the same bytes as before");
    frame(instancer);
    require(written == 0, "still nothing");
    frame(ordinary);
    require(written == 2 * kRecordSize, "the two slots the GPU owned are written");
  }

  // Lists that are replaced by equal or different ones, resized, removed and moved.
  void testSharedLists(uint32_t seed) {
    using Lists = SharedListTable<uint64_t>;
    std::mt19937 rng(seed);
    std::vector<Lists::List> lists;
    Lists table;
    table.setMirror(true);
    SimulatedBuffer buffer;
    const auto make = [&]() {
      auto list = std::make_shared<std::vector<uint64_t>>(rng() % 40);
      std::generate(list->begin(), list->end(), [&]() { return rng() % 3; });
      return Lists::List(std::move(list));
    };
    for (uint32_t frame = 0; frame < 100; ++frame) {
      const uint32_t action = lists.empty() ? 0 : rng() % 5;
      const size_t at = lists.empty() ? 0 : rng() % lists.size();
      if (action == 0) {
        lists.insert(lists.begin() + at, make());
      } else if (action == 1) {
        lists.erase(lists.begin() + at);
      } else if (action == 2) {
        lists[at] = make();
      } else if (action == 3) {
        lists[at] = std::make_shared<const std::vector<uint64_t>>(*lists[at]);
      }
      std::vector<uint64_t> expected;
      table.begin();
      for (const Lists::List& list : lists) {
        require(table.add(list, uint32_t(list->size())) == expected.size(), "first element of a list");
        expected.insert(expected.end(), list->begin(), list->end());
      }
      require(table.size() == expected.size(), "size of all lists");
      const bool grown = buffer.bytes.size() < expected.size() * 8;
      if (grown) {
        buffer.bytes.assign(expected.size() * 8 + 256, 0xCC);
        table.forget();
      }
      const size_t written = table.upload([&](size_t o, size_t s, const void* d) { buffer.write(o, s, d); });
      require(expected.empty() || std::memcmp(buffer.bytes.data(), expected.data(), expected.size() * 8) == 0, "list elements");
      require(table.countMirrorMismatches() == 0, "list mirror");
      require(grown || action < 3 || written == 0, "equal lists are not written again");
    }
  }

  // The work of a frame without changes must not depend on the number of copies.
  void testLargeInstancer() {
    constexpr uint32_t kCopies = 2000000;
    SlotRecordTable table(64, CopySlots::RepeatTemplate);
    SlotValueTable values(0);
    size_t writes = 0, largest = 0;
    const auto count = [&](size_t, size_t size, const void*) {
      ++writes;
      largest = std::max(largest, size);
    };
    const auto frame = [&](int fill) {
      table.begin({ { 0, kCopies } });
      std::memset(table.record(0), fill, 64);
      values.begin();
      values.add(0, kCopies, 5, 3);
      return table.upload(count) + values.upload(kCopies, count);
    };
    require(frame(1) == size_t(kCopies) * 68, "all copies are written");
    require(largest <= kMaxWriteBytes, "writes are split");
    writes = 0;
    require(frame(1) == 0 && writes == 0, "nothing is written when nothing changed");
    require(frame(2) == size_t(kCopies) * 64, "a new template record reaches every copy");
  }

} // namespace

int main() {
  try {
    for (uint32_t seed = 1; seed <= 300; ++seed) {
      runSequence(seed, seed % 3 == 0);
      testSharedLists(seed);
    }
    testOwnerChange();
    testLargeInstancer();
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "All slot range tests passed." << std::endl;
  return 0;
}
