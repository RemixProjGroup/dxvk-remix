#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <vector>

#include "../../../src/d3d9/d3d9_table_copies.h"

namespace dxvk {
  Logger Logger::s_instance("test_table_copies.log");
}

namespace {
  using namespace dxvk;
  using translator::CopyMesh;
  using translator::CopyModel;
  using translator::CopyParts;

  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  // The few shader tokens the test needs.
  constexpr uint32_t kTemp = 0;
  constexpr uint32_t kInput = 1;
  constexpr uint32_t kConst = 2;
  constexpr uint32_t kXyzw = 0xe4;
  constexpr uint32_t kX = 0x00;
  constexpr uint32_t kY = 0x55;
  constexpr uint32_t kZ = 0xaa;
  constexpr uint32_t kW = 0xff;
  constexpr uint32_t kNegate = 1u << 24;
  constexpr uint32_t kRelative = 1u << 13;
  constexpr uint32_t kAddress = 0xb0000000;

  uint32_t to(uint32_t num, uint32_t mask) { return 0x80000000u | mask << 16 | num; }
  uint32_t from(uint32_t type, uint32_t num, uint32_t swizzle = kXyzw) { return 0x80000000u | type << 28 | swizzle << 16 | num; }

  constexpr uint32_t kClip = 30;
  constexpr uint32_t kWind = 50;
  constexpr uint32_t kRowsPerCopy = 3;

  // vs_2_0. v0 holds the position, packed over its w, v1.x the copy's slot, v1.y its row of the wind and v1.z the wind's
  // weight. A slot has three rows: the copy's place, its cosine and sine about y, and its scale in x.
  // With plainWind the wind is the same for all copies, from one register, and v1.w is its weight.
  DxsoVertexProgram copyShader(bool plainWind = false) {
    std::vector<uint32_t> code = {
      0x05000051, 0xa00f0064, 0, 0, 0, 0,        // def c100, 3, 0, 0, 1
      0x0200001f, 0x80000000, 0x900f0000,        // dcl_position v0
      0x0200001f, 0x80010005, 0x900f0001,        // dcl_texcoord1 v1
      0x03000005, to(0, 1), from(kInput, 1, kX), from(kConst, 100, kX),
      0x0200002e, 0xb0010000, from(kTemp, 0, kX),
      0x02000006, to(1, 8), from(kInput, 0, kW),
      0x03000005, to(1, 7), from(kInput, 0), from(kTemp, 1, kW),
      0x04000005, to(1, 7), from(kTemp, 1), from(kConst, 2, kX) | kRelative, kAddress,
      0x04000005, to(2, 1), from(kTemp, 1, kX), from(kConst, 1, kX) | kRelative, kAddress,
      0x05000004, to(2, 1), from(kTemp, 1, kZ), from(kConst, 1, kY) | kRelative, kAddress, from(kTemp, 2, kX),
      0x04000005, to(2, 4), from(kTemp, 1, kZ), from(kConst, 1, kX) | kRelative, kAddress,
      0x05000004, to(2, 4), from(kTemp, 1, kX), from(kConst, 1, kY) | kRelative | kNegate, kAddress, from(kTemp, 2, kZ),
      0x02000001, to(2, 2), from(kTemp, 1, kY),
      0x04000002, to(2, 7), from(kTemp, 2), from(kConst, 0) | kRelative, kAddress,
      0x0200002e, 0xb0010000, from(kInput, 1, kY),
      0x05000004, to(2, 7), from(kConst, kWind) | kRelative, kAddress, from(kInput, 1, kZ), from(kTemp, 2),
      0x02000001, to(2, 8), from(kConst, 100, kW),
    };
    if (plainWind) {
      code.resize(code.size() - 12);
      code.insert(code.end(), { 0x04000004, to(2, 7), from(kConst, kWind), from(kInput, 1, kW), from(kTemp, 2), 0x02000001, to(2, 8), from(kConst, 100, kW) });
    }
    const float literals[4] = { float(kRowsPerCopy), 0.f, 0.f, 1.f };
    std::memcpy(&code[2], literals, sizeof(literals));
    for (uint32_t row = 0; row < 4; ++row) {
      code.insert(code.end(), { 0x03000009, 0xc0000000u | (1u << row) << 16, from(kTemp, 2), from(kConst, kClip + row) });
    }
    code.push_back(0x0000ffff);
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 0, 2 };
    return extractVertexProgram(info, DxsoCodeIter(code.data()));
  }

  std::vector<DxsoConstantValue> identityClip() {
    std::vector<DxsoConstantValue> clip;
    for (uint32_t row = 0; row < 4; ++row) {
      std::array<float, 4> value = {};
      value[row] = 1.f;
      clip.emplace_back(kClip + row, value);
    }
    return clip;
  }

  // One plant of the world.
  struct Plant {
    Vector3 place;
    float angle = 0.f;
    float scale = 1.f;
  };

  struct Vertex {
    std::array<float, 4> position;
    std::array<float, 4> select;
  };

  // The vertices of one mesh, in its own space, and its triangles.
  struct Mesh {
    std::vector<Vector3> vertices;
    std::vector<uint32_t> corners;
  };

  const Mesh kTree = { { Vector3(-1.f, 0.f, 0.f), Vector3(1.f, 0.f, 0.f), Vector3(1.f, 6.f, 0.f), Vector3(-1.f, 6.f, 0.f), Vector3(0.f, 3.f, 2.f) },
                       { 0, 1, 2, 0, 2, 3, 0, 1, 4 } };
  const Mesh kBush = { { Vector3(-1.f, 0.f, 0.f), Vector3(1.f, 0.f, 0.f), Vector3(0.f, 1.f, 0.5f) }, { 0, 1, 2 } };
  // The detail levels a plant is drawn with farther away.
  const Mesh kFarTree = { { Vector3(-1.f, 0.f, 0.f), Vector3(1.f, 0.f, 0.f), Vector3(0.f, 6.f, 0.f) }, { 0, 1, 2 } };
  const Mesh kFarBush = { { Vector3(-1.f, 0.f, 0.f), Vector3(1.f, 0.f, 0.f), Vector3(0.f, 1.f, 0.f) }, { 0, 1, 2 } };

  // A batch as a game stores it: the copies' vertices one after the other, each with its table slot.
  struct Batch {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> corners;

    void add(const Mesh& mesh, uint32_t slot, bool turnedOver = false) {
      const uint32_t first = uint32_t(vertices.size());
      constexpr float kPacked = 4.f;
      for (const Vector3& own : mesh.vertices) {
        const float weight = own.y;
        vertices.push_back({ { own.x * kPacked, own.y * kPacked, own.z * kPacked, kPacked }, { float(slot), float(slot % 2), weight, 1.f } });
      }
      for (size_t i = 0; i < mesh.corners.size(); i += 3) {
        corners.push_back(first + mesh.corners[i]);
        corners.push_back(first + mesh.corners[turnedOver ? i + 2 : i + 1]);
        corners.push_back(first + mesh.corners[turnedOver ? i + 1 : i + 2]);
      }
    }

    std::vector<TableCopyElement> elements() const {
      constexpr uint32_t kFloat4 = 3;
      const uint8_t* pBase = reinterpret_cast<const uint8_t*>(vertices.data());
      return { { 0, 0, kFloat4, uint32_t(sizeof(Vertex)), pBase },
               { 5, 1, kFloat4, uint32_t(sizeof(Vertex)), pBase + sizeof(Vertex::position) } };
    }
  };

  using Constants = std::array<std::array<float, 4>, 256>;

  // The game's constants for the plants in their slots, relative to the camera. Every register not set holds a value left
  // by another draw.
  Constants drawConstants(const std::map<uint32_t, Plant>& slots, const Vector3& eye) {
    Constants constants;
    for (uint32_t reg = 0; reg < constants.size(); ++reg) {
      constants[reg] = { 900.f + float(reg), -700.f, 31.f * float(reg), 5.f };
    }
    for (const auto& [slot, plant] : slots) {
      const Vector3 place = plant.place - eye;
      constants[slot * kRowsPerCopy] = { place.x, place.y, place.z, 0.f };
      constants[slot * kRowsPerCopy + 1] = { std::cos(plant.angle), std::sin(plant.angle), 0.f, 0.f };
      constants[slot * kRowsPerCopy + 2] = { plant.scale, 0.f, 0.f, 0.f };
    }
    constants[kWind] = { 0.3f, 0.f, 0.1f, 0.f };
    constants[kWind + 1] = { -0.2f, 0.f, 0.2f, 0.f };
    return constants;
  }

  struct Scene {
    DxsoVertexProgram program = copyShader();
    DxsoCopyPlacer placer { program, identityClip() };
    // What the mods have.
    translator::CopyModels mods;
    std::unordered_map<uint64_t, CopyModel>& models = mods.models;

    // Reads the batch for a draw of its first triangles, or of all of them.
    TableCopyBatch read(const Batch& batch, uint32_t drawn = 0) {
      return findTableCopies(program, placer, batch.elements(), uint32_t(batch.vertices.size()), batch.corners,
                             drawn ? drawn : uint32_t(batch.corners.size() / 3));
    }

    // Places the draw as one of its frame, and returns the result.
    TableCopyResult draw(const TableCopyBatch& batch, uint64_t texture, const Constants& constants, const Vector3& eye, CopyParts& parts,
                         std::vector<TableCopyModel>& placed, uint64_t* pMissing = nullptr, uint32_t drawn = UINT32_MAX) {
      const CopyModel none;
      const auto modelOf = [this, &none](const CopyMesh& mesh) -> const CopyModel& {
        const CopyModel* pModel = mods.find(mesh);
        return pModel != nullptr ? *pModel : none;
      };
      CopyMesh missing;
      const TableCopyResult result = placeTableCopies(batch, drawn, texture, placer, constants.data(), eye, modelOf, parts, placed, missing);
      if (pMissing != nullptr) {
        *pMissing = missing.hash;
      }
      return result;
    }

    // The result for a draw that shows all there is of its copies, once it was seen for a frame.
    TableCopyResult place(const TableCopyBatch& batch, const Constants& constants, const Vector3& eye, std::vector<TableCopyModel>& placed,
                          uint64_t* pMissing = nullptr, uint32_t drawn = UINT32_MAX) {
      CopyParts parts;
      draw(batch, 0, constants, eye, parts, placed, pMissing, drawn);
      parts.endFrame();
      return draw(batch, 0, constants, eye, parts, placed, pMissing, drawn);
    }
  };

  constexpr uint64_t kTreeModel = 77;
  const Vector3 kEye(1000.f, 20.f, -400.f);

  float distance(const Vector3& a, const Vector3& b) {
    return length(a - b);
  }

  // Where the plant's own point goes.
  Vector3 standing(const Plant& plant, const Vector3& own) {
    const float c = std::cos(plant.angle);
    const float s = std::sin(plant.angle);
    const Vector3 p = own * plant.scale;
    return plant.place + Vector3(p.x * c + p.z * s, p.y, p.z * c - p.x * s);
  }

  void requireStands(const Matrix4& objectToWorld, const Plant& plant, const char* message) {
    for (const Vector3& own : kTree.vertices) {
      require(distance((objectToWorld * Vector4(own, 1.f)).xyz(), standing(plant, own)) < 1e-3f, message);
    }
  }

  void testCopiesOfOneBatch() {
    Scene scene;
    require(scene.program.valid(), "The test's shader cannot run.");
    require(scene.placer.hasTables(), "The shader's tables were not found.");
    // Slot 1 is not used by any vertex.
    const std::map<uint32_t, Plant> plants = { { 0, { Vector3(1010.f, 5.f, -390.f), 0.4f, 1.2f } }, { 2, { Vector3(990.f, 6.f, -420.f), 2.5f, 0.7f } },
                                               { 3, { Vector3(1003.f, 4.f, -380.f), -1.f, 1.f } } };
    Batch vertices;
    vertices.add(kTree, 0);
    vertices.add(kTree, 2, true);
    vertices.add(kBush, 3);
    const TableCopyBatch batch = scene.read(vertices);
    require(batch.problem.empty() && batch.copies.size() == 3, "The three copies of the batch were not told apart.");
    const uint64_t tree = batch.copies[0].mesh.hash;
    const uint64_t bush = batch.copies[2].mesh.hash;
    require(batch.copies[1].mesh.hash == tree, "Copies of one mesh have different hashes.");
    require(bush != tree, "Two meshes share a hash.");
    require(batch.copies[0].mesh.triangleCount == 3 && batch.copies[0].mesh.vertexCount == 5, "The copy's size is wrong.");
    require(distance(batch.copies[1].bounds.minPos, Vector3(-1.f, 0.f, 0.f)) < 1e-6f &&
            distance(batch.copies[1].bounds.maxPos, Vector3(1.f, 6.f, 2.f)) < 1e-6f, "The bounds are not those of the copy's own space.");

    scene.models[tree] = { CopyModel::Kind::Model, kTreeModel };
    scene.models[bush] = { CopyModel::Kind::Hidden, 0 };
    std::vector<TableCopyModel> placed;
    require(scene.place(batch, drawConstants(plants, kEye), kEye, placed) == TableCopyResult::Replaced && placed.size() == 2,
            "A hidden copy and two copies with a model were not replaced.");
    requireStands(placed[0].objectToWorld, plants.at(0), "The first copy's model stands elsewhere.");
    requireStands(placed[1].objectToWorld, plants.at(2), "The second copy's model stands elsewhere.");
    require(placed[0].model == kTreeModel && placed[1].copy == 1, "A copy got the wrong model.");

    // The same mesh alone in a batch, in another slot.
    Batch single;
    single.add(kTree, 6);
    const TableCopyBatch one = scene.read(single);
    require(one.copies.size() == 1 && one.copies[0].mesh.hash == tree, "A batch of one copy gives the mesh another hash.");
    const Plant lone { Vector3(1020.f, 3.f, -410.f), 0.9f, 1.5f };
    require(scene.place(one, drawConstants({ { 6, lone } }, kEye), kEye, placed) == TableCopyResult::Replaced && placed.size() == 1,
            "A batch of one copy was not replaced.");
    requireStands(placed[0].objectToWorld, lone, "The model of a batch of one copy stands elsewhere.");
  }

  void testPlainWind() {
    const DxsoVertexProgram program = copyShader(true);
    DxsoCopyPlacer placer(program, identityClip());
    require(program.valid() && placer.hasTables(), "The shader with one wind for all copies cannot run.");
    Batch vertices;
    vertices.add(kTree, 2);
    const TableCopyBatch batch = findTableCopies(program, placer, vertices.elements(), uint32_t(vertices.vertices.size()), vertices.corners,
                                                 uint32_t(vertices.corners.size() / 3));
    require(batch.problem.empty() && batch.copies.size() == 1, "The copy in the wind was not found.");
    const Plant plant { Vector3(1010.f, 5.f, -390.f), 0.4f, 1.2f };
    Constants constants = drawConstants({ { 2, plant } }, kEye);
    for (uint32_t frame = 0; frame < 3; ++frame) {
      constants[kWind] = { 0.3f + float(frame), 0.f, 0.1f * float(frame), 0.f };
      DxsoCopyTransform transform;
      require(placer.solve(*batch.copies[0].pPlacement, constants.data(), transform), "The copy in the wind was not placed.");
      requireStands(copyMatrix(transform, kEye), plant, "The wind moved the root of a copy.");
    }
    require(placer.runs() == 1, "A change of the wind made the program run again.");
  }

  void testAnswers() {
    Scene scene;
    Batch vertices;
    vertices.add(kTree, 0);
    vertices.add(kBush, 1);
    const TableCopyBatch batch = scene.read(vertices);
    const uint64_t tree = batch.copies[0].mesh.hash;
    const uint64_t bush = batch.copies[1].mesh.hash;
    std::map<uint32_t, Plant> plants = { { 0, { Vector3(1010.f, 5.f, -390.f) } }, { 1, { Vector3(990.f, 6.f, -420.f) } } };
    std::vector<TableCopyModel> placed;
    uint64_t missing = 0;
    require(scene.place(batch, drawConstants(plants, kEye), kEye, placed) == TableCopyResult::None, "A mesh without a replacement was replaced.");
    scene.models[tree] = { CopyModel::Kind::Model, kTreeModel };
    require(scene.place(batch, drawConstants(plants, kEye), kEye, placed, &missing) == TableCopyResult::Mixed && missing == bush,
            "A copy without a replacement did not keep the game's own draw.");
    // A copy the game scales to nothing needs no replacement.
    plants[1].scale = 0.f;
    require(scene.place(batch, drawConstants(plants, kEye), kEye, placed) == TableCopyResult::Replaced && placed.size() == 1,
            "A copy scaled to nothing kept the game's own draw.");
    plants[0].scale = 0.f;
    require(scene.place(batch, drawConstants(plants, kEye), kEye, placed) == TableCopyResult::Replaced && placed.empty(),
            "A model was placed for a copy scaled to nothing.");
    // A negative scale mirrors the model.
    plants[0].scale = -1.5f;
    require(scene.place(batch, drawConstants(plants, kEye), kEye, placed) == TableCopyResult::Replaced && placed.size() == 1,
            "A mirrored copy was not replaced.");
    requireStands(placed[0].objectToWorld, plants[0], "A mirrored copy's model stands elsewhere.");
    // A place that is not a number.
    plants[0].scale = std::nanf("");
    require(scene.place(batch, drawConstants(plants, kEye), kEye, placed) == TableCopyResult::Unsolved, "A copy without a valid place was replaced.");
  }

  void testUnreadableBatches() {
    Scene scene;
    Batch joined;
    joined.add(kTree, 0);
    joined.add(kTree, 1);
    joined.corners.insert(joined.corners.end(), { 0, 1, uint32_t(kTree.vertices.size()) });
    require(!scene.read(joined).problem.empty() && scene.read(joined).copies.empty(), "A triangle across two copies was accepted.");
    Batch outside;
    outside.add(kTree, 0);
    outside.corners[2] = 99;
    require(!scene.read(outside).problem.empty(), "A triangle outside the draw's vertices was accepted.");
    require(!scene.read(Batch()).problem.empty(), "An empty batch was accepted.");
  }

  // A game draws the first triangles of a batch that holds more copies, and can end the draw within a copy.
  void testShortDraws() {
    Scene scene;
    Batch stored;
    stored.add(kTree, 0);
    stored.add(kTree, 1);
    stored.add(kTree, 2);
    const uint32_t treeTriangles = uint32_t(kTree.corners.size() / 3);
    const uint64_t tree = scene.read(stored).copies[0].mesh.hash;
    scene.models[tree] = { CopyModel::Kind::Model, kTreeModel };
    const std::map<uint32_t, Plant> plants = { { 0, { Vector3(1010.f, 5.f, -390.f) } }, { 1, { Vector3(990.f, 6.f, -420.f) } } };
    std::vector<TableCopyModel> placed;
    for (uint32_t drawn = 1; drawn <= 3 * treeTriangles; ++drawn) {
      const TableCopyBatch batch = scene.read(stored, drawn);
      require(batch.copies.size() == 3 && batch.triangles == 3 * treeTriangles, "The copies after the draw's end were not read.");
      for (const TableCopyBatch::Copy& copy : batch.copies) {
        require(copy.mesh.hash == tree && copy.mesh.triangleCount == treeTriangles, "A copy the draw ends in has another hash.");
      }
      // Slot 2 holds nothing, so only a draw that reaches it may ask for its place.
      if (drawn <= 2 * treeTriangles) {
        const uint32_t shown = (drawn + treeTriangles - 1) / treeTriangles;
        require(scene.place(batch, drawConstants(plants, kEye), kEye, placed, nullptr, drawn) == TableCopyResult::Replaced && placed.size() == shown,
                "The models are not those of the copies the draw shows.");
        requireStands(placed.back().objectToWorld, plants.at(shown - 1), "The model of a cut copy stands elsewhere.");
      }
    }

    // What follows the copies in the buffers is left out: another mesh in the same slots, or one with other vertices.
    Batch levels = stored;
    levels.add(kBush, 0);
    levels.add(kBush, 1);
    const TableCopyBatch first = scene.read(levels, 1);
    require(first.copies.size() == 3 && first.triangles == 3 * treeTriangles && first.copies[0].mesh.hash == tree,
            "The mesh after the last copy was taken for a part of it.");
    Batch others = stored;
    others.corners.insert(others.corners.end(), { 100, 101, 102 });
    require(scene.read(others, 1).copies.size() == 3 && scene.read(others, 1).copies[2].mesh.hash == tree, "A mesh with other vertices was read.");
    // A triangle across two copies matters to a draw that has it only.
    Batch joined = stored;
    joined.corners.insert(joined.corners.end(), { 0, 1, uint32_t(kTree.vertices.size()) });
    require(scene.read(joined, 3 * treeTriangles).copies.size() == 3 && scene.read(joined).copies.empty(), "A triangle after the draw's end was held against it.");
    // Two meshes in one draw make one copy per slot.
    const TableCopyBatch both = scene.read(levels);
    require(both.copies.size() == 3 && both.copies[0].mesh.triangleCount == treeTriangles + 1 && both.copies[0].mesh.hash == both.copies[1].mesh.hash &&
            both.copies[2].mesh.hash == tree, "The two meshes of a slot are not one copy.");
  }

  // A scene capture takes the vertices a draw put in the world back to the space of the mesh they belong to.
  void testSceneCapture() {
    Scene scene;
    Batch stored;
    stored.add(kTree, 0);
    stored.add(kBush, 1);
    stored.add(kTree, 2);
    stored.add(kTree, 3);
    stored.add(kTree, 4);
    const uint32_t treeTriangles = uint32_t(kTree.corners.size() / 3);
    // The third plant is mirrored, the fourth has no size, and the draw ends within the last.
    const std::map<uint32_t, Plant> plants = { { 0, { Vector3(1010.f, 5.f, -390.f), 0.4f, 1.2f } }, { 1, { Vector3(990.f, 6.f, -420.f), 2.5f, 0.7f } },
                                               { 2, { Vector3(1003.f, 4.f, -380.f), -1.f, -1.5f } }, { 3, { Vector3(1003.f, 4.f, -370.f), 0.f, 0.f } },
                                               { 4, { Vector3(1003.f, 4.f, -360.f), 0.2f, 1.f } } };
    const Mesh* const meshes[] = { &kTree, &kBush, &kTree, &kTree, &kTree };
    const uint32_t drawn = 3 * treeTriangles + 1 + 1;
    const TableCopyBatch batch = scene.read(stored, drawn);
    const Constants constants = drawConstants(plants, kEye);
    std::vector<Vector3> world;
    uint32_t firsts[5];
    for (uint32_t copy = 0; copy < 5; ++copy) {
      firsts[copy] = uint32_t(world.size());
      for (const Vector3& own : meshes[copy]->vertices) {
        world.push_back(standing(plants.at(copy), own));
      }
    }

    // The captured geometry can start at a later vertex than the draw.
    for (const uint32_t firstVertex : { 0u, uint32_t(kTree.vertices.size()) }) {
      const std::shared_ptr<PlacedMeshes> pPlaced = placedTableMeshes(batch, drawn, scene.placer, constants.data(), kEye, firstVertex);
      require(pPlaced != nullptr && pPlaced->meshes.size() == 5, "The copies have no places for a scene capture.");
      std::vector<uint32_t> captured;
      for (const uint32_t corner : stored.corners) {
        if (captured.size() < drawn * 3) {
          captured.push_back(corner);
        }
      }
      if (firstVertex != 0) {
        captured.erase(captured.begin(), captured.begin() + treeTriangles * 3);
      }
      for (uint32_t& corner : captured) {
        corner -= firstVertex;
      }
      for (uint32_t copy = firstVertex != 0 ? 1 : 0; copy < 5; ++copy) {
        const PlacedMeshes::Mesh& mesh = pPlaced->meshes[copy];
        require(mesh.hash == batch.copies[copy].mesh.hash, "A captured copy has another hash than its replacement is found under.");
        require(mesh.shown == (copy != 3) && mesh.whole == (copy != 4), "A captured copy is wrongly taken for a hidden or cut one.");
        if (!mesh.shown) {
          continue;
        }
        std::vector<uint32_t> triangles = captured;
        pPlaced->keepTriangles(copy, triangles);
        const std::vector<uint32_t>& corners = meshes[copy]->corners;
        require(triangles.size() == (mesh.whole ? corners.size() : 3), "A captured copy has triangles of another one.");
        const uint32_t first = firsts[copy];
        const OwnSpace ownSpace(mesh.objectToWorld);
        require(ownSpace.isMirrored() == (copy == 2), "A mirrored copy was not told from the others.");
        for (size_t i = 0; i < triangles.size(); ++i) {
          const uint32_t vertex = triangles[i] + firstVertex;
          require(vertex == first + corners[i], "A captured copy has other triangles than its mesh.");
          require(distance(ownSpace.position(world[vertex]), meshes[copy]->vertices[corners[i]]) < 1e-3f, "A captured vertex is not where the mesh has it.");
        }
      }
    }

    require(placedTableMeshes(TableCopyBatch(), 1, scene.placer, constants.data(), kEye, 0) == nullptr, "A batch without copies has places.");
    Constants invalid = constants;
    invalid[2][0] = std::nanf("");
    require(placedTableMeshes(batch, drawn, scene.placer, invalid.data(), kEye, 0) == nullptr, "A copy without a valid place was captured.");
  }

  void testStrip() {
    // Two quads joined by triangles without an area.
    std::vector<uint32_t> corners;
    translator::stripCorners({ 0, 1, 2, 3, 3, 4, 4, 5, 6, 7 }, corners);
    std::vector<uint64_t> rows(8, 0);
    std::fill(rows.begin() + 4, rows.end(), 1);
    std::vector<translator::MeshCopy> copies;
    uint32_t triangles = uint32_t(corners.size() / 3);
    require(translator::splitCopies(corners, triangles, rows, {}, copies) && copies.size() == 2, "A strip's joins were taken for triangles.");
    require(copies[0].triangleCount == 2 && copies[1].triangleCount == 2 && copies[0].hash == copies[1].hash, "The strip's copies differ.");
    require(copies[1].firstTriangle == 6, "The second copy starts elsewhere.");
  }

  // Draws the batch with the camera at eye, and returns the handles its models stand under.
  std::vector<uint64_t> draw(Scene& scene, translator::PlacedCopies& models, const TableCopyBatch& batch, const std::map<uint32_t, Plant>& slots,
                             const Vector3& eye, uint32_t frame, uint64_t& nextHandle, uint32_t* pFirst = nullptr) {
    std::vector<TableCopyModel> placed;
    require(scene.place(batch, drawConstants(slots, eye), eye, placed) == TableCopyResult::Replaced, "A draw was not replaced.");
    std::vector<uint64_t> handles;
    for (const TableCopyModel& model : placed) {
      const auto found = models.find(model.model, model.objectToWorld, translator::placeRounding(model.objectToWorld[3].xyz(), eye), frame, nextHandle);
      nextHandle += found.created ? 1 : 0;
      if (pFirst != nullptr) {
        *pFirst += found.first ? 1 : 0;
      }
      handles.push_back(found.handle);
    }
    return handles;
  }

  void testIdentity() {
    Scene scene;
    const Plant a { Vector3(1010.25f, 5.1f, -390.7f), 0.4f, 1.2f };
    const Plant b { Vector3(990.6f, 6.3f, -420.2f), 2.5f, 0.7f };
    const Plant c { Vector3(1010.25f, 5.1f, -388.7f), 1.4f, 1.f };
    Batch two;
    two.add(kTree, 0);
    two.add(kTree, 1);
    Batch late;
    late.add(kTree, 4);
    late.add(kTree, 5);
    const TableCopyBatch first = scene.read(two);
    const TableCopyBatch second = scene.read(late);
    scene.models[first.copies[0].mesh.hash] = { CopyModel::Kind::Model, kTreeModel };

    translator::PlacedCopies models;
    uint64_t next = 1;
    const std::vector<uint64_t> before = draw(scene, models, first, { { 0, a }, { 1, b } }, kEye, 1, next);
    require(before.size() == 2 && before[0] != before[1], "Two plants share an identity.");
    const Matrix4 held = models.get(before[0])->objectToWorld;

    // The camera moves, another batch holds the plants in other slots, and they keep their identities and exact places.
    for (uint32_t frame = 2; frame < 400; ++frame) {
      const Vector3 eye = kEye + Vector3(0.137f * float(frame), 0.011f * float(frame), -0.093f * float(frame));
      const bool swapped = frame % 3 == 0;
      const std::vector<uint64_t> now = frame % 2 == 0
        ? draw(scene, models, first, { { 0, swapped ? b : a }, { 1, swapped ? a : b } }, eye, frame, next)
        : draw(scene, models, second, { { 4, swapped ? b : a }, { 5, swapped ? a : b } }, eye, frame, next);
      require(now[swapped ? 1 : 0] == before[0] && now[swapped ? 0 : 1] == before[1], "A plant that changed its slot or batch lost its identity.");
    }
    require(models.get(before[0])->objectToWorld == held && models.size() == 2, "A plant that stands still did not keep its exact place.");

    // Two batches of one frame: the plant both draw is placed once, and the third is new.
    uint32_t firstSeen = 0;
    draw(scene, models, first, { { 0, a }, { 1, b } }, kEye, 400, next, &firstSeen);
    const std::vector<uint64_t> again = draw(scene, models, second, { { 4, a }, { 5, c } }, kEye, 400, next, &firstSeen);
    require(again[0] == before[0] && again[1] != before[0] && models.size() == 3 && firstSeen == 3, "A plant drawn twice in a frame counted twice.");

    // Two detail levels of one plant with one model, one drawn a little larger, are one entry.
    Plant larger = a;
    larger.scale *= 1.f + 3.f / 1024.f;
    firstSeen = 0;
    const std::vector<uint64_t> levels = draw(scene, models, second, { { 4, a }, { 5, larger } }, kEye, 401, next, &firstSeen);
    require(levels[0] == before[0] && levels[1] == before[0] && firstSeen == 1, "A plant between two detail levels counted twice.");
    require(models.get(before[0])->objectToWorld == held, "A detail level changed the exact place of its plant.");

    // A plant that moved or turned is another one.
    Plant moved = a;
    moved.place.x += 0.05f;
    Plant turned = a;
    turned.angle += 0.05f;
    require(draw(scene, models, first, { { 0, moved }, { 1, turned } }, kEye, 401, next)[0] != before[0], "A moved plant kept its identity.");
    require(models.size() == 5, "A turned plant kept its identity.");
    // Another model at the same place is another entry.
    require(models.find(kTreeModel + 1, held, 0.01f, 401, next++).created, "Two models share one entry.");

    require(models.erase(before[0]) && !models.erase(before[0]) && models.get(before[0]) == nullptr, "A dropped plant is still there.");
    require(models.handles().size() == models.size() && models.size() == 5, "The entries are miscounted.");
    require(draw(scene, models, first, { { 0, a }, { 1, b } }, kEye, 402, next)[0] != before[0], "A dropped plant came back under its old handle.");
  }

  constexpr uint64_t kBark = 0x1010101010101010ull;
  constexpr uint64_t kSummer = 0x2020202020202020ull;
  constexpr uint64_t kWinter = 0x3030303030303030ull;

  // Plants whose trunks with one bark are one draw, and whose leaves with one texture are another.
  struct Orchard {
    Scene scene;
    CopyParts parts;
    translator::PlacedCopies models;
    std::vector<Plant> plants;
    // By plant: the texture of its trunk, kBark if it is not given, and whether it is drawn in the far detail level.
    std::map<size_t, uint64_t> barks;
    std::map<size_t, bool> distant;
    uint64_t trunk = 0;
    uint64_t leaves = 0;
    uint64_t farTrunk = 0;
    uint64_t farLeaves = 0;
    uint64_t nextHandle = 1;
    uint32_t frame = 0;

    Orchard() {
      Batch batch;
      batch.add(kTree, 0);
      batch.add(kBush, 1);
      batch.add(kFarTree, 2);
      batch.add(kFarBush, 3);
      const TableCopyBatch read = scene.read(batch);
      trunk = read.copies[0].mesh.hash;
      leaves = read.copies[1].mesh.hash;
      farTrunk = read.copies[2].mesh.hash;
      farLeaves = read.copies[3].mesh.hash;
    }

    // Gives the mesh in one texture a model.
    void replace(uint64_t mesh, uint64_t texture, uint64_t model) {
      scene.models[mesh ^ texture] = { CopyModel::Kind::Model, model };
    }

    struct Shown {
      bool trunks = false;
      bool leaves = false;
      // The model at each plant, 0 for none.
      std::vector<uint64_t> models;
      // By plant, whether it shows a mesh of the game's own.
      std::vector<bool> own;
      // A plant shows a model and a mesh of the game's own.
      bool both = false;
    };

    // Draws the plants' trunks, and their leaves with one texture for each plant. Returns what is seen of the game's own
    // meshes, and the models.
    Shown show(const std::vector<uint64_t>& leafTextures, bool leavesFirst = false) {
      struct Queued {
        TableCopyModel model;
        float rounding = 0.f;
      };
      std::vector<Queued> queued;
      const Vector3 eye = kEye + Vector3(0.21f, 0.f, 0.13f) * float(++frame);
      Shown shown;
      shown.models.resize(plants.size());
      std::vector<bool> own(plants.size());
      const auto draw = [&](const Mesh& close, const Mesh& farther, uint64_t texture, const std::vector<size_t>& which) {
        Batch batch;
        std::map<uint32_t, Plant> slots;
        for (const size_t plant : which) {
          const uint32_t slot = uint32_t(slots.size());
          batch.add(distant[plant] ? farther : close, slot);
          slots[slot] = plants[plant];
        }
        std::vector<TableCopyModel> placed;
        if (scene.draw(scene.read(batch), texture, drawConstants(slots, eye), eye, parts, placed) != TableCopyResult::Replaced) {
          for (const size_t plant : which) {
            own[plant] = true;
          }
          return true;
        }
        for (const TableCopyModel& model : placed) {
          queued.push_back({ model, translator::placeRounding(model.objectToWorld[3].xyz(), eye) });
        }
        return false;
      };
      const auto drawTrunks = [&]() {
        std::map<uint64_t, std::vector<size_t>> byBark;
        for (size_t i = 0; i < plants.size(); ++i) {
          byBark[barks.count(i) != 0 ? barks[i] : kBark].push_back(i);
        }
        for (const auto& [texture, which] : byBark) {
          shown.trunks |= draw(kTree, kFarTree, texture, which);
        }
      };
      if (!leavesFirst) {
        drawTrunks();
      }
      std::map<uint64_t, std::vector<size_t>> byTexture;
      for (size_t i = 0; i < plants.size(); ++i) {
        byTexture[leafTextures[i]].push_back(i);
      }
      for (const auto& [texture, which] : byTexture) {
        shown.leaves |= draw(kBush, kFarBush, texture, which);
      }
      if (leavesFirst) {
        drawTrunks();
      }
      for (const Queued& entry : queued) {
        if (parts.showsOwnPart(entry.model.objectToWorld, entry.rounding)) {
          continue;
        }
        const auto found = models.find(entry.model.model, entry.model.objectToWorld, entry.rounding, frame, nextHandle);
        nextHandle += found.created ? 1 : 0;
        for (size_t i = 0; i < plants.size(); ++i) {
          if (distance(models.get(found.handle)->objectToWorld[3].xyz(), plants[i].place) < 0.05f) {
            require(shown.models[i] == 0 || shown.models[i] == entry.model.model, "Two models stand at one plant.");
            shown.models[i] = entry.model.model;
          }
        }
      }
      for (size_t i = 0; i < plants.size(); ++i) {
        shown.both |= own[i] && shown.models[i] != 0;
      }
      parts.endFrame();
      shown.own = std::move(own);
      return shown;
    }
  };

  const Plant kFirst { Vector3(1010.25f, 5.1f, -390.7f), 0.4f, 1.2f };
  const Plant kSecond { Vector3(990.6f, 6.3f, -420.2f), 2.5f, 0.7f };
  const Plant kThird { Vector3(1033.7f, 4.8f, -371.9f), 5.1f, 1.f };

  void testMeshNames() {
    // The tool that writes a mod joins the hashes in the same way.
    const CopyMesh named = translator::texturedMesh(0x0123456789abcdefull, kSummer);
    require(named.hash == 0x21036547a98bedcfull && named.alone == 0x0123456789abcdefull, "A mesh with its texture has another name.");
    require(translator::texturedMesh(5, 0).hash == 5, "A mesh without a texture has another name than the mesh alone.");

    // A replacement for the mesh with its texture comes before one for the mesh in every look.
    Orchard orchard;
    orchard.plants = { kFirst, kSecond };
    orchard.scene.models[orchard.trunk] = { CopyModel::Kind::Hidden, 0 };
    orchard.scene.models[orchard.leaves] = { CopyModel::Kind::Model, 1 };
    orchard.scene.models[orchard.leaves ^ kSummer] = { CopyModel::Kind::Model, 2 };
    orchard.show({ kSummer, kWinter });
    const Orchard::Shown shown = orchard.show({ kSummer, kWinter });
    require(!shown.trunks && !shown.leaves && shown.models == std::vector<uint64_t>({ 2, 1 }), "Two looks of a mesh did not get their own models.");

    // A replacement that keeps the original mesh does not give way to the one for every look either.
    CopyModel kept;
    kept.keepsOriginal = true;
    orchard.scene.models[orchard.leaves ^ kSummer] = kept;
    const CopyModel* pKept = orchard.scene.mods.find(translator::texturedMesh(orchard.leaves, kSummer));
    require(pKept != nullptr && *pKept == kept, "A replacement that keeps the original mesh was passed over.");
    require(orchard.scene.mods.find(translator::texturedMesh(orchard.farLeaves, kSummer)) == nullptr, "A mesh the mods do not name has a replacement.");
  }

  void testPartsOfACopy() {
    Orchard orchard;
    orchard.plants = { kFirst };
    auto& models = orchard.scene.models;
    models[orchard.trunk ^ kBark] = { CopyModel::Kind::Model, kTreeModel };
    models[orchard.leaves ^ kSummer] = { CopyModel::Kind::Model, kTreeModel };

    // The first frame does not know which parts a trunk comes with.
    Orchard::Shown shown = orchard.show({ kSummer });
    require(shown.trunks && shown.leaves && shown.models[0] == 0, "A copy was replaced before its parts were known.");
    shown = orchard.show({ kSummer });
    require(!shown.trunks && !shown.leaves && shown.models[0] == kTreeModel && orchard.models.size() == 1, "The parts of a plant were not replaced by one model.");
    // Later copies of the mesh need no such frame.
    orchard.plants.push_back(kSecond);
    shown = orchard.show({ kSummer, kSummer });
    require(!shown.trunks && !shown.leaves && shown.models[1] == kTreeModel, "A plant that came into view was not replaced at once.");

    // The season changes the leaves of the standing plants. No frame shows the model with the game's own leaves.
    for (uint32_t i = 0; i < 4; ++i) {
      if (i == 2) {
        models[orchard.leaves ^ kWinter] = {};
      }
      shown = orchard.show({ kWinter, kWinter }, i == 1);
      require(shown.leaves && shown.models == std::vector<uint64_t>({ 0, 0 }), "A plant's summer model stands with its winter leaves.");
      require(i == 0 || shown.trunks, "A plant lost its trunk in winter.");
    }
    // One plant is green again. Its trunk is in the draw of the plant that stays as it is, so both keep the game's own look.
    for (const bool leavesFirst : { false, true }) {
      for (uint32_t i = 0; i < 4; ++i) {
        shown = orchard.show({ kSummer, kWinter }, leavesFirst);
        require(shown.trunks && shown.leaves && !shown.both && shown.models == std::vector<uint64_t>({ 0, 0 }), "A plant lost a part to a model.");
      }
    }
    for (uint32_t i = 0; i < 2; ++i) {
      shown = orchard.show({ kSummer, kSummer });
    }
    require(!shown.trunks && !shown.leaves && shown.models == std::vector<uint64_t>({ kTreeModel, kTreeModel }), "The plants stayed as the game draws them.");
  }

  // The trunk has the summer model's replacement and the leaves have none, from the first frame on.
  void testWinter() {
    for (const bool leavesFirst : { false, true }) {
      Orchard orchard;
      orchard.plants = { kFirst };
      orchard.scene.models[orchard.trunk ^ kBark] = { CopyModel::Kind::Model, kTreeModel };
      orchard.scene.models[orchard.leaves ^ kSummer] = { CopyModel::Kind::Model, kTreeModel };
      orchard.scene.models[orchard.leaves ^ kWinter] = {};
      for (uint32_t i = 0; i < 6; ++i) {
        // A second plant comes into view, then a third one alone, whose trunk is known from the others.
        if (i == 2) {
          orchard.plants.push_back(kSecond);
        } else if (i == 4) {
          orchard.plants = { kThird };
        }
        const Orchard::Shown shown = orchard.show(std::vector<uint64_t>(orchard.plants.size(), kWinter), leavesFirst);
        require(shown.trunks && shown.leaves && shown.models == std::vector<uint64_t>(orchard.plants.size(), 0), "A part of a plant in winter was replaced.");
      }
      require(orchard.models.size() == 0, "A model was placed in winter.");
    }
  }

  // Two kinds of trees share the trunk and its bark, and only their leaves tell them apart.
  void testSharedTrunk() {
    constexpr uint64_t kRed = 0x4040404040404040ull;
    Orchard orchard;
    orchard.plants = { kFirst, kSecond };
    orchard.scene.models[orchard.trunk ^ kBark] = { CopyModel::Kind::Hidden, 0 };
    orchard.scene.models[orchard.leaves ^ kSummer] = { CopyModel::Kind::Model, 1 };
    orchard.scene.models[orchard.leaves ^ kRed] = { CopyModel::Kind::Model, 2 };
    orchard.show({ kSummer, kRed });
    Orchard::Shown shown = orchard.show({ kSummer, kRed });
    require(!shown.trunks && !shown.leaves && shown.models == std::vector<uint64_t>({ 1, 2 }), "The leaves did not choose the model of their tree.");
    orchard.scene.models[orchard.leaves ^ kRed] = {};
    orchard.show({ kSummer, kRed });
    for (uint32_t i = 0; i < 3; ++i) {
      // Later a tree of the kind with a model comes into view, and its leaves wait for the trunk.
      if (i == 2) {
        orchard.plants[0] = kThird;
      }
      shown = orchard.show({ kSummer, kRed });
      require(shown.trunks && shown.leaves && !shown.both && shown.models == std::vector<uint64_t>({ 0, 0 }), "A tree shows its model and the game's trunk.");
    }
    // In a draw of its own the tree with a model is replaced.
    orchard.plants = { kThird };
    orchard.show({ kSummer });
    shown = orchard.show({ kSummer });
    require(!shown.trunks && !shown.leaves && shown.models[0] == 1, "A tree waits for one that is gone.");
  }

  constexpr uint64_t kOtherBark = 0x5050505050505050ull;

  // Gives every mesh of a plant one model, but for its leaves in winter.
  void replaceInSummer(Orchard& orchard) {
    for (const uint64_t trunk : { orchard.trunk, orchard.farTrunk }) {
      orchard.replace(trunk, kBark, kTreeModel);
      orchard.replace(trunk, kOtherBark, kTreeModel);
    }
    orchard.replace(orchard.leaves, kSummer, kTreeModel);
    orchard.replace(orchard.farLeaves, kSummer, kTreeModel);
  }

  // A game draws a plant with other meshes when it is farther away. A plant that has its model keeps it when it is drawn
  // with meshes the game did not draw before, also together with a plant that comes into view.
  void testDetailLevels() {
    for (const bool leavesFirst : { false, true }) {
      Orchard orchard;
      replaceInSummer(orchard);
      orchard.plants = { kFirst };
      orchard.show({ kSummer }, leavesFirst);
      Orchard::Shown shown = orchard.show({ kSummer }, leavesFirst);
      require(!shown.own[0] && shown.models[0] == kTreeModel, "A plant with a model was not replaced.");
      orchard.plants.push_back(kSecond);
      orchard.distant = { { 0, true }, { 1, true } };
      shown = orchard.show({ kSummer, kSummer }, leavesFirst);
      require(!shown.trunks && !shown.leaves && shown.models == std::vector<uint64_t>({ kTreeModel, kTreeModel }) && orchard.models.size() == 2,
              "A new detail level brought the game's own plant back.");
    }
  }

  // The same beside a tree in winter, which has no model and lets meshes wait at new places.
  void testDetailLevelsInWinter() {
    Orchard orchard;
    replaceInSummer(orchard);
    orchard.plants = { kFirst, kSecond };
    orchard.barks[1] = kOtherBark;
    Orchard::Shown shown;
    for (uint32_t i = 0; i < 3; ++i) {
      shown = orchard.show({ kSummer, kWinter });
      require(shown.own[1] && shown.models[1] == 0, "A part of a tree in winter was replaced.");
    }
    require(!shown.own[0] && shown.models[0] == kTreeModel, "A tree in winter kept the one beside it.");
    orchard.plants.push_back(kThird);
    orchard.distant = { { 0, true }, { 2, true } };
    shown = orchard.show({ kSummer, kWinter, kSummer });
    require(!shown.own[0] && !shown.own[2] && shown.models == std::vector<uint64_t>({ kTreeModel, 0, kTreeModel }),
            "A new detail level brought the game's own plant back in winter.");
    // A tree that comes into view alone, with a trunk the game did not draw before, shows no model for a frame.
    orchard.plants = { { Vector3(1060.f, 5.f, -350.f), 1.f, 1.f } };
    orchard.barks = { { 0, kOtherBark } };
    orchard.distant = { { 0, true } };
    shown = orchard.show({ kWinter });
    require(shown.trunks && shown.leaves && shown.models[0] == 0, "A tree in winter lost its trunk.");
  }

  // The mods are loaded again while the game runs, and now have a model for the tree in winter.
  void testReload() {
    for (const bool forget : { false, true }) {
      Orchard orchard;
      orchard.plants = { kFirst };
      orchard.replace(orchard.trunk, kBark, 1);
      orchard.replace(orchard.leaves, kSummer, 1);
      orchard.show({ kWinter });
      Orchard::Shown shown = orchard.show({ kWinter });
      require(shown.own[0] && shown.models[0] == 0, "A part of a tree in winter was replaced.");

      orchard.replace(orchard.leaves, kWinter, 1);
      if (forget) {
        orchard.parts.forgetWaits();
      }
      // Another plant is drawn for a frame, then one with the first one's trunk comes into view alone.
      orchard.replace(orchard.farTrunk, kBark, 2);
      orchard.replace(orchard.farLeaves, kSummer, 2);
      orchard.plants = { kSecond };
      orchard.distant[0] = true;
      orchard.show({ kSummer });
      orchard.plants = { kThird };
      orchard.distant[0] = false;
      shown = orchard.show({ kWinter });
      require(shown.own[0] != forget && shown.models[0] == (forget ? 1 : 0), "A plant waits for a replacement that has arrived.");
    }
  }

  void testDrawsWithoutReplacements() {
    Orchard orchard;
    orchard.plants = { kFirst, kSecond };
    orchard.scene.models[orchard.trunk] = {};
    orchard.scene.models[orchard.leaves] = {};
    const uint64_t runs = orchard.scene.placer.runs();
    for (uint32_t i = 0; i < 3; ++i) {
      const Orchard::Shown shown = orchard.show({ kSummer, kWinter });
      require(shown.trunks && shown.leaves, "A draw without a replacement was replaced.");
    }
    require(orchard.scene.placer.runs() == runs && !orchard.parts.active(), "Places were worked out although nothing has a replacement.");
  }
}

int main() {
  try {
    testCopiesOfOneBatch();
    testPlainWind();
    testAnswers();
    testUnreadableBatches();
    testShortDraws();
    testSceneCapture();
    testStrip();
    testIdentity();
    testMeshNames();
    testPartsOfACopy();
    testWinter();
    testSharedTrunk();
    testDetailLevels();
    testDetailLevelsInWinter();
    testReload();
    testDrawsWithoutReplacements();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "test_table_copies passed" << std::endl;
  return 0;
}
