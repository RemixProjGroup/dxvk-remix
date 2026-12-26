// Which captures keep their vertices although registers changed (d3d9_capture_reuse.h), for
// rtx.worldSpaceCapture.reuseUnmovedCaptures and logRecaptureRegisters.

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "../../../src/d3d9/d3d9_capture_inputs.h"
#include "../../../src/d3d9/d3d9_capture_reuse.h"

namespace {
  using namespace dxvk::capture_reuse;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  Snapshot snapshot(uint64_t rest, std::vector<Register> registers) {
    Snapshot s;
    s.rest = rest;
    s.registers = std::move(registers);
    return s;
  }

  Facts reusable() {
    Facts f;
    f.slotKnown = true;
    f.previous = true;
    f.changedRegisters = 2;
    f.programRuns = true;
    f.outputsEqual = true;
    return f;
  }

  void testDifferingRegisters() {
    const Snapshot a = snapshot(1, { { 1, 2, 3, 4 }, { 0, 0, 0, 1 }, { 5, 5, 5, 5 } });
    Snapshot b = a;
    require(differingRegisters(a, b).empty(), "Equal snapshots differ in no register.");
    b.registers[2][3] = 6.f;
    const auto d = differingRegisters(a, b);
    require(d.size() == 1 && d[0] == 2, "Only the register with a changed component differs.");
    b.registers.push_back({ 0, 0, 0, 0 });
    require(differingRegisters(a, b).size() == 1, "A zero register past the shorter snapshot counts as unchanged.");
    b.registers.back()[0] = 1.f;
    require(differingRegisters(a, b).size() == 2, "A non-zero register past the shorter snapshot counts as changed.");
    Snapshot c = a;
    c.registers[0][0] = -0.f;
    Snapshot z = a;
    z.registers[0][0] = 0.f;
    require(differingRegisters(c, z).size() == 1, "Registers are compared bit for bit, as the hash compares them.");
  }

  void testNearestSnapshot() {
    // Two copies of a mesh in other places, and one with other vertices.
    const std::vector<Snapshot> previous = {
      snapshot(7, { { 10, 0, 0, 1 }, { 1, 1, 1, 1 } }),
      snapshot(7, { { 20, 0, 0, 1 }, { 1, 1, 1, 1 } }),
      snapshot(8, { { 20, 0, 0, 1 }, { 2, 2, 2, 2 } }),
    };
    std::vector<uint32_t> diff;
    const Snapshot moved = snapshot(7, { { 20, 0, 0, 1 }, { 3, 3, 3, 3 } });
    require(nearestSnapshot(previous, moved, diff) == 1 && diff.size() == 1 && diff[0] == 1,
            "The copy with the same placement register is the nearest, and only the camera register differs.");
    require(nearestSnapshot(previous, previous[1], diff) == 1 && diff.empty(), "An equal copy is found without differing registers.");
    const Snapshot shorter = snapshot(7, { { 20, 0, 0, 1 } });
    require(nearestSnapshot({ snapshot(7, { { 20, 0, 0, 1 }, { 0, 0, 0, 0 } }) }, shorter, diff) == 0 && diff.empty(),
            "Zero registers past the shorter snapshot count as equal.");
    const Snapshot other = snapshot(9, { { 20, 0, 0, 1 }, { 1, 1, 1, 1 } });
    diff.clear();
    require(nearestSnapshot(previous, other, diff) == -1, "A snapshot with other inputs has no nearest one.");
  }

  void testDecide() {
    require(decide(reusable()) == Reason::Reused, "Changed registers that move no output keep the capture.");
    Facts f = reusable();
    f.slotKnown = false;
    require(decide(f) == Reason::NoPrevious, "A new slot is captured.");
    f = reusable();
    f.previous = false;
    require(decide(f) == Reason::OtherInputs, "Other vertices, indices or placement are captured.");
    f = reusable();
    f.changedRegisters = kMaxChangedRegisters + 1;
    require(decide(f) == Reason::TooManyRegisters, "A draw with most of its registers changed is captured.");
    f = reusable();
    f.changesWorldValue = true;
    require(decide(f) == Reason::WorldValues, "A changed world-value register is captured.");
    f = reusable();
    f.programRuns = false;
    require(decide(f) == Reason::NoProgram, "A shader that cannot run on the processor is captured.");
    f = reusable();
    f.outputsEqual = false;
    require(decide(f) == Reason::OutputsMoved, "A changed register that moves an output is captured.");
    f = reusable();
    f.selfCheckDue = true;
    require(decide(f) == Reason::SelfCheck, "A draw due for the check is captured again.");
    f = reusable();
    f.changesIndexedRegister = true;
    require(decide(f) == Reason::Indexed, "A changed register a per-vertex index can reach is captured, whatever the samples show.");
    f.shaderFailedCheck = true;
    require(decide(f) == Reason::FailedCheck, "A shader whose check failed is captured from then on.");
    f = reusable();
    f.untested = true;
    require(decide(f) == Reason::Untested, "A mesh not yet tested on all its vertices is captured.");
    require(!deferrable(Reason::Untested), "A mesh not yet tested on all its vertices is never kept for a frame.");
    f.outputsEqual = false;
    require(decide(f) == Reason::OutputsMoved, "Samples that moved decide before the pending full test.");

    // A bone palette read as c[a0 + 32]: c44 is in its reach, and so is c20 when a0 is -12.
    require(reachesIndexed({ 20, 44 }, 32) && reachesIndexed({ 18, 20 }, 32), "The reach of a relative read was misjudged.");
    require(!reachesIndexed({}, 32), "No changed register reached a relative read.");
    require(!reachesIndexed({ 0, 255 }, UINT32_MAX), "A shader without relative reads reached a register.");
  }

  void testMovement() {
    using Step = MovementPace::Step;
    Facts f;
    f.slotKnown = f.previous = f.changesIndexedRegister = f.movedLittle = true;
    f.changedRegisters = 24;
    require(decide(f) == Reason::MovedLittle && keepsVertices(Reason::MovedLittle), "A draw that moved too little to see is not kept.");
    f.changesWorldValue = true;
    require(decide(f) == Reason::WorldValues, "A draw with a new place is kept.");
    f.changesWorldValue = false;
    f.movedLittle = false;
    require(decide(f) == Reason::Indexed && !keepsVertices(Reason::Indexed), "A draw that moved is kept.");
    // Grass reads its wind by name, not through an index.
    f.changesIndexedRegister = false;
    f.programRuns = true;
    require(decide(f) == Reason::OutputsMoved, "A draw whose outputs moved is kept.");
    f.movedLittle = true;
    require(decide(f) == Reason::MovedLittle, "A draw whose outputs moved too little to see is not kept.");

    const std::array<float, 3> eye = { 1.f, 2.f, 3.f };
    MovementPace pace;
    require(!pace.tested(), "A new draw counts as tested.");
    require(pace.next(0.001f, eye, 1000.f) == Step::Test, "A draw is kept before its first test.");
    // 0.1 of 0.5 pixels at a difference of 0.01: the next test comes at 0.025.
    require(pace.take(0.01f, 0.1f, 0.5f, eye, 1000.f, 20.f), "A movement below the limit is captured again.");
    require(pace.tested(), "A tested draw does not count as one.");
    require(pace.next(0.024f, eye, 1000.f) == Step::Keep && pace.next(0.026f, eye, 1000.f) == Step::Test, "The next test does not follow the movement.");
    require(pace.next(0.01f, { 1.f, 2.f, 6.f }, 1000.f) == Step::Test, "A camera that came closer does not test again.");
    require(pace.next(0.01f, { 1.f, 2.f, 4.f }, 1000.f) == Step::Keep, "A camera that hardly moved tests again.");
    require(pace.next(0.01f, eye, 1200.f) == Step::Test, "A zoom does not test again.");
    // Near the limit the next test still waits for a quarter more.
    require(pace.take(0.01f, 0.39f, 0.5f, eye, 1000.f, 20.f) && pace.next(0.0124f, eye, 1000.f) == Step::Keep &&
            pace.next(0.0126f, eye, 1000.f) == Step::Test, "A movement near the limit is tested in every frame.");
    // No movement at all still tests again at four times the difference.
    require(pace.take(0.01f, 0.f, 0.5f, eye, 1000.f, 20.f) && pace.next(0.039f, eye, 1000.f) == Step::Keep &&
            pace.next(0.041f, eye, 1000.f) == Step::Test, "A test without movement is trusted for too long.");
    // Too much movement: the draw is captured again, and the next capture is tested sooner.
    require(!pace.take(0.04f, 0.8f, 0.5f, eye, 1000.f, 20.f), "A movement above the limit is kept.");
    require(pace.next(0.012f, eye, 1000.f) == Step::Keep && pace.next(0.013f, eye, 1000.f) == Step::Test, "The pace did not follow a stronger wind.");
    // What moves in every frame is tested less and less often.
    require(!pace.take(0.04f, 9.f, 0.5f, eye, 1000.f, 20.f), "A movement above the limit is kept.");
    require(pace.next(9.f, eye, 1000.f) == Step::Capture && pace.next(9.f, eye, 1000.f) == Step::Capture &&
            pace.next(9.f, eye, 1000.f) == Step::Test, "A second failure does not pause the tests for two frames.");
    for (uint32_t i = 0; i < 20; ++i) {
      pace.take(0.04f, 9.f, 0.5f, eye, 1000.f, 20.f);
    }
    require(pace.pause == 64, "The pause of the tests has no end.");
    MovementPace broken;
    require(!broken.take(0.01f, std::numeric_limits<float>::quiet_NaN(), 0.5f, eye, 1000.f, 20.f) && broken.safe == 0.f,
            "A movement that is not a number is kept.");
    require(!broken.take(0.01f, std::numeric_limits<float>::infinity(), 0.5f, eye, 1000.f, 20.f) && broken.safe == 0.f,
            "An endless movement is kept.");

    FullTestBudget budget;
    require(budget.take(900, 1024) && !budget.take(200, 1024) && budget.take(100, 1024), "The first tests of new meshes are not spread over frames.");

    // Two groups of vertices that take other registers: both are tested, on the vertices that move most.
    std::vector<uint32_t> vertices;
    using Registers = std::array<uint64_t, 4>;
    std::vector<Registers> groups;
    for (uint32_t i = 0; i < 1000; ++i) {
      vertices.push_back(i);
      groups.push_back(i < 900 ? Registers { 11 } : Registers { 0, 22 });
    }
    MovementSamples samples;
    samples.spread(vertices, groups);
    require(samples.candidates.size() == 128 && samples.partCount == 8 && samples.samples.empty(), "The candidates were not spread over the groups.");
    std::vector<float> movements;
    for (const uint32_t vertex : samples.candidates) {
      movements.push_back(vertex == 899 ? 5.f : vertex == 999 ? 7.f : 1.f);
    }
    samples.choose(movements);
    require(samples.samples.size() == 8, "Not every part of the mesh is tested.");
    require(std::count(samples.samples.begin(), samples.samples.end(), 899u) == 1 && std::count(samples.samples.begin(), samples.samples.end(), 999u) == 1,
            "The vertices that move most are not tested.");
    samples.spread({ 4 }, { Registers { 1 } });
    require(samples.candidates == std::vector<uint32_t>({ 4 }) && samples.partCount == 1, "A mesh of one vertex was not taken.");
    // A person: 12 bones of three registers each, and every vertex takes two of them. The 66 pairs are more than the
    // groups that fit, so each bone gets its own vertices.
    std::vector<uint32_t> bonesOf[12];
    for (uint32_t i = 0; i < 1000; ++i) {
      const uint32_t a = i % 12;
      const uint32_t b = (a + 1 + (i / 12) % 11) % 12;
      groups[i] = Registers { (uint64_t(7) << (3 * a)) | (uint64_t(7) << (3 * b)) };
      bonesOf[a].push_back(i);
      bonesOf[b].push_back(i);
    }
    samples.spread(vertices, groups);
    require(samples.partCount == 12 && samples.candidates.size() == 120, "A mesh with many bones is not tested on each of them.");
    for (size_t i = 0; i < samples.candidates.size(); ++i) {
      const auto& bone = bonesOf[samples.parts[i]];
      require(std::find(bone.begin(), bone.end(), samples.candidates[i]) != bone.end(), "A bone is tested on a vertex that does not follow it.");
    }
    // A batch of plants, each with a register of its own: too many to test, and a sample would miss the nearest plant.
    for (uint32_t i = 0; i < 1000; ++i) {
      const uint32_t plant = i / 5;
      groups[i] = {};
      groups[i][plant / 64] = uint64_t(1) << (plant % 64);
    }
    samples.spread(vertices, groups);
    require(samples.candidates.empty() && samples.partCount == 0, "A batch with too many plants to test them all is tested.");
  }

  void testDrawnVertices() {
    // A batch of three quads from vertex 100 on, of which the draw takes the first and the last.
    const uint16_t indices[] = { 108, 109, 110, 100, 101, 102, 102, 101, 103, 110, 109, 111 };
    std::vector<uint32_t> vertices = { 7 };
    require(drawnVertices(indices, 12, 100, 12, vertices) && vertices == std::vector<uint32_t>({ 0, 1, 2, 3, 8, 9, 10, 11 }),
            "The vertices a part of a batch draws were not found.");
    require(drawnVertices(indices, 3, 100, 200, vertices) && vertices == std::vector<uint32_t>({ 8, 9, 10 }), "Vertices were kept from an earlier draw.");
    require(!drawnVertices(indices, 12, 100, 11, vertices), "An index past the draw's range was taken.");
    require(!drawnVertices(indices, 12, 101, 12, vertices), "An index before the draw's range was taken.");
    const uint32_t wide[] = { 70000, 70065, 70001 };
    require(drawnVertices(wide, 3, 70000, 66, vertices) && vertices == std::vector<uint32_t>({ 0, 1, 65 }), "Wide indices were misread.");
    require(drawnVertices(wide, 0, 0, 0, vertices) && vertices.empty(), "A draw without indices named a vertex.");
  }

  void testLastValue() {
    const Register current = { 1, 2, 3, 4 };
    const Register hashed = { 9, 0, 7, 0 };
    const auto keptXZ = [](uint32_t, uint32_t c) { return c == 0 || c == 2; };
    const Register v = lastValue(current, hashed, 5, keptXZ);
    require(v[0] == 9 && v[1] == 2 && v[2] == 7 && v[3] == 4, "Kept components come from the snapshot, the others stay current.");
  }

  void testOutputsMatch() {
    require(outputsMatch({ 1.f, 2.f }, { 1.f, 2.f }, 0.f), "Equal outputs match with no tolerance.");
    require(!outputsMatch({ 1.f, 2.f }, { 1.f, 2.0001f }, 0.f), "A changed output does not match with no tolerance.");
    require(outputsMatch({ 1.f, 2.f }, { 1.f, 2.0001f }, 1e-3f), "A rounding difference matches within the tolerance.");
    require(!outputsMatch({ 1000.f }, { 1000.5f }, 1e-4f), "The tolerance scales with the value.");
    require(outputsMatch({ 1e-6f }, { 2e-6f }, 1e-5f), "Values below 1 are compared against 1.");
    require(!outputsMatch({ 1.f }, { 1.f, 2.f }), "Outputs of different length do not match.");
    require(!outputsMatch({}, {}), "No outputs prove nothing.");
    const std::array<float, 4> output = { 1.f, 2.f, 3.f, 1.f };
    const std::array<float, 4> moved = { 1.f, 2.f, 3.1f, 1.f };
    require(outputsMatch(output, output, 0.f) && !outputsMatch(output, moved, 1e-3f), "One output of a vertex is compared like many.");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    require(!outputsMatch({ nan }, { nan }, 1.f), "Values that are not finite never match.");
  }

  void testSampleVertices() {
    const auto s = sampleVertices(100, 1000, 8);
    require(s.size() == 8 && s.front() == 100 && s.back() == 1099, "The first and last vertex are always tested.");
    for (size_t i = 1; i < s.size(); ++i) {
      require(s[i] > s[i - 1], "Tested vertices are distinct and in order.");
    }
    require(sampleVertices(5, 3, 8).size() == 3, "A small draw tests every vertex.");
    require(sampleVertices(0, 0, 8).empty() && sampleVertices(0, 10, 0).empty(), "No vertices or no samples test nothing.");
  }

  void testAccount() {
    ShaderAccount a;
    a.add(Reason::OutputsMoved, { 0, 1, 2, 3, 20 });
    a.add(Reason::OutputsMoved, { 0, 1, 2, 3 });
    a.add(Reason::OtherInputs, { 50 });
    require(a.recaptures == 3 && a.reasons[uint32_t(Reason::OutputsMoved)] == 2, "Recaptures are counted by reason.");
    require(a.registers.count(50) == 0, "Registers of draws whose other inputs changed are not counted.");
    require(formatRegisters(a.registers, 2) == "c0-3 2, c20 1", "Registers are listed as ranges, most frequent first.");
    require(formatRegisters(a.registers, 2, 0.6f) == "c0-3 2", "Rare registers are left out.");
    require(formatRegisters({}, 0) == "none", "No registers read as none.");
  }

  void testCheckPacer() {
    // Without a frame limit, every interval-th kept capture is checked.
    CheckPacer free;
    uint32_t checks = 0;
    for (uint32_t i = 1; i <= 100; ++i) {
      const bool due = free.due(10, 0);
      require(due == (i % 10 == 0), "Without a limit, the interval-th kept capture is checked.");
      checks += due ? 1 : 0;
    }
    require(checks == 10, "Without a limit, one in every interval is checked.");

    // A frame with 40 kept captures and an interval of 10 has 4 checks due; with a limit of 1 the rest wait.
    CheckPacer paced;
    uint32_t frameChecks[6] = {};
    for (uint32_t frame = 0; frame < 6; ++frame) {
      const uint32_t kept = frame < 2 ? 40 : 5;
      for (uint32_t i = 0; i < kept; ++i) {
        frameChecks[frame] += paced.due(10, 1) ? 1 : 0;
      }
      paced.endFrame();
    }
    for (uint32_t frame = 0; frame < 6; ++frame) {
      require(frameChecks[frame] <= 1, "No frame runs more checks than the limit.");
    }
    uint32_t total = 0;
    for (const uint32_t c : frameChecks) {
      total += c;
    }
    require(total == 6 && paced.owed == 4, "Checks past the limit wait for later frames.");

    // An interval of 0 turns the checks off and drops those that waited.
    require(!paced.due(0, 1) && paced.owed == 0, "An interval of 0 checks nothing.");

    // At most kMaxOwed checks wait.
    CheckPacer capped;
    for (uint32_t i = 0; i < 1000; ++i) {
      capped.due(1, 1);
    }
    require(capped.owed == CheckPacer::kMaxOwed, "The waiting checks are capped.");
  }

  void testParts() {
    Snapshot a = snapshot(1, { { 1.f, 0.f, 0.f, 0.f } });
    Snapshot b = a;
    require(differingParts(a, b) == 0, "Equal snapshots differ in a part.");
    b.parts[uint32_t(Part::Placement)] = 7;
    require(differingParts(a, b) == 1u << uint32_t(Part::Placement), "The placement part was not found.");

    // The nearest snapshot by parts is the one with the fewest differing parts.
    Snapshot distant = a;
    distant.parts[uint32_t(Part::Streams)] = 3;
    distant.parts[uint32_t(Part::Placement)] = 9;
    uint32_t parts = 0;
    require(nearestParts({ distant, b }, a, parts) == 1 && parts == 1u << uint32_t(Part::Placement), "The nearest parts were not chosen.");
    require(nearestParts({}, a, parts) == -1, "An empty slot gave a snapshot.");

    // One rounding step is adjacent, two are not.
    std::array<float, 16> p = {};
    std::array<float, 16> q = {};
    q[12] = 1.f / 256.f;
    q[0] = 1.f / 4096.f;
    require(placementsAdjacent(p, q), "A placement one step away is not adjacent.");
    q[12] = 2.f / 256.f;
    require(!placementsAdjacent(p, q), "A placement two steps away is adjacent.");
    q[12] = 0.f;
    q[1] = 2.f / 4096.f;
    require(!placementsAdjacent(p, q), "A rotation two steps away is adjacent.");

    // The step grows with the camera's distance from the origin, and rotations keep theirs.
    q = {};
    q[12] = 0.02f;
    require(!placementsAdjacent(p, q, placementTranslationStep(0.f)), "Near the origin five steps are adjacent.");
    require(placementsAdjacent(p, q, placementTranslationStep(72000.f)), "Float rounding at 72,000 units is not adjacent.");
    q[12] = 0.05f;
    require(!placementsAdjacent(p, q, placementTranslationStep(72000.f)), "A small move at 72,000 units is adjacent.");

    // A later pass finds the mesh where the first pass drew it, also with another rounding, and no other copy of it.
    FramePlacements drawn;
    p = {};
    q = {};
    q[12] = 1.f / 256.f;
    std::array<float, 16> elsewhere = {};
    elsewhere[12] = 30.f;
    require(!drawn.contains(1, p, 1.f / 256.f), "A mesh was found before it was drawn.");
    drawn.insert(1, elsewhere);
    drawn.insert(1, p);
    require(drawn.contains(1, q, 1.f / 256.f) && drawn.contains(1, elsewhere, 1.f / 256.f), "A drawn mesh was not found at its place.");
    q[12] = 15.f;
    require(!drawn.contains(1, q, 1.f / 256.f) && !drawn.contains(2, p, 1.f / 256.f), "A mesh was found where it was not drawn.");
    drawn.clear();
    require(!drawn.contains(1, p, 1.f / 256.f), "A mesh of the last frame was found.");

    // A still object's place keeps its key while its rounding changes from frame to frame, also behind a break.
    {
      const auto at = [](float x, float y, float z) {
        StandingPlacements::Placement place = {};
        place[0] = place[5] = place[10] = place[15] = 1.f;
        place[12] = x;
        place[13] = y;
        place[14] = z;
        return place;
      };
      uint32_t asked = 0;
      const auto distance = [&]() {
        ++asked;
        return 72000.f;
      };
      StandingPlacements places;
      const float step = 1.f / 128.f;
      const XXH64_hash_t hill = places.key(at(65536.f, -65536.f, 0.f), distance, 1);
      for (uint32_t frame = 2; frame < 60; ++frame) {
        const float x = 65536.f + step * float(int32_t(frame % 3) - 1);
        const float y = -65536.f + step * float(int32_t(frame / 3 % 3) - 1);
        const float z = step * float(int32_t(frame / 9 % 3) - 1);
        require(places.key(at(x, y, z), distance, frame) == hill, "A hill got another key from the rounding of its place.");
      }
      require(places.size() == 1 && asked <= 27, "The places of one hill were kept apart or looked for again.");
      require(places.key(at(65536.f + 1.f, -65536.f, 0.f), distance, 60) != hill, "A place one unit away got the key of the hill.");
      auto turned = at(65536.f, -65536.f, 0.f);
      turned[1] = 0.01f;
      require(places.key(turned, distance, 60) != hill, "A turned object got the key of the hill.");
      places.forget(5000);
      require(places.size() == 1 && places.key(at(65536.f, -65536.f + step, 0.f), distance, 5000) == hill, "The hill was forgotten behind the camera.");
      places.forget(5000 + StandingPlacements::kKeptFrames + 1);
      require(places.size() == 0, "A place was kept for good.");
      // Something that moves leaves nothing behind.
      for (uint32_t frame = 30000; frame < 31000; ++frame) {
        places.key(at(float(frame) * 0.25f, 0.f, 0.f), distance, frame);
        places.forget(frame);
      }
      require(places.size() <= StandingPlacements::kSettledFrames + 2, "The places of a moving object pile up.");
      // A place far out has a larger float step than the camera's own position.
      const XXH64_hash_t distant = places.key(at(-262144.f, 131072.f, 0.f), []() { return 100.f; }, 31000);
      require(places.key(at(-262144.f + 1.f / 32.f, 131072.f - 1.f / 64.f, 0.f), []() { return 100.f; }, 31001) == distant, "A far place got another key.");

      // A draw that keeps its answer gets the same key and keeps its place, also one it was not drawn at for a while.
      StandingPlacements drawn;
      StandingPlacements::KeptKey kept;
      const auto still = at(100.f, 200.f, 300.f);
      const auto beside = at(100.f, 200.f + 1.f / 4096.f, 300.f);
      const XXH64_hash_t place = drawn.key(still, kept, []() { return 100.f; }, 1);
      for (uint32_t frame = 2; frame < 200; ++frame) {
        require(drawn.key(still, kept, []() { return 100.f; }, frame) == place, "A kept place key changed.");
        drawn.forget(frame);
        require(drawn.size() == 1, "A place in use through its kept key was dropped.");
      }
      drawn.forget(5000);
      require(drawn.key(still, kept, []() { return 100.f; }, 5000) == place && drawn.key(beside, []() { return 100.f; }, 5000) == place,
              "A settled place got another key after a while.");
      StandingPlacements::KeptKey brief;
      const auto passing = at(500.f, 0.f, 0.f);
      drawn.key(beside, []() { return 100.f; }, 6000);
      const XXH64_hash_t first = drawn.key(passing, brief, []() { return 100.f; }, 6000);
      drawn.forget(6000 + StandingPlacements::kSettledFrames + 1);
      require(drawn.key(passing, brief, []() { return 100.f; }, 6020) == first && drawn.size() == 2, "A dropped place was not found again.");
    }

    // Zero has one sign, so a placement that wobbles around it keeps its bits.
    const float zeros[3] = { roundedTo(1e-9f, 4096.f), roundedTo(-1e-9f, 4096.f), roundedTo(-0.f, 4096.f) };
    for (const float zero : zeros) {
      require(zero == 0.f && !std::signbit(zero), "A value rounded to zero kept a minus sign.");
    }
    require(roundedTo(-0.5001f, 4096.f) == -2048.f / 4096.f, "A negative value was not rounded.");

    // Copies of a mesh share a slot. The copy one step away is found behind another one, and other inputs are no match.
    Snapshot current = snapshot(1, { { 1.f, 0.f, 0.f, 0.f } });
    current.placement[12] = 100.f;
    Snapshot other = current;
    other.placement[12] = 50.f;
    other.parts[uint32_t(Part::Placement)] = 7;
    Snapshot same = current;
    same.placement[12] = 100.f + 1.f / 256.f;
    same.parts[uint32_t(Part::Placement)] = 8;
    Snapshot sameChanged = same;
    sameChanged.registers[0][1] = 2.f;
    Snapshot sameStreams = same;
    sameStreams.parts[uint32_t(Part::Streams)] = 5;
    require(adjacentPlacement({ other, sameStreams, sameChanged, same }, current, 1.f / 256.f) == 3, "The copy one step away was not found.");
    require(adjacentPlacement({ other, sameStreams }, current, 1.f / 256.f) == -1, "Another copy was taken for the draw.");

    // A placement one step away with no changed register is kept, and other inputs are not.
    Facts f;
    f.slotKnown = true;
    f.previous = true;
    f.roundedPlacement = true;
    require(decide(f) == Reason::Reused, "A placement one step away was not kept.");
    f.roundedPlacement = false;
    require(decide(f) == Reason::OtherInputs, "Equal registers without a matching rest were kept.");

    ShaderAccount account;
    account.add(Reason::OtherInputs, {});
    account.addParts(1u << uint32_t(Part::Placement));
    account.addKeptMiss(KeptMiss::Material);
    account.addKeptMiss(KeptMiss::Dropped);
    require(formatOtherInputs(account) == " | other inputs: placement 1, material 1, dropped by the scene in the last frame 1",
            "The other inputs were formatted as " + formatOtherInputs(account));
    require(formatOtherInputs(ShaderAccount()).empty(), "A shader without other inputs got a list.");
  }

  void testSpread() {
    require(deferrable(Reason::Indexed) && deferrable(Reason::OutputsMoved) && !deferrable(Reason::OtherInputs) &&
            !deferrable(Reason::NoPrevious) && !deferrable(Reason::SelfCheck), "The deferrable reasons are wrong.");
    RecaptureSpread spread;
    require(!spread.defer(1, 0), "A share of 0 deferred a capture.");
    spread = RecaptureSpread();
    require(!spread.defer(1, 2) && !spread.defer(2, 2), "Captures within the share were deferred.");
    require(spread.defer(3, 2) && spread.defer(4, 2), "Captures past the share were not deferred.");
    spread.endFrame();
    // The deferred ones are captured in the next frame although they exceed its share, and new ones wait.
    require(!spread.defer(3, 1) && !spread.defer(4, 1), "A deferred capture was deferred twice.");
    require(spread.defer(5, 1), "A new capture past the share was not deferred.");
    spread.endFrame();
    spread.endFrame();
    require(!spread.defer(5, 1), "A capture within an empty frame's share was deferred.");
  }

  void testBoolConstantWords() {
    const uint32_t bits[3] = { 0xffffff05u, 0x00000003u, 0x80000000u };
    std::array<uint32_t, 64> out = {};
    require(boolConstantWords(bits, 3, 0, out) == 0, "A shader without bool constants hashes none.");
    require(boolConstantWords(bits, 3, 3, out) == 1 && out[0] == 0x5u, "Three bools take the first word, masked to b0-b2.");
    require(boolConstantWords(bits, 3, 7, out) == 1 && out[0] == 0x05u, "Seven bools take b0-b6 and not a byte less.");
    uint32_t flipped[3] = { 0xffffff01u, 0x00000003u, 0x80000000u };
    std::array<uint32_t, 64> other = {};
    boolConstantWords(flipped, 3, 7, other);
    require(other[0] != out[0], "A change of b2 changes the hashed words of a shader with seven bools.");
    require(boolConstantWords(bits, 3, 32, out) == 1 && out[0] == bits[0], "32 bools take the whole first word.");
    require(boolConstantWords(bits, 3, 33, out) == 2 && out[1] == 0x1u, "33 bools take b32 from the second word.");
    require(boolConstantWords(bits, 1, 64, out) == 1, "Words past the available ones are not read.");
  }

  void testFullTestBudget() {
    constexpr uint64_t kFrame = FullTestBudget::kVerticesPerFrame;
    FullTestBudget budget;
    require(budget.takePart(600, 600) == 600, "A mesh within the frame's budget is tested whole.");
    require(budget.takePart(5000, 5000) == kFrame - 600, "A larger mesh takes what the frame has left.");
    require(budget.takePart(10, 10) == 0, "Nothing follows once the frame's budget is spent.");
    budget.endFrame();
    require(budget.takePart(5000, 100) == 100, "The last part of a test takes only what is left of the mesh.");
    require(budget.takePart(FullTestBudget::kMaxVertices + 1, FullTestBudget::kMaxVertices + 1) == 0, "A mesh past the largest size is never tested.");
    require(budget.takePart(0, 0) == 0, "A mesh without vertices is not tested.");
  }

  void testFullTestParts() {
    using Answer = FullTest::Answer;
    FullTest test;
    require(!test.addPart({ 1.f, 0.2f }, 1024, 2500, true) && test.tested == 1024, "A part of a mesh is no result.");
    require(test.answer({ 0.1f, 0.1f }) == Answer::Untested, "A mesh is untested until its last part.");
    require(!test.addPart({ 0.5f, 0.4f }, 1024, 2500, true), "Two parts of three are no result.");
    require(test.addPart({ 0.8f, 0.3f }, 452, 2500, true) && test.tested == 0, "The last part ends the test.");
    require(test.unmoved == std::vector<float>({ 0.5f, 0.2f }), "The whole test counts for the smallest changes of its parts.");
    require(!test.addPart({ 4.f, 4.f }, 1024, 2500, true) && test.answer({ 0.5f, 0.2f }) == Answer::Unmoved,
            "A new test for a larger change keeps the earlier result.");
    require(test.addPart({ 4.f, 4.f }, 1024, 2500, false) && test.tested == 0 && test.answer({ 4.f, 4.f }) == Answer::Moved,
            "A moved vertex ends the test at once.");

    require(consecutiveVertices(3, 5, 4) == std::vector<uint32_t>({ 3, 4, 0, 1 }), "Consecutive vertices start over past the last one.");
    require(consecutiveVertices(7, 5, 9) == std::vector<uint32_t>({ 2, 3, 4, 0, 1 }), "Each vertex is taken once at most.");
    require(consecutiveVertices(0, 0, 4).empty(), "A mesh without vertices has none.");
  }

  void testDroppedCaptures() {
    DroppedCaptures dropped;
    require(!dropped.takeAgain(1), "A capture that was not dropped needs nothing from the scene.");
    dropped.note(1);
    require(!dropped.takeAgain(1), "A capture dropped in this frame waits for the next one.");
    dropped.endFrame();
    require(dropped.droppedLastFrame(1) && dropped.takeAgain(1), "A draw without written vertices is taken once more.");
    require(!dropped.takeAgain(1), "It is asked for once.");
    dropped.note(1);
    dropped.endFrame();
    require(!dropped.takeAgain(1), "A draw the scene drops even then is not asked for again.");
    dropped.note(1);
    dropped.endFrame();
    require(!dropped.takeAgain(1), "That holds for as long as it is dropped.");
    dropped.endFrame();
    require(!dropped.droppedLastFrame(1), "A drawn or missing draw is forgotten.");
    dropped.note(1);
    dropped.endFrame();
    require(dropped.takeAgain(1), "The next time it is dropped, it is asked for again.");

    dropped.endFrame();
    constexpr uint32_t kMany = DroppedCaptures::kTakenPerFrame + 10;
    for (uint32_t i = 0; i < kMany; ++i) {
      dropped.note(i);
    }
    dropped.endFrame();
    uint32_t taken = 0;
    for (uint32_t i = 0; i < kMany; ++i) {
      if (dropped.takeAgain(i)) {
        ++taken;
      } else {
        dropped.note(i);
      }
    }
    require(taken == DroppedCaptures::kTakenPerFrame, "A frame takes a limited number of draws.");
    dropped.endFrame();
    require(dropped.takeAgain(kMany - 1), "The others follow in the next frame.");
  }

  void testFullTest() {
    const std::vector<Register> last = { { 0.f, 0.f, 0.f, 0.f }, { 1.f, 2.f, 3.f, 4.f } };
    const std::vector<Register> now = { { 0.f, 0.f, 0.f, 0.f }, { 1.f, 2.5f, 1.f, 4.f } };
    require(registerChanges(last, now, { 1 }) == std::vector<float> { 2.f }, "A register's change is its largest component's.");
    require(!std::isfinite(registerChanges(last, now, { 7 })[0]), "A register without a value has changed without a limit.");

    using Answer = FullTest::Answer;
    FullTest test;
    require(test.answer({ 0.001f, 1.f }) == Answer::Untested, "Nothing is known before the first test.");
    test.add({ 0.001f, 1.f }, true);
    require(test.answer({ 0.001f, 1.f }) == Answer::Unmoved, "A tested change keeps its result.");
    require(test.answer({ 0.0039f, 3.9f }) == Answer::Unmoved, "A slightly larger change needs no new test.");
    require(test.answer({ 0.1f, 1.f }) == Answer::Untested, "A tiny camera turn proves nothing about a large one.");
    require(test.answer({ std::numeric_limits<float>::infinity(), 1.f }) == Answer::Untested, "A change without a limit is never covered.");
    test.add({ 0.1f, 0.5f }, true);
    require(test.answer({ 0.1f, 1.f }) == Answer::Unmoved, "Each register keeps its largest tested change.");
    test.add({ 2.f, 1.f }, false);
    require(test.answer({ 2.f, 1.f }) == Answer::Moved, "A change that moved the mesh is captured again.");
    require(test.answer({ 0.2f, 1.f }) == Answer::Moved, "Once a change moved the mesh, only tested sizes keep it.");
    require(test.answer({ 0.05f, 1.f }) == Answer::Unmoved, "A mesh that a large change moved is still kept for small ones.");

    FullTest moving;
    moving.add({ 0.001f }, false);
    require(moving.answer({ 0.0001f }) == Answer::Moved, "A mesh that its first test found moving is always captured again.");
  }

  void testFormatRegisterList() {
    require(formatRegisterList({}) == "none", "An empty list names no register.");
    require(formatRegisterList({ 12, 0, 1, 2, 3, 2 }) == "c0-3, c12", "Registers are sorted, merged and listed as ranges.");
  }

  void testDeclaredStreams() {
    using namespace dxvk;
    // A declaration of two elements in stream 0 and one in stream 2, with the element that ends it. No shader is asked, so a
    // stream the declaration names counts whether it is read or not.
    struct Element {
      uint16_t Stream;
    };
    const std::vector<Element> declaration = { { 0 }, { 0 }, { 2 }, { 0xFF } };
    const auto drawKey = [&declaration](const std::vector<CaptureStream>& bound) {
      XXH64_hash_t key = 0;
      for (const CaptureStream& stream : bound) {
        if ((declaredStreams(declaration, 16) >> stream.index) & 1u) {
          key = mixCaptureStream(key, stream);
        }
      }
      return key;
    };
    const std::vector<CaptureStream> bound = { { 0, 44, 0, 100, 7 }, { 1, 8, 64, 200, 3 }, { 2, 4, 32, 101, 8 } };
    require(drawKey(bound) != drawKey({ bound[1] }), "The streams a declaration names do not count.");
    for (const CaptureStream& leftOver : { CaptureStream { 1, 8, 64, 201, 3 }, CaptureStream { 1, 8, 64, 200, 4 },
                                          CaptureStream { 1, 8, 0, 200, 3 }, CaptureStream { 1, 16, 64, 200, 3 } }) {
      require(drawKey({ bound[0], leftOver, bound[2] }) == drawKey(bound), "A stream the declaration does not name changes a draw.");
    }
    require(drawKey({ bound[0], bound[2] }) == drawKey(bound), "A stream the declaration does not name is missed.");
    for (const CaptureStream& other : { CaptureStream { 2, 4, 32, 102, 8 }, CaptureStream { 2, 4, 32, 101, 9 },
                                       CaptureStream { 2, 4, 36, 101, 8 }, CaptureStream { 2, 8, 32, 101, 8 } }) {
      require(drawKey({ bound[0], bound[1], other }) != drawKey(bound), "Another buffer, content, offset or stride keeps a draw.");
    }
  }

  void testAnyDeclaredStream() {
    using namespace dxvk;
    struct Element {
      uint16_t Stream;
    };
    // The game rewrites the buffers bound to the streams of a mask.
    const auto rewritten = [](const std::vector<Element>& declaration, uint32_t mask) {
      return anyDeclaredStream(declaration, 16, [mask](uint32_t stream) { return ((mask >> stream) & 1u) != 0; });
    };
    const std::vector<Element> declaration = { { 0 }, { 0 }, { 2 }, { 0xFF } };
    require(rewritten(declaration, 1u << 0), "A rewritten stream of the declaration is missed.");
    require(rewritten(declaration, 1u << 2), "A rewritten second stream of the declaration is missed.");
    require(!rewritten(declaration, 1u << 1), "A buffer an earlier draw left bound counts as the draw's own.");
    require(!rewritten(declaration, ~((1u << 0) | (1u << 2))), "Any stream outside the declaration counts as the draw's own.");
    require(rewritten(declaration, ~0u), "A left-over buffer hides a rewritten stream of the declaration.");
    require(!rewritten(declaration, 0), "A draw with fixed vertices counts as rewritten.");
    require(!rewritten({}, ~0u), "A declaration without elements has a rewritten stream.");
  }
}

int main() {
  try {
    testDifferingRegisters();
    testNearestSnapshot();
    testDecide();
    testLastValue();
    testDrawnVertices();
    testMovement();
    testOutputsMatch();
    testSampleVertices();
    testAccount();
    testCheckPacer();
    testParts();
    testSpread();
    testBoolConstantWords();
    testFullTestBudget();
    testFullTestParts();
    testDroppedCaptures();
    testFullTest();
    testFormatRegisterList();
    testDeclaredStreams();
    testAnyDeclaredStream();
  } catch (const std::exception& e) {
    std::cerr << "test_capture_reuse failed: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "test_capture_reuse passed" << std::endl;
  return 0;
}
