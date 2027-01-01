// What an instance of the scene's acceleration structure takes from the
// material of its draw, and what is not in the structure yet.
//
//  - the mask: which rays see it (shadow / reflection casters, alpha blended,
//    emissive, the two bits of the material's `rt_mask` property);
//  - the flags: front faces are counter-clockwise, a double-sided material is
//    not culled by facing, a material whose alpha mode is not opaque runs the
//    any-hit stage of its hit group;
//  - the shader binding table offset: the hit group the material resolves to
//    among the consumer's (properties["hit_group_id"], properties["hit_group"],
//    the tag, the alpha mode), times the consumer's ray type count. Two
//    consumers whose hit groups differ each get a structure of their own.
//
// Then what used to be the two limits of the structure: the instances of an
// instance group are in it, and a skinned mesh is traced where its skeleton
// puts it.
#include "GfxSceneRt.hpp"

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::srt;
using NodeStats = score::gfx::RenderedRawRaytracePipelineNode::Stats;
using SceneStats = score::gfx::GpuResourceRegistry::RtSceneStats;

namespace
{
constexpr RGBA kYellow{255, 255, 0, 255};
constexpr RGBA kCyan{0, 255, 255, 255};

bool vulkanRun()
{
  const auto backends = platform_backends();
  return std::find(backends.begin(), backends.end(), score::gfx::Vulkan) != backends.end();
}

void expect(const ReadbackImage& img, double x, double y, const RGBA& colour)
{
  const RGBA got = at(img, x, y);
  INFO("at (" << x << ", " << y << "): got " << str(got) << ", expected " << str(colour));
  CHECK(close(got, colour));
}

// -----------------------------------------------------------------------------
// Eleven draws of one square, one material each.

constexpr int W = 128;
constexpr int H = 128;

struct Draw
{
  const char* what;
  double x, y;
  bool turnedAway{};
};
const Draw kDraws[] = {
    {"default material", -1.5, 1.2},
    {"shadow_caster off", -0.75, 1.2},
    {"reflection_caster off, rt_mask 0x40", 0., 1.2},
    {"properties hit_group = second", 0.75, 1.2},
    {"tag = second", 1.5, 1.2},
    {"properties hit_group_id = 1, tag = plain", -1.5, 0.25},
    {"alpha mode mask", -0.75, 0.25},
    {"opaque, properties hit_group = alpha_mask", 0., 0.25},
    {"alpha mode blend, emissive", 0.75, 0.25},
    {"single sided, turned away", 1.5, 0.25, true},
    {"double sided, turned away", -1.5, -1., true},
};
constexpr int kDrawCount = int(std::size(kDraws));

struct World
{
  std::vector<std::shared_ptr<ossia::material_component>> materials;
  std::vector<ossia::mesh_component_ptr> meshes;

  World()
  {
    for(int i = 0; i < kDrawCount; i++)
      materials.push_back(makeMaterial(0x3A7E100 + i));
    materials[1]->shadow_caster = false;
    materials[2]->reflection_caster = false;
    materials[2]->properties["rt_mask"] = 0x40;
    materials[3]->properties["hit_group"] = std::string{"second"};
    materials[4]->tag = "second";
    materials[5]->properties["hit_group_id"] = 1;
    materials[5]->tag = "plain";
    materials[6]->alpha = ossia::alpha_mode::mask;
    materials[7]->properties["hit_group"] = std::string{"alpha_mask"};
    materials[8]->alpha = ossia::alpha_mode::blend;
    materials[8]->emissive_factor[0] = 1.f;
    materials[10]->double_sided = true;
    // One mesh for all: the material is the primitive's, so each draw has
    // its own mesh component over the same stable id.
    const MeshData square = quad(0.3f, 0.3f);
    for(int i = 0; i < kDrawCount; i++)
      meshes.push_back(makeMesh(square, 0x3A7E001, materials[i]));
  }

  std::shared_ptr<ossia::scene_state> scene() const
  {
    std::vector<Placement> placements;
    for(int i = 0; i < kDrawCount; i++)
    {
      Placement pl;
      pl.mesh = meshes[i];
      pl.at = {float(kDraws[i].x), float(kDraws[i].y), 0.f};
      if(kDraws[i].turnedAway)
        pl.rotation = kTurnedAway;
      placements.push_back(pl);
    }
    return makeScene(
        placements,
        std::vector<ossia::material_component_ptr>(materials.begin(), materials.end()), 1);
  }
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  // One picture per value of the shader's `what`.
  ossia::flat_map<int, ReadbackImage> img;
  NodeStats node;
  SceneStats scene;
  uint32_t instances{};
  std::vector<std::string> validation;
};

Out run(const char* shader)
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    const Capturing<MessageCapture> capture;
    GfxPipeline p;
    const World world;
    const int sceneIdx
        = p.addNode(std::make_unique<scene::StaticSceneNode>(world.scene()));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture(shader));
    if(sceneIdx < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(score::gfx::Vulkan))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(const auto why = rtUnavailable(p); !why.empty())
    {
      out.skipped = true;
      out.skipReason = why;
      return;
    }
    auto& isf = *p.isf(node);
    for(int what = 0; what < 8; what++)
    {
      setControl(isf, nth_control_input(isf, 0), ossia::value{what});
      p.render(what == 0 ? 4 : 2);
      out.img[what] = p.readback(sink);
    }
    out.node = rtStats(isf);
    out.scene = sceneStats(isf);
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    if(const auto tlas = publishedTlas(isf))
      out.instances = tlas->instanceCount;
#endif
  });
  out.validation = MessageCapture::validationMessages();
  return out;
}

const Out& required()
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  static const Out out = run("rts-materials.rt");
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("refusal: " << out.node.refusal);
  REQUIRE(out.node.refusal.empty());
  return out;
}

// The same scene through the shader that shows what the node says of the
// stages the scene runs.
const Out& requiredStages()
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  static const Out out = run("rts-hit-stages.rt");
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("refusal: " << out.node.refusal);
  REQUIRE(out.node.refusal.empty());
  return out;
}

// The same scene through the shader whose hit groups have material rules.
const Out& requiredRules()
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  static const Out out = run("rts-material-rules.rt");
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("refusal: " << out.node.refusal);
  REQUIRE(out.node.refusal.empty());
  return out;
}

const ReadbackImage& picture(const Out& out, int what)
{
  const auto it = out.img.find(what);
  REQUIRE(it != out.img.end());
  REQUIRE(it->second.valid());
  REQUIRE(it->second.width == W);
  REQUIRE(it->second.height == H);
  return it->second;
}

// The colour of each draw, at its centre and near two of its corners. An
// entry of kMiss: nothing is hit there.
void expectDraws(const ReadbackImage& img, const std::array<RGBA, kDrawCount>& colours)
{
  for(int i = 0; i < kDrawCount; i++)
  {
    INFO("draw " << i << ": " << kDraws[i].what);
    // Above the centre: for the rows the draws are on (y = 1.2 and 0.25),
    // y + 0.125 to y + 0.2 is inside a stripe the any-hit stage keeps.
    expect(img, kDraws[i].x, kDraws[i].y + 0.125, colours[i]);
    expect(img, kDraws[i].x - 0.2, kDraws[i].y + 0.2, colours[i]);
    expect(img, kDraws[i].x + 0.2, kDraws[i].y + 0.175, colours[i]);
  }
  // Between the draws: nothing.
  expect(img, 0., -0.5, kMiss);
  expect(img, 1., -1.2, kMiss);
  expect(img, -0.375, 1.2, kMiss);
}
}

TEST_CASE(
    "scene instances: one mesh, eleven draws, the hit group of each material",
    "[gfx][rt][scene][materials][vulkan]")
{
  const Out& out = required();
  // Every ray, primary type: plain is red, second green, alpha_mask blue.
  expectDraws(
      picture(out, 0),
      {kRed,   // default: group 0
       kRed,   // casters off: still seen by a ray that takes everything
       kRed,
       kGreen, // properties["hit_group"]
       kGreen, // tag
       kGreen, // properties["hit_group_id"] before the tag
       kBlue,  // alpha mask: the group called alpha_mask
       kBlue,  // by name
       kRed,   // blend: no group called alpha_blend here, group 0
       kRed,   // turned away, no cull flag on the ray
       kRed});

  // One bottom level for the eleven draws, built once over the 18 frames.
  CHECK(out.instances == kDrawCount);
  CHECK(out.scene.blasCount == 1);
  CHECK(out.scene.blasBuilds == 1);
  CHECK(out.node.publishedStructures == 1);
  CHECK(out.node.skippedTraces == 0);
}

TEST_CASE(
    "scene instances: a hit group chosen by the features of the material",
    "[gfx][rt][scene][materials][vulkan]")
{
  // The scene of the case above (where draws 8 and 10 are red: that shader
  // has no rule), through a shader with four more groups: `emitters`
  // (yellow) for emissive materials, `two_sided` (cyan) for double-sided
  // ones, `never` (a feature that does not exist), `rest` (white) for what
  // is opaque and single-sided.
  const Out& out = requiredRules();
  expectDraws(
      picture(out, 0),
      {kWhite,  // default: no property, no tag: the first rule that holds is `rest`
       kWhite,
       kWhite,
       kGreen,  // properties["hit_group"]: before any rule
       kGreen,  // tag
       kGreen,  // properties["hit_group_id"]
       kBlue,   // alpha mask: no rule holds, the group called alpha_mask
       kBlue,   // properties["hit_group"] = alpha_mask
       kYellow, // emissive: `emitters`, declared before `rest`
       kWhite,  // turned away, single-sided: `rest`
       kCyan}); // double-sided: `two_sided`
  // The any-hit stage of alpha_mask still runs for the masked material.
  expect(picture(out, 0), -0.75, 0.125, kMiss);
  CHECK(out.instances == kDrawCount);
  CHECK(out.node.publishedStructures == 1);
  CHECK(out.node.skippedTraces == 0);
}

TEST_CASE(
    "scene instances: the shader is told which closest-hit stages the scene runs",
    "[gfx][rt][scene][materials][vulkan]")
{
  // Eleven draws: six in group `plain`, three in `second`, two in
  // `alpha_mask`. In this shader the first two groups run the same
  // closest-hit stage: two stages, the most used by nine draws of eleven.
  // (Counting groups instead of stages would say three, and six of eleven;
  // rts-materials.rt, where the three groups have a stage each, is that
  // case in the unit test of rtHitStageUse.)
  const Out& out = requiredStages();
  CHECK(out.node.hitStages == 2);
  CHECK(out.node.hitStageShare == Catch::Approx(9. / 11.).margin(1e-6));
  // And the shader read the same: red = stages / 8, green = share.
  const RGBA got = at(picture(out, 0), 0., -0.5);
  INFO("got " << str(got));
  CHECK(std::abs(got[0] - 64) <= 2);
  CHECK(std::abs(got[1] - 209) <= 2);
  CHECK(out.instances == kDrawCount);
}

TEST_CASE(
    "scene instances: the any-hit stage runs on materials that are not opaque, only",
    "[gfx][rt][scene][materials][vulkan]")
{
  const Out& out = required();
  const auto& img = picture(out, 0);
  // Draw 6, alpha mode mask, around (-0.75, 0.25), from y = -0.05 to 0.55:
  // the stripes y in [0, 0.25) and [0.5, 0.55) are cut out.
  expect(img, -0.75, 0.375, kBlue);
  expect(img, -0.75, 0.125, kMiss);
  expect(img, -0.95, 0.06, kMiss);
  expect(img, -0.55, 0.19, kMiss);
  expect(img, -0.95, 0.44, kBlue);
  // Draw 7, the same hit group by name with an opaque material, around
  // (0, 0.25): the stage does not run, the square is whole.
  expect(img, 0., 0.375, kBlue);
  expect(img, 0., 0.125, kBlue);
  expect(img, -0.2, 0.06, kBlue);
  expect(img, 0.2, 0.19, kBlue);
  // Draw 8, alpha mode blend, in a group without an any-hit stage: whole.
  expect(img, 0.75, 0.125, kRed);
  expect(img, 0.75, 0.375, kRed);
}

TEST_CASE(
    "scene instances: the second ray type runs the second record of each hit group",
    "[gfx][rt][scene][materials][vulkan]")
{
  const Out& out = required();
  // Probe rays: plain is white, second yellow, alpha_mask cyan. The offset of
  // an instance is its group times the two ray types.
  expectDraws(
      picture(out, 4), {kWhite, kWhite, kWhite, kYellow, kYellow, kYellow, kCyan, kCyan,
                        kWhite, kWhite, kWhite});
  // With its own any-hit record.
  expect(picture(out, 4), -0.75, 0.125, kMiss);
  expect(picture(out, 4), 0., 0.125, kCyan);
}

TEST_CASE(
    "scene instances: the mask says which rays see a draw",
    "[gfx][rt][scene][materials][vulkan]")
{
  const Out& out = required();
  const RGBA r = kRed, g = kGreen, b = kBlue, m = kMiss;

  SECTION("rays for shadow casters do not see a material with shadow_caster off")
  {
    expectDraws(picture(out, 1), {r, m, r, g, g, g, b, b, r, r, r});
  }
  SECTION("rays for reflection casters do not see one with reflection_caster off")
  {
    expectDraws(picture(out, 2), {r, r, m, g, g, g, b, b, r, r, r});
  }
  SECTION("a user bit: only the material whose rt_mask has it")
  {
    expectDraws(picture(out, 3), {m, m, r, m, m, m, m, m, m, m, m});
  }
  SECTION("alpha blended or emissive: only that material")
  {
    expectDraws(picture(out, 6), {m, m, m, m, m, m, m, m, r, m, m});
  }
}

TEST_CASE(
    "scene instances: facing follows the winding, and double-sided materials are "
    "not culled",
    "[gfx][rt][scene][materials][vulkan]")
{
  const Out& out = required();
  const RGBA r = kRed, g = kGreen, b = kBlue, m = kMiss;

  SECTION("back faces culled: the single-sided square turned away is not hit")
  {
    expectDraws(picture(out, 5), {r, r, r, g, g, g, b, b, r, m, r});
  }
  SECTION("front faces culled: only what is turned away, or double-sided, is hit")
  {
    expectDraws(picture(out, 7), {m, m, m, m, m, m, m, m, m, r, r});
  }
}

TEST_CASE(
    "scene instances: no validation message", "[gfx][rt][scene][materials][vulkan]")
{
  const Out& out = required();
  requireValidationLayer();
  for(const auto& m : out.validation)
    UNSCOPED_INFO(m);
  CHECK(out.validation.empty());
}

// -----------------------------------------------------------------------------
// Two consumers of one preprocessor whose hit groups differ.

namespace
{
constexpr int PW = 128;
constexpr int PH = 64;

struct Profiles
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ReadbackImage img;
  NodeStats a, b;
  SceneStats scene;
  std::vector<uint64_t> profiles;
  uint64_t builds[2]{};
  uint32_t instances[2]{};
};

Profiles runProfiles()
{
  Profiles out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto plain = makeMaterial(0x9F0F1);
    auto named = makeMaterial(0x9F0F2);
    named->properties["hit_group"] = std::string{"second"};
    auto tagged = makeMaterial(0x9F0F3);
    tagged->tag = "second";
    auto indexed = makeMaterial(0x9F0F4);
    indexed->properties["hit_group_id"] = 1;
    const MeshData square = quad(0.4f, 0.4f);
    const auto state = makeScene(
        {{makeMesh(square, 0x9F001, plain), {-1.f, 0.8f, 0.f}},
         {makeMesh(square, 0x9F001, named), {1.f, 0.8f, 0.f}},
         {makeMesh(square, 0x9F001, tagged), {-1.f, -0.8f, 0.f}},
         {makeMesh(square, 0x9F001, indexed), {1.f, -0.8f, 0.f}}},
        {plain, named, tagged, indexed}, 1);

    const int sceneIdx = p.addNode(std::make_unique<scene::StaticSceneNode>(state));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int a = p.addRaytrace(fixture("rts-profile-a.rt"));
    const int b = p.addRaytrace(fixture("rts-profile-b.rt"));
    if(sceneIdx < 0 || flat < 0 || a < 0 || b < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(a, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(b, 0));
    // b's picture is shown by a: one render list, one preprocessor renderer.
    p.wire(p.imageOut(b, 0), p.imageIn(a, 0));
    const int sink = p.addSink({PW, PH});
    p.wire(p.imageOut(a, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(score::gfx::Vulkan))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(const auto why = rtUnavailable(p); !why.empty())
    {
      out.skipped = true;
      out.skipReason = why;
      return;
    }
    p.render(6);
    out.img = p.readback(sink);
    out.a = rtStats(*p.isf(a));
    out.b = rtStats(*p.isf(b));
    out.scene = sceneStats(*p.isf(a));
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    if(const auto* g = receivedGeometry(*p.isf(a)))
      for(const auto& as : g->auxiliary_acceleration_structures)
      {
        const std::size_t i = out.profiles.size();
        out.profiles.push_back(as.profile);
        if(i < 2 && as.handle)
        {
          const auto* tlas = static_cast<const score::gfx::RtPublishedTlas*>(as.handle.get());
          out.builds[i] = tlas->builds;
          out.instances[i] = tlas->instanceCount;
        }
      }
#endif
  });
  return out;
}

// World (x, y) in one half of the picture. Each half is the whole view,
// which is twice as wide as high like the picture: the camera follows the
// aspect of what it renders into, so it sees x in [-4.14, 4.14].
RGBA half(const ReadbackImage& img, bool right, double x, double y)
{
  const auto px = scenePixel(PW / 2, PH, x * PH / PW, y);
  return pixel(img, px[0] + (right ? PW / 2 : 0), px[1]);
}
}

TEST_CASE(
    "scene TLAS: consumers with different hit groups each get a structure",
    "[gfx][rt][scene][materials][profiles][vulkan]")
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  static const Profiles out = runProfiles();
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("refusal a: " << out.a.refusal << ", b: " << out.b.refusal);
  REQUIRE(out.a.refusal.empty());
  REQUIRE(out.b.refusal.empty());
  REQUIRE(out.img.valid());
  REQUIRE(out.img.width == PW);
  REQUIRE(out.img.height == PH);

  const auto check = [&](bool right, double x, double y, const RGBA& colour) {
    const RGBA got = half(out.img, right, x, y);
    INFO((right ? "b" : "a") << " at (" << x << ", " << y << "): got " << str(got)
                             << ", expected " << str(colour));
    CHECK(close(got, colour));
  };
  // a: groups plain (red), second (green). b: second (green), plain (red),
  // two ray types. A material that names its group gets the same colour from
  // both: each consumer's structure has that consumer's offsets.
  for(const bool right : {false, true})
  {
    check(right, 1., 0.8, kGreen);   // properties["hit_group"] = second
    check(right, -1., -0.8, kGreen); // tag = second
    check(right, 0., 0., kMiss);
  }
  // A material that names nothing gets each consumer's first group, and one
  // that gives an index that consumer's group of that index: plain then
  // second for a, second then plain for b.
  check(false, -1., 0.8, kRed);
  check(true, -1., 0.8, kGreen);
  check(false, 1., -0.8, kGreen);
  check(true, 1., -0.8, kRed);

  // Two structures, with two profiles, over one bottom level.
  REQUIRE(out.profiles.size() == 2);
  CHECK(out.profiles[0] != out.profiles[1]);
  CHECK(out.profiles[0] != 0);
  CHECK(out.profiles[1] != 0);
  CHECK(out.instances[0] == 4);
  CHECK(out.instances[1] == 4);
  CHECK(out.builds[0] == 1);
  CHECK(out.builds[1] == 1);
  CHECK(out.scene.blasCount == 1);
  CHECK(out.scene.blasBuilds == 1);
  CHECK(out.a.publishedStructures == 1);
  CHECK(out.b.publishedStructures == 1);
  CHECK(out.a.skippedTraces == 0);
  CHECK(out.b.skippedTraces == 0);
}

// -----------------------------------------------------------------------------
// Instance groups and skinned meshes in the structure.

namespace
{
struct Limits
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ReadbackImage picture; // rtn-camera.rt
  ReadbackImage table;   // rts-table.rt
  std::string refusal;
  uint32_t instances{};
  std::vector<std::string> said;
};

std::shared_ptr<ossia::scene_state> limitsScene(int64_t version, float plainX)
{
  auto material = makeMaterial(0x11A17);

  // A square whose every vertex follows joint 1 of a skeleton that moves it
  // 1.5 to the right: a rasterizer that skins draws it there.
  MeshData skinned = quad(0.3f, 0.3f);
  for(int v = 0; v < 4; v++)
  {
    skinned.joints.insert(skinned.joints.end(), {1u, 0u, 0u, 0u});
    skinned.weights.insert(skinned.weights.end(), {1.f, 0.f, 0.f, 0.f});
  }
  auto skeleton = std::make_shared<ossia::skeleton_component>();
  for(const auto& [parent, x] : {std::pair{-1, 0.f}, std::pair{0, 1.5f}})
  {
    ossia::skeleton_joint j;
    j.parent_index = parent;
    j.translation[0] = x;
    skeleton->joints.push_back(j);
    skeleton->joint_node_ids.push_back(
        ossia::scene_node_id{uint64_t(0x500 + skeleton->joints.size())});
  }
  skeleton->dirty_index = 1;

  static const auto plainMesh = makeMesh(quad(0.3f, 0.3f), 0x11A01, makeMaterial(0x11A18));
  static const auto prototype = makeMesh(quad(0.3f, 0.3f), 0x11A03, makeMaterial(0x11A19));
  Placement group;
  group.instances = instanceGroup(prototype, 3);
  group.at = {1.f, 1.f, 0.f};

  auto st = makeScene(
      {{plainMesh, {plainX, 1.f, 0.f}},
       {makeMesh(skinned, 0x11A02, material, skeleton), {-1.f, -1.f, 0.f}},
       group},
      {material}, version);
  st->skeletons = std::make_shared<std::vector<ossia::skeleton_component_ptr>>(
      std::vector<ossia::skeleton_component_ptr>{skeleton});
  return st;
}

ReadbackImage runLimits(Limits& out, const char* shader, QSize size, bool listen)
{
  ReadbackImage img;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    std::optional<Capturing<PreprocessorMessages>> capture;
    if(listen)
      capture.emplace();
    GfxPipeline p;
    auto scene = std::make_unique<scene::StaticSceneNode>(limitsScene(1, -1.f));
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture(shader));
    if(sceneIdx < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink(size);
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(score::gfx::Vulkan))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(const auto why = rtUnavailable(p); !why.empty())
    {
      out.skipped = true;
      out.skipReason = why;
      return;
    }
    p.render(4);
    // The scene is published again, twice: what is said once is said once.
    sceneNode->state = limitsScene(2, -1.2f);
    p.render(3);
    sceneNode->state = limitsScene(3, -1.f);
    p.render(3);
    img = p.readback(sink);
    out.refusal = rtStats(*p.isf(node)).refusal;
#if defined(SCORE_HAS_VULKAN_RAYTRACING)
    if(const auto tlas = publishedTlas(*p.isf(node)))
      out.instances = tlas->instanceCount;
#endif
  });
  return img;
}

const Limits& limits()
{
  static const Limits out = [] {
    Limits l;
    l.picture = runLimits(l, "rtn-camera.rt", {64, 64}, true);
    l.said = PreprocessorMessages::all();
    if(!l.skipped && l.err.empty())
      l.table = runLimits(l, "rts-table.rt", {72, 4}, false);
    return l;
  }();
  return out;
}
}

TEST_CASE(
    "scene TLAS: the instances of a group are traced, a skinned mesh is where its "
    "skeleton puts it",
    "[gfx][rt][scene][materials][limits][vulkan]")
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  const Limits& out = limits();
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("refusal: " << out.refusal);
  REQUIRE(out.refusal.empty());
  REQUIRE(out.picture.valid());
  REQUIRE(out.table.valid());

  // Draw 0, a plain square at (-1, 1): hit, red.
  expect(out.picture, -1., 1., kRed);
  // Draw 1, the skinned square: hit where its skeleton puts it, (0.5, -1),
  // not where its vertices are before skinning, (-1, -1).
  expect(out.picture, 0.5, -1., kGreen);
  expect(out.picture, -1., -1., kMiss);
  // Draw 2, the instance group at (1, 1): its three instances are hit.
  expect(out.picture, 1., 1., kBlue);
  CHECK(out.instances == 5);

  // The table says so, for a shader that wants to know.
  using namespace score::gfx;
  const auto row = [&](int draw) {
    SceneRtDrawGPU r;
    uint32_t words[12];
    for(int i = 0; i < 12; i++)
      words[i] = word(out.table, i, draw);
    std::memcpy(&r, words, sizeof(r));
    return r;
  };
  CHECK(row(0).flags == 0);
  CHECK(row(0).tlas_instance_base == 0);
  CHECK((row(1).flags & SceneRtDrawFlag::SkinnedBindPose) == 0);
  CHECK((row(1).flags & SceneRtDrawFlag::InstanceGroup) == 0);
  CHECK(row(1).tlas_instance_base == 1);
  CHECK((row(2).flags & SceneRtDrawFlag::InstanceGroup) != 0);
  // Its instances follow the two single draws in the structure.
  CHECK(row(2).tlas_instance_base == 2);
  CHECK(row(2).index_count == 6);
  // Its three instances take three slots of the per-instance arrays, after
  // the two single draws.
  CHECK(row(2).inst_slot_base == 2);

  // Neither is a limit any more: nothing is said about them.
  int groups = 0, skinned = 0;
  for(const auto& m : out.said)
  {
    UNSCOPED_INFO(m);
    groups += m.find("instance groups") != std::string::npos;
    skinned += m.find("skinned meshes") != std::string::npos;
  }
  CHECK(groups == 0);
  CHECK(skinned == 0);
}

// -----------------------------------------------------------------------------
// The node's own structure, for a geometry that publishes none: facing as the
// meshes declare it.

TEST_CASE(
    "ray tracing node, plain geometry: facing follows the declared front face",
    "[gfx][rt][node][facing][vulkan]")
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");

  struct Result
  {
    bool skipped{};
    std::string skipReason, err, refusal;
    ossia::flat_map<int, ReadbackImage> img;
    uint32_t published{};
  };
  static const Result out = [] {
    Result r;
    score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
      GfxPipeline p;
      // Three squares facing +z, counter-clockwise seen from there, which is
      // where the camera is.
      TriMesh front = rect(-1.f, 0.8f, 0.4f, 0.4f);
      front.cullBack = true;
      TriMesh declaredClockwise = rect(1.f, 0.8f, 0.4f, 0.4f);
      declaredClockwise.cullBack = true;
      declaredClockwise.clockwiseFront = true;
      const TriMesh unculled = rect(-1.f, -0.8f, 0.4f, 0.4f);
      const int source = p.addNode(std::make_unique<GeometrySourceNode>(
          std::vector<TriMesh>{front, declaredClockwise, unculled}));
      // The camera alone, into the node's camera input.
      const int camera = p.addNode(
          std::make_unique<scene::StaticSceneNode>(makeScene({}, {}, 1)));
      const int node = p.addRaytrace(fixture("rts-materials.rt"));
      if(source < 0 || camera < 0 || node < 0)
      {
        r.err = "node build failed: " + p.error();
        return;
      }
      auto& isf = *p.isf(node);
      if(isf.cameraInput() < 0)
      {
        r.err = "the shader has no camera input";
        return;
      }
      p.wire(p.nodeGeometryOut(source, 0), p.geometryIn(node, 0));
      p.wire(p.nodeSceneOut(camera, 0), isf.input[isf.cameraInput()]);
      const int sink = p.addSink({64, 64});
      p.wire(p.imageOut(node, 0), p.sinkInput(sink));
      if(!p.error().empty())
      {
        r.err = p.error();
        return;
      }
      if(!p.create(score::gfx::Vulkan))
      {
        r.skipped = p.skipped();
        r.skipReason = p.skipReason();
        r.err = r.skipped ? std::string{} : p.error();
        return;
      }
      if(const auto why = rtUnavailable(p); !why.empty())
      {
        r.skipped = true;
        r.skipReason = why;
        return;
      }
      for(const int what : {0, 5, 7})
      {
        setControl(isf, nth_control_input(isf, 0), ossia::value{what});
        p.render(what == 0 ? 4 : 2);
        r.img[what] = p.readback(sink);
      }
      r.refusal = rtStats(isf).refusal;
      r.published = rtStats(isf).publishedStructures;
    });
    return r;
  }();
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("refusal: " << out.refusal);
  REQUIRE(out.refusal.empty());
  // The node's own structure.
  CHECK(out.published == 0);

  const auto colours = [&](int what, const RGBA& a, const RGBA& b, const RGBA& c) {
    const auto it = out.img.find(what);
    REQUIRE(it != out.img.end());
    REQUIRE(it->second.valid());
    INFO("what = " << what);
    expect(it->second, -1., 0.8, a);
    expect(it->second, 1., 0.8, b);
    expect(it->second, -1., -0.8, c);
    expect(it->second, 1., -0.8, kMiss);
  };
  // No cull flag on the ray: everything.
  colours(0, kRed, kRed, kRed);
  // Back faces culled: the square that declares clockwise front faces shows
  // its back to the camera.
  colours(5, kRed, kMiss, kRed);
  // Front faces culled: that one only, and the one that is never culled.
  colours(7, kMiss, kRed, kRed);
}

namespace
{
// The picture of the primary rays (plain red, second green) of the scene as
// made, then after two of its materials were changed where they are and the
// scene published again: the hit group named by a property, to another name;
// the tag that names one, to a tag of the same length that names none.
struct Changed
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  std::string refusal;
  ReadbackImage before, after;
};

Changed runChangedInPlace()
{
  Changed out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const World world;
    auto source = std::make_unique<scene::StaticSceneNode>(world.scene());
    auto* sceneNode = source.get();
    const int sceneIdx = p.addNode(std::move(source));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = p.addRaytrace(fixture("rts-materials.rt"));
    if(sceneIdx < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(score::gfx::Vulkan))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(const auto why = rtUnavailable(p); !why.empty())
    {
      out.skipped = true;
      out.skipReason = why;
      return;
    }
    auto& isf = *p.isf(node);
    setControl(isf, nth_control_input(isf, 0), ossia::value{0});
    p.render(4);
    out.before = p.readback(sink);

    // The same objects, the same dirty_index, as many properties and as long
    // a tag as before.
    world.materials[3]->properties["hit_group"] = std::string{"plain"};
    world.materials[4]->tag = "sec0nd";
    auto again = std::make_shared<ossia::scene_state>(*world.scene());
    again->version = 2;
    again->dirty_index = 2;
    sceneNode->state = again;
    p.render(3);
    out.after = p.readback(sink);
    out.refusal = rtStats(isf).refusal;
  });
  return out;
}
}

TEST_CASE(
    "scene instances: a hit group named by a material changed where it is, is followed",
    "[gfx][rt][scene][materials][vulkan]")
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  static const Changed out = runChangedInPlace();
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("refusal: " << out.refusal);
  REQUIRE(out.refusal.empty());
  REQUIRE(out.before.valid());
  REQUIRE(out.after.valid());

  const auto centre = [](const ReadbackImage& img, int draw) {
    return at(img, kDraws[draw].x, kDraws[draw].y + 0.125);
  };
  // As made: both run `second`.
  CHECK(centre(out.before, 3) == kGreen);
  CHECK(centre(out.before, 4) == kGreen);
  // properties["hit_group"] = plain; a tag that is no group's name: group 0.
  INFO("draw 3 " << str(centre(out.after, 3)) << ", draw 4 " << str(centre(out.after, 4)));
  CHECK(centre(out.after, 3) == kRed);
  CHECK(centre(out.after, 4) == kRed);
  // The others are as they were.
  CHECK(centre(out.after, 0) == kRed);
  CHECK(centre(out.after, 5) == kGreen);
}
