// The CPU side of the scene's acceleration structure, without a device:
//  - ossia::geometry::auxiliary_acceleration_structures and its finder;
//  - SceneTlasRequest: the profile of a request, the walk that collects the
//    requests downstream of a geometry producer, the count that lets a graph
//    without a requester skip the walk;
//  - what an instance gets from a material: hit group, mask, flags.
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>
#include <Gfx/Graph/SceneTlasRequest.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <memory>

using namespace score::gfx;

namespace
{
struct TestNode final : Node
{
  NodeRenderer* createRenderer(RenderList&) const noexcept override { return nullptr; }

  Port* in(Types t)
  {
    input.push_back(new Port{this, {}, t, {}});
    return input.back();
  }
  Port* out(Types t)
  {
    output.push_back(new Port{this, {}, t, {}});
    return output.back();
  }
};

SceneTlasRequest request(int rayTypes, std::vector<std::string> groups)
{
  SceneTlasRequest r;
  r.ray_type_count = rayTypes;
  r.hit_group_names = std::move(groups);
  return r;
}

std::unique_ptr<Edge> wire(Port* from, Port* to)
{
  return std::make_unique<Edge>(from, to, Process::CableType::ImmediateGlutton);
}
}

TEST_CASE("geometry: acceleration structures travel as auxiliaries", "[rt][scene][unit]")
{
  ossia::geometry g;
  CHECK(g.auxiliary_acceleration_structures.empty());
  CHECK(g.find_auxiliary_acceleration_structure("scene_tlas") == nullptr);

  auto any = std::make_shared<int>(1);
  auto forA = std::make_shared<int>(2);
  auto forB = std::make_shared<int>(3);
  g.auxiliary_acceleration_structures.push_back(
      {.name = "scene_tlas", .profile = 0xA, .handle = forA});
  g.auxiliary_acceleration_structures.push_back(
      {.name = "scene_tlas", .profile = 0, .handle = any});
  g.auxiliary_acceleration_structures.push_back(
      {.name = "scene_tlas", .profile = 0xB, .handle = forB});
  g.auxiliary_acceleration_structures.push_back(
      {.name = "other", .profile = 0xB, .handle = forB});

  SECTION("an exact profile wins wherever it is in the list")
  {
    const auto* a = g.find_auxiliary_acceleration_structure("scene_tlas", 0xA);
    REQUIRE(a);
    CHECK(a->handle == forA);
    const auto* b = g.find_auxiliary_acceleration_structure("scene_tlas", 0xB);
    REQUIRE(b);
    CHECK(b->handle == forB);
  }
  SECTION("an unknown profile gets the structure built for any consumer")
  {
    const auto* c = g.find_auxiliary_acceleration_structure("scene_tlas", 0xC);
    REQUIRE(c);
    CHECK(c->handle == any);
    CHECK(c->profile == 0);
  }
  SECTION("profile 0 asks for any structure of that name")
  {
    const auto* z = g.find_auxiliary_acceleration_structure("scene_tlas");
    REQUIRE(z);
    // The one built for any consumer when there is one.
    CHECK(z->handle == any);

    ossia::geometry only;
    only.auxiliary_acceleration_structures.push_back(
        {.name = "scene_tlas", .profile = 0xA, .handle = forA});
    const auto* first = only.find_auxiliary_acceleration_structure("scene_tlas", 0);
    REQUIRE(first);
    CHECK(first->handle == forA);
    // And a consumer with its own profile does not take another's.
    CHECK(only.find_auxiliary_acceleration_structure("scene_tlas", 0xB) == nullptr);
  }
  SECTION("the name is part of the key")
  {
    CHECK(g.find_auxiliary_acceleration_structure("nope", 0xA) == nullptr);
    const auto* o = g.find_auxiliary_acceleration_structure("other", 0xB);
    REQUIRE(o);
    CHECK(o->handle == forB);
  }
  SECTION("a copy of the geometry shares the handles")
  {
    const ossia::geometry copy = g;
    REQUIRE(copy.auxiliary_acceleration_structures.size() == 4);
    CHECK(copy.auxiliary_acceleration_structures[0].handle == forA);
    CHECK(copy.auxiliary_acceleration_structures[0].profile == 0xA);
    CHECK(copy.auxiliary_acceleration_structures[0].name == "scene_tlas");
    CHECK(forA.use_count() == 3);
  }
}

TEST_CASE("scene TLAS request: profiles", "[rt][scene][unit]")
{
  // Nothing in an instance depends on the consumer without at least two hit
  // groups: any structure serves.
  CHECK(sceneTlasProfile(request(1, {})) == 0);
  CHECK(sceneTlasProfile(request(3, {})) == 0);
  CHECK(sceneTlasProfile(request(2, {"only"})) == 0);

  const uint64_t ab1 = sceneTlasProfile(request(1, {"a", "b"}));
  CHECK(ab1 != 0);
  CHECK(ab1 == sceneTlasProfile(request(1, {"a", "b"})));
  // The order of the groups is the order of the records.
  CHECK(ab1 != sceneTlasProfile(request(1, {"b", "a"})));
  // The ray type count is the stride between two groups.
  CHECK(ab1 != sceneTlasProfile(request(2, {"a", "b"})));
  CHECK(ab1 != sceneTlasProfile(request(1, {"a", "b", "c"})));
  // Who reads it is not part of what it is.
  auto readers = request(1, {"a", "b"});
  readers.reader_stages = 0x800;
  CHECK(sceneTlasProfile(readers) == ab1);
}

TEST_CASE("scene TLAS request: the walk downstream of a producer", "[rt][scene][unit]")
{
  const int before = sceneTlasRequesterCount();

  TestNode producer;
  Port* geometryOut = producer.out(Types::Geometry);
  Port* imageOut = producer.out(Types::Image);

  SECTION("a graph without a requester")
  {
    TestNode raster;
    auto e = wire(geometryOut, raster.in(Types::Geometry));
    const auto demand = collectSceneTlasRequests(producer);
    CHECK_FALSE(demand.any());
    CHECK_FALSE(demand.accelerationStructures());
    CHECK(demand.hash == 0);
    CHECK(demand.requests.empty());
    CHECK(sceneTlasRequesterCount() == before);
  }

  SECTION("a requester on the geometry output")
  {
    TestNode tracer;
    tracer.setSceneTlasRequest(request(2, {"opaque", "glass"}));
    CHECK(sceneTlasRequesterCount() == before + 1);
    Port* in = tracer.in(Types::Geometry);

    // Not connected: not a requester of this producer.
    CHECK_FALSE(collectSceneTlasRequests(producer).any());

    const uint64_t generation = sceneTlasRequestGeneration();
    const uint64_t edges = Edge::generation.load();
    {
      auto e = wire(geometryOut, in);
      // What tells a preprocessor to look again.
      CHECK(Edge::generation.load() != edges);
      const auto demand = collectSceneTlasRequests(producer);
      REQUIRE(demand.any());
      REQUIRE(demand.requests.size() == 1);
      CHECK(demand.requesters == 1);
      CHECK(demand.requests[0].ray_type_count == 2);
      CHECK(demand.requests[0].hit_group_names
            == std::vector<std::string>{"opaque", "glass"});
      CHECK(demand.profiles[0] == sceneTlasProfile(request(2, {"opaque", "glass"})));
      CHECK(demand.reader_stages == 0x00200000u);
      CHECK(demand.hash != 0);
    }
    // Disconnected at run time.
    CHECK_FALSE(collectSceneTlasRequests(producer).any());

    // The request removed: counted, and signalled.
    tracer.setSceneTlasRequest(std::nullopt);
    CHECK(sceneTlasRequesterCount() == before);
    CHECK(sceneTlasRequestGeneration() != generation);
  }

  SECTION("through nodes that pass the geometry on, not through textures")
  {
    TestNode filter;
    Port* filterIn = filter.in(Types::Geometry);
    Port* filterOut = filter.out(Types::Geometry);
    Port* filterImage = filter.out(Types::Image);
    TestNode tracer;
    tracer.setSceneTlasRequest(request(1, {"a", "b"}));
    Port* tracerGeometry = tracer.in(Types::Geometry);
    Port* tracerImage = tracer.in(Types::Image);

    auto e1 = wire(geometryOut, filterIn);
    {
      auto e2 = wire(filterOut, tracerGeometry);
      CHECK(collectSceneTlasRequests(producer).requests.size() == 1);
    }
    {
      // An image of the producer, or of the filter, into the tracer: the
      // tracer's geometry is not this producer's.
      auto e3 = wire(imageOut, tracerImage);
      CHECK_FALSE(collectSceneTlasRequests(producer).any());
    }
    {
      auto e4 = wire(filterImage, tracerImage);
      CHECK_FALSE(collectSceneTlasRequests(producer).any());
    }
  }

  SECTION("requests with one profile share a structure, others do not")
  {
    TestNode a, b, c, queries, table;
    a.setSceneTlasRequest(request(2, {"x", "y"}));
    b.setSceneTlasRequest(request(2, {"x", "y"}));
    c.setSceneTlasRequest(request(1, {"x", "y"}));
    auto q = request(1, {});
    q.reader_stages = 0x800; // compute
    queries.setSceneTlasRequest(q);
    auto t = request(1, {});
    t.acceleration_structure = false;
    t.reader_stages = 0x80;
    table.setSceneTlasRequest(t);

    auto ea = wire(geometryOut, a.in(Types::Geometry));
    auto eb = wire(geometryOut, b.in(Types::Geometry));
    const auto two = collectSceneTlasRequests(producer);
    CHECK(two.requesters == 2);
    CHECK(two.requests.size() == 1);

    auto ec = wire(geometryOut, c.in(Types::Geometry));
    const auto three = collectSceneTlasRequests(producer);
    CHECK(three.requesters == 3);
    CHECK(three.requests.size() == 2);
    CHECK(three.hash != two.hash);

    auto eq = wire(geometryOut, queries.in(Types::Geometry));
    const auto four = collectSceneTlasRequests(producer);
    CHECK(four.requests.size() == 3);
    CHECK(four.profiles[2] == 0);
    CHECK(four.reader_stages == (0x00200000u | 0x800u));
    CHECK(four.hash != three.hash);

    // Only the per-draw table: a requester, without a structure of its own
    // and without a say in who reads one.
    auto et = wire(geometryOut, table.in(Types::Geometry));
    const auto five = collectSceneTlasRequests(producer);
    CHECK(five.requesters == 5);
    CHECK(five.requests.size() == 3);
    CHECK(five.reader_stages == four.reader_stages);
  }

  SECTION("only the per-draw table")
  {
    TestNode table;
    auto t = request(1, {});
    t.acceleration_structure = false;
    table.setSceneTlasRequest(t);
    auto e = wire(geometryOut, table.in(Types::Geometry));
    const auto demand = collectSceneTlasRequests(producer);
    CHECK(demand.any());
    CHECK_FALSE(demand.accelerationStructures());
    CHECK(demand.hash != 0);
  }

  SECTION("a cycle is walked once")
  {
    TestNode a, b;
    b.setSceneTlasRequest(request(1, {"p", "q"}));
    Port* aIn = a.in(Types::Geometry);
    Port* aOut = a.out(Types::Geometry);
    Port* bIn = b.in(Types::Geometry);
    Port* bOut = b.out(Types::Geometry);
    auto e1 = wire(geometryOut, aIn);
    auto e2 = wire(aOut, bIn);
    auto e3 = wire(bOut, a.in(Types::Geometry));
    const auto demand = collectSceneTlasRequests(producer);
    CHECK(demand.requesters == 1);
    CHECK(demand.requests.size() == 1);
  }

  CHECK(sceneTlasRequesterCount() == before);
}

TEST_CASE("scene TLAS request: a node that dies is no longer counted", "[rt][scene][unit]")
{
  const int before = sceneTlasRequesterCount();
  {
    TestNode n;
    n.setSceneTlasRequest(request(1, {"a", "b"}));
    // Replacing a request does not count twice.
    n.setSceneTlasRequest(request(2, {"a", "b"}));
    CHECK(sceneTlasRequesterCount() == before + 1);
  }
  CHECK(sceneTlasRequesterCount() == before);
}

TEST_CASE("scene acceleration structure: the budget is the one that was set", "[rt][scene][unit]")
{
  const RtSceneBudget before = rtSceneBudget();
  CHECK(before.memoryBytes == RtSceneBudget{}.memoryBytes);
  setRtSceneBudget(
      {.memoryBytes = 1,
       .buildTrianglesPerFrame = 2,
       .compactionMinBytes = 3,
       .compactionBatch = 4});
  const RtSceneBudget now = rtSceneBudget();
  setRtSceneBudget(before);
  CHECK(now.memoryBytes == 1);
  CHECK(now.buildTrianglesPerFrame == 2);
  CHECK(now.compactionMinBytes == 3);
  CHECK(now.compactionBatch == 4);
  CHECK(rtSceneBudget().compactionBatch == before.compactionBatch);
}

TEST_CASE("scene memory: the limit of a device", "[rt][scene][memory][unit]")
{
  constexpr uint64_t MiB = uint64_t(1) << 20, GiB = uint64_t(1) << 30;
  // Nothing set: the device says.
  CHECK(RtSceneBudget{}.memoryBytes == 0);

  // A quarter of a graphics card's memory: a 4090, a card of 8 GiB.
  CHECK(rtSceneMemoryLimit(24564 * MiB, false) == 6141 * MiB);
  CHECK(rtSceneMemoryLimit(8 * GiB, false) == 2 * GiB);
  // 1 GiB at least, also when nothing is known of the memory.
  CHECK(rtSceneMemoryLimit(2 * GiB, false) == 1 * GiB);
  CHECK(rtSceneMemoryLimit(0, false) == 1 * GiB);
  // Integrated graphics and lavapipe have the computer's memory: 2 GiB at most.
  CHECK(rtSceneMemoryLimit(48 * GiB, true) == 2 * GiB);
  CHECK(rtSceneMemoryLimit(125 * GiB, true) == 2 * GiB);
  CHECK(rtSceneMemoryLimit(6 * GiB, true) == 1536 * MiB);
  CHECK(rtSceneMemoryLimit(3 * GiB, true) == 1 * GiB);
}

TEST_CASE("scene memory: the room left for a mesh", "[rt][scene][memory][unit]")
{
  constexpr uint64_t GiB = uint64_t(1) << 30;
  // The driver says nothing: the limit alone.
  CHECK(rtSceneMemoryRoom(6 * GiB, 2 * GiB, {}) == 4 * GiB);
  CHECK(rtSceneMemoryRoom(6 * GiB, 6 * GiB, {}) == 0);
  CHECK(rtSceneMemoryRoom(6 * GiB, 7 * GiB, {}) == 0);
  // Plenty left on the card.
  CHECK(rtSceneMemoryRoom(6 * GiB, 2 * GiB, {20 * GiB, 4 * GiB}) == 4 * GiB);
  // A tenth of it stays free: 18 of 20 can be used.
  CHECK(rtSceneMemoryRoom(6 * GiB, 2 * GiB, {20 * GiB, 17 * GiB}) == 1 * GiB);
  CHECK(rtSceneMemoryRoom(6 * GiB, 2 * GiB, {20 * GiB, 19 * GiB}) == 0);
  CHECK(rtSceneMemoryRoom(6 * GiB, 2 * GiB, {20 * GiB, 30 * GiB}) == 0);
  // The first GiB does not depend on that, unless the limit is lower.
  CHECK(rtSceneMemoryRoom(6 * GiB, GiB / 4, {20 * GiB, 20 * GiB}) == GiB - GiB / 4);
  CHECK(rtSceneMemoryRoom(GiB / 2, GiB / 4, {20 * GiB, 20 * GiB}) == GiB / 4);
}

TEST_CASE("scene memory: the outputs share one total", "[rt][scene][memory][unit]")
{
  const uint64_t before = RtSceneMemoryShare::total();
  RtSceneMemoryShare a;
  a.seen();
  {
    RtSceneMemoryShare b;
    b.seen();
    a.add(100);
    b.add(50);
    CHECK(RtSceneMemoryShare::total() == before + 150);
    CHECK(a.bytes() == 100);
    CHECK(b.bytes() == 50);
    // Nobody gave anything back yet.
    CHECK_FALSE(a.othersMadeRoom());
    CHECK_FALSE(b.othersMadeRoom());

    // What one gives back is news to the other only.
    a.remove(30);
    CHECK(RtSceneMemoryShare::total() == before + 120);
    CHECK_FALSE(a.othersMadeRoom());
    CHECK(b.othersMadeRoom());
    b.seen();
    CHECK_FALSE(b.othersMadeRoom());

    // No more than it has.
    a.remove(1000);
    CHECK(a.bytes() == 0);
    CHECK(RtSceneMemoryShare::total() == before + 50);
  }
  // An output that goes gives its share back, and the others hear of it.
  CHECK(RtSceneMemoryShare::total() == before);
  CHECK(a.othersMadeRoom());
}

TEST_CASE("scene instances: hit group of a material", "[rt][scene][unit]")
{
  const std::vector<std::string> groups{"opaque", "glass", "alpha_mask", "alpha_blend"};

  CHECK(resolveSceneHitGroup(nullptr, groups) == 0);

  ossia::material_component m;
  CHECK(resolveSceneHitGroup(&m, groups) == 0);
  CHECK(resolveSceneHitGroup(&m, {}) == 0);

  SECTION("5 < 4: the alpha mode names a group")
  {
    m.alpha = ossia::alpha_mode::mask;
    CHECK(resolveSceneHitGroup(&m, groups) == 2);
    m.alpha = ossia::alpha_mode::blend;
    CHECK(resolveSceneHitGroup(&m, groups) == 3);
    // Only when the consumer has such a group.
    const std::vector<std::string> plain{"opaque", "glass"};
    CHECK(resolveSceneHitGroup(&m, plain) == 0);
  }
  SECTION("4 < 3: the tag")
  {
    m.alpha = ossia::alpha_mode::mask;
    m.tag = "glass";
    CHECK(resolveSceneHitGroup(&m, groups) == 1);
    m.tag = "not-a-group";
    CHECK(resolveSceneHitGroup(&m, groups) == 2);
  }
  SECTION("3 < 2: properties[hit_group]")
  {
    m.tag = "glass";
    m.properties["hit_group"] = std::string{"alpha_blend"};
    CHECK(resolveSceneHitGroup(&m, groups) == 3);
    m.properties["hit_group"] = std::string{"unknown"};
    CHECK(resolveSceneHitGroup(&m, groups) == 1);
    // Not a string: ignored.
    m.properties["hit_group"] = 2;
    CHECK(resolveSceneHitGroup(&m, groups) == 1);
  }
  SECTION("2 < 1: properties[hit_group_id]")
  {
    m.tag = "glass";
    m.properties["hit_group"] = std::string{"alpha_blend"};
    m.properties["hit_group_id"] = 2;
    CHECK(resolveSceneHitGroup(&m, groups) == 2);
    m.properties["hit_group_id"] = 0;
    CHECK(resolveSceneHitGroup(&m, groups) == 0);
    m.properties["hit_group_id"] = 1.f;
    CHECK(resolveSceneHitGroup(&m, groups) == 1);
    // Out of range: the next rule.
    m.properties["hit_group_id"] = 4;
    CHECK(resolveSceneHitGroup(&m, groups) == 3);
    m.properties["hit_group_id"] = -1;
    CHECK(resolveSceneHitGroup(&m, groups) == 3);
    // Not an integer at all.
    for(const float v :
        {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
         1.e30f})
    {
      m.properties["hit_group_id"] = v;
      CHECK(resolveSceneHitGroup(&m, groups) == 3);
    }
  }
}

TEST_CASE("scene instances: hit group from the material's features", "[rt][scene][unit]")
{
  // What a shader with a stage per class of material declares: the complete
  // groups first (they take what no rule fits), then the classes.
  const std::vector<std::string> groups{"opaque",     "alpha_mask",       "dielectric",
                                        "dielectric_alpha_mask", "plain", "coated"};
  const std::vector<std::string> translucent{"has_transmission", "has_diffuse_transmission",
                                             "thin_walled"};
  const auto without = [&](std::vector<std::string> more) {
    more.insert(more.end(), translucent.begin(), translucent.end());
    return more;
  };
  const std::vector<std::string> none;
  const std::vector<std::string> mask{"alpha_mask"};
  std::vector<SceneHitGroupRule> rules(6);
  rules[2] = sceneHitGroupRule(
      none, without({"alpha_mask", "alpha_blend", "has_clearcoat", "has_sheen", "metallic"}));
  rules[3] = sceneHitGroupRule(mask, without({"has_clearcoat", "has_sheen", "metallic"}));
  rules[4] = sceneHitGroupRule(
      none, without({"alpha_mask", "alpha_blend", "has_clearcoat", "has_sheen"}));
  rules[5] = sceneHitGroupRule(none, without({"alpha_mask", "alpha_blend"}));
  for(int i : {2, 3, 4, 5})
  {
    CHECK(rules[i].present);
    CHECK(rules[i].known);
  }
  CHECK_FALSE(rules[0].present);

  ossia::material_component m;
  m.metallic_factor = 0.f;
  // Without rules: as before.
  CHECK(resolveSceneHitGroup(&m, groups) == 0);
  CHECK(resolveSceneHitGroup(nullptr, groups, rules) == 0);

  SECTION("the first group whose rule holds")
  {
    CHECK(resolveSceneHitGroup(&m, groups, rules) == 2);
    m.metallic_factor = 0.5f;
    CHECK(resolveSceneHitGroup(&m, groups, rules) == 4);
    m.clearcoat.factor = 1.f;
    CHECK(resolveSceneHitGroup(&m, groups, rules) == 5);
    m.transmission.factor = 0.25f;
    // No rule fits a material that transmits: the complete group.
    CHECK(resolveSceneHitGroup(&m, groups, rules) == 0);
  }
  SECTION("what the feature mask has no bit for")
  {
    CHECK((sceneMaterialFeatures(m) & scene_material_feature::metallic) == 0);
    CHECK((sceneMaterialFeatures(m) & scene_material_feature::emissive) == 0);
    m.metallic_factor = 1.f;
    CHECK((sceneMaterialFeatures(m) & scene_material_feature::metallic) != 0);
    m.emissive_factor[1] = 2.f;
    m.emissive_strength = 1.f;
    CHECK((sceneMaterialFeatures(m) & scene_material_feature::emissive) != 0);
    CHECK((sceneMaterialFeatures(m) & material_feature::thin_walled) == 0);
    m.properties["thin_walled"] = true;
    CHECK((sceneMaterialFeatures(m) & material_feature::thin_walled) != 0);
    CHECK(resolveSceneHitGroup(&m, groups, rules) == 0);
    // The low half is the mask the shaders read.
    CHECK(uint32_t(sceneMaterialFeatures(m) & ~uint64_t(material_feature::thin_walled))
          == (packMaterial(m).feature_mask & ~material_feature::thin_walled));
  }
  SECTION("the alpha mode is a feature like another")
  {
    m.alpha = ossia::alpha_mode::mask;
    CHECK(resolveSceneHitGroup(&m, groups, rules) == 3);
    // A class with no group for it: the group named after the mode.
    m.metallic_factor = 1.f;
    CHECK(resolveSceneHitGroup(&m, groups, rules) == 1);
  }
  SECTION("the tag and the properties still come first")
  {
    m.tag = "coated";
    CHECK(resolveSceneHitGroup(&m, groups, rules) == 5);
    m.properties["hit_group"] = std::string{"plain"};
    CHECK(resolveSceneHitGroup(&m, groups, rules) == 4);
  }
  SECTION("a rule that names no feature there is never holds")
  {
    const std::vector<std::string> typo{"has_clearcot"};
    auto bad = rules;
    bad[2] = sceneHitGroupRule(none, typo);
    CHECK(bad[2].present);
    CHECK_FALSE(bad[2].known);
    CHECK(resolveSceneHitGroup(&m, groups, bad) == 4);
    CHECK(sceneMaterialFeatureBit("has_clearcot") == 0);
    CHECK(sceneMaterialFeatureBit("has_clearcoat") == material_feature::has_clearcoat);
    CHECK(sceneMaterialFeatureBit("metallic") == scene_material_feature::metallic);
  }
  SECTION("the rules are part of the profile")
  {
    SceneTlasRequest a = request(2, groups);
    SceneTlasRequest b = request(2, groups);
    b.hit_group_rules = rules;
    CHECK(sceneTlasProfile(a) != sceneTlasProfile(b));
    SceneTlasRequest c = b;
    CHECK(sceneTlasProfile(c) == sceneTlasProfile(b));
    c.hit_group_rules[4].without |= scene_material_feature::metallic;
    CHECK(sceneTlasProfile(c) != sceneTlasProfile(b));
  }
}

TEST_CASE("scene instances: mask and flags of a material", "[rt][scene][unit]")
{
  using namespace SceneRtMask;
  CHECK(sceneInstanceMask(nullptr, false) == (Visible | ShadowCaster | ReflectionCaster));
  CHECK(sceneInstanceMask(nullptr, true)
        == (Visible | ShadowCaster | ReflectionCaster | Deforming));

  ossia::material_component m;
  CHECK(sceneInstanceMask(&m, false) == (Visible | ShadowCaster | ReflectionCaster));
  m.shadow_caster = false;
  CHECK(sceneInstanceMask(&m, false) == (Visible | ReflectionCaster));
  m.reflection_caster = false;
  CHECK(sceneInstanceMask(&m, false) == Visible);
  m.alpha = ossia::alpha_mode::blend;
  CHECK(sceneInstanceMask(&m, false) == (Visible | AlphaBlend));
  m.alpha = ossia::alpha_mode::mask;
  CHECK(sceneInstanceMask(&m, false) == Visible);
  m.emissive_factor[1] = 0.5f;
  CHECK(sceneInstanceMask(&m, false) == (Visible | Emissive));
  m.emissive_strength = 0.f;
  CHECK(sceneInstanceMask(&m, false) == Visible);
  // The two user bits, and only them.
  m.properties["rt_mask"] = 0xFF;
  CHECK(sceneInstanceMask(&m, false) == (Visible | User0 | User1));
  m.properties["rt_mask"] = 0x40;
  CHECK(sceneInstanceMask(&m, false) == (Visible | User0));

  // No facing flag: counter-clockwise is front as it is.
  using namespace SceneRtInstanceFlag;
  CHECK(sceneInstanceFlags(nullptr) == 0);
  ossia::material_component f;
  CHECK(sceneInstanceFlags(&f) == 0);
  f.double_sided = true;
  CHECK(sceneInstanceFlags(&f) == FacingCullDisable);
  f.alpha = ossia::alpha_mode::mask;
  CHECK(sceneInstanceFlags(&f) == (FacingCullDisable | ForceNoOpaque));
  f.double_sided = false;
  f.alpha = ossia::alpha_mode::blend;
  CHECK(sceneInstanceFlags(&f) == ForceNoOpaque);

  namespace D = SceneRtDrawFlag;
  CHECK(sceneRtDrawMaterialFlags(nullptr) == 0);
  ossia::material_component d;
  CHECK(sceneRtDrawMaterialFlags(&d) == 0);
  d.double_sided = true;
  d.alpha = ossia::alpha_mode::mask;
  CHECK(sceneRtDrawMaterialFlags(&d) == (D::DoubleSided | D::AlphaMask));
  d.alpha = ossia::alpha_mode::blend;
  CHECK(sceneRtDrawMaterialFlags(&d) == (D::DoubleSided | D::AlphaBlend));
}
