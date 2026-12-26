#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

#include "../../../src/d3d9/d3d9_mesh_place.h"

namespace dxvk {
  Logger Logger::s_instance("test_mesh_place.log");
}

namespace {
  using namespace dxvk;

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

  constexpr uint32_t kObject = 0;
  constexpr uint32_t kOffset = 20;
  constexpr uint32_t kClip = 30;
  constexpr uint32_t kWind = 40;

  // What a test shader does with the vertex position before the clip matrix.
  enum class Kind {
    Plain,        // nothing, the clip matrix holds the object's place
    Divided,      // divides it by its w
    Object,       // applies the object's matrix
    ObjectToEye,  // applies the object's matrix and takes c20 away
    Pivot,        // adds c20
    Instance,     // turns it by v2.xy, scales it by v2.z and moves it to v1
    Morph,        // adds the vertex's own offset in v1
    Bones,        // applies the matrix the vertex names in v1.x
    BlendedBones, // the same, with the row in the blend indices
    Sway,         // bends it by the matrix the vertex names in v1.y and by c20, both with the weight v1.x
  };

  // vs_2_0. r1 holds the position in the mesh's space, and r2 the one the clip matrix gets.
  DxsoVertexProgram shader(Kind kind) {
    std::vector<uint32_t> code = {
      0x05000051, 0xa00f0064, 0, 0, 0, 0,        // def c100, 0, 0, 0, 1
      0x0200001f, 0x80000000, 0x900f0000,        // dcl_position v0
    };
    const float one = 1.f;
    std::memcpy(&code[5], &one, sizeof(one));
    if (kind == Kind::Instance || kind == Kind::Morph || kind == Kind::Bones) {
      code.insert(code.end(), { 0x0200001f, 0x80010005, 0x900f0001 });  // dcl_texcoord1 v1
    }
    if (kind == Kind::BlendedBones || kind == Kind::Sway) {
      code.insert(code.end(), { 0x0200001f, 0x80000002, 0x900f0001 });  // dcl_blendindices v1
    }
    if (kind == Kind::Instance) {
      code.insert(code.end(), { 0x0200001f, 0x80020005, 0x900f0002 });  // dcl_texcoord2 v2
    }
    if (kind == Kind::Divided) {
      code.insert(code.end(), { 0x02000006, to(1, 8), from(kInput, 0, kW), 0x03000005, to(1, 7), from(kInput, 0), from(kTemp, 1, kW),
                                0x02000001, to(1, 8), from(kConst, 100, kW) });
    } else {
      code.insert(code.end(), { 0x02000001, to(1, 15), from(kInput, 0) });
    }

    switch (kind) {
    case Kind::Object:
    case Kind::ObjectToEye:
      for (uint32_t row = 0; row < 3; ++row) {
        code.insert(code.end(), { 0x03000009, to(2, 1u << row), from(kTemp, 1), from(kConst, kObject + row) });
      }
      code.insert(code.end(), { 0x02000001, to(2, 8), from(kConst, 100, kW) });
      if (kind == Kind::ObjectToEye) {
        code.insert(code.end(), { 0x03000002, to(2, 7), from(kTemp, 2), from(kConst, kOffset) | kNegate });
      }
      break;
    case Kind::Pivot:
      code.insert(code.end(), { 0x03000002, to(2, 7), from(kTemp, 1), from(kConst, kOffset), 0x02000001, to(2, 8), from(kConst, 100, kW) });
      break;
    case Kind::Instance:
      code.insert(code.end(), {
        0x03000005, to(2, 1), from(kTemp, 1, kX), from(kInput, 2, kX),
        0x04000004, to(2, 1), from(kTemp, 1, kZ), from(kInput, 2, kY), from(kTemp, 2, kX),
        0x02000001, to(2, 2), from(kTemp, 1, kY),
        0x03000005, to(2, 4), from(kTemp, 1, kZ), from(kInput, 2, kX),
        0x04000004, to(2, 4), from(kTemp, 1, kX), from(kInput, 2, kY) | kNegate, from(kTemp, 2, kZ),
        0x04000004, to(2, 7), from(kTemp, 2), from(kInput, 2, kZ), from(kInput, 1),
        0x02000001, to(2, 8), from(kConst, 100, kW),
      });
      break;
    case Kind::Morph:
      code.insert(code.end(), { 0x03000002, to(2, 7), from(kTemp, 1), from(kInput, 1), 0x02000001, to(2, 8), from(kConst, 100, kW) });
      break;
    case Kind::Sway:
      code.insert(code.end(), { 0x0200002e, 0xb0010000, from(kInput, 1, kY) });
      for (uint32_t row = 0; row < 3; ++row) {
        code.insert(code.end(), { 0x04000009, to(3, 1u << row), from(kTemp, 1), from(kConst, kWind + row) | kRelative, kAddress });
      }
      code.insert(code.end(), {
        0x03000002, to(3, 7), from(kTemp, 3), from(kTemp, 1) | kNegate,
        0x04000004, to(2, 7), from(kTemp, 3), from(kInput, 1, kX), from(kTemp, 1),
        0x04000004, to(2, 7), from(kConst, kOffset), from(kInput, 1, kX), from(kTemp, 2),
        0x02000001, to(2, 8), from(kConst, 100, kW),
      });
      break;
    case Kind::Bones:
    case Kind::BlendedBones:
      code.insert(code.end(), { 0x0200002e, 0xb0010000, from(kInput, 1, kX) });
      for (uint32_t row = 0; row < 3; ++row) {
        code.insert(code.end(), { 0x04000009, to(2, 1u << row), from(kTemp, 1), from(kConst, kObject + row) | kRelative, kAddress });
      }
      code.insert(code.end(), { 0x02000001, to(2, 8), from(kConst, 100, kW) });
      break;
    default:
      code.insert(code.end(), { 0x02000001, to(2, 15), from(kTemp, 1) });
      break;
    }
    for (uint32_t row = 0; row < 4; ++row) {
      code.insert(code.end(), { 0x03000009, 0xc0000000u | (1u << row) << 16, from(kTemp, 2), from(kConst, kClip + row) });
    }
    code.push_back(0x0000ffff);
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 0, 2 };
    return extractVertexProgram(info, DxsoCodeIter(code.data()));
  }

  Matrix4 objectMatrix(const Vector3& place, float angle, float scale) {
    const float c = std::cos(angle) * scale;
    const float s = std::sin(angle) * scale;
    return Matrix4(Vector4(c, 0.f, -s, 0.f), Vector4(0.f, scale, 0.f, 0.f), Vector4(s, 0.f, c, 0.f), Vector4(place, 1.f));
  }

  Matrix4 translation(const Vector3& place) {
    return objectMatrix(place, 0.f, 1.f);
  }

  const Vector3 kEye(1000.3f, 20.7f, -400.9f);

  struct Scene {
    DxsoVertexProgram program;
    DxsoMeshPlacer placer { program };
    std::array<std::array<float, 4>, 256> registers;
    MeshPlaceDraw draw;

    explicit Scene(Kind kind)
      : program(shader(kind)) {
      require(program.valid(), "The test's shader cannot run.");
      // Registers the shader does not read hold what another draw left.
      for (uint32_t reg = 0; reg < registers.size(); ++reg) {
        registers[reg] = { 900.f + float(reg), -700.f, 31.f * float(reg), 5.f };
      }
      draw.constants.pRegisters = registers.data();
    }

    void setRows(uint32_t first, const Matrix4& matrix, uint32_t rows) {
      for (uint32_t row = 0; row < rows; ++row) {
        registers[first + row] = { matrix[0][row], matrix[1][row], matrix[2][row], matrix[3][row] };
      }
    }

    // The matrix the capture puts in place of the game's clip matrix.
    void setCaptured(const Matrix4& matrix) {
      setRows(kClip, matrix, 4);
      draw.setMatrix(kClip, matrix);
    }

    // The same for a matrix that only adds something.
    void setCaptured(const Vector3& added) {
      setCaptured(translation(added));
      draw.constants.eye = std::array<float, 3> { added.x, added.y, added.z };
    }

    FoundMeshPlace place(const char* message) {
      FoundMeshPlace found;
      require(findMeshPlace(placer, draw, DxsoVertexInputs(), 0, found), message);
      return found;
    }
  };

  void requireSame(const Matrix4& a, const Matrix4& b, float tolerance, const char* message) {
    for (const Vector3& own : { Vector3(0.f, 0.f, 0.f), Vector3(1.f, 0.f, 0.f), Vector3(0.f, 2.f, 0.f), Vector3(-1.f, 1.f, 3.f) }) {
      require(length((a * Vector4(own, 1.f)).xyz() - (b * Vector4(own, 1.f)).xyz()) <= tolerance, message);
    }
  }

  void testOrdinaryObject() {
    const Matrix4 object = objectMatrix(Vector3(1010.f, 5.f, -390.f), 0.4f, 1.2f);
    // The game multiplies the object's matrix into the clip matrix.
    Scene joined(Kind::Plain);
    joined.setCaptured(object);
    FoundMeshPlace found = joined.place("An object the clip matrix places has no place.");
    require(found.objectToWorld == object && found.rounding == 0.f, "The place is not the object's matrix.");
    joined.draw.measured = true;
    found = joined.place("An object without its camera has no place.");
    require(found.objectToWorld == object && found.rounding > kMeasuredRounding, "A measured place claims to be exact.");

    // The game's shader applies the object's matrix, and the clip matrix is the camera's alone.
    Scene apart(Kind::Object);
    apart.setRows(kObject, object, 3);
    apart.setCaptured(Matrix4());
    found = apart.place("An object with a matrix of its own has no place.");
    requireSame(found.objectToWorld, object, 1e-3f, "An object with a matrix of its own stands elsewhere.");
    require(found.rounding == 0.f && hasVolume(found.objectToWorld), "A place made from the game's own matrix is not exact.");
    const uint64_t runs = apart.placer.runs();
    apart.place("The second draw has no place.");
    require(apart.placer.runs() == runs, "The program ran again for a draw with the same numbers.");

    // Scaled to nothing.
    apart.setRows(kObject, objectMatrix(Vector3(1010.f, 5.f, -390.f), 0.f, 0.f), 3);
    FoundMeshPlace none;
    require(!findMeshPlace(apart.placer, apart.draw, DxsoVertexInputs(), 0, none) || !hasVolume(none.objectToWorld), "An object of no size has a volume.");
  }

  // The clip matrix of an object that is moved but not turned is the camera times a translation, as that of a draw
  // whose positions are relative to the camera is.
  void testMovedButNotTurned() {
    Scene scene(Kind::Plain);
    // Without a register that holds the translation, the place is measured.
    scene.draw.measured = true;
    translator::PlacedCopies models;
    std::vector<Matrix4> found;
    const std::vector<Vector3> places = { Vector3(1010.f, 5.f, -390.f), Vector3(1012.f, 5.f, -390.f), Vector3(1010.f, 8.f, -391.f) };
    for (const Vector3& place : places) {
      scene.setCaptured(place);
      const FoundMeshPlace now = scene.place("An object that is not turned has no place.");
      requireSame(now.objectToWorld, translation(place), 1e-3f, "An object that is not turned stands elsewhere.");
      for (const Matrix4& other : found) {
        require(!translator::holdsPlace(other, now.objectToWorld, now.rounding), "An object is held at the place of another one.");
      }
      require(models.find(7, now.objectToWorld, now.rounding, 1, 1 + found.size()).created, "Two objects that are not turned share one model.");
      found.push_back(now.objectToWorld);
    }

    // The shader reads the same numbers from a register, so they are not the camera position it takes away.
    Scene pivot(Kind::Pivot);
    const Vector3 place(1010.f, 5.f, -390.f);
    pivot.registers[kOffset] = { place.x, place.y, place.z, 1.f };
    pivot.setCaptured(place);
    requireSame(pivot.place("An object with its place in a register has no place.").objectToWorld, translation(place * 2.f), 1e-3f,
                "The place of an object was taken for the camera's.");
  }

  void testCameraRelative() {
    const Matrix4 object = objectMatrix(Vector3(1010.25f, 5.1f, -390.7f), 0.4f, 1.2f);
    // The shader takes the camera position away, and the capture's matrix gives it back.
    Scene own(Kind::ObjectToEye);
    own.setRows(kObject, object, 3);
    // The game gives the object's matrix relative to the camera.
    Scene given(Kind::Object);
    std::optional<Matrix4> first;
    std::optional<Matrix4> held;
    for (uint32_t frame = 0; frame < 300; ++frame) {
      const Vector3 eye = kEye + Vector3(0.137f * float(frame), 0.011f * float(frame), -0.093f * float(frame));
      own.registers[kOffset] = { eye.x, eye.y, eye.z, 0.f };
      own.setCaptured(eye);
      const FoundMeshPlace exact = own.place("An object relative to the camera has no place.");
      requireSame(exact.objectToWorld, object, 1e-3f, "An object relative to the camera stands elsewhere.");
      require(exact.rounding == 0.f, "A place the camera is left out of is not exact.");
      first = first.value_or(exact.objectToWorld);
      require(*first == exact.objectToWorld, "The camera changed the place of an object that stands still.");

      Matrix4 relative = object;
      relative[3] = Vector4(object[3].xyz() - eye, 1.f);
      given.setRows(kObject, relative, 3);
      given.setCaptured(eye);
      const FoundMeshPlace rounded = given.place("An object given relative to the camera has no place.");
      requireSame(rounded.objectToWorld, object, 1e-2f, "An object given relative to the camera stands elsewhere.");
      held = held.value_or(rounded.objectToWorld);
      require(translator::holdsPlace(*held, rounded.objectToWorld, rounded.rounding), "Rounding moved an object that stands still.");
    }
    const FoundMeshPlace now = given.place("The last draw has no place.");
    Matrix4 moved = now.objectToWorld;
    moved[3].x += 0.05f;
    require(!translator::holdsPlace(moved, now.objectToWorld, now.rounding), "A moved object was held.");
    require(!translator::holdsPlace(objectMatrix(object[3].xyz(), 0.41f, 1.2f), now.objectToWorld, now.rounding), "A turned object was held.");
    require(!translator::holdsPlace(now.objectToWorld, now.objectToWorld, 0.f), "An exact place was held.");
  }

  void testStoredW() {
    const Matrix4 object = objectMatrix(Vector3(1010.f, 5.f, -390.f), 0.4f, 1.2f);
    Scene divided(Kind::Divided);
    divided.setCaptured(object);
    divided.draw.storesW = true;
    requireSame(divided.place("An object stored over its w has no place.").objectToWorld, object, 1e-3f, "An object stored over its w stands elsewhere.");
    require(divided.placer.dividesByW(), "The division by w was not found.");
    // The stored w scales what the matrix adds, so vertices with another w go elsewhere.
    Scene plain(Kind::Plain);
    plain.setCaptured(object);
    plain.draw.storesW = true;
    FoundMeshPlace found;
    require(!findMeshPlace(plain.placer, plain.draw, DxsoVertexInputs(), 0, found), "Vertices with a w of their own share one place.");
  }

  void testInstances() {
    constexpr uint32_t kPerInstance = 0b110;
    struct Instance {
      Vector3 place;
      float angle;
      float scale;
    };
    const std::vector<Instance> instances = { { Vector3(1010.f, 5.f, -390.f), 0.4f, 1.2f }, { Vector3(1011.f, 5.f, -391.f), 0.f, 0.f },
                                              { Vector3(1012.f, 6.f, -392.f), 2.4f, 0.8f }, { Vector3(990.f, 6.f, -392.f), 0.f, 1.f } };
    Scene scene(Kind::Instance);
    scene.setCaptured(Matrix4());
    std::vector<DxsoVertexInputs> inputs;
    for (const Instance& instance : instances) {
      DxsoVertexInputs input;
      input.fill({ 0.f, 0.f, 0.f, 1.f });
      input[1] = { instance.place.x, instance.place.y, instance.place.z, 1.f };
      input[2] = { std::cos(instance.angle), std::sin(instance.angle), instance.scale, 1.f };
      inputs.push_back(input);
    }
    std::vector<FoundMeshPlace> places;
    require(!scene.placer.placesWhole(0) && scene.placer.placesWhole(kPerInstance), "The inputs of an instance were not told from those of a vertex.");
    require(findInstancePlaces(scene.placer, scene.draw, inputs, kPerInstance, places), "The instances have no places.");
    require(places.size() == 3, "An instance scaled to nothing was kept.");
    for (size_t i = 0; i < places.size(); ++i) {
      const Instance& instance = instances[i == 0 ? 0 : i + 1];
      requireSame(places[i].objectToWorld, objectMatrix(instance.place, instance.angle, instance.scale), 1e-3f, "An instance stands elsewhere.");
    }
    inputs[2][1][0] = std::nanf("");
    require(!findInstancePlaces(scene.placer, scene.draw, inputs, kPerInstance, places), "An instance without a valid place was accepted.");
  }

  // What a scene capture gets of a draw: each mesh it holds, with the vertices that belong to it.
  void testSceneCapture() {
    const Matrix4 object = objectMatrix(Vector3(1010.f, 5.f, -390.f), 0.4f, 1.2f);
    bool measured = true;
    Scene single(Kind::Object);
    single.setRows(kObject, object, 3);
    single.setCaptured(Matrix4());
    std::shared_ptr<PlacedMeshes> pPlaced = placedDrawMeshes(single.placer, single.draw, {}, 0, 0, measured);
    require(pPlaced != nullptr && pPlaced->meshes.size() == 1 && !measured, "An object has no place for a scene capture.");
    requireSame(pPlaced->meshes[0].objectToWorld, object, 1e-3f, "A captured object stands elsewhere.");
    require(pPlaced->meshes[0].hash == 0 && pPlaced->meshes[0].shown && pPlaced->meshOf(7) == 0, "A captured object does not stand for its draw.");
    single.draw.measured = true;
    require(placedDrawMeshes(single.placer, single.draw, {}, 0, 0, measured) != nullptr && measured, "A measured place is taken for the game's.");

    constexpr uint32_t kPerInstance = 0b110;
    constexpr uint32_t kVertices = 4;
    Scene instanced(Kind::Instance);
    instanced.setCaptured(Matrix4());
    std::vector<DxsoVertexInputs> inputs(3);
    for (uint32_t i = 0; i < inputs.size(); ++i) {
      inputs[i].fill({ 0.f, 0.f, 0.f, 1.f });
      inputs[i][1] = { 1000.f + float(i), 5.f, -390.f, 1.f };
      inputs[i][2] = { 1.f, 0.f, i == 1 ? 0.f : 1.f, 1.f };
    }
    pPlaced = placedDrawMeshes(instanced.placer, instanced.draw, inputs, kPerInstance, kVertices, measured);
    require(pPlaced != nullptr && pPlaced->meshes.size() == 3, "The instances have no places for a scene capture.");
    // An instance of no size keeps its number, because the vertices of the later ones follow its own.
    require(pPlaced->meshes[0].shown && !pPlaced->meshes[1].shown && pPlaced->meshes[2].shown, "The wrong instance was left out of a scene capture.");
    requireSame(pPlaced->meshes[2].objectToWorld, translation(Vector3(1002.f, 5.f, -390.f)), 1e-3f, "A captured instance stands elsewhere.");
    std::vector<uint32_t> triangles = { 0, 1, 2, 4, 5, 6, 8, 9, 10, 8, 8, 10, 9, 10, 11 };
    pPlaced->keepTriangles(2, triangles);
    require(triangles == std::vector<uint32_t>({ 8, 9, 10, 9, 10, 11 }), "A captured instance has other triangles than its own.");
  }

  // A mesh in its own space, drawn at its place, looks as the game's vertices do in the world.
  void testOwnSpace() {
    Matrix4 stretched = objectMatrix(Vector3(1010.f, 5.f, -390.f), 0.4f, 1.f);
    stretched[0] *= 3.f;
    Matrix4 mirrored = stretched;
    mirrored[1] *= -1.f;
    const Vector3 corners[3] = { Vector3(0.5f, 0.f, 1.f), Vector3(2.f, 0.3f, -1.f), Vector3(-1.f, 4.f, 0.2f) };
    const Vector3 normal = normalize(cross(corners[1] - corners[0], corners[2] - corners[0]));
    for (const Matrix4& place : { objectMatrix(Vector3(1010.f, 5.f, -390.f), 0.4f, 1.2f), stretched, mirrored }) {
      const OwnSpace ownSpace(place);
      Vector3 world[3];
      for (uint32_t i = 0; i < 3; ++i) {
        world[i] = (place * Vector4(corners[i], 1.f)).xyz();
        require(length(ownSpace.position(world[i]) - corners[i]) < 1e-3f, "A vertex does not come back to its own space.");
      }
      const Vector3 worldNormal = normalize(cross(world[1] - world[0], world[2] - world[0]));
      const Vector3 ownNormal = ownSpace.normal(worldNormal);
      require(std::abs(length(ownNormal) - 1.f) < 1e-5f, "A normal in the mesh's own space is not of unit length.");
      // The winding of a mirrored mesh is turned over, so its front stays where the game shows it.
      require(ownSpace.isMirrored() == (place == mirrored) && dot(ownNormal, normal) * (ownSpace.isMirrored() ? -1.f : 1.f) > 0.9999f,
              "A normal does not come back to the mesh's own space.");
    }
  }

  // A plant is placed as it stands without the wind, whose constants change in every frame.
  void testSwayingPlant() {
    const Matrix4 object = objectMatrix(Vector3(1010.f, 5.f, -390.f), 0.4f, 1.2f);
    Scene scene(Kind::Sway);
    scene.setCaptured(object);
    for (uint32_t frame = 0; frame < 3; ++frame) {
      scene.setRows(kWind, objectMatrix(Vector3(float(frame), 0.f, 2.f), 0.1f * float(frame), 1.f), 3);
      scene.registers[kOffset] = { float(frame), 3.f, 0.f, 0.f };
      require(scene.place("A plant in the wind has no place.").objectToWorld == object, "A plant in the wind stands elsewhere.");
    }
    require(scene.placer.runs() == 1, "A change of the wind made the program run again.");
  }

  void testStandingDraws() {
    translator::StandingDraws draws;
    const Matrix4 here = translation(Vector3(1010.f, 5.f, -390.f));
    const Matrix4 beside = translation(Vector3(1010.005f, 5.f, -390.f));
    require(!draws.holds(7) && draws.frames(7, here, 0.01f) == 0, "A mesh that was never drawn stands somewhere.");
    for (uint32_t frame = 1; frame <= 3; ++frame) {
      draws.note(7, frame == 2 ? beside : here, 0.01f);
      draws.note(7, here, 0.01f);
      // The same mesh somewhere else in every frame.
      draws.note(7, translation(Vector3(10.f * float(frame), 0.f, 0.f)), 0.01f);
      draws.endFrame();
      require(draws.frames(7, beside, 0.01f) == frame, "The frames of a standing mesh are counted wrong.");
    }
    require(draws.frames(7, translation(Vector3(30.f, 0.f, 0.f)), 0.01f) == 1 && draws.frames(7, translation(Vector3(20.f, 0.f, 0.f)), 0.01f) == 0,
            "A moving mesh counts as standing.");
    require(draws.holds(7) && !draws.holds(8), "The wrong mesh is held.");
    draws.endFrame();
    require(!draws.holds(7) && draws.frames(7, here, 0.01f) == 0, "A mesh that is no longer drawn still stands.");
  }

  void testMeshesWithoutOnePlace() {
    for (const Kind kind : { Kind::Morph, Kind::Bones, Kind::BlendedBones }) {
      Scene scene(kind);
      scene.setCaptured(Matrix4());
      FoundMeshPlace found;
      require(!scene.placer.placesWhole(0) && !findMeshPlace(scene.placer, scene.draw, DxsoVertexInputs(), 0, found),
              "A mesh whose vertices move apart has one place.");
      bool measured = false;
      require(placedDrawMeshes(scene.placer, scene.draw, {}, 0, 0, measured) == nullptr, "A mesh whose vertices move apart is captured in its own space.");
    }
  }

  // A model without a material shows what the draw shows, so a draw with another look is another entry.
  void testLooks() {
    translator::PlacedCopies models;
    const Matrix4 place = translation(Vector3(1010.f, 5.f, -390.f));
    const uint64_t red = models.find(7, place, 0.01f, 1, 1, 100).handle;
    require(models.find(7, place, 0.01f, 1, 2, 200).created, "Two looks at one place share an entry.");
    require(models.find(7, place, 0.01f, 2, 3, 100).handle == red, "A look lost its entry.");
  }
}

int main() {
  try {
    testOrdinaryObject();
    testMovedButNotTurned();
    testCameraRelative();
    testStoredW();
    testInstances();
    testSceneCapture();
    testOwnSpace();
    testSwayingPlant();
    testMeshesWithoutOnePlace();
    testLooks();
    testStandingDraws();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "test_mesh_place passed" << std::endl;
  return 0;
}
