#pragma once

// rtx.worldSpaceCapture.drawListIntervalFrames: one line of JSON per draw of one frame, with what became of the draw and
// the material it was given, in the order the game drew. An offline check compares the lines with the draws of a frame
// recording. See documentation/WorldSpaceShaderCapture.md, "The draw list".

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dxvk::draw_list {

  struct Entry {
    // Which draw: its place in the frame and what identifies it in a recording of the same frame.
    uint32_t number = 0;
    bool indexed = false;
    bool userMemory = false;
    uint32_t primitiveType = 0;
    uint32_t primitives = 0;
    uint32_t start = 0;
    int32_t baseVertex = 0;
    uint64_t vertexShader = 0;
    uint64_t pixelShader = 0;

    // What became of it. exitLine: the line of prepareDrawBody that returned, 0 when the draw never got there.
    bool pathTraced = false;
    bool raster = false;
    bool unchanged = false;
    bool planned = false;
    uint32_t exitLine = 0;
    const char* cause = nullptr;

    // The material of a path traced draw. Stages are pixel shader samplers, -1 for none.
    int32_t colourStage = -1;
    uint64_t colourTexture = 0;
    int32_t normalStage = -1;
    // The colour texture's coordinate: the vertex buffer's own, or a vertex shader output and two of its components.
    bool hasCoordinate = false;
    bool coordinateFromInput = false;
    uint32_t coordinateOutput = 0;
    uint32_t coordinateU = 0;
    uint32_t coordinateV = 1;
    bool vertexColour = false;
    bool vertexAlpha = false;
    uint32_t colourScale = 1;
    uint32_t factor = 0xffffffff;
    // What the shader's constants leave of the texture's alpha, 0 to 255.
    uint32_t opacity = 255;
    // The draw is a particle that takes the sky's light.
    bool skyLit = false;
    bool alphaTest = false;
    uint32_t alphaTestOp = 0;
    uint32_t alphaTestReference = 0;
    bool blend = false;
    uint32_t blendSource = 0;
    uint32_t blendDestination = 0;
    int32_t cutoutStage = -1;
    uint32_t cutoutChannel = 0;
    bool water = false;
    // The stages baked as the paints of ground, one bit each. 0 for a draw that is not baked by the material probe.
    uint32_t groundPaints = 0;
    uint32_t categories = 0;

    // Resources by their identity number, which stays the same for as long as the game keeps the resource. The colour target
    // has no stage and no hash.
    struct Texture {
      uint32_t stage = 0;
      uint64_t hash = 0;
      uint64_t id = 0;
      uint32_t width = 0;
      uint32_t height = 0;
      bool renderTarget = false;
    };
    // The textures bound to the samplers the pixel shader reads.
    std::vector<Texture> textures;
    // The colour target the draw goes into. Its id is 0 when it is unknown.
    Texture target;
    // The game's own raster state, in D3D9's numbers. Only listed with a target.
    bool depthTest = false;
    bool depthWrite = false;
    bool gameBlend = false;
    uint32_t gameBlendSource = 0;
    uint32_t gameBlendDestination = 0;
    uint32_t colourWrite = 0;
  };

  inline std::string toJson(const Entry& e) {
    char text[512];
    std::string out;
    const auto add = [&](const char* format, auto... values) {
      std::snprintf(text, sizeof(text), format, values...);
      out += text;
    };
    add("{\"n\": %u, \"call\": \"%s%s\", \"type\": %u, \"prims\": %u, \"start\": %u, \"base\": %d, \"vs\": \"%016llx\", \"ps\": \"%016llx\"",
        e.number, e.indexed ? "DIP" : "DP", e.userMemory ? "UP" : "", e.primitiveType, e.primitives, e.start, e.baseVertex,
        static_cast<unsigned long long>(e.vertexShader), static_cast<unsigned long long>(e.pixelShader));
    add(", \"became\": \"%s\"", e.pathTraced ? "path traced" : e.raster ? "raster" : "left out");
    if (e.unchanged) {
      out += ", \"unchanged\": true";
    }
    add(", \"planned\": %s", e.planned ? "true" : "false");
    if (!e.pathTraced && e.exitLine != 0) {
      add(", \"line\": %u", e.exitLine);
    }
    if (e.cause != nullptr) {
      add(", \"cause\": \"%s\"", e.cause);
    }
    if (e.pathTraced && !e.unchanged) {
      add(", \"color\": %d, \"color_texture\": \"%016llx\", \"normal\": %d", e.colourStage,
          static_cast<unsigned long long>(e.colourTexture), e.normalStage);
      constexpr const char kComponents[] = "xyzw";
      if (!e.hasCoordinate) {
        out += ", \"uv\": null";
      } else if (e.coordinateFromInput) {
        out += ", \"uv\": \"input\"";
      } else {
        add(", \"uv\": \"TEXCOORD%u.%c%c\"", e.coordinateOutput, kComponents[e.coordinateU & 3], kComponents[e.coordinateV & 3]);
      }
      add(", \"vertex_color\": %s, \"vertex_alpha\": %s, \"scale\": %u, \"factor\": \"%08x\"", e.vertexColour ? "true" : "false",
          e.vertexAlpha ? "true" : "false", e.colourScale, e.factor);
      if (e.alphaTest) {
        add(", \"alpha_test\": [%u, %u]", e.alphaTestOp, e.alphaTestReference);
      }
      if (e.blend) {
        add(", \"blend\": [%u, %u]", e.blendSource, e.blendDestination);
      }
      if (e.cutoutStage >= 0) {
        add(", \"cutout\": [%d, %u]", e.cutoutStage, e.cutoutChannel);
      }
      if (e.opacity != 255) {
        add(", \"opacity\": %u", e.opacity);
      }
      if (e.water) {
        out += ", \"water\": true";
      }
      if (e.skyLit) {
        out += ", \"sky_lit\": true";
      }
      if (e.groundPaints != 0) {
        const char* separator = ", \"ground_paints\": [";
        for (uint32_t stage = 0; stage < 32; ++stage) {
          if ((e.groundPaints >> stage) & 1) {
            add("%s%u", separator, stage);
            separator = ", ";
          }
        }
        out += "]";
      }
      add(", \"categories\": %u", e.categories);
    }
    const auto resource = [&](const Entry::Texture& texture) {
      add("\"id\": %llu, \"size\": [%u, %u]", static_cast<unsigned long long>(texture.id), texture.width, texture.height);
    };
    if (e.target.id != 0) {
      out += ", \"target\": {";
      resource(e.target);
      add("}, \"state\": {\"ztest\": %u, \"zwrite\": %u, \"colorwrite\": %u", e.depthTest ? 1 : 0, e.depthWrite ? 1 : 0, e.colourWrite);
      if (e.gameBlend) {
        add(", \"blend\": [%u, %u]", e.gameBlendSource, e.gameBlendDestination);
      }
      out += "}";
    }
    if (!e.textures.empty()) {
      const char* separator = ", \"textures\": [{";
      for (const Entry::Texture& texture : e.textures) {
        add("%s\"s\": %u, \"hash\": \"%016llx\", ", separator, texture.stage, static_cast<unsigned long long>(texture.hash));
        resource(texture);
        out += texture.renderTarget ? ", \"rendered\": true}" : "}";
        separator = ", {";
      }
      out += "]";
    }
    out += "}\n";
    return out;
  }

}
