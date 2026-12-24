// The run-based surface tables (rtx_slot_ranges.h) against plain tables with one entry per slot: random sequences of
// layouts, with a simulated GPU buffer whose bytes are compared after every frame.

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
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

  // No placement may be nearer than the returned distance, with the arithmetic of the culling shader.
  void testPlacementDistance(std::mt19937& rng) {
    std::uniform_real_distribution<float> unit(-1.f, 1.f);
    for (uint32_t round = 0; round < 2000; ++round) {
      const float scale = std::pow(10.f, unit(rng) * 3.f + 2.f);
      float matrix[4][4] = {};
      for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 3; ++r) {
          matrix[c][r] = unit(rng) * (c == 3 ? 100.f * scale : 2.f);
        }
      }
      const float camera[3] = { unit(rng) * scale * 100.f, unit(rng) * scale * 100.f, unit(rng) * scale };
      PlacementBounds bounds;
      float nearest = FLT_MAX;
      for (uint32_t i = 0, n = 1 + rng() % 30; i < n; ++i) {
        const float p[3] = { unit(rng) * scale, unit(rng) * scale, unit(rng) * scale };
        bounds.add(p[0], p[1], p[2]);
        float distanceSq = 0.f;
        for (int r = 0; r < 3; ++r) {
          const float world = matrix[0][r] * p[0] + matrix[1][r] * p[1] + matrix[2][r] * p[2] + matrix[3][r];
          distanceSq += (world - camera[r]) * (world - camera[r]);
        }
        nearest = std::min(nearest, std::sqrt(distanceSq));
      }
      const float distance = minPlacementDistance(camera, matrix, bounds);
      require(distance <= nearest, "a placement is nearer than the distance");
    }

    float identity[4][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
    PlacementBounds bounds;
    bounds.add(100.f, 0.f, 0.f);
    bounds.add(200.f, 0.f, 0.f);
    require(std::abs(minPlacementDistance({ 0.f, 0.f, 0.f }, identity, bounds) - 100.f) < 0.01f, "distance along one axis");
    require(minPlacementDistance({ 150.f, 0.f, 0.f }, identity, bounds) == 0.f, "distance from inside");
    identity[0][0] = std::numeric_limits<float>::quiet_NaN();
    require(minPlacementDistance({ 0.f, 0.f, 0.f }, identity, bounds) == 0.f, "distance with an invalid transform");
  }

  void testSlotGrants(std::mt19937& rng) {
    for (uint32_t round = 0; round < 3000; ++round) {
      std::vector<SlotRequest> requests(rng() % 20);
      uint64_t total = 0;
      for (SlotRequest& request : requests) {
        request.count = rng() % 50;
        request.distance = float(rng() % 1000);
        request.hadSlots = rng() % 2 != 0;
        total += request.count;
      }
      const uint32_t budget = rng() % 600;
      grantSlots(requests, budget);
      uint64_t granted = 0;
      uint32_t cut = 0;
      for (const SlotRequest& request : requests) {
        granted += request.granted;
        require(request.granted <= request.count, "more slots than asked for");
        cut += request.granted != 0 && request.granted != request.count ? 1 : 0;
        for (const SlotRequest& other : requests) {
          // Nothing is dropped while something clearly farther away keeps its slots.
          require(!(request.count != 0 && request.granted == 0 && other.granted != 0 && budget != 0 && request.distance < other.distance * 0.9f),
                  "a nearer instancer is dropped");
        }
      }
      require(granted <= budget || granted == 0, "over the budget");
      require(total > budget || granted == total, "all fit, but some are dropped");
      require(cut <= 1, "more than one instancer is cut short");
    }

    std::vector<SlotRequest> single = { { 100, 5.f, false, 0 }, { 10, 50.f, true, 0 } };
    grantSlots(single, 60);
    require(single[0].granted == 60 && single[1].granted == 0, "the nearest instancer is cut short");

    // Two instancers at nearly the same distance: the one that has slots keeps them.
    std::vector<SlotRequest> pair = { { 100, 1000.f, false, 0 }, { 100, 1001.f, false, 0 } };
    for (uint32_t frame = 0; frame < 20; ++frame) {
      grantSlots(pair, 150);
      require(pair[0].granted == 100 && pair[1].granted == 0, "instancers take turns");
      for (SlotRequest& request : pair) {
        request.hadSlots = request.granted != 0;
      }
      pair[0].distance = 1000.f + float(frame % 2) * 20.f;
    }

    // Large counts do not wrap.
    std::vector<SlotRequest> many(3, SlotRequest { 0xC0000000u, 1.f, false, 0 });
    grantSlots(many, 1000);
    require(many[0].granted == 1000 && many[1].granted == 0 && many[2].granted == 0, "large counts");

    require(instancerSlotBudget(2097150, 0) == 2097150, "budget without ordinary surfaces");
    require(instancerSlotBudget(2097150, 1) == 2097150 - 16384 && instancerSlotBudget(2097150, 16384) == 2097150 - 16384, "budget in steps");
    require(instancerSlotBudget(2097150, 2097150) == 0 && instancerSlotBudget(2097150, UINT32_MAX) == 0, "no budget left");
  }

  void testFarInstancers(std::mt19937& rng) {
    std::uniform_real_distribution<float> unit(-1.f, 1.f);
    // A camera that wanders and jumps past a few instancers. The placements are tested as the culling shader does it.
    for (uint32_t round = 0; round < 200; ++round) {
      const float matrix[4][4] = { { 1.f + unit(rng), unit(rng), unit(rng), 0.f }, { unit(rng), 1.f + unit(rng), unit(rng), 0.f },
                                   { unit(rng), unit(rng), 1.f + unit(rng), 0.f }, { unit(rng) * 1e5f, unit(rng) * 1e5f, unit(rng) * 1e3f, 1.f } };
      std::vector<std::vector<float>> placements;
      PlacementBounds bounds;
      for (uint32_t i = 0, n = 1 + rng() % 50; i < n; ++i) {
        placements.push_back({ unit(rng) * 2000.f, unit(rng) * 2000.f, unit(rng) * 200.f });
        bounds.add(placements.back()[0], placements.back()[1], placements.back()[2]);
      }
      const float radius = 5000.f;
      float camera[3] = { matrix[3][0], matrix[3][1], matrix[3][2] };
      bool outOfRange = false;
      for (uint32_t frame = 0; frame < 100; ++frame) {
        const float step = rng() % 10 == 0 ? 20000.f : 500.f;
        for (int axis = 0; axis < 3; ++axis) {
          camera[axis] = rng() % 20 == 0 ? matrix[3][axis] : camera[axis] + unit(rng) * step;
        }
        const float distance = minPlacementDistance(camera, matrix, bounds);
        const bool was = outOfRange;
        outOfRange = isOutOfRange(distance, radius, was);
        require(outOfRange == was || (outOfRange ? distance > radius * 1.09f : distance < radius * 1.06f), "far instancer hysteresis");
        for (const std::vector<float>& p : placements) {
          float distanceSq = 0.f;
          for (int r = 0; r < 3; ++r) {
            const float delta = matrix[0][r] * p[0] + matrix[1][r] * p[1] + matrix[2][r] * p[2] + matrix[3][r] - camera[r];
            distanceSq += delta * delta;
          }
          require(!outOfRange || distanceSq > radius * radius, "a visible copy is left out");
        }
      }
    }
    require(!isOutOfRange(0.f, 0.f, false) && !isOutOfRange(1e30f, FLT_MAX, false), "radius limits");

    // At the boundary a small movement back and forth changes nothing.
    bool outOfRange = false;
    uint32_t changes = 0;
    for (uint32_t frame = 0; frame < 100; ++frame) {
      const bool was = outOfRange;
      outOfRange = isOutOfRange(5500.f + (frame % 2 ? 100.f : -100.f), 5000.f, was);
      changes += was != outOfRange ? 1 : 0;
    }
    require(changes == 1, "a far instancer flickers at the boundary");
  }

  void testPrefixSumLimit(std::mt19937& rng) {
    for (uint32_t round = 0; round < 2000; ++round) {
      const uint32_t limit = 1 + rng() % 400;
      SlotValueTable table(kFillValue);
      table.begin();
      std::vector<uint32_t> expected;
      uint64_t sum = 0;
      uint64_t running = 0;
      for (uint32_t r = 0, runs = 1 + rng() % 12; r < runs; ++r) {
        const SlotRun run { uint32_t(expected.size()), 1 + uint32_t(rng() % 40) };
        const uint32_t value = uint32_t(rng() % 4) * uint32_t(rng() % 9);
        sum = addPrefixSumRun(table, run, value, sum, limit);
        for (uint32_t i = 0; i < run.count; ++i) {
          expected.push_back(uint32_t(std::min<uint64_t>(running, limit)));
          running += value;
        }
      }
      require(sum == running, "prefix sum total");
      std::vector<uint32_t> buffer(expected.size(), 0xCDCDCDCDu);
      table.upload(uint32_t(expected.size()), [&](size_t offset, size_t size, const void* data) {
        std::memcpy(reinterpret_cast<unsigned char*>(buffer.data()) + offset, data, size);
      });
      require(buffer == expected, "prefix sum stops at its limit");
    }

    // A total beyond 32 bits.
    SlotValueTable table(kFillValue);
    require(addPrefixSumRun(table, { 0, 2000000 }, 32000, 0, 0x7FFFFFF) == 64000000000ull, "prefix sum beyond 32 bits");
  }

} // namespace

int main() {
  try {
    for (uint32_t seed = 1; seed <= 300; ++seed) {
      runSequence(seed, seed % 3 == 0);
      testSharedLists(seed);
    }
    testOwnerChange();
    std::mt19937 rng(7);
    testPlacementDistance(rng);
    testSlotGrants(rng);
    testFarInstancers(rng);
    testPrefixSumLimit(rng);
    testLargeInstancer();
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "All slot range tests passed." << std::endl;
  return 0;
}
