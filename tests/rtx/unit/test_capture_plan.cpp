#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../../src/d3d9/d3d9_capture_plan.h"
#include "../../../src/d3d9/d3d9_capture_plan_check.h"

namespace dxvk {
  Logger Logger::s_instance("test_capture_plan.log");
}

namespace {
  using namespace dxvk;
  using namespace dxvk::capture_plan;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  Constant matrix(const char* name, uint32_t first, uint32_t count = 4) {
    Constant constant { name, kFloatRegisterSet, first, count };
    constant.matrix = true;
    return constant;
  }

  DxsoConstantMask registers(std::initializer_list<std::pair<uint32_t, uint32_t>> ranges) {
    DxsoConstantMask mask = {};
    for (const auto& [first, count] : ranges) {
      addRegisters(mask, first, count);
    }
    return mask;
  }

  void declare(DxsoIsgn& signature, DxsoUsage usage, uint32_t index) {
    signature.elems[signature.elemCount++].semantic = DxsoSemantic { usage, index };
  }

  // A vertex shader with every kind of constant a plan looks for.
  struct Shader {
    ConstantTable ctab = {
      matrix("viewProj", 0),
      matrix("view", 4),
      matrix("proj", 8),
      matrix("world", 12, 3),
      matrix("worldView", 16),
      { "tint", kFloatRegisterSet, 20, 1 },
      { "wind", kFloatRegisterSet, 21, 2 },
      { "bones", kFloatRegisterSet, 30, 60 },
      { "useWind", kBoolRegisterSet, 3, 1 },
      { "time", kFloatRegisterSet, 23, 1 },
    };
    DxsoIsgn inputs;
    DxsoIsgn outputs;
    DxsoOutputConstants outputConstants;
    DxsoDefinedConstants literals = { { 100, {} }, { 255, {} } };

    Shader() {
      declare(inputs, DxsoUsage::Position, 0);
      declare(inputs, DxsoUsage::Normal, 0);
      declare(outputs, DxsoUsage::Position, 0);
      declare(outputs, DxsoUsage::Texcoord, 0);
      declare(outputs, DxsoUsage::Texcoord, 5);
      declare(outputs, DxsoUsage::Color, 1);
      // The position reads the combined matrix and one row of worldView.
      outputConstants.valid = true;
      DxsoOutputConstants::Output position;
      position.semantic = DxsoSemantic { DxsoUsage::Position, 0 };
      position.registers = registers({ { 0, 4 }, { 18, 1 } });
      outputConstants.outputs.push_back(position);
    }

    VertexShaderView view() const {
      VertexShaderView view { ctab, inputs, outputs, outputConstants, literals };
      view.takesNormal = true;
      view.normalUsage = DxsoUsage::Texcoord;
      view.normalIndex = 5;
      return view;
    }
  };

  const ConstantTable kPixelTable = {
    { "diffuse", kSamplerRegisterSet, 0, 1 },
    { "mask", kSamplerRegisterSet, 1, 1 },
    { "bump", kSamplerRegisterSet, 2, 1 },
    { "shine", kSamplerRegisterSet, 3, 1 },
    { "glow", kSamplerRegisterSet, 4, 1 },
    { "late", kSamplerRegisterSet, kNamedStages, 1 },
    { "mask2", kFloatRegisterSet, 5, 1 },
    { "strength", kFloatRegisterSet, 6, 1 },
  };

  OptionValues allOptions() {
    OptionValues options;
    options.autoDetect = true;
    options[NameOption::Camera] = "viewProj, missing ,view,proj";
    options[NameOption::SharedCamera] = "\tviewProj";
    options[NameOption::Substitute] = "worldView=world, view = missing,broken,missing=world";
    options[NameOption::Unproject] = "missing,time";
    options[NameOption::ObjectToView] = "worldView";
    options[NameOption::BoolGated] = "wind:useWind,tint:missing";
    options[NameOption::Ignored] = "time,missing";
    options[NameOption::WorldToView] = "view";
    options[NameOption::ViewToProjection] = "proj";
    options[NameOption::WorldToProjection] = "viewProj";
    options[NameOption::ObjectToWorld] = "world";
    options[NameOption::LampColor] = "tint";
    options[NameOption::OpacitySamplers] = "late,mask2,mask";
    options[NameOption::NormalSamplers] = "bump";
    options[NameOption::GlossSamplers] = "shine";
    options[NameOption::EmissiveSamplers] = "glow";
    options[NameOption::EmissiveColor] = "missing,glow,strength,mask2";
    return options;
  }

  DxsoInputReach cutout() {
    DxsoInputReach reach;
    reach.valid = true;
    reach.colour.samplers = 0b0101;
    reach.colour.texelColours = 0b0001;
    reach.alpha.samplers = 0b0110;
    reach.kill.samplers = 0b1001;
    return reach;
  }

  void requireSame(const char* pDifference, const std::string& message) {
    require(pDifference == nullptr, message + " The check names " + (pDifference != nullptr ? pDifference : "nothing") + ".");
  }

  void testLists() {
    require(splitNameList(" a, b\t,, c ") == std::vector<std::string>({ "a", "b", "c" }), "A list of names was not split and trimmed.");
    require(splitNameList("").empty() && splitNameList(" , ").empty(), "An empty list has names.");
    require(splitPairList("a = b, c, d=e=f", '=') == NamePairs({ { "a", "b" }, { "d", "e=f" } }), "A list of pairs was not split.");
  }

  void testVertexPlan() {
    const Shader shader;
    const ConstantTable& ctab = shader.ctab;
    const OptionValues options = allOptions();
    const VertexPlan plan = buildVertexPlan(shader.view(), Names(options));
    requireSame(findDifference(plan, shader.view(), options), "A new plan differs from the searches.");

    require(plan.pWorldToProjection == &ctab[0] && plan.pWorldToView == &ctab[1] && plan.pViewToProjection == &ctab[2] &&
            plan.pObjectToWorld == &ctab[3] && plan.pLampColor == &ctab[5], "A single constant is wrong.");
    require(plan.camera.size() == 3 && plan.camera[0].pConstant == &ctab[0] && plan.camera[0].worldToProjection && !plan.camera[0].worldToView &&
            plan.camera[1].pConstant == &ctab[1] && plan.camera[1].worldToView && plan.camera[2].pConstant == &ctab[2] &&
            plan.camera[2].viewToProjection, "The camera constants are not those of the list, in its order.");
    require(plan.sharedCamera == std::vector<const Constant*>({ &ctab[0] }), "The shared camera is wrong.");
    require(plan.objectToView == std::vector<const Constant*>({ &ctab[4] }), "The object-to-view constant is wrong.");
    require(plan.substitutes.size() == 2 && plan.substitutes[0].pTarget == &ctab[4] && plan.substitutes[0].pSource == &ctab[3] &&
            plan.substitutes[0].sourceIsObjectToWorld && !plan.substitutes[0].sharedTarget && plan.substitutes[1].pTarget == &ctab[1] &&
            plan.substitutes[1].pSource == nullptr, "The substitutes are wrong.");
    require(plan.unproject, "A constant of the unproject list was not found.");
    require(plan.pLargestArray == &ctab[7] && !plan.namesNoMatrix, "The bones are not the largest array.");

    require(plan.positionAnalyzed && plan.position == registers({ { 0, 4 }, { 18, 1 } }), "The position's registers are wrong.");
    require(plan.matrices == std::vector<const Constant*>({ &ctab[0], &ctab[1], &ctab[2], &ctab[4] }), "The four-register matrices are wrong.");
    require(plan.positionMatrices == std::vector<const Constant*>({ &ctab[0], &ctab[4] }), "The matrices that reach the position are wrong.");

    require(writesOutput(plan.texcoordOutputs, 0) && writesOutput(plan.texcoordOutputs, 5) && !writesOutput(plan.texcoordOutputs, 1) &&
            writesOutput(plan.colorOutputs, 1) && !writesOutput(plan.colorOutputs, 0) && !writesOutput(plan.texcoordOutputs, 32),
            "The outputs are wrong.");
    require(plan.capturesNormal && plan.normalUsage == DxsoUsage::Texcoord && plan.normalIndex == 5 && !plan.writesNormal &&
            plan.readsNormal && plan.readsFrame, "The normals are wrong.");
    require(plan.literals == registers({ { 100, 1 }, { 255, 1 } }), "The literals are wrong.");
  }

  void testLeftOutRegisters() {
    const Shader shader;
    const VertexPlan plan = buildVertexPlan(shader.view(), Names(allOptions()));
    const auto declared = registers({ { 0, 15 }, { 16, 7 }, { 23, 1 }, { 30, 60 } });
    for (uint32_t reg = 0; reg < kFloatRegisters; ++reg) {
      const bool on = hasRegister(plan.unhashedRegisters([](uint32_t boolRegister) { return boolRegister == 3; }), reg);
      const bool off = hasRegister(plan.unhashedRegisters([](uint32_t) { return false; }), reg);
      const bool left = !hasRegister(declared, reg) || reg == 23;
      require(on == left, "c" + std::to_string(reg) + " is wrong with the bool on.");
      require(off == (left || reg == 21 || reg == 22), "c" + std::to_string(reg) + " is wrong with the bool off.");
    }
    // The bool of tint is not in the table, so tint always counts.
    require(plan.gated.size() == 2 && plan.gated[1].boolRegister == kNoRegister, "A missing bool has a register.");

    // A table with traced matrices alone declares nothing, so no register is left out.
    Shader stripped;
    stripped.ctab = { matrix("viewProj", 0) };
    stripped.ctab[0].matrix = false;
    stripped.ctab[0].traced = true;
    const VertexPlan traced = buildVertexPlan(stripped.view(), Names(allOptions()));
    require(traced.pWorldToProjection == &stripped.ctab[0] && traced.unhashed == DxsoConstantMask {}, "A traced matrix counts as a declaration.");
    stripped.ctab.clear();
    const VertexPlan bare = buildVertexPlan(stripped.view(), Names(allOptions()));
    require(bare.unhashed == DxsoConstantMask {} && !bare.namesNoMatrix && bare.camera.empty(), "A shader without a table has answers.");
    requireSame(findDifference(bare, stripped.view(), allOptions()), "The plan of a shader without a table differs.");
  }

  void testLimits() {
    // Constants past the last register, as software vertex processing allows.
    Shader shader;
    shader.ctab = { matrix("viewProj", 254), matrix("view", 300), { "time", kFloatRegisterSet, 250, 100 }, { "tint", kSamplerRegisterSet, 7, 1 } };
    shader.literals = { { 300, {} } };
    shader.outputConstants.valid = false;
    OptionValues options = allOptions();
    const VertexPlan plan = buildVertexPlan(shader.view(), Names(options));
    requireSame(findDifference(plan, shader.view(), options), "The plan of constants past the last register differs.");
    require(plan.matrices.empty() && plan.pWorldToView == &shader.ctab[1], "A matrix past the last register is listed.");
    require(plan.literals == DxsoConstantMask {}, "A literal past the last register is listed.");
    require(!plan.positionAnalyzed && plan.position == DxsoConstantMask {}, "An unanalysed shader has position registers.");
    require(hasRegister(plan.unhashed, 250) && hasRegister(plan.unhashed, 255) && !hasRegister(plan.unhashed, 256), "The last registers are wrong.");

    // Without the analysis, every matrix may reach the position.
    Shader unknown;
    unknown.outputConstants.valid = false;
    const VertexPlan all = buildVertexPlan(unknown.view(), Names(options));
    require(all.positionMatrices == all.matrices && all.matrices.size() == 4, "An unanalysed shader lost a matrix.");
  }

  void testPixelPlan() {
    const DxsoInputReach reach = cutout();
    const OptionValues options = allOptions();
    const PixelPlan plan = buildPixelPlan(kPixelTable, reach, Names(options));
    requireSame(findDifference(plan, kPixelTable, reach, options), "A new pixel plan differs from the searches.");
    // "late" is past the stages names are looked for in, and "mask2" is not a sampler.
    require(plan.opacityStage == 1 && plan.normalStage == 2 && plan.glossStage == 3 && plan.emissiveStage == 4, "A sampler's stage is wrong.");
    require(plan.cutSamplers == 0b1011 && plan.leafSamplers == 0b0001 && plan.colouredCutSamplers == 0b0101, "The cut's samplers are wrong.");
    // "glow" is a sampler and no constant.
    require(plan.emissiveColor == 6, "The constant of the emission map is wrong.");
    const PixelPlan none = buildPixelPlan({}, DxsoInputReach {}, Names(options));
    require(none.opacityStage == kNoStage && none.emissiveColor == kNoRegister && none.cutSamplers == 0, "A shader without a table has a sampler.");
  }

  // The check has to see an error in any answer.
  void testCheckSeesEveryAnswer() {
    const Shader shader;
    const OptionValues options = allOptions();
    const VertexPlan right = buildVertexPlan(shader.view(), Names(options));
    const Constant* pOther = &shader.ctab[9];
    const std::vector<std::pair<const char*, std::function<void(VertexPlan&)>>> errors = {
      { "pWorldToProjection", [&](VertexPlan& p) { p.pWorldToProjection = nullptr; } },
      { "pWorldToView", [&](VertexPlan& p) { p.pWorldToView = pOther; } },
      { "pViewToProjection", [&](VertexPlan& p) { p.pViewToProjection = pOther; } },
      { "pObjectToWorld", [&](VertexPlan& p) { p.pObjectToWorld = pOther; } },
      { "pLampColor", [&](VertexPlan& p) { p.pLampColor = nullptr; } },
      { "camera missing", [&](VertexPlan& p) { p.camera.pop_back(); } },
      { "camera extra", [&](VertexPlan& p) { p.camera.push_back(p.camera.back()); } },
      { "camera constant", [&](VertexPlan& p) { p.camera[1].pConstant = pOther; } },
      { "camera worldToProjection", [&](VertexPlan& p) { p.camera[1].worldToProjection = true; } },
      { "camera worldToView", [&](VertexPlan& p) { p.camera[1].worldToView = false; } },
      { "camera viewToProjection", [&](VertexPlan& p) { p.camera[1].viewToProjection = true; } },
      { "sharedCamera missing", [&](VertexPlan& p) { p.sharedCamera.clear(); } },
      { "sharedCamera constant", [&](VertexPlan& p) { p.sharedCamera[0] = pOther; } },
      { "substitute missing", [&](VertexPlan& p) { p.substitutes.pop_back(); } },
      { "substitute target", [&](VertexPlan& p) { p.substitutes[0].pTarget = pOther; } },
      { "substitute source", [&](VertexPlan& p) { p.substitutes[1].pSource = pOther; } },
      { "substitute sharedTarget", [&](VertexPlan& p) { p.substitutes[0].sharedTarget = true; } },
      { "substitute sourceIsObjectToWorld", [&](VertexPlan& p) { p.substitutes[0].sourceIsObjectToWorld = false; } },
      { "objectToView", [&](VertexPlan& p) { p.objectToView.push_back(pOther); } },
      { "gated registers", [&](VertexPlan& p) { p.gated[0].registers = {}; } },
      { "gated bool", [&](VertexPlan& p) { p.gated[0].boolRegister = 4; } },
      { "gated missing bool", [&](VertexPlan& p) { p.gated[1].boolRegister = 0; } },
      { "unproject", [&](VertexPlan& p) { p.unproject = false; } },
      { "unhashed", [&](VertexPlan& p) { p.unhashed[3] ^= uint64_t(1) << 63; } },
      { "literals", [&](VertexPlan& p) { p.literals[1] ^= 1; } },
      { "positionAnalyzed", [&](VertexPlan& p) { p.positionAnalyzed = false; } },
      { "position", [&](VertexPlan& p) { p.position[0] ^= 1; } },
      { "matrices", [&](VertexPlan& p) { p.matrices.pop_back(); } },
      { "positionMatrices", [&](VertexPlan& p) { p.positionMatrices.pop_back(); } },
      { "namesNoMatrix", [&](VertexPlan& p) { p.namesNoMatrix = true; } },
      { "pLargestArray", [&](VertexPlan& p) { p.pLargestArray = nullptr; } },
      { "texcoordOutputs", [&](VertexPlan& p) { p.texcoordOutputs ^= 2; } },
      { "colorOutputs", [&](VertexPlan& p) { p.colorOutputs ^= 1; } },
      { "writesNormal", [&](VertexPlan& p) { p.writesNormal = true; } },
      { "capturesNormal", [&](VertexPlan& p) { p.capturesNormal = false; } },
      { "normalUsage", [&](VertexPlan& p) { p.normalUsage = DxsoUsage::Normal; } },
      { "normalIndex", [&](VertexPlan& p) { p.normalIndex = 0; } },
      { "readsNormal", [&](VertexPlan& p) { p.readsNormal = false; } },
      { "readsFrame", [&](VertexPlan& p) { p.readsFrame = false; } },
    };
    for (const auto& [name, damage] : errors) {
      VertexPlan wrong = right;
      damage(wrong);
      require(findDifference(wrong, shader.view(), options) != nullptr, std::string("The check does not see a wrong ") + name + ".");
    }

    const DxsoInputReach reach = cutout();
    const PixelPlan pixel = buildPixelPlan(kPixelTable, reach, Names(options));
    for (uint32_t PixelPlan::* pAnswer : { &PixelPlan::opacityStage, &PixelPlan::normalStage, &PixelPlan::glossStage, &PixelPlan::emissiveStage, &PixelPlan::emissiveColor,
                                           &PixelPlan::cutSamplers, &PixelPlan::leafSamplers, &PixelPlan::colouredCutSamplers }) {
      PixelPlan wrong = pixel;
      wrong.*pAnswer ^= 1;
      require(findDifference(wrong, kPixelTable, reach, options) != nullptr, "The check does not see a wrong pixel shader answer.");
    }
  }

  void testOptionWatch() {
    OptionValues current = allOptions();
    uint32_t reads = 0;
    const auto read = [&]() {
      ++reads;
      return current;
    };
    OptionWatch watch;
    require(watch.version() == 0 && !watch.isCurrent(0), "A watch is current before it read the options.");
    require(watch.refresh(7, read) && watch.version() == 1 && watch.values() == current && watch.isCurrent(7), "The first refresh did not read.");
    require(!watch.refresh(7, read) && reads == 1, "The options were read again though none changed.");
    require(!watch.isCurrent(8), "A changed option was not noticed.");
    require(!watch.refresh(8, read) && reads == 2 && watch.version() == 1 && watch.isCurrent(8), "Another option's change made the plans stale.");

    // Every value counts, and the plans built before it changed are wrong for at least one of these shaders.
    uint64_t generation = 8;
    const Shader shader;
    const DxsoInputReach reach = cutout();
    for (size_t option = 0; option < kNameOptions; ++option) {
      const VertexPlan vertex = buildVertexPlan(shader.view(), watch.names());
      const PixelPlan pixel = buildPixelPlan(kPixelTable, reach, watch.names());
      const uint32_t version = watch.version();
      const std::string old = current.names[option];
      current.names[option] = "nothing";
      const std::string number = std::to_string(option);
      require(findDifference(vertex, shader.view(), current) != nullptr || findDifference(pixel, kPixelTable, reach, current) != nullptr,
              "The check does not see an outdated plan after name option " + number + " changed.");
      require(watch.refresh(++generation, read) && watch.version() == version + 1, "The change of name option " + number + " was not noticed.");
      requireSame(findDifference(buildVertexPlan(shader.view(), watch.names()), shader.view(), current), "The vertex plan of new options differs.");
      requireSame(findDifference(buildPixelPlan(kPixelTable, reach, watch.names()), kPixelTable, reach, current), "The pixel plan of new options differs.");
      current.names[option] = old;
      require(watch.refresh(++generation, read), "The change back of name option " + number + " was not noticed.");
    }
    current.autoDetect = false;
    require(watch.refresh(++generation, read), "The change of autoDetect was not noticed.");

    // A change that lands while the values are read has a later generation, so the next refresh reads again.
    const uint64_t before = ++generation;
    current[NameOption::Camera] = "view";
    require(watch.refresh(before, [&]() {
      const OptionValues values = current;
      current[NameOption::Camera] = "proj";
      ++generation;
      return values;
    }), "The change was not noticed.");
    require(watch.values()[NameOption::Camera] == "view" && !watch.isCurrent(generation), "A change during the read was lost.");
    require(watch.refresh(generation, read) && watch.values()[NameOption::Camera] == "proj", "A change during the read was not taken.");
  }

  void testPairs() {
    std::unordered_map<ShaderPair, int, ShaderPairHash> pairs;
    pairs[{ 1, 2 }] = 1;
    pairs[{ 2, 1 }] = 2;
    pairs[{ 1, 0 }] = 3;
    require(pairs.size() == 3 && pairs[{ 1, 2 }] == 1 && pairs[{ 2, 1 }] == 2, "Two pairs share an entry.");
    require(ShaderPairHash()({ 1, 2 }) != ShaderPairHash()({ 2, 1 }) && ShaderPairHash()({ 5, 5 }) != 0, "Swapped or equal hashes collide.");
  }

  void testNamedColour() {
    const ConstantTable ctab = {
      { "Shallow", kFloatRegisterSet, 2, 1 },
      { "Deep", kFloatRegisterSet, 3, 1 },
      { "Amounts", kFloatRegisterSet, 1, 1 },
      { "Broken", kFloatRegisterSet, 0, 1 },
      { "Beyond", kFloatRegisterSet, 9, 1 },
      { "Picture", kSamplerRegisterSet, 1, 1 },
    };
    Vector4 values[4] = {};
    values[0] = Vector4(std::numeric_limits<float>::quiet_NaN(), 0.f, 0.f, 0.f);
    values[1] = Vector4(500.f, 0.f, 0.5f, -1.f);
    values[2] = Vector4(0.2f, 0.4f, 3.f, 1.f);
    values[3] = Vector4(0.f, 0.2f, 0.f, 1.f);
    const auto read = [&](const std::vector<std::string>& names, const char* pShare) { return namedColour(ctab, names, pShare, values, 4); };

    const auto both = read({ "Shallow", "Deep", "Missing" }, "Amounts.z");
    require(both.has_value() && both->share == 0.5f, "The share is not the named component.");
    require(std::fabs(both->colour[0] - 0.1f) < 1e-6f && std::fabs(both->colour[1] - 0.3f) < 1e-6f && both->colour[2] == 1.f,
            "The colour is not the mean of the names the shader has, up to 1.");
    require(read({ "Deep" }, "Amounts.x")->share == 1.f && read({ "Deep" }, "Amounts.w")->share == 0.f, "The share is not kept between 0 and 1.");
    require(!read({ "Missing" }, "Amounts.z") && !read({}, "Amounts.z") && !read({ "Beyond" }, "Amounts.z"), "A colour without a register was taken.");
    require(!read({ "Deep" }, "Amounts") && !read({ "Deep" }, "Amounts.q") && !read({ "Deep" }, "Amounts.zz") && !read({ "Deep" }, "") &&
            !read({ "Deep" }, "Picture.x"), "A share without a component or a register was taken.");
    require(!read({ "Broken" }, "Amounts.z") && !read({ "Deep" }, "Broken.x"), "A value that is not finite was taken.");
  }
}

int main() {
  try {
    testLists();
    testVertexPlan();
    testLeftOutRegisters();
    testLimits();
    testPixelPlan();
    testCheckSeesEveryAnswer();
    testOptionWatch();
    testPairs();
    testNamedColour();
  } catch (const std::exception& e) {
    std::cerr << "test_capture_plan failed: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "test_capture_plan passed" << std::endl;
  return 0;
}
