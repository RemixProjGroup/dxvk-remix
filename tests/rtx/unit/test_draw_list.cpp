// The lines of the draw list (d3d9_draw_list.h), which rtx.worldSpaceCapture.drawListIntervalFrames writes and an offline
// check reads.

#include <iostream>
#include <stdexcept>
#include <string>

#include "../../../src/d3d9/d3d9_draw_list.h"

namespace {
  using namespace dxvk::draw_list;

  void requireEqual(const std::string& got, const std::string& expected, const std::string& message) {
    if (got != expected) {
      throw std::runtime_error(message + "\n  got      " + got + "  expected " + expected);
    }
  }

  Entry draw() {
    Entry e;
    e.number = 12;
    e.indexed = true;
    e.primitiveType = 4;
    e.primitives = 512;
    e.start = 96;
    e.baseVertex = -3;
    e.vertexShader = 0x0123456789abcdeULL;
    e.pixelShader = 0xfedcba9876543210ULL;
    return e;
  }

  void testLeftOut() {
    Entry e = draw();
    e.planned = true;
    e.exitLine = 5790;
    // What the material would have been says nothing about a draw that is not path traced.
    e.colourStage = 3;
    requireEqual(toJson(e),
      "{\"n\": 12, \"call\": \"DIP\", \"type\": 4, \"prims\": 512, \"start\": 96, \"base\": -3, \"vs\": \"00123456789abcde\", "
      "\"ps\": \"fedcba9876543210\", \"became\": \"left out\", \"planned\": true, \"line\": 5790}\n",
      "A draw left out names the line that left it out, and no material.");
    e = draw();
    e.indexed = false;
    e.userMemory = true;
    e.raster = true;
    e.cause = "no matrix fits";
    requireEqual(toJson(e),
      "{\"n\": 12, \"call\": \"DPUP\", \"type\": 4, \"prims\": 512, \"start\": 96, \"base\": -3, \"vs\": \"00123456789abcde\", "
      "\"ps\": \"fedcba9876543210\", \"became\": \"raster\", \"planned\": false, \"cause\": \"no matrix fits\"}\n",
      "A raster draw names its cause.");
  }

  void testResources() {
    Entry e = draw();
    e.raster = true;
    e.target.id = 7;
    e.target.width = 1920;
    e.target.height = 1200;
    e.depthTest = true;
    e.gameBlend = true;
    e.gameBlendSource = 5;
    e.gameBlendDestination = 6;
    e.colourWrite = 15;
    Entry::Texture texture;
    texture.stage = 2;
    texture.hash = 0xabcULL;
    texture.id = 9;
    texture.width = texture.height = 256;
    e.textures.push_back(texture);
    texture.stage = 3;
    texture.renderTarget = true;
    e.textures.push_back(texture);
    requireEqual(toJson(e),
      "{\"n\": 12, \"call\": \"DIP\", \"type\": 4, \"prims\": 512, \"start\": 96, \"base\": -3, \"vs\": \"00123456789abcde\", "
      "\"ps\": \"fedcba9876543210\", \"became\": \"raster\", \"planned\": false, \"target\": {\"id\": 7, \"size\": [1920, 1200]}, "
      "\"state\": {\"ztest\": 1, \"zwrite\": 0, \"colorwrite\": 15, \"blend\": [5, 6]}, "
      "\"textures\": [{\"s\": 2, \"hash\": \"0000000000000abc\", \"id\": 9, \"size\": [256, 256]}, "
      "{\"s\": 3, \"hash\": \"0000000000000abc\", \"id\": 9, \"size\": [256, 256], \"rendered\": true}]}\n",
      "Every draw lists its target, its raster state and its textures.");
  }

  void testMaterial() {
    Entry e = draw();
    e.pathTraced = true;
    e.raster = true;
    e.planned = true;
    e.exitLine = 6380;
    e.colourStage = 2;
    e.colourTexture = 0xabcULL;
    e.hasCoordinate = true;
    e.coordinateOutput = 1;
    e.coordinateU = 2;
    e.coordinateV = 3;
    e.vertexColour = true;
    e.colourScale = 2;
    e.alphaTest = true;
    e.alphaTestOp = 4;
    e.alphaTestReference = 128;
    e.blend = true;
    e.blendSource = 6;
    e.blendDestination = 7;
    e.cutoutStage = 0;
    e.cutoutChannel = 3;
    e.groundPaints = 0x43;
    e.categories = 1u << 17;
    const std::string head = "{\"n\": 12, \"call\": \"DIP\", \"type\": 4, \"prims\": 512, \"start\": 96, \"base\": -3, \"vs\": \"00123456789abcde\", "
      "\"ps\": \"fedcba9876543210\", \"became\": \"path traced\"";
    requireEqual(toJson(e), head + ", \"planned\": true, \"color\": 2, \"color_texture\": \"0000000000000abc\", \"normal\": -1, "
      "\"uv\": \"TEXCOORD1.zw\", \"vertex_color\": true, \"vertex_alpha\": false, \"scale\": 2, \"factor\": \"ffffffff\", "
      "\"alpha_test\": [4, 128], \"blend\": [6, 7], \"cutout\": [0, 3], \"ground_paints\": [0, 1, 6], \"categories\": 131072}\n",
      "A path traced draw lists the material it was given, also when it is drawn raster as well.");
    e.coordinateFromInput = true;
    e.alphaTest = e.blend = false;
    e.cutoutStage = -1;
    e.groundPaints = 0;
    e.opacity = 119;
    e.water = true;
    e.skyLit = true;
    requireEqual(toJson(e), head + ", \"planned\": true, \"color\": 2, \"color_texture\": \"0000000000000abc\", \"normal\": -1, "
      "\"uv\": \"input\", \"vertex_color\": true, \"vertex_alpha\": false, \"scale\": 2, \"factor\": \"ffffffff\", "
      "\"opacity\": 119, \"water\": true, \"sky_lit\": true, \"categories\": 131072}\n", "A coordinate from the vertex buffer is told from a shader output.");
    e.unchanged = true;
    requireEqual(toJson(e), head + ", \"unchanged\": true, \"planned\": true}\n",
      "A draw kept from the last frame has no material of its own in this one.");
  }
}

int main() {
  try {
    testLeftOut();
    testResources();
    testMaterial();
  } catch (const std::exception& e) {
    std::cerr << "test_draw_list failed: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "test_draw_list passed" << std::endl;
  return 0;
}
