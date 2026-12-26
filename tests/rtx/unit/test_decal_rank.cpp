// Checks the frontend's decal ranks (src/frontends/translator/decal_rank.h):
// - plain decals take one rank each, in draw order, and the ranks restart every frame;
// - an object whose mesh replacement has k decal prims reserves k ranks, so the scene's numbering of its parts
//   (rank + i in prim order, RetainedScene's decalPartOrder) never gives a part the next decal object's rank, also
//   when the ranks wrap at 8 bits;
// - a count of 0 still takes one rank (a decal draw whose replacement has no decal prims);
// - pieces of paint on the ground among other decals keep their draw order;
// - a rank is sent again after the object's last sent rank is reset (a changed decal-part count), even when the rank
//   itself stays the same.

#include <cstdint>
#include <cstdio>
#include <vector>

#include "../../../src/frontends/translator/decal_rank.h"

namespace {
  using dxvk::translator::DecalRank;

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  // The scene's order for decal part i of an object at `rank` (rtx_retained_scene.cpp, decalPartOrder).
  uint32_t partOrder(uint8_t rank, uint32_t part) {
    return (uint32_t(rank) + part) & 0xFFu;
  }

  void plainDecals() {
    DecalRank ranks;
    check(ranks.next() == 0 && ranks.next() == 1 && ranks.next() == 2, "plain decals take consecutive ranks");
    ranks.endFrame();
    check(ranks.next() == 0, "the ranks restart every frame");
  }

  void replacementReservesItsParts() {
    // A frame: a plain decal, a replacement with 3 decal prims, a plain decal, a replacement with 2.
    DecalRank ranks;
    const uint32_t parts[] = { 1, 3, 1, 2 };
    std::vector<uint32_t> orders;
    for (const uint32_t count : parts) {
      const uint8_t rank = ranks.next(count);
      for (uint32_t i = 0; i < count; ++i) {
        orders.push_back(partOrder(rank, i));
      }
    }
    bool distinct = true;
    bool inDrawOrder = true;
    for (size_t i = 1; i < orders.size(); ++i) {
      inDrawOrder = inDrawOrder && orders[i] == orders[i - 1] + 1;
      for (size_t j = 0; j < i; ++j) {
        distinct = distinct && orders[i] != orders[j];
      }
    }
    check(distinct, "no decal part shares an order with another decal of the frame");
    check(inDrawOrder, "the parts follow draw order, then prim order");
  }

  void zeroCountTakesOneRank() {
    DecalRank ranks;
    check(ranks.next(0) == 0, "a count of 0 takes a rank");
    check(ranks.next() == 1, "... and only one");
  }

  void wrapsAt8Bits() {
    DecalRank ranks;
    for (int i = 0; i < 254; ++i) {
      ranks.next();
    }
    const uint8_t rank = ranks.next(4);  // orders 254, 255, 0, 1
    check(rank == 254, "the reserved block starts at the next rank");
    check(partOrder(rank, 2) == 0 && partOrder(rank, 3) == 1, "the parts wrap at 8 bits as the GPU stores them");
    check(ranks.next() == 2, "the next decal comes after the wrapped block");
  }

  // Blended pieces of layered ground (documentation/ShaderLayers.md, "Blended passes") are decals among the game's own. A
  // pass that joined the surface below is no decal and asks for no rank.
  void groundPaintKeepsDrawOrder() {
    DecalRank ranks;
    int32_t last = -1;
    bool inDrawOrder = true;
    for (uint32_t i = 0; i < 200; ++i) {
      if (i % 5 == 0) {
        continue;
      }
      const uint8_t rank = ranks.next(i % 7 == 0 ? 2 : 1);
      inDrawOrder = inDrawOrder && int32_t(rank) > last;
      last = rank;
    }
    check(inDrawOrder, "paint on the ground and other decals keep their draw order");
  }

  void resendAfterReset() {
    int32_t lastSent = -1;
    check(DecalRank::needsSend(lastSent, 5, false), "a first rank is sent");
    check(!DecalRank::needsSend(lastSent, 5, false), "an unchanged rank is not sent again");
    check(DecalRank::needsSend(lastSent, 5, true), "a rebuild sends it again");
    lastSent = -1;  // the decal-part count changed (Channel::Kind::DecalParts)
    check(DecalRank::needsSend(lastSent, 5, false), "a reset sends the same rank again");
  }
}

int main() {
  plainDecals();
  replacementReservesItsParts();
  zeroCountTakesOneRank();
  wrapsAt8Bits();
  groundPaintKeepsDrawOrder();
  resendAfterReset();
  if (g_failures != 0) {
    std::printf("%d check(s) failed\n", g_failures);
    return 1;
  }
  std::printf("test_decal_rank: all checks passed\n");
  return 0;
}
