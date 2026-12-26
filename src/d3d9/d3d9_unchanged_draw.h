#pragma once

// Draws that need no preparation because nothing they read changed (rtx.worldSpaceCapture.skipUnchangedDraws).
// See documentation/WorldSpaceShaderCapture.md, "Draws that did not change".
// Pure logic without runtime types, so it can be unit tested (tests/rtx/unit/test_unchanged_draw.cpp).

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dxvk::unchanged_draw {

  // A set of float constant registers, one bit each.
  using RegisterMask = std::array<uint64_t, 4>;
  // A set of components of those registers, one bit each at register * 4 + component.
  using ComponentMask = std::array<uint64_t, 16>;

  // Adds one component, given as register times 4 plus the component.
  inline void addComponent(ComponentMask& mask, uint32_t component) {
    if (component / 64 < mask.size()) {
      mask[component / 64] |= uint64_t(1) << (component % 64);
    }
  }

  // Adds all four components of a register.
  inline void addRegister(ComponentMask& mask, uint32_t reg) {
    if (reg / 16 < mask.size()) {
      mask[reg / 16] |= uint64_t(0xf) << ((reg % 16) * 4);
    }
  }

  // The constants a draw was prepared with, limited to the components its preparation read.
  class ConstantRecord {
  public:
    // Takes the components of read from the first count registers at pRegisters, four floats each.
    // Components of the registers in left are not taken.
    void take(const float* pRegisters, uint32_t count, const ComponentMask& read, const RegisterMask& left = {}) {
      m_entries.clear();
      for (uint32_t reg = 0; reg < count && reg < 256; ++reg) {
        const uint32_t components = uint32_t(read[reg / 16] >> ((reg % 16) * 4)) & 0xfu;
        if (components == 0 || ((left[reg / 64] >> (reg % 64)) & 1u)) {
          continue;
        }
        Entry entry;
        entry.reg = uint16_t(reg);
        entry.components = uint16_t(components);
        std::memcpy(entry.value.data(), pRegisters + size_t(reg) * 4, sizeof(entry.value));
        m_entries.push_back(entry);
      }
    }

    // Returns the first component that holds other bits than when it was taken, as register times 4 plus component.
    // Returns -1 when none does. Registers past count count as changed.
    int32_t firstChanged(const float* pRegisters, uint32_t count) const {
      for (const Entry& entry : m_entries) {
        if (entry.reg >= count) {
          return entry.reg * 4;
        }
        std::array<uint32_t, 4> value;
        std::memcpy(value.data(), pRegisters + size_t(entry.reg) * 4, sizeof(value));
        for (uint32_t c = 0; c < 4; ++c) {
          if (((entry.components >> c) & 1u) && value[c] != entry.value[c]) {
            return int32_t(entry.reg * 4 + c);
          }
        }
      }
      return -1;
    }

    size_t size() const {
      return m_entries.size();
    }

  private:
    struct Entry {
      uint16_t reg = 0;
      uint16_t components = 0;
      std::array<uint32_t, 4> value = {};
    };
    std::vector<Entry> m_entries;
  };

  // A skipped draw is prepared in full again after this many frames at the latest, so that something its key does not
  // hold shows after a moment. The draws are spread over the second half of the interval.
  constexpr uint32_t kRefreshFrames = 64;

  inline uint32_t refreshFrame(uint32_t frame, uint64_t key) {
    return frame + kRefreshFrames / 2 + uint32_t((key >> 17) % (kRefreshFrames / 2));
  }

  // A draw that was not drawn for this many frames is forgotten, with the captured vertices it holds.
  constexpr uint32_t kForgetFrames = 16;

  // How the full preparation of a pass over a surface ended before ray tracing.
  enum class PassEnd : uint8_t {
    None,          // it did not, or by a rule that is asked anew in every frame
    AddsNothing,   // its constants make the colour it adds black
    LightingOnly,  // it adds light to a surface whose opaque pass holds only light
    NoAlbedo,      // its pixel shader reads no texture that can be the surface's colour
    RepeatedLight, // it adds light to a mesh that an earlier pass of the frame showed
    RepeatedPass   // an earlier pass of the frame showed the mesh
  };

  // What a pass's constants and the passes before it in the frame say about it. Everything else that ends a pass follows
  // from the buffers, textures and states it is drawn with.
  struct PassState {
    bool addsNothing = false;
    bool lightingOnly = false;
    bool drawnBefore = false;
    bool joinsLayers = false; // the mesh is shown with layers, which the pass can become one of
  };

  // Returns true when a pass that ended this way ends the same way now. The full preparation asks its rules in this order.
  inline bool endsAlike(PassEnd end, const PassState& now) {
    if (end == PassEnd::AddsNothing || now.addsNothing) {
      return end == PassEnd::AddsNothing && now.addsNothing;
    }
    if (end == PassEnd::LightingOnly || now.lightingOnly) {
      return end == PassEnd::LightingOnly && now.lightingOnly;
    }
    switch (end) {
    case PassEnd::NoAlbedo:
      return true;
    case PassEnd::RepeatedLight:
      return now.drawnBefore;
    case PassEnd::RepeatedPass:
      return now.drawnBefore && !now.joinsLayers;
    default:
      return false;
    }
  }

  // Why a draw was prepared in full. The first cases can never be skipped, the later ones held a record that did not fit.
  enum class Reason : uint8_t {
    Skipped,         // the draw was skipped
    SkippedPass,     // the draw is a pass that ended before ray tracing again, without a full preparation
    NotSimple,       // without depth writes, or without both shaders
    Shader,          // the shader's camera is not found through the one combined matrix, or could not be analysed
    Source,          // a buffer the game refills, or a texture it renders
    Camera,          // the frame's camera is not known yet, or the draw's camera is none
    Inset,           // a view inside the picture
    New,             // no record for these buffers, textures and states
    Place,           // records exist, but none at this place
    VertexConstants, // a constant that reaches the captured vertices changed
    PixelConstants,  // a constant the material was read with changed
    Refresh,         // the record is due for a full preparation
    Repeat,          // another pass drew the mesh first
    PassOrder,       // the passes before it or its own colour changed what becomes of it
    Ground,          // the surface is a candidate for the ground bake that is or can become ground
    Probe,           // the material probe measures the draw
    Scene,           // the scene does not hold the object unchanged
    Check,           // prepared in full to compare it with the record
    Count
  };

  inline const char* reasonName(Reason reason) {
    switch (reason) {
    case Reason::Skipped:         return "skipped";
    case Reason::SkippedPass:     return "skipped passes";
    case Reason::NotSimple:       return "without depth writes or shaders";
    case Reason::Shader:          return "shader without one camera matrix";
    case Reason::Source:          return "refilled buffer or rendered texture";
    case Reason::Camera:          return "camera not known yet";
    case Reason::Inset:           return "inset view";
    case Reason::New:             return "new draw or state";
    case Reason::Place:           return "new place";
    case Reason::VertexConstants: return "vertex constants";
    case Reason::PixelConstants:  return "pixel constants";
    case Reason::Refresh:         return "refresh";
    case Reason::Repeat:          return "repeated mesh";
    case Reason::PassOrder:       return "other passes before it";
    case Reason::Ground:          return "ground";
    case Reason::Probe:           return "material measurement";
    case Reason::Scene:           return "scene update";
    case Reason::Check:           return "check";
    default:                      return "unknown";
    }
  }

  // The outcomes of the draws since the last log line, and which constants changed how often.
  struct Account {
    std::array<uint32_t, size_t(Reason::Count)> draws = {};
    std::map<std::pair<bool, uint32_t>, uint32_t> constants; // by pixel shader or not, and register times 4 plus component
    std::map<std::string, uint32_t> refusals; // prepared draws that got no record, by why
    uint32_t frames = 0;
    uint32_t recorded = 0;
    uint32_t checked = 0;
    uint32_t mismatches = 0;

    void add(Reason reason) {
      ++draws[size_t(reason)];
    }

    void addConstant(bool pixelShader, uint32_t component) {
      ++constants[{ pixelShader, component }];
    }

    void addRefusal(const char* pReason) {
      ++refusals[pReason];
    }
  };

}
