#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "../../../src/frontends/translator/instance_matcher.h"
#include "../../../src/frontends/translator/place_history.h"
#include "../../../src/util/log/log.h"

namespace dxvk {
  Logger Logger::s_instance("test_place_history.log");
}

namespace {
  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  // One frame of the draws of one mesh, as the D3D9 frontend asks for their objects. Returns each draw's object.
  std::vector<XXH64_hash_t> matchCopies(dxvk::translator::InstanceMatcher& matcher, uint32_t frame, const std::vector<dxvk::Vector3>& places) {
    using namespace dxvk;
    const Vector3 eye(0.f, 0.f, 0.f);
    std::vector<XXH64_hash_t> keys;
    for (const Vector3& place : places) {
      translator::InstanceMatcher::Query query;
      query.material = 7;
      query.uniqueDistanceSqr = 300.f * 300.f;
      query.staleDistanceSqr = query.uniqueDistanceSqr;
      query.reach = translator::startReach(place, eye);
      keys.push_back(matcher.match(1, place, 5, query, frame));
    }
    matcher.endFrame();
    return keys;
  }

  void testCopiesKeepTheirObjects() {
    using namespace dxvk;
    const Vector3 a(40.f, 0.f, 10.f);
    const Vector3 b(64.f, 0.f, 10.f);
    const Vector3 c(88.f, 0.f, 10.f);
    const Vector3 d(52.f, 0.f, 30.f);
    translator::InstanceMatcher matcher;
    matchCopies(matcher, 1, { a, b, c });
    const std::vector<XXH64_hash_t> all = matchCopies(matcher, 2, { a, b, c });
    require(all[0] != all[1] && all[1] != all[2] && all[0] != all[2], "Three copies shared an object.");
    const std::vector<XXH64_hash_t> without = matchCopies(matcher, 3, { b, c });
    require(without[0] == all[1] && without[1] == all[2], "A copy took the object of the one that left the view.");
    // A new copy drawn first must not take the object of a copy that stood still.
    const std::vector<XXH64_hash_t> added = matchCopies(matcher, 4, { d, b, c });
    require(added[1] == all[1] && added[2] == all[2], "A copy that came into view took a still copy's object.");
    require(added[0] != all[0] && added[0] != all[1] && added[0] != all[2], "A new copy got another copy's history.");
    const std::vector<XXH64_hash_t> back = matchCopies(matcher, 5, { a, d, b, c });
    require(back[0] == all[0] && back[1] == added[0] && back[2] == all[1] && back[3] == all[2],
            "A copy that came back did not find its own object.");
  }

  void testMovingCopyAmongStillOnes() {
    using namespace dxvk;
    const Vector3 left(40.f, 0.f, 10.f);
    const Vector3 right(60.f, 0.f, 10.f);
    translator::InstanceMatcher matcher;
    Vector3 car(50.f, 0.f, 0.f);
    matchCopies(matcher, 1, { left, car, right });
    const std::vector<XXH64_hash_t> first = matchCopies(matcher, 2, { left, car, right });
    float step = 0.f;
    for (uint32_t frame = 3; frame < 60; ++frame) {
      // The car speeds up to half a unit a frame and passes between the still copies.
      step = (std::min)(step + 0.05f, 0.5f);
      car.z += step;
      const std::vector<XXH64_hash_t> now = frame % 2 == 0 ? matchCopies(matcher, frame, { left, car, right })
                                                           : matchCopies(matcher, frame, { car, left, right });
      const size_t carIndex = frame % 2 == 0 ? 1 : 0;
      require(now[carIndex] == first[1], "A moving object lost its identity.");
      require(now[1 - carIndex] == first[0] && now[2] == first[2], "A still copy lost its identity to a moving one.");
    }
  }

  // Bushes of one mesh around the player: most are out of view, and the objects of those in view were made last.
  void testCopiesFarFromTheirOccurrence() {
    using namespace dxvk;
    for (const uint32_t count : { 40u, 90u, 400u }) {
      std::vector<Vector3> all;
      for (uint32_t i = 0; i < count; ++i) {
        all.push_back(Vector3(40.f + 24.f * i, 0.f, 10.f));
      }
      translator::InstanceMatcher matcher;
      matchCopies(matcher, 1, all);
      const std::vector<XXH64_hash_t> known = matchCopies(matcher, 2, all);
      const std::vector<Vector3> inView(all.end() - 3, all.end());
      for (uint32_t frame = 3; frame < 9; ++frame) {
        const std::vector<XXH64_hash_t> now = matchCopies(matcher, frame, inView);
        require(std::equal(now.begin(), now.end(), known.end() - 3), "A still copy became a new object because others left the view.");
      }
      if (count > 256) {
        continue;
      }
      // One of them starts to move, while the others stay out of view.
      Vector3 moving = all.back();
      for (uint32_t frame = 9; frame < 20; ++frame) {
        moving.z += 0.2f;
        require(matchCopies(matcher, frame, { moving })[0] == known.back(), "A moving copy became a new object because others left the view.");
      }
    }
  }

  void testBatchPlaces() {
    using namespace dxvk;
    using Places = std::vector<std::pair<uint32_t, Vector4>>;
    const Vector4 a(40.f, 0.f, 10.f, 1.f);
    const Vector4 b(64.f, 0.f, 10.f, 1.f);
    const Vector4 c(88.f, 0.f, 10.f, 1.f);
    const Vector4 d(99.f, 0.f, 40.f, 1.f);
    const auto follow = [](translator::PlaceHistory& history, const Places& places) {
      translator::PlaceList list;
      list.pPlaces = places.data();
      list.count = places.size();
      return history.follow(list);
    };
    translator::PlaceHistory history;
    require(history.empty(), "A new object had places.");
    follow(history, { { 10, a }, { 11, b }, { 12, c } });
    require(follow(history, { { 10, a }, { 11, b }, { 12, c } }), "An unchanged batch lost its vertex history.");
    // The second tree leaves: the first place is unchanged and every later index holds another tree.
    require(!follow(history, { { 10, a }, { 11, c }, { 12, d } }), "A list that shifts after its first place kept another tree's history.");
    require(follow(history, { { 10, a }, { 11, c }, { 12, d } }), "A batch did not settle on its new list.");
    require(!follow(history, { { 10, a }, { 11, c } }), "A shorter list kept the longer one's history.");
    // An object that moves keeps its vertex history, also while it speeds up.
    Vector4 car(50.f, 0.f, 0.f, 1.f);
    follow(history, { { 10, car } });
    for (float step = 0.1f; step < 8.f; step *= 1.5f) {
      car.x += step;
      require(follow(history, { { 10, car } }), "A moving object's history was dropped.");
    }

    translator::PlaceList one;
    const Places abc { { 10, a }, { 11, b }, { 12, c } };
    const Places acb { { 10, a }, { 11, c }, { 12, b } };
    require(one.key() == 0, "An empty list has a key.");
    one.pPlaces = abc.data();
    one.count = abc.size();
    const uint64_t key = one.key();
    one.pPlaces = acb.data();
    require(key != 0 && one.key() != key, "Two batches of the same trees in another order have one key.");
  }

  void testContinuedPlace() {
    using namespace dxvk;
    translator::PlacedDraw last;
    last.mesh = 11;
    last.centre = Vector3(40.f, 2.f, 10.f);
    last.extent = 6.f;
    translator::PlacedDraw now = last;
    require(translator::continuedDistanceSqr(last, now, false) == 0.f, "A change of the vertex shader in place lost the history.");
    now.centre.x += 24.f;
    require(translator::continuedDistanceSqr(last, now, true) < 0.f, "Another copy of the mesh took over the history.");
    now = last;
    now.mesh = 12;
    require(translator::continuedDistanceSqr(last, now, false) < 0.f, "Another mesh in the same place took over the history.");
    require(translator::continuedDistanceSqr(last, now, true) == 0.f, "The same look from another range of a buffer lost the history.");
    last.places = 21;
    now = last;
    require(translator::continuedDistanceSqr(last, now, false) == 0.f, "A batch with another shader lost the history.");
    now.places = 23;
    require(translator::continuedDistanceSqr(last, now, true) < 0.f, "A batch of other trees took over the history.");
  }

  void testViewEye() {
    using namespace dxvk;
    const float c = std::cos(0.7f);
    const float s = std::sin(0.7f);
    Matrix4 viewToWorld;
    viewToWorld[0] = Vector4(c, 0.f, -s, 0.f);
    viewToWorld[2] = Vector4(s, 0.f, c, 0.f);
    viewToWorld[3] = Vector4(12.f, 3.f, -40.f, 1.f);
    const Vector3 eye = translator::viewEye(inverseAffine(viewToWorld));
    require(length(eye - Vector3(12.f, 3.f, -40.f)) < 1e-3f, "The camera's place was not read from its view matrix.");
  }
}

int main() {
  try {
    testCopiesKeepTheirObjects();
    testMovingCopyAmongStillOnes();
    testCopiesFarFromTheirOccurrence();
    testBatchPlaces();
    testContinuedPlace();
    testViewEye();
  } catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return -1;
  }
  std::cout << "All place history tests passed." << std::endl;
  return 0;
}
