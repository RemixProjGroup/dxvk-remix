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
#pragma once

// Translator toolkit: what a frontend's two threads exchange. The thread that sees the game's draws decides per draw
// and collects the frame's commands in a FrameBatch. The render thread applies the batch once per frame and answers
// through the Channel.

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "fog_order.h"
#include "../../util/util_bounding_box.h"
#include "../../util/util_matrix.h"

namespace dxvk {
  struct LayeredSurfaceDesc;
  struct LegacyMaterialData;

  namespace translator {

    // The names a mesh replacement of a copy can have, in the order they are looked up (frontend::AssetKeys).
    struct CopyMesh {
      // The mesh with the colour texture of its draw.
      uint64_t hash = 0;
      // The mesh in every look.
      uint64_t alone = 0;
    };

    // The names of a mesh drawn with a colour texture, or with none for a texture of 0. An asset hash joins the two in the same way.
    inline CopyMesh texturedMesh(uint64_t mesh, uint64_t texture) {
      return { mesh ^ texture, mesh };
    }

    // What the mods have for the mesh of a copy that a draw places from a table or as one of its instances (PlacedCopies).
    struct CopyModel {
      enum class Kind : uint8_t {
        None,    // no model: the copy is ray traced as the game draws it
        Hidden,  // a replacement without a mesh: nothing is shown
        Model,
      };
      Kind kind = Kind::None;
      // Kind::Model: the same for all meshes whose replacement shows the same model.
      uint64_t model = 0;
      // Kind::Model: a part of the model has no material of its own and shows the draw's.
      bool drawMaterial = false;
      // Kind::None: there is a replacement, but it keeps the original mesh, which a draw of several copies cannot do.
      bool keepsOriginal = false;

      bool operator==(const CopyModel& other) const {
        return kind == other.kind && model == other.model && drawMaterial == other.drawMaterial && keepsOriginal == other.keepsOriginal;
      }
    };

    // What the mods have for every mesh they replace, by the hash the replacement is bound to. The draw thread holds all of
    // it, so a mesh that the game draws for the first time is replaced in that frame.
    struct CopyModels {
      std::unordered_map<uint64_t, CopyModel> models;

      // A replacement for the mesh with its texture comes before one for the mesh alone. Returns null without either.
      const CopyModel* find(const CopyMesh& mesh) const {
        auto found = models.find(mesh.hash);
        found = found != models.end() ? found : models.find(mesh.alone);
        return found != models.end() ? &found->second : nullptr;
      }
    };

    // The look a draw gives to the parts of a model that have no material of their own. Empty for a model without such.
    struct CopyLook {
      std::shared_ptr<const LegacyMaterialData> material;
      // A hash of the material and the categories.
      uint64_t key = 0;
      // Bits of the backend's InstanceCategories.
      uint32_t categories = 0;
    };

    // Render thread to draw thread: what became of a handed-over object.
    struct Channel {
      enum class Kind : uint8_t {
        Rejected,  // it cannot be owned by the scene: its draws are dropped (with a back-off)
        Released,  // the render thread wants it back (aged out, a reset, rebuilt and rejected): the draw thread sends
                   // a destroy and hands the draw over again. The scene keeps the entry until that destroy, so
                   // nothing disappears while the draw thread still skips the draw.
        Retry,     // it cannot be built yet (a 3D-skybox draw before the first main camera): handed back without a
                   // back-off, so the next draw is handed over again.
        DecalParts,  // it was built with a mesh replacement of `count` decal instances, which take consecutive decal
                     // orders from the object's (DecalRank::next(count)). The object stays scene-owned.
      };
      struct Result {
        uint64_t handle;
        Kind kind;
        uint32_t count = 0;  // DecalParts: the number of decal instances
      };
      std::mutex mutex;
      std::vector<Result> results;
      // An option that invalidates draw-call translation changed: every scene-owned object is prepared and described
      // again at its next draw.
      bool reprepare = false;
      // Sent once, and again when the mods or an option that decides which of them apply change. Null once it is taken.
      std::shared_ptr<const CopyModels> copyModels;

      void push(uint64_t handle, Kind kind, uint32_t count = 0) {
        std::lock_guard<std::mutex> lock(mutex);
        results.push_back({ handle, kind, count });
      }

      void sendCopyModels(std::shared_ptr<const CopyModels> models) {
        std::lock_guard<std::mutex> lock(mutex);
        copyModels = std::move(models);
      }

      void requestReprepare() {
        std::lock_guard<std::mutex> lock(mutex);
        reprepare = true;
      }
    };

    // Draw thread to render thread: the frame's commands for the objects the scene owns.
    struct FrameBatch {
      struct Move {
        uint64_t handle;
        Matrix4 objectToWorld;
      };
      std::vector<uint64_t> seen;        // scene-owned objects drawn this frame (unchanged, moved or updated)
      std::vector<Move> moves;
      std::vector<uint64_t> destroys;    // scene-owned objects whose draw changed, or that the scene handed back
      // Scene-owned decals whose rank in this frame's draw order changed, or that were built or rebuilt (DecalRank).
      struct SortOrder {
        uint64_t handle;
        uint8_t order;
      };
      std::vector<SortOrder> sortOrders;
      // Scene-owned objects whose layered albedo differs from the one the scene has once every pass of the frame is known
      // (null = none). See documentation/ShaderLayers.md, "Blended passes".
      struct Layers {
        uint64_t handle;
        std::shared_ptr<const LayeredSurfaceDesc> layers;
      };
      std::vector<Layers> layers;
      // The frame's fog states in draw order (FogOrder).
      std::vector<FogRecord> fogOrder;
      // Models that now stand at the place of a copy that a draw places from a table or as one of its instances.
      // They are scene-owned objects from here on.
      struct Copy {
        uint64_t handle;
        CopyMesh mesh;
        Matrix4 objectToWorld;
        AxisAlignedBoundingBox bounds;  // the replaced mesh, in its own space
        CopyLook look;
      };
      std::vector<Copy> copies;

      bool empty() const {
        return seen.empty() && moves.empty() && destroys.empty() && sortOrders.empty() && layers.empty() && fogOrder.empty() &&
               copies.empty();
      }
    };

  } // namespace translator
} // namespace dxvk
