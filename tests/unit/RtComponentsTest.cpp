// The parts of the native ray tracing components that are arithmetic: the
// order of the shader groups and where each record of the shader binding
// table goes, what a bottom level is built from and with which flags, the
// instance struct, scratch ranges, the descriptor set layout, the conversion
// of QRhi resource bindings, and the barrier between two uses of an image.
//
// Nothing here opens a device: what needs one is in test_gfx_ray_trace_slice.
#include <Gfx/Graph/rt/RtAccelerationStructure.hpp>
#include <Gfx/Graph/rt/RtDescriptors.hpp>
#include <Gfx/Graph/rt/RtInstanceFill.hpp>
#include <Gfx/Graph/rt/RtPipeline.hpp>
#include <Gfx/Graph/rt/RtPipelineCache.hpp>
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtSceneAccel.hpp>
#include <Gfx/Graph/rt/RtSkinDeform.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)

#include <isf.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

using namespace score::gfx;
using Catch::Matchers::ContainsSubstring;

namespace
{
std::string slurp(const std::filesystem::path& p)
{
  std::ifstream f{p, std::ios::binary};
  REQUIRE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

isf::raytrace_pipeline parse(const std::filesystem::path& p)
{
  isf::parser parser{slurp(p), isf::parser::ShaderType::RawRaytracePipeline};
  return parser.data().raytrace;
}

isf::raytrace_pipeline unitFixture(const char* name)
{
  return parse(std::filesystem::path{RT_TEST_FIXTURE_DIR} / name);
}

isf::raytrace_pipeline sliceFixture()
{
  return parse(std::filesystem::path{GFX_TEST_RAYTRACE_DIR} / "rt-slice.rt");
}

// What the RTX 4090 reports (driver 595.99.02).
RayTracingCaps nvidiaCaps()
{
  RayTracingCaps c;
  c.available = true;
  c.shaderGroupHandleSize = 32;
  c.shaderGroupHandleAlignment = 32;
  c.shaderGroupBaseAlignment = 64;
  c.maxShaderGroupStride = 4096;
  c.maxRayRecursionDepth = 31;
  return c;
}

template <typename T>
T* fake(uintptr_t v)
{
  return reinterpret_cast<T*>(v);
}
}

TEST_CASE("RT pipeline: stage kinds map to their Vulkan stage", "[rt][pipeline]")
{
  using K = isf::raytrace_stage_kind;
  CHECK(rtStageFlag(K::raygen) == VK_SHADER_STAGE_RAYGEN_BIT_KHR);
  CHECK(rtStageFlag(K::miss) == VK_SHADER_STAGE_MISS_BIT_KHR);
  CHECK(rtStageFlag(K::closest_hit) == VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR);
  CHECK(rtStageFlag(K::any_hit) == VK_SHADER_STAGE_ANY_HIT_BIT_KHR);
  CHECK(rtStageFlag(K::intersection) == VK_SHADER_STAGE_INTERSECTION_BIT_KHR);
  CHECK(rtStageFlag(K::callable) == VK_SHADER_STAGE_CALLABLE_BIT_KHR);
}

TEST_CASE("RT pipeline: shader groups follow the descriptor's order", "[rt][pipeline]")
{
  // rt-slice.rt: 2 ray types, 2 miss, 5 hit groups, no callable.
  const auto rt = sliceFixture();
  REQUIRE(rt.ray_types.size() == 2);
  REQUIRE(rt.miss.size() == 2);
  REQUIRE(rt.hit_groups.size() == 5);
  const auto groups = rtShaderGroups(rt);
  REQUIRE(groups.size() == 1 + 2 + 5 * 2);
  REQUIRE(groups.size() == rt.groups.size());

  const auto stageNamed = [&](uint32_t stage) -> std::string {
    if(stage == VK_SHADER_UNUSED_KHR)
      return "-";
    REQUIRE(stage < rt.stages.size());
    return rt.stages[stage].name;
  };

  for(const auto& g : groups)
  {
    CHECK(g.sType == VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR);
    CHECK(g.pNext == nullptr);
    CHECK(g.pShaderGroupCaptureReplayHandle == nullptr);
  }

  // [0] raygen.
  CHECK(groups[0].type == VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR);
  CHECK(groups[0].generalShader == 0);
  CHECK(rt.stages[0].kind == isf::raytrace_stage_kind::raygen);
  CHECK(groups[0].closestHitShader == VK_SHADER_UNUSED_KHR);
  CHECK(groups[0].anyHitShader == VK_SHADER_UNUSED_KHR);
  CHECK(groups[0].intersectionShader == VK_SHADER_UNUSED_KHR);

  // [1 + m] MISS[m].
  CHECK(groups[1].type == VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR);
  CHECK(stageNamed(groups[1].generalShader) == "background");
  CHECK(stageNamed(groups[2].generalShader) == "lit");

  // [3 + h * 2 + r].
  const auto hit = [&](const char* group, int ray) -> const auto& {
    const int h = rt.hit_group_index(group);
    REQUIRE(h >= 0);
    return groups[std::size_t(rt.hit_group_offset + h * 2 + ray)];
  };
  CHECK(rt.hit_group_index("tinted") == 0);
  CHECK(rt.hit_group_index("receiver") == 4);

  CHECK(hit("tinted", 0).type == VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR);
  CHECK(stageNamed(hit("tinted", 0).closestHitShader) == "tinted");
  CHECK(stageNamed(hit("tinted", 1).closestHitShader) == "occlude");
  CHECK(hit("tinted", 0).generalShader == VK_SHADER_UNUSED_KHR);

  // A ray type without a hit stage is a group with every stage unused.
  CHECK(hit("fetched", 1).type == VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR);
  CHECK(hit("fetched", 1).closestHitShader == VK_SHADER_UNUSED_KHR);
  CHECK(hit("fetched", 1).anyHitShader == VK_SHADER_UNUSED_KHR);

  CHECK(stageNamed(hit("cutout", 0).closestHitShader) == "from_palette");
  CHECK(stageNamed(hit("cutout", 0).anyHitShader) == "holes");
  CHECK(hit("cutout", 0).intersectionShader == VK_SHADER_UNUSED_KHR);

  CHECK(hit("discs", 0).type == VK_RAY_TRACING_SHADER_GROUP_TYPE_PROCEDURAL_HIT_GROUP_KHR);
  CHECK(stageNamed(hit("discs", 0).intersectionShader) == "disc");
  CHECK(stageNamed(hit("discs", 0).closestHitShader) == "disc_shade");
  // The intersection stage belongs to the geometry: the shadow ray type of a
  // procedural group keeps it.
  CHECK(hit("discs", 1).type == VK_RAY_TRACING_SHADER_GROUP_TYPE_PROCEDURAL_HIT_GROUP_KHR);
  CHECK(stageNamed(hit("discs", 1).intersectionShader) == "disc");
  CHECK(hit("discs", 1).closestHitShader == VK_SHADER_UNUSED_KHR);
}

TEST_CASE("RT pipeline: callables come last", "[rt][pipeline]")
{
  const auto rt = unitFixture("rt-procedural.rt");
  const auto groups = rtShaderGroups(rt);
  REQUIRE(rt.callables.size() == 2);
  REQUIRE(groups.size() == 1 + 1 + 2 * 1 + 2);
  CHECK(rt.callable_group_offset == 4);
  for(int c = 0; c < 2; c++)
  {
    const auto& g = groups[std::size_t(rt.callable_group_offset + c)];
    CHECK(g.type == VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR);
    REQUIRE(g.generalShader < rt.stages.size());
    CHECK(rt.stages[g.generalShader].kind == isf::raytrace_stage_kind::callable);
    CHECK(rt.stages[g.generalShader].name == rt.callables[std::size_t(c)].name);
  }
}

TEST_CASE("RT pipeline: the recursion depth is clamped to the device", "[rt][pipeline]")
{
  auto rt = sliceFixture();
  auto caps = nvidiaCaps();
  CHECK(rt.max_recursion_depth == 2);
  CHECK(rtRecursionDepth(rt, caps) == 2);
  caps.maxRayRecursionDepth = 1;
  CHECK(rtRecursionDepth(rt, caps) == 1);
  rt.max_recursion_depth = 64;
  caps.maxRayRecursionDepth = 31;
  CHECK(rtRecursionDepth(rt, caps) == 31);
  rt.max_recursion_depth = 0;
  CHECK(rtRecursionDepth(rt, caps) == 0);
  rt.max_recursion_depth = -3;
  CHECK(rtRecursionDepth(rt, caps) == 0);
}

TEST_CASE("RT pipeline: which closest-hit stages a scene's instances run", "[rt][pipeline]")
{
  // rts-materials.rt: two ray types, three hit groups, each with its own
  // closest-hit stage for the first ray type. rts-hit-stages.rt: the same
  // groups, the first two sharing a stage.
  const auto three = parse(std::filesystem::path{GFX_TEST_RAYTRACE_DIR} / "rts-materials.rt");
  const auto two = parse(std::filesystem::path{GFX_TEST_RAYTRACE_DIR} / "rts-hit-stages.rt");
  REQUIRE(three.ray_types.size() == 2);
  REQUIRE(three.hit_groups.size() == 3);

  // Six instances in group 0, three in group 1, two in group 2: offsets
  // 0, 2 and 4.
  std::vector<RtInstance> instances;
  const auto add = [&](uint32_t group, int n) {
    for(int i = 0; i < n; i++)
    {
      RtInstance inst;
      inst.sbtOffset = group * 2;
      instances.push_back(inst);
    }
  };
  add(0, 6);
  add(1, 3);
  add(2, 2);
  const auto counts = rtInstancesPerSbtOffset(instances);
  REQUIRE(counts.size() == 5);
  CHECK(counts[0] == 6);
  CHECK(counts[1] == 0);
  CHECK(counts[2] == 3);
  CHECK(counts[4] == 2);

  auto use = rtHitStageUse(three, counts);
  CHECK(use.stages == 3);
  CHECK(use.share == 6.f / 11.f);
  use = rtHitStageUse(two, counts);
  CHECK(use.stages == 2);
  CHECK(use.share == 9.f / 11.f);

  // One group for everything; no instance at all; an offset no group has.
  use = rtHitStageUse(three, std::vector<uint32_t>{0, 0, 40});
  CHECK(use.stages == 1);
  CHECK(use.share == 1.f);
  use = rtHitStageUse(three, {});
  CHECK(use.stages == 0);
  CHECK(use.share == 1.f);
  use = rtHitStageUse(three, std::vector<uint32_t>{1, 0, 0, 0, 0, 0, 0, 0, 3});
  CHECK(use.stages == 2);
  CHECK(use.share == 0.75f);
  CHECK(rtInstancesPerSbtOffset({}).empty());
}

TEST_CASE("RT shader binding table: regions and records", "[rt][sbt]")
{
  const auto rt = sliceFixture();
  const auto l = rtSbtLayout(rt, nvidiaCaps());
  INFO(l.error);
  REQUIRE(l.valid());
  CHECK(l.handleSize == 32);

  // Handles of 32 bytes aligned on 32, regions aligned on 64.
  CHECK(l.raygen.offset == 0);
  CHECK(l.raygen.stride == 32);
  CHECK(l.raygen.size == 32); // one record: size == stride
  CHECK(l.raygen.count == 1);
  CHECK(l.raygen.firstGroup == 0);

  CHECK(l.miss.offset == 64);
  CHECK(l.miss.stride == 32);
  CHECK(l.miss.size == 64);
  CHECK(l.miss.count == 2);
  CHECK(l.miss.firstGroup == 1);

  CHECK(l.hit.offset == 128);
  CHECK(l.hit.stride == 32);
  CHECK(l.hit.size == 320);
  CHECK(l.hit.count == 10);
  CHECK(l.hit.firstGroup == 3);

  // No callable: no region.
  CHECK(l.callable.count == 0);
  CHECK(l.callable.size == 0);
  CHECK(l.callable.stride == 0);
  CHECK(l.size == 448);

  // The record of (hit group h, ray type r) is h * R + r records into the
  // hit region: what instanceShaderBindingTableRecordOffset + sbtRecordOffset
  // index.
  const int R = rt.hit_record_stride();
  for(int h = 0; h < 5; h++)
    for(int r = 0; r < R; r++)
      CHECK(
          l.recordOffset(uint32_t(rt.hit_group_offset + h * R + r))
          == l.hit.offset + VkDeviceSize(h * R + r) * l.hit.stride);
  CHECK(l.recordOffset(0) == 0);
  CHECK(l.recordOffset(1) == 64);
  CHECK(l.recordOffset(2) == 96);
  CHECK(l.recordOffset(13) == ~VkDeviceSize(0));
}

TEST_CASE("RT shader binding table: other alignments", "[rt][sbt]")
{
  const auto rt = unitFixture("rt-procedural.rt"); // 1 miss, 2 hit groups x 1, 2 callables
  RayTracingCaps caps = nvidiaCaps();

  SECTION("a handle smaller than its alignment")
  {
    caps.shaderGroupHandleSize = 24;
    caps.shaderGroupHandleAlignment = 16;
    caps.shaderGroupBaseAlignment = 128;
    const auto l = rtSbtLayout(rt, caps);
    REQUIRE(l.valid());
    CHECK(l.raygen.stride == 32);
    CHECK(l.raygen.size == 32);
    CHECK(l.miss.offset == 128);
    CHECK(l.miss.size == 32);
    CHECK(l.hit.offset == 256);
    CHECK(l.hit.size == 64);
    CHECK(l.callable.offset == 384);
    CHECK(l.callable.size == 64);
    CHECK(l.callable.firstGroup == 4);
    CHECK(l.size == 448);
    for(const RtSbtRegion* r : {&l.raygen, &l.miss, &l.hit, &l.callable})
    {
      CHECK(r->offset % caps.shaderGroupBaseAlignment == 0);
      CHECK(r->stride % caps.shaderGroupHandleAlignment == 0);
      CHECK(r->stride >= caps.shaderGroupHandleSize);
      CHECK(r->size == r->stride * r->count);
    }
    CHECK(l.recordOffset(5) == 384 + 32);
  }

  SECTION("no alignment at all")
  {
    caps.shaderGroupHandleSize = 20;
    caps.shaderGroupHandleAlignment = 0;
    caps.shaderGroupBaseAlignment = 1;
    const auto l = rtSbtLayout(rt, caps);
    REQUIRE(l.valid());
    CHECK(l.raygen.stride == 20);
    CHECK(l.miss.offset == 20);
    CHECK(l.hit.offset == 40);
    CHECK(l.callable.offset == 80);
    CHECK(l.size == 120);
  }

  SECTION("a device without a handle size")
  {
    caps.shaderGroupHandleSize = 0;
    const auto l = rtSbtLayout(rt, caps);
    CHECK_FALSE(l.valid());
    CHECK_THAT(l.error, ContainsSubstring("handle size"));
  }

  SECTION("a record larger than the maximum stride")
  {
    caps.maxShaderGroupStride = 16;
    const auto l = rtSbtLayout(rt, caps);
    CHECK_FALSE(l.valid());
    CHECK_THAT(l.error, ContainsSubstring("maximum stride"));
  }

  SECTION("a descriptor whose groups do not add up")
  {
    auto broken = rt;
    broken.groups.pop_back();
    CHECK_FALSE(rtSbtLayout(broken, caps).valid());
    broken = rt;
    broken.hit_group_offset = 1;
    CHECK_FALSE(rtSbtLayout(broken, caps).valid());
  }
}

TEST_CASE("RT acceleration structures: build flags", "[rt][as]")
{
  const auto staticFlags = rtBlasBuildFlags({});
  CHECK((staticFlags & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR));
  CHECK((staticFlags & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR));
  CHECK_FALSE((staticFlags & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR));
  CHECK_FALSE((staticFlags & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR));
  CHECK_FALSE((staticFlags & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_KHR));

  const auto dynamicFlags = rtBlasBuildFlags({.dynamic = true});
  CHECK((dynamicFlags & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR));
  CHECK((dynamicFlags & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR));
  // Fast trace and fast build exclude each other
  // (VUID-VkAccelerationStructureBuildGeometryInfoKHR-flags-03796).
  CHECK_FALSE((dynamicFlags & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR));
  CHECK_FALSE((dynamicFlags & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR));

  CHECK(
      (rtBlasBuildFlags({.positionFetch = true})
       & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_KHR));
  CHECK(
      (rtBlasBuildFlags({.dynamic = true, .positionFetch = true})
       & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_KHR));

  const auto tlas = rtTlasBuildFlags();
  CHECK_FALSE((tlas & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR));
  CHECK_FALSE(
      ((tlas & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR)
       && (tlas & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR)));
}

TEST_CASE("RT acceleration structures: triangle geometry", "[rt][as]")
{
  RtBlasGeometry geo;
  RtTriangles t;
  t.vertices = 0x1000;
  t.vertexCount = 6;
  t.vertexStride = 16;
  t.triangleCount = 2;
  geo.triangles.push_back(t);

  RtTriangles indexed = t;
  indexed.vertices = 0x2000;
  indexed.vertexCount = 4;
  indexed.indices = 0x3000;
  indexed.indexType = VK_INDEX_TYPE_UINT16;
  indexed.transform = 0x4000;
  indexed.opaque = false;
  geo.triangles.push_back(indexed);

  std::vector<uint32_t> counts;
  std::string error;
  const auto g = rtBlasGeometries(geo, counts, &error);
  INFO(error);
  REQUIRE(g.size() == 2);
  CHECK(counts == std::vector<uint32_t>{2, 2});

  CHECK(g[0].sType == VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR);
  CHECK(g[0].geometryType == VK_GEOMETRY_TYPE_TRIANGLES_KHR);
  CHECK(g[0].flags == VK_GEOMETRY_OPAQUE_BIT_KHR);
  const auto& a = g[0].geometry.triangles;
  CHECK(a.sType == VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR);
  CHECK(a.vertexFormat == VK_FORMAT_R32G32B32_SFLOAT);
  CHECK(a.vertexData.deviceAddress == 0x1000);
  CHECK(a.vertexStride == 16);
  CHECK(a.maxVertex == 5); // the highest index, not the count
  CHECK(a.indexType == VK_INDEX_TYPE_NONE_KHR);
  CHECK(a.indexData.deviceAddress == 0);
  CHECK(a.transformData.deviceAddress == 0);

  CHECK(g[1].flags == 0); // not opaque: any-hit stages run
  const auto& b = g[1].geometry.triangles;
  CHECK(b.maxVertex == 3);
  CHECK(b.indexType == VK_INDEX_TYPE_UINT16);
  CHECK(b.indexData.deviceAddress == 0x3000);
  CHECK(b.transformData.deviceAddress == 0x4000);
}

TEST_CASE("RT acceleration structures: boxes", "[rt][as]")
{
  RtBlasGeometry geo;
  geo.aabbs.push_back(RtAabbs{.data = 0x5000, .stride = 32, .count = 7, .opaque = false});
  std::vector<uint32_t> counts;
  const auto g = rtBlasGeometries(geo, counts);
  REQUIRE(g.size() == 1);
  CHECK(counts == std::vector<uint32_t>{7});
  CHECK(g[0].geometryType == VK_GEOMETRY_TYPE_AABBS_KHR);
  CHECK(g[0].flags == 0);
  CHECK(
      g[0].geometry.aabbs.sType
      == VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR);
  CHECK(g[0].geometry.aabbs.data.deviceAddress == 0x5000);
  CHECK(g[0].geometry.aabbs.stride == 32);
}

TEST_CASE("RT acceleration structures: geometry that cannot be built", "[rt][as]")
{
  std::vector<uint32_t> counts{1, 2, 3};
  std::string error;
  const auto rejected = [&](const RtBlasGeometry& geo, const char* why) {
    error.clear();
    counts.assign({9});
    const auto g = rtBlasGeometries(geo, counts, &error);
    INFO(why << " -> " << error);
    CHECK(g.empty());
    CHECK_THAT(error, ContainsSubstring(why));
  };

  RtTriangles ok;
  ok.vertices = 0x1000;
  ok.vertexCount = 3;
  ok.triangleCount = 1;
  RtAabbs box{.data = 0x2000, .count = 1};

  rejected({}, "at least one geometry");
  rejected({.triangles = {ok}, .aabbs = {box}}, "not both");

  auto t = ok;
  t.vertices = 0;
  rejected({.triangles = {t}}, "without vertices");
  t = ok;
  t.triangleCount = 0;
  rejected({.triangles = {t}}, "without vertices");
  t = ok;
  t.indexType = VK_INDEX_TYPE_UINT32;
  rejected({.triangles = {t}}, "index type without indices");
  t = ok;
  t.indices = 0x3000;
  rejected({.triangles = {t}}, "indices without an index type");
  t = ok;
  t.indices = 0x3000;
  t.indexType = VK_INDEX_TYPE_UINT8;
  rejected({.triangles = {t}}, "16 or 32 bits");
  t = ok;
  t.vertexStride = 10;
  rejected({.triangles = {t}}, "vertex stride");
  t = ok;
  t.vertexStride = 8;
  rejected({.triangles = {t}}, "vertex stride");
  t = ok;
  t.triangleCount = 2; // 6 vertices needed, 3 given, no indices
  rejected({.triangles = {t}}, "more triangles");

  auto b = box;
  b.data = 0;
  rejected({.aabbs = {b}}, "without data");
  b = box;
  b.stride = 20;
  rejected({.aabbs = {b}}, "multiple of 8");
  b = box;
  b.stride = 28;
  rejected({.aabbs = {b}}, "multiple of 8");

  // Without an error string too.
  CHECK(rtBlasGeometries({}, counts).empty());
  CHECK(counts.empty());
}

TEST_CASE("RT acceleration structures: the instance struct", "[rt][as]")
{
  RtInstance i;
  // Identity by default.
  auto v = rtInstance(i);
  for(int r = 0; r < 3; r++)
    for(int c = 0; c < 4; c++)
      CHECK(v.transform.matrix[r][c] == (r == c ? 1.f : 0.f));
  CHECK(v.mask == 0xFF);
  CHECK(v.instanceCustomIndex == 0);
  CHECK(v.instanceShaderBindingTableRecordOffset == 0);
  CHECK(v.flags == 0);

  i.transform[0][3] = 2.f;
  i.transform[1][3] = -3.f;
  i.transform[2][3] = 4.f;
  i.customIndex = 0x123456;
  i.mask = 0x0F;
  i.sbtOffset = 6;
  i.flags = VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR
            | VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
  i.blas = 0xABCDEF0000ull;
  v = rtInstance(i);
  // Row-major 3x4: the translation is the last column.
  CHECK(v.transform.matrix[0][3] == 2.f);
  CHECK(v.transform.matrix[1][3] == -3.f);
  CHECK(v.transform.matrix[2][3] == 4.f);
  CHECK(v.instanceCustomIndex == 0x123456);
  CHECK(v.mask == 0x0F);
  CHECK(v.instanceShaderBindingTableRecordOffset == 6);
  CHECK(
      v.flags
      == (VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR
          | VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR));
  CHECK(v.accelerationStructureReference == 0xABCDEF0000ull);

  // 24-bit fields keep their low 24 bits and leave their neighbours alone.
  i.customIndex = 0xFF000001u;
  i.sbtOffset = 0xFF000002u;
  v = rtInstance(i);
  CHECK(v.instanceCustomIndex == 1);
  CHECK(v.mask == 0x0F);
  CHECK(v.instanceShaderBindingTableRecordOffset == 2);
  CHECK(sizeof(VkAccelerationStructureInstanceKHR) == 64);
}

TEST_CASE("RT acceleration structures: scratch ranges", "[rt][as]")
{
  using B = RtAccelerationStructureBuilder;
  const std::vector<VkDeviceSize> sizes{100, 1, 128, 0, 7};
  const auto at = B::scratchOffsets(sizes, 128);
  // One offset per build, then the total.
  REQUIRE(at.size() == 6);
  CHECK(at == std::vector<VkDeviceSize>{0, 128, 256, 384, 384, 391});
  for(std::size_t i = 0; i + 1 < at.size(); i++)
    CHECK(at[i] % 128 == 0);
  // Ranges do not overlap.
  for(std::size_t i = 0; i + 2 < at.size(); i++)
    CHECK(at[i] + sizes[i] <= at[i + 1]);

  CHECK(B::scratchOffsets(sizes, 0) == std::vector<VkDeviceSize>{0, 100, 101, 229, 229, 236});
  CHECK(B::scratchOffsets(sizes, 1) == B::scratchOffsets(sizes, 0));
  CHECK(B::scratchOffsets({}, 128) == std::vector<VkDeviceSize>{0});

  CHECK(rtAlignUp(0, 256) == 0);
  CHECK(rtAlignUp(1, 256) == 256);
  CHECK(rtAlignUp(256, 256) == 256);
  CHECK(rtAlignUp(257, 256) == 512);
  CHECK(rtAlignUp(33, 0) == 33);
}

TEST_CASE("RT acceleration structures: the builder refuses what it cannot build", "[rt][as]")
{
  RtAccelerationStructureBuilder builder;
  std::string error;

  RtTriangles tri;
  tri.vertices = 0x1000;
  tri.vertexCount = 3;
  tri.triangleCount = 1;
  const RtBlasGeometry geo{.triangles = {tri}};

  // No structure.
  RtAccelerationStructure none;
  CHECK_FALSE(builder.addBlas(none, geo, false, &error));
  CHECK_THAT(error, ContainsSubstring("bottom-level"));
  CHECK_FALSE(builder.addTlas(none, 0x9000, 1, &error));
  CHECK_THAT(error, ContainsSubstring("top-level"));

  // A structure that only exists as far as the builder's checks go.
  RtAccelerationStructure blas;
  blas.handle = fake<VkAccelerationStructureKHR_T>(0x10);
  blas.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
  blas.flags = rtBlasBuildFlags({});
  blas.capacity = {1};

  auto two = geo;
  two.triangles.push_back(tri);
  CHECK_FALSE(builder.addBlas(blas, two, false, &error));
  CHECK_THAT(error, ContainsSubstring("another geometry count"));

  auto bigger = geo;
  bigger.triangles[0].vertexCount = 6;
  bigger.triangles[0].triangleCount = 2;
  CHECK_FALSE(builder.addBlas(blas, bigger, false, &error));
  CHECK_THAT(error, ContainsSubstring("more primitives"));

  // An update of a structure made for building once.
  CHECK_FALSE(builder.addBlas(blas, geo, true, &error));
  CHECK_THAT(error, ContainsSubstring("not created to be updated"));

  // An update before any build, then with another primitive count.
  RtAccelerationStructure dynamic = blas;
  dynamic.flags = rtBlasBuildFlags({.dynamic = true});
  dynamic.capacity = {2};
  CHECK_FALSE(builder.addBlas(dynamic, geo, true, &error));
  CHECK_THAT(error, ContainsSubstring("previous build"));
  dynamic.built = true;
  dynamic.lastBuilt = {2};
  CHECK_FALSE(builder.addBlas(dynamic, geo, true, &error));
  CHECK_THAT(error, ContainsSubstring("same primitive counts"));
  CHECK(builder.empty());
  dynamic.lastBuilt = {1};
  CHECK(builder.addBlas(dynamic, geo, true, &error));
  CHECK_FALSE(builder.empty());

  // A top level.
  RtAccelerationStructure tlas;
  tlas.handle = fake<VkAccelerationStructureKHR_T>(0x20);
  tlas.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  tlas.capacity = {16};
  CHECK_FALSE(builder.addTlas(tlas, 0x9000, 17, &error));
  CHECK_THAT(error, ContainsSubstring("more instances"));
  CHECK_FALSE(builder.addTlas(tlas, 0, 1, &error));
  CHECK_THAT(error, ContainsSubstring("without an address"));
  CHECK_FALSE(builder.addBlas(tlas, geo, false, &error));
  CHECK(builder.addTlas(tlas, 0x9000, 0, &error)); // an empty scene is a scene
  builder.discard();
  CHECK(builder.addTlas(tlas, 0x9000, 16, &error));

  // Without a device nothing is recorded, and the queue is emptied.
  RtRetireQueue retire;
  CHECK_FALSE(builder.record(RtDevice{}, RtFrameCommands{}, retire, 0, &error));
  CHECK(builder.empty());
  CHECK(retire.empty());
  // Nothing queued: nothing to do, whatever the device.
  CHECK(builder.record(RtDevice{}, RtFrameCommands{}, retire));
}

TEST_CASE("RT instance groups: the record of an instance", "[rt][as][instances]")
{
  // A model that scales by 2 and moves by (10, 20, 30), column-major.
  const float model[16]{2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 10, 20, 30, 1};
  const uint64_t blas = 0x0000123456789AB0ull;
  using Fill = RtInstanceFill;

  // The compact slot: translation, colour.
  const Fill::SlotLayout compact{32, 0, 0};
  const float slot[8]{1, 2, 3, 0, 1, 1, 1, 1};
  const auto g = Fill::group(model, 5, 7, 11, false, 0x01ABCDEF, 0x81, 0x02000003, 0x105, blas);
  CHECK(g.first == 5);
  CHECK(g.count == 7);
  CHECK(g.slot_base == 11);
  CHECK(g.flags == 0);

  // What the CPU writes for the same instance: model * translate(1, 2, 3).
  RtInstance ref;
  const float rows[3][4]{{2, 0, 0, 12}, {0, 2, 0, 24}, {0, 0, 2, 36}};
  std::memcpy(ref.transform, rows, sizeof(rows));
  ref.customIndex = 0x00ABCDEF;
  ref.mask = 0x81;
  ref.sbtOffset = 3;
  ref.flags = 0x05;
  ref.blas = blas;
  const VkAccelerationStructureInstanceKHR expected = rtInstance(ref);
  auto words = Fill::record(g, slot, compact);
  REQUIRE(sizeof(words) == sizeof(expected));
  CHECK(std::memcmp(words.data(), &expected, sizeof(expected)) == 0);

  // The full slot: three columns of a linear part (a quarter turn about z,
  // x to y), then the translation.
  const Fill::SlotLayout full{96, 0, 48};
  float wide[24]{};
  wide[0 + 1] = 1.f;  // column 0 = (0, 1, 0)
  wide[4 + 0] = -1.f; // column 1 = (-1, 0, 0)
  wide[8 + 2] = 1.f;  // column 2 = (0, 0, 1)
  wide[12] = 1.f;
  wide[13] = 2.f;
  wide[14] = 3.f;
  const auto gm = Fill::group(model, 0, 1, 0, true, 1, 0xFF, 0, 0, blas);
  CHECK(gm.flags == Fill::HasMatrix);
  const float turned[3][4]{{0, -2, 0, 12}, {2, 0, 0, 24}, {0, 0, 2, 36}};
  std::memcpy(ref.transform, turned, sizeof(turned));
  ref.customIndex = 1;
  ref.mask = 0xFF;
  ref.sbtOffset = 0;
  ref.flags = 0;
  const VkAccelerationStructureInstanceKHR expectedTurned = rtInstance(ref);
  words = Fill::record(gm, wide, full);
  CHECK(std::memcmp(words.data(), &expectedTurned, sizeof(expectedTurned)) == 0);

  // Without the flag the linear part of the slot is not read.
  const auto gt = Fill::group(model, 0, 1, 0, false, 1, 0xFF, 0, 0, blas);
  std::memcpy(ref.transform, rows, sizeof(rows));
  const VkAccelerationStructureInstanceKHR expectedPlain = rtInstance(ref);
  words = Fill::record(gt, wide, full);
  CHECK(std::memcmp(words.data(), &expectedPlain, sizeof(expectedPlain)) == 0);
}

TEST_CASE("RT skinned meshes: a vertex in its pose", "[rt][as][skin]")
{
  using Deform = RtSkinDeform;
  const auto nearly = [](const float a[3], float x, float y, float z) {
    return std::abs(a[0] - x) < 1e-5f && std::abs(a[1] - y) < 1e-5f
           && std::abs(a[2] - z) < 1e-5f;
  };
  // Column-major matrices, one after the other: a skeleton of one joint
  // nobody uses, then one of four: a move by (1, 2, 3), a quarter turn about
  // z (x to y), a stretch by 2 along x, a mirror of x.
  const float joints[5 * 16]{
      9, 0, 0, 0, 0, 9, 0, 0, 0, 0, 9, 0, 9, 9, 9, 1, //
      1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1, //
      0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, //
      2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, //
      -1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  const float s = std::sqrt(0.5f);
  Deform::Vertex bind;
  bind.position[0] = 1.f;
  bind.normal[0] = 1.f;
  bind.tangent[1] = 1.f;

  // No weight: the vertex stays where it is, as the rasterizer leaves it.
  {
    const uint32_t j[4]{0, 1, 2, 3};
    const float w[4]{0, 0, 0, 0};
    const auto v = Deform::pose(bind, j, w, joints, 1);
    CHECK(nearly(v.position, 1, 0, 0));
    CHECK(nearly(v.normal, 1, 0, 0));
    CHECK(nearly(v.tangent, 0, 1, 0));
  }
  // One joint, found past the skeleton's first matrix; the weights need not
  // sum to one.
  {
    const uint32_t j[4]{0, 0, 0, 0};
    const float w[4]{0.25f, 0, 0, 0};
    const auto v = Deform::pose(bind, j, w, joints, 1);
    CHECK(nearly(v.position, 2, 2, 3));
    CHECK(nearly(v.normal, 1, 0, 0));
    CHECK(nearly(v.tangent, 0, 1, 0));
  }
  // Half the move and half the turn: the matrices are blended, the normal
  // and the tangent come out normalized.
  {
    const uint32_t j[4]{0, 1, 0, 0};
    const float w[4]{0.5f, 0.5f, 0, 0};
    const auto v = Deform::pose(bind, j, w, joints, 1);
    CHECK(nearly(v.position, 1.0f, 1.5f, 1.5f));
    CHECK(nearly(v.normal, s, s, 0));
    CHECK(nearly(v.tangent, -s, s, 0));
  }
  // A stretch: the normal goes by the inverse transpose, the tangent by the
  // matrix.
  {
    Deform::Vertex d = bind;
    d.normal[0] = s;
    d.normal[1] = s;
    d.tangent[0] = s;
    d.tangent[1] = s;
    const uint32_t j[4]{2, 0, 0, 0};
    const float w[4]{1, 0, 0, 0};
    const auto v = Deform::pose(d, j, w, joints, 1);
    CHECK(nearly(v.position, 2, 0, 0));
    const float n = std::sqrt(1.25f);
    CHECK(nearly(v.normal, 0.5f / n, 1.f / n, 0));
    const float t = std::sqrt(5.f);
    CHECK(nearly(v.tangent, 2.f / t, 1.f / t, 0));
  }
  // A mirror turns the normal with the surface.
  {
    const uint32_t j[4]{3, 0, 0, 0};
    const float w[4]{1, 0, 0, 0};
    const auto v = Deform::pose(bind, j, w, joints, 1);
    CHECK(nearly(v.position, -1, 0, 0));
    CHECK(nearly(v.normal, -1, 0, 0));
    CHECK(nearly(v.tangent, 0, 1, 0));
  }
  // A mesh without normals keeps none: a hit then takes the triangle's.
  {
    Deform::Vertex d = bind;
    d.normal[0] = 0.f;
    const uint32_t j[4]{1, 0, 0, 0};
    const float w[4]{1, 0, 0, 0};
    const auto v = Deform::pose(d, j, w, joints, 1);
    CHECK(nearly(v.normal, 0, 0, 0));
  }
}

TEST_CASE("RT acceleration structures: top-level capacity", "[rt][as]")
{
  CHECK(RtTlas::grownCapacity(0, 0) == 16);
  CHECK(RtTlas::grownCapacity(0, 1) == 16);
  CHECK(RtTlas::grownCapacity(0, 100) == 100);
  CHECK(RtTlas::grownCapacity(16, 16) == 16);
  CHECK(RtTlas::grownCapacity(16, 3) == 16); // never shrinks
  CHECK(RtTlas::grownCapacity(16, 17) == 32);
  CHECK(RtTlas::grownCapacity(16, 1000) == 1000);
  CHECK(RtTlas::grownCapacity(0x90000000u, 0x90000001u) == 0xFFFFFFFFu);

  // Not past what the device takes, as long as the count itself is not.
  constexpr uint64_t limit = 1u << 24;
  CHECK(RtTlas::grownCapacity(9'000'000, 9'000'001, limit) == limit);
  CHECK(RtTlas::grownCapacity(16, 17, limit) == 32);
  CHECK(RtTlas::grownCapacity(16, uint32_t(limit), limit) == limit);
  CHECK(RtTlas::grownCapacity(16, uint32_t(limit) + 1, limit) == limit + 1);
  CHECK(RtTlas::grownCapacity(0, 3, 8) == 8);
}

TEST_CASE("RT descriptors: kinds", "[rt][descriptors]")
{
  CHECK(
      rtDescriptorType(RtBindingKind::AccelerationStructure)
      == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
  CHECK(rtDescriptorType(RtBindingKind::StorageImage) == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
  CHECK(rtDescriptorType(RtBindingKind::UniformBuffer) == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
  CHECK(rtDescriptorType(RtBindingKind::StorageBuffer) == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
  CHECK(
      rtDescriptorType(RtBindingKind::CombinedImageSampler)
      == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
}

TEST_CASE("RT descriptors: layout from a binding list", "[rt][descriptors]")
{
  const auto view = fake<VkImageView_T>(0x100);
  const auto sampler = fake<VkSampler_T>(0x200);
  const auto buffer = fake<VkBuffer_T>(0x300);
  const auto as = fake<VkAccelerationStructureKHR_T>(0x400);

  // Given out of order, with an array of three samplers at 3.
  const std::vector<RtBinding> bindings{
      RtBinding::storageImage(7, view),
      RtBinding::tlas(6, as),
      RtBinding::sampledTexture(3, view, sampler, 2),
      RtBinding::uniformBuffer(2, buffer),
      RtBinding::sampledTexture(3, view, sampler, 0),
      RtBinding::storageBuffer(4, buffer, 16, 64),
      RtBinding::sampledTexture(3, view, sampler, 1),
      RtBinding::uniformBuffer(0, buffer)};

  std::string error;
  const auto layout = rtLayoutBindings(bindings, &error);
  INFO(error);
  REQUIRE(layout.size() == 6);
  const uint32_t numbers[] = {0, 2, 3, 4, 6, 7};
  const VkDescriptorType types[] = {
      VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
  const uint32_t counts[] = {1, 1, 3, 1, 1, 1};
  for(int i = 0; i < 6; i++)
  {
    CHECK(layout[i].binding == numbers[i]);
    CHECK(layout[i].descriptorType == types[i]);
    CHECK(layout[i].descriptorCount == counts[i]);
    CHECK(layout[i].stageFlags == rtLayoutStages);
    CHECK(layout[i].pImmutableSamplers == nullptr);
  }
  CHECK((rtAllStages & VK_SHADER_STAGE_RAYGEN_BIT_KHR));
  CHECK((rtAllStages & VK_SHADER_STAGE_INTERSECTION_BIT_KHR));
  CHECK((rtAllStages & VK_SHADER_STAGE_CALLABLE_BIT_KHR));
  CHECK_FALSE((rtAllStages & VK_SHADER_STAGE_FRAGMENT_BIT));

  // Two sets (one per frame slot): each type's descriptors, doubled.
  const auto sizes = rtPoolSizes(layout, 2);
  REQUIRE(sizes.size() == 5);
  const auto count = [&](VkDescriptorType t) {
    for(const auto& s : sizes)
      if(s.type == t)
        return s.descriptorCount;
    return 0u;
  };
  CHECK(count(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) == 4);
  CHECK(count(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) == 6);
  CHECK(count(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) == 2);
  CHECK(count(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR) == 2);
  CHECK(count(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) == 2);

  // The handles are not part of the layout.
  RtDescriptorSets sets;
  sets.layoutBindings = layout;
  CHECK(sets.compatible(bindings));
  auto other = bindings;
  other[0].view = fake<VkImageView_T>(0x999);
  other[5].offset = 0;
  CHECK(sets.compatible(other));
  other.pop_back();
  CHECK_FALSE(sets.compatible(other));
  other = bindings;
  other[3].kind = RtBindingKind::StorageBuffer;
  CHECK_FALSE(sets.compatible(other));
}

TEST_CASE("RT descriptors: layouts that are refused", "[rt][descriptors]")
{
  const auto view = fake<VkImageView_T>(0x100);
  const auto sampler = fake<VkSampler_T>(0x200);
  const auto buffer = fake<VkBuffer_T>(0x300);
  std::string error;

  CHECK(rtLayoutBindings({}, &error).empty());

  std::vector<RtBinding> twoKinds{
      RtBinding::uniformBuffer(1, buffer), RtBinding::storageBuffer(1, buffer)};
  CHECK(rtLayoutBindings(twoKinds, &error).empty());
  CHECK_THAT(error, ContainsSubstring("binding 1 is given two kinds"));

  std::vector<RtBinding> twice{
      RtBinding::uniformBuffer(1, buffer), RtBinding::uniformBuffer(1, buffer)};
  CHECK(rtLayoutBindings(twice, &error).empty());
  CHECK_THAT(error, ContainsSubstring("given twice"));

  std::vector<RtBinding> hole{
      RtBinding::sampledTexture(3, view, sampler, 0),
      RtBinding::sampledTexture(3, view, sampler, 2)};
  CHECK(rtLayoutBindings(hole, &error).empty());
  CHECK_THAT(error, ContainsSubstring("missing element"));

  // Writing without a device, or without sets, changes nothing.
  RtDescriptorSets sets;
  CHECK_FALSE(sets.write(RtDevice{}, 0, twice, &error));
  CHECK(sets.set(0) == VK_NULL_HANDLE);
  CHECK(sets.set(-1) == VK_NULL_HANDLE);
  CHECK(sets.destroy(RtDevice{}));
}

TEST_CASE("RT descriptors: from QRhi resource bindings", "[rt][descriptors][qrhi]")
{
  using B = QRhiShaderResourceBinding;
  // Never dereferenced: the conversion only moves pointers.
  auto* ubo = fake<QRhiBuffer>(0x1000);
  auto* ssbo = fake<QRhiBuffer>(0x2000);
  auto* texA = fake<QRhiTexture>(0x3000);
  auto* texB = fake<QRhiTexture>(0x4000);
  auto* samplerA = fake<QRhiSampler>(0x5000);
  auto* samplerB = fake<QRhiSampler>(0x6000);
  const auto stages = B::FragmentStage | B::VertexStage;

  const B::TextureAndSampler pair[2]{{texA, samplerA}, {texB, samplerB}};
  const std::vector<B> list{
      B::uniformBuffer(0, stages, ubo),
      B::uniformBuffer(2, stages, ubo, 256, 64),
      B::sampledTexture(3, stages, texA, samplerA),
      B::sampledTextures(4, stages, 2, pair),
      B::imageLoad(5, stages, texA, 0),
      B::imageStore(6, stages, texB, 0),
      B::imageLoadStore(7, stages, texB, 2),
      B::bufferLoad(8, stages, ssbo),
      B::bufferStore(9, stages, ssbo, 32, 128),
      B::bufferLoadStore(10, stages, ssbo)};

  std::string error;
  const auto out = rtDescribeBindings(list, &error);
  INFO(error);
  // One entry per binding, two for the array of two.
  REQUIRE(out.size() == 11);

  CHECK(out[0].binding == 0);
  CHECK(out[0].kind == RtBindingKind::UniformBuffer);
  CHECK(out[0].buffer == ubo);
  CHECK(out[0].offset == 0);
  CHECK(out[0].size == 0); // the whole buffer
  CHECK_FALSE(out[0].written);

  CHECK(out[1].binding == 2);
  CHECK(out[1].kind == RtBindingKind::UniformBuffer);
  CHECK(out[1].offset == 256);
  CHECK(out[1].size == 64);

  CHECK(out[2].binding == 3);
  CHECK(out[2].kind == RtBindingKind::CombinedImageSampler);
  CHECK(out[2].texture == texA);
  CHECK(out[2].sampler == samplerA);
  CHECK(out[2].arrayElement == 0);

  CHECK(out[3].binding == 4);
  CHECK(out[3].arrayElement == 0);
  CHECK(out[3].texture == texA);
  CHECK(out[3].sampler == samplerA);
  CHECK(out[4].binding == 4);
  CHECK(out[4].arrayElement == 1);
  CHECK(out[4].texture == texB);
  CHECK(out[4].sampler == samplerB);
  CHECK(out[4].kind == RtBindingKind::CombinedImageSampler);

  CHECK(out[5].binding == 5);
  CHECK(out[5].kind == RtBindingKind::StorageImage);
  CHECK(out[5].texture == texA);
  CHECK_FALSE(out[5].written);
  CHECK(out[6].kind == RtBindingKind::StorageImage);
  CHECK(out[6].written);
  CHECK(out[7].kind == RtBindingKind::StorageImage);
  CHECK(out[7].written);
  CHECK(out[7].level == 2);
  CHECK(out[7].texture == texB);

  CHECK(out[8].binding == 8);
  CHECK(out[8].kind == RtBindingKind::StorageBuffer);
  CHECK(out[8].buffer == ssbo);
  CHECK_FALSE(out[8].written);
  CHECK(out[9].written);
  CHECK(out[9].offset == 32);
  CHECK(out[9].size == 128);
  CHECK(out[10].written);
  CHECK(out[10].size == 0);

  // The neutral list gives the same layout as the native one will: kinds,
  // numbers and array sizes are already known.
  std::vector<RtBinding> native;
  for(const auto& b : out)
  {
    RtBinding n;
    n.binding = b.binding;
    n.kind = b.kind;
    n.arrayElement = b.arrayElement;
    native.push_back(n);
  }
  const auto layout = rtLayoutBindings(native, &error);
  REQUIRE(layout.size() == 10);
  CHECK(layout[3].binding == 4);
  CHECK(layout[3].descriptorCount == 2);
  CHECK(layout[3].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
  CHECK(layout[9].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
}

TEST_CASE(
    "RT descriptors: separate textures and samplers, as a run of auxiliary textures "
    "is declared",
    "[rt][descriptors][qrhi]")
{
  using B = QRhiShaderResourceBinding;
  auto* texA = fake<QRhiTexture>(0x3000);
  auto* texB = fake<QRhiTexture>(0x4000);
  auto* texC = fake<QRhiTexture>(0x4800);
  auto* sampler = fake<QRhiSampler>(0x5000);
  const auto stages = B::StageFlags{B::ComputeStage};

  CHECK(rtDescriptorType(RtBindingKind::SampledImage) == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  CHECK(rtDescriptorType(RtBindingKind::Sampler) == VK_DESCRIPTOR_TYPE_SAMPLER);

  // `texture2DArray materialArray_tex[3]` at 7, `sampler materialArray_smp`
  // at 8, and a single separate texture at 9.
  QRhiTexture* rungs[3]{texA, texB, texC};
  const std::vector<B> list{
      B::textures(7, stages, 3, rungs), B::sampler(8, stages, sampler),
      B::texture(9, stages, texB)};
  std::string error;
  const auto out = rtDescribeBindings(list, &error);
  INFO(error);
  REQUIRE(out.size() == 5);
  for(int i = 0; i < 3; i++)
  {
    CHECK(out[i].binding == 7);
    CHECK(out[i].kind == RtBindingKind::SampledImage);
    CHECK(out[i].arrayElement == uint32_t(i));
    CHECK(out[i].texture == rungs[i]);
    CHECK(out[i].sampler == nullptr);
  }
  CHECK(out[3].binding == 8);
  CHECK(out[3].kind == RtBindingKind::Sampler);
  CHECK(out[3].sampler == sampler);
  CHECK(out[3].texture == nullptr);
  CHECK(out[4].binding == 9);
  CHECK(out[4].kind == RtBindingKind::SampledImage);
  CHECK(out[4].arrayElement == 0);
  CHECK(out[4].texture == texB);

  // The layout: an array of three sampled images, one sampler, one image.
  std::vector<RtBinding> native;
  for(const auto& b : out)
  {
    RtBinding n;
    n.binding = b.binding;
    n.kind = b.kind;
    n.arrayElement = b.arrayElement;
    native.push_back(n);
  }
  const auto layout = rtLayoutBindings(native, &error);
  REQUIRE(layout.size() == 3);
  CHECK(layout[0].binding == 7);
  CHECK(layout[0].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  CHECK(layout[0].descriptorCount == 3);
  CHECK(layout[0].stageFlags == rtLayoutStages);
  CHECK(layout[1].binding == 8);
  CHECK(layout[1].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER);
  CHECK(layout[1].descriptorCount == 1);
  CHECK(layout[2].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  CHECK(layout[2].descriptorCount == 1);

  // A pool for two frame slots holds eight sampled images and two samplers.
  const auto sizes = rtPoolSizes(layout, 2);
  const auto count = [&](VkDescriptorType t) {
    uint32_t n = 0;
    for(const auto& s : sizes)
      if(s.type == t)
        n += s.descriptorCount;
    return n;
  };
  CHECK(count(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) == 8);
  CHECK(count(VK_DESCRIPTOR_TYPE_SAMPLER) == 2);

  // The factories.
  const auto view = fake<VkImageView_T>(0x900);
  const auto vkSampler = fake<VkSampler_T>(0xA00);
  const RtBinding image = RtBinding::sampledImage(7, view, 2);
  CHECK(image.kind == RtBindingKind::SampledImage);
  CHECK(image.binding == 7);
  CHECK(image.arrayElement == 2);
  CHECK(image.view == view);
  CHECK(image.sampler == VK_NULL_HANDLE);
  CHECK(image.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  const RtBinding smp = RtBinding::samplerOnly(8, vkSampler);
  CHECK(smp.kind == RtBindingKind::Sampler);
  CHECK(smp.sampler == vkSampler);
  CHECK(smp.view == VK_NULL_HANDLE);

  // An array with a hole, or a binding that is a texture for one element and
  // a sampler for another, is not a layout.
  const std::vector<RtBinding> hole{
      RtBinding::sampledImage(7, view, 0), RtBinding::sampledImage(7, view, 2)};
  CHECK(rtLayoutBindings(hole, &error).empty());
  const std::vector<RtBinding> mixed{
      RtBinding::sampledImage(7, view, 0), RtBinding::samplerOnly(7, vkSampler, 1)};
  CHECK(rtLayoutBindings(mixed, &error).empty());
}

TEST_CASE("RT descriptors: QRhi bindings without an equivalent", "[rt][descriptors][qrhi]")
{
  using B = QRhiShaderResourceBinding;
  auto* buf = fake<QRhiBuffer>(0x1000);
  auto* tex = fake<QRhiTexture>(0x3000);
  auto* sampler = fake<QRhiSampler>(0x5000);
  const auto stages = B::StageFlags{B::ComputeStage};
  std::string error;

  const auto refused = [&](const B& b, const char* why) {
    error.clear();
    const std::vector<B> list{B::uniformBuffer(0, stages, buf), b};
    CHECK(rtDescribeBindings(list, &error).empty());
    INFO(error);
    CHECK_THAT(error, ContainsSubstring(why));
  };
  refused(B::texture(4, stages, nullptr), "binding 4: no texture");
  refused(B::sampler(5, stages, nullptr), "binding 5: no sampler");
  refused(B::uniformBufferWithDynamicOffset(6, stages, buf, 64), "dynamic offset");
  refused(B::uniformBuffer(7, stages, nullptr), "binding 7: no buffer");
  refused(B::sampledTexture(8, stages, tex, nullptr), "no texture or no sampler");
  refused(B::sampledTexture(8, stages, nullptr, sampler), "no texture or no sampler");
  refused(B::imageLoadStore(9, stages, nullptr, 0), "binding 9: no texture");
  refused(B::bufferLoad(10, stages, nullptr), "binding 10: no buffer");

  CHECK(rtDescribeBindings({}, &error).empty());

  // Resolving the native handles needs a device and a frame.
  std::vector<RtBinding> out;
  const auto described = rtDescribeBindings(std::vector<B>{B::uniformBuffer(0, stages, buf)});
  REQUIRE(described.size() == 1);
  CHECK_FALSE(rtUseBindings(RtDevice{}, RtFrameCommands{}, described, out, &error));
  CHECK(out.empty());
}

TEST_CASE("RT QRhi interop: the barrier between two uses of an image", "[rt][qrhi]")
{
  const auto image = fake<VkImage_T>(0x700);
  const RtTextureUse fresh{VK_IMAGE_LAYOUT_PREINITIALIZED, 0, 0};
  const RtTextureUse sampledInFragment{
      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT};

  // A texture QRhi created and never used, about to be written by a trace.
  auto t = rtImageTransition(image, VK_IMAGE_ASPECT_COLOR_BIT, fresh, rtStorageImageUse);
  REQUIRE(t.needed);
  CHECK(t.barrier.sType == VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
  CHECK(t.barrier.image == image);
  CHECK(t.barrier.oldLayout == VK_IMAGE_LAYOUT_PREINITIALIZED);
  CHECK(t.barrier.newLayout == VK_IMAGE_LAYOUT_GENERAL);
  CHECK(t.barrier.srcAccessMask == 0);
  CHECK(
      t.barrier.dstAccessMask == (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT));
  // No stage to wait for: the top of the pipe, never 0.
  CHECK(t.srcStage == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
  CHECK(t.dstStage == VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR);
  CHECK(t.barrier.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED);
  CHECK(t.barrier.dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED);
  CHECK(t.barrier.subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT);
  CHECK(t.barrier.subresourceRange.levelCount == VK_REMAINING_MIP_LEVELS);
  CHECK(t.barrier.subresourceRange.layerCount == VK_REMAINING_ARRAY_LAYERS);

  // What QRhi will do with it afterwards starts from the trace's write.
  t = rtImageTransition(image, VK_IMAGE_ASPECT_COLOR_BIT, rtStorageImageUse, sampledInFragment);
  REQUIRE(t.needed);
  CHECK(t.barrier.oldLayout == VK_IMAGE_LAYOUT_GENERAL);
  CHECK(t.barrier.newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  CHECK(
      t.barrier.srcAccessMask == (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT));
  CHECK(t.srcStage == VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR);
  CHECK(t.dstStage == VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

  // Sampled by the fragment stage, then by the ray tracing stages: the
  // layout stays, the stage changes.
  t = rtImageTransition(image, VK_IMAGE_ASPECT_COLOR_BIT, sampledInFragment, rtSampledTextureUse);
  REQUIRE(t.needed);
  CHECK(t.barrier.oldLayout == t.barrier.newLayout);

  // The same read again: nothing.
  CHECK_FALSE(
      rtImageTransition(
          image, VK_IMAGE_ASPECT_COLOR_BIT, rtSampledTextureUse, rtSampledTextureUse)
          .needed);
  // The same write again: a second trace into the image waits for the first.
  CHECK(
      rtImageTransition(image, VK_IMAGE_ASPECT_COLOR_BIT, rtStorageImageUse, rtStorageImageUse)
          .needed);
}

TEST_CASE(
    "RT instance history: when the previous frame's instance attributes are copied",
    "[rt][instances]")
{
  using H = RtInstanceHistory;
  H h;
  // Nothing to keep.
  CHECK(h.step(0, true) == H::None);
  // A new array: no previous frame, the copy is made level behind the writes.
  CHECK(h.step(7, true) == H::After);
  // Level and not written: left alone.
  CHECK(h.step(7, false) == H::None);
  CHECK(h.step(7, false) == H::None);
  // Written: the copy takes the previous frame's contents first.
  CHECK(h.step(7, true) == H::Before);
  CHECK(h.step(7, true) == H::Before);
  // The frame after the last write: once more, then nothing.
  CHECK(h.step(7, false) == H::Before);
  CHECK(h.step(7, false) == H::None);
  // Other slots (another count, another buffer): as a new array, written or not.
  CHECK(h.step(9, false) == H::After);
  CHECK(h.step(9, false) == H::None);
  CHECK(h.step(11, true) == H::After);
  CHECK(h.step(11, true) == H::Before);
  // The groups go and come back with the layout they had.
  CHECK(h.step(0, false) == H::None);
  CHECK(h.step(11, false) == H::After);
  h.reset();
  CHECK(h.step(11, false) == H::After);
}

TEST_CASE("RT retire queue: objects of any kind, each destroyed once", "[rt][retire]")
{
  struct Thing
  {
    int* destroyed{};
    int id{0};
    explicit operator bool() const noexcept { return id != 0; }
    void destroy(const RtDevice&)
    {
      if(destroyed)
        *destroyed += id;
    }
  };
  int destroyed = 0;
  const RtDevice dev{};
  RtRetireQueue q{2};

  Thing a{&destroyed, 1}, b{&destroyed, 10}, none{&destroyed, 0};
  q.retire(a, 0);
  CHECK(a.id == 0); // taken from the caller
  q.retire(b, 1);
  q.retire(none, 0); // an empty object is not queued
  CHECK(q.pending() == 2);

  q.beginFrame(dev, 1, 1);
  CHECK(destroyed == 10);
  q.beginFrame(dev, 1, 1); // the same frame again
  CHECK(destroyed == 10);
  q.beginFrame(dev, 0, 2);
  CHECK(destroyed == 11);
  CHECK(q.empty());

  Thing c{&destroyed, 100};
  q.retire(c, RtRetireQueue::AllSlots);
  q.beginFrame(dev, 1, 3);
  CHECK(destroyed == 11);
  q.drain(dev);
  CHECK(destroyed == 111);
  CHECK(q.empty());
}


// What follows runs the components against a device that records what it is
// asked: no Vulkan instance, but the calls a real one would get.
namespace
{
void VKAPI_CALL anyEntryPoint() { }

struct FakeRtDevice
{
  // Buffers.
  int liveBuffers{0};
  int buffersCreated{0};
  alignas(64) char storage[8192]{};
  // Acceleration structures.
  VkDeviceSize structureSize{1000};
  int liveStructures{0};
  int sizeQueries{0};
  // Descriptor sets.
  int updateCalls{0};
  std::vector<VkWriteDescriptorSet> writes;
  std::vector<uint64_t> writtenHandles;
  // Deferred operations.
  int joinErrors{0};
  int joinCalls{0};
  bool operationDone{false};
  // Pipelines.
  int liveModules{0};
  int modulesCreated{0};
  int liveLayouts{0};
  int pipelineCreations{0};
  // Source stages of the barriers, in the order they were recorded.
  std::vector<VkPipelineStageFlags> barrierSources;
  // What a pipeline cache holds, and what the last one was created with.
  std::string cacheData;
  std::size_t cacheInitialSize{0};
};
FakeRtDevice* g_dev = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL
fCreateBuffer(VkDevice, const VkBufferCreateInfo*, const VkAllocationCallbacks*, VkBuffer* out)
{
  g_dev->liveBuffers++;
  *out = reinterpret_cast<VkBuffer>(uintptr_t(0x10000) * uintptr_t(++g_dev->buffersCreated));
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL fDestroyBuffer(VkDevice, VkBuffer, const VkAllocationCallbacks*)
{
  g_dev->liveBuffers--;
}
VKAPI_ATTR void VKAPI_CALL
fGetBufferMemoryRequirements(VkDevice, VkBuffer, VkMemoryRequirements* req)
{
  req->size = 4096;
  req->alignment = 256;
  req->memoryTypeBits = 0b11;
}
VKAPI_ATTR VkResult VKAPI_CALL fAllocateMemory(
    VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory* out)
{
  *out = reinterpret_cast<VkDeviceMemory>(uintptr_t(0x2000));
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL fFreeMemory(VkDevice, VkDeviceMemory, const VkAllocationCallbacks*)
{
}
VKAPI_ATTR VkResult VKAPI_CALL fBindBufferMemory(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize)
{
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL
fMapMemory(VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void** out)
{
  *out = g_dev->storage;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL fUnmapMemory(VkDevice, VkDeviceMemory) { }
VKAPI_ATTR VkDeviceAddress VKAPI_CALL
fGetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo* info)
{
  return VkDeviceAddress(reinterpret_cast<uintptr_t>(info->buffer)) << 8;
}

VKAPI_ATTR void VKAPI_CALL fGetBuildSizes(
    VkDevice, VkAccelerationStructureBuildTypeKHR,
    const VkAccelerationStructureBuildGeometryInfoKHR*, const uint32_t*,
    VkAccelerationStructureBuildSizesInfoKHR* sizes)
{
  g_dev->sizeQueries++;
  sizes->accelerationStructureSize = g_dev->structureSize;
  sizes->buildScratchSize = 512;
  sizes->updateScratchSize = 128;
}
VKAPI_ATTR VkResult VKAPI_CALL fCreateStructure(
    VkDevice, const VkAccelerationStructureCreateInfoKHR*, const VkAllocationCallbacks*,
    VkAccelerationStructureKHR* out)
{
  g_dev->liveStructures++;
  *out = reinterpret_cast<VkAccelerationStructureKHR>(uintptr_t(0x7000));
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL
fDestroyStructure(VkDevice, VkAccelerationStructureKHR, const VkAllocationCallbacks*)
{
  g_dev->liveStructures--;
}
VKAPI_ATTR VkDeviceAddress VKAPI_CALL
fStructureAddress(VkDevice, const VkAccelerationStructureDeviceAddressInfoKHR*)
{
  return 0x70000000u;
}

VKAPI_ATTR VkResult VKAPI_CALL fCreateSetLayout(
    VkDevice, const VkDescriptorSetLayoutCreateInfo*, const VkAllocationCallbacks*,
    VkDescriptorSetLayout* out)
{
  *out = reinterpret_cast<VkDescriptorSetLayout>(uintptr_t(0x4000));
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL fCreatePool(
    VkDevice, const VkDescriptorPoolCreateInfo*, const VkAllocationCallbacks*,
    VkDescriptorPool* out)
{
  *out = reinterpret_cast<VkDescriptorPool>(uintptr_t(0x5000));
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL
fAllocateSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out)
{
  for(uint32_t i = 0; i < info->descriptorSetCount; i++)
    out[i] = reinterpret_cast<VkDescriptorSet>(uintptr_t(0x6000 + i));
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL fUpdateSets(
    VkDevice, uint32_t count, const VkWriteDescriptorSet* writes, uint32_t,
    const VkCopyDescriptorSet*)
{
  g_dev->updateCalls++;
  for(uint32_t i = 0; i < count; i++)
  {
    g_dev->writes.push_back(writes[i]);
    // The handle the write points at, read through its pointers while they
    // are valid.
    uint64_t handle = 0;
    if(writes[i].pBufferInfo)
      handle = reinterpret_cast<uintptr_t>(writes[i].pBufferInfo->buffer);
    else if(writes[i].pImageInfo)
      handle = reinterpret_cast<uintptr_t>(
          writes[i].pImageInfo->imageView != VK_NULL_HANDLE
              ? reinterpret_cast<void*>(writes[i].pImageInfo->imageView)
              : reinterpret_cast<void*>(writes[i].pImageInfo->sampler));
    else if(writes[i].pNext)
      handle = reinterpret_cast<uintptr_t>(
          static_cast<const VkWriteDescriptorSetAccelerationStructureKHR*>(writes[i].pNext)
              ->pAccelerationStructures[0]);
    g_dev->writtenHandles.push_back(handle);
  }
}

VKAPI_ATTR VkResult VKAPI_CALL fDeferredJoin(VkDevice, VkDeferredOperationKHR)
{
  g_dev->joinCalls++;
  if(g_dev->joinErrors > 0)
  {
    g_dev->joinErrors--;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  g_dev->operationDone = true;
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL fDeferredResult(VkDevice, VkDeferredOperationKHR)
{
  return g_dev->operationDone ? VK_SUCCESS : VK_NOT_READY;
}

VKAPI_ATTR VkResult VKAPI_CALL fCreateModule(
    VkDevice, const VkShaderModuleCreateInfo*, const VkAllocationCallbacks*,
    VkShaderModule* out)
{
  g_dev->liveModules++;
  *out = reinterpret_cast<VkShaderModule>(uintptr_t(0x8000 + ++g_dev->modulesCreated));
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL fDestroyModule(VkDevice, VkShaderModule, const VkAllocationCallbacks*)
{
  g_dev->liveModules--;
}
VKAPI_ATTR VkResult VKAPI_CALL fCreatePipelineLayout(
    VkDevice, const VkPipelineLayoutCreateInfo*, const VkAllocationCallbacks*,
    VkPipelineLayout* out)
{
  g_dev->liveLayouts++;
  *out = reinterpret_cast<VkPipelineLayout>(uintptr_t(0x9000));
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL
fDestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks*)
{
  g_dev->liveLayouts--;
}
VKAPI_ATTR void VKAPI_CALL fDestroyPipeline(VkDevice, VkPipeline, const VkAllocationCallbacks*)
{
}
// No deferred operation to be had: the pipeline is created in the call.
VKAPI_ATTR VkResult VKAPI_CALL
fCreateDeferred(VkDevice, const VkAllocationCallbacks*, VkDeferredOperationKHR* out)
{
  *out = VK_NULL_HANDLE;
  return VK_ERROR_OUT_OF_HOST_MEMORY;
}
VKAPI_ATTR VkResult VKAPI_CALL fCreateRtPipelines(
    VkDevice, VkDeferredOperationKHR, VkPipelineCache, uint32_t,
    const VkRayTracingPipelineCreateInfoKHR*, const VkAllocationCallbacks*, VkPipeline* out)
{
  g_dev->pipelineCreations++;
  *out = VK_NULL_HANDLE;
  return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

VKAPI_ATTR void VKAPI_CALL fBarrier(
    VkCommandBuffer, VkPipelineStageFlags from, VkPipelineStageFlags, VkDependencyFlags,
    uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t,
    const VkImageMemoryBarrier*)
{
  g_dev->barrierSources.push_back(from);
}

VKAPI_ATTR VkResult VKAPI_CALL fCreateCache(
    VkDevice, const VkPipelineCacheCreateInfo* info, const VkAllocationCallbacks*,
    VkPipelineCache* out)
{
  g_dev->cacheInitialSize = info->initialDataSize;
  *out = reinterpret_cast<VkPipelineCache>(uintptr_t(0xA000));
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL
fDestroyCache(VkDevice, VkPipelineCache, const VkAllocationCallbacks*)
{
}
VKAPI_ATTR VkResult VKAPI_CALL
fCacheData(VkDevice, VkPipelineCache, std::size_t* size, void* data)
{
  *size = g_dev->cacheData.size();
  if(data)
    std::memcpy(data, g_dev->cacheData.data(), *size);
  return VK_SUCCESS;
}

struct FakeRt
{
  FakeRtDevice fake;
  RtDevice dev;
  FakeRt()
  {
    g_dev = &fake;
    dev.vk = RtFunctions::load(
        [](const char*) { return reinterpret_cast<PFN_vkVoidFunction>(&anyEntryPoint); });
    dev.vk.CreateBuffer = fCreateBuffer;
    dev.vk.DestroyBuffer = fDestroyBuffer;
    dev.vk.GetBufferMemoryRequirements = fGetBufferMemoryRequirements;
    dev.vk.AllocateMemory = fAllocateMemory;
    dev.vk.FreeMemory = fFreeMemory;
    dev.vk.BindBufferMemory = fBindBufferMemory;
    dev.vk.MapMemory = fMapMemory;
    dev.vk.UnmapMemory = fUnmapMemory;
    dev.vk.GetBufferDeviceAddress = fGetBufferDeviceAddress;
    dev.vk.GetAccelerationStructureBuildSizesKHR = fGetBuildSizes;
    dev.vk.CreateAccelerationStructureKHR = fCreateStructure;
    dev.vk.DestroyAccelerationStructureKHR = fDestroyStructure;
    dev.vk.GetAccelerationStructureDeviceAddressKHR = fStructureAddress;
    dev.vk.CreateDescriptorSetLayout = fCreateSetLayout;
    dev.vk.CreateDescriptorPool = fCreatePool;
    dev.vk.AllocateDescriptorSets = fAllocateSets;
    dev.vk.UpdateDescriptorSets = fUpdateSets;
    dev.vk.DeferredOperationJoinKHR = fDeferredJoin;
    dev.vk.GetDeferredOperationResultKHR = fDeferredResult;
    dev.vk.CreateShaderModule = fCreateModule;
    dev.vk.DestroyShaderModule = fDestroyModule;
    dev.vk.CreatePipelineLayout = fCreatePipelineLayout;
    dev.vk.DestroyPipelineLayout = fDestroyPipelineLayout;
    dev.vk.DestroyPipeline = fDestroyPipeline;
    dev.vk.CreateDeferredOperationKHR = fCreateDeferred;
    dev.vk.CreateRayTracingPipelinesKHR = fCreateRtPipelines;
    dev.vk.CmdPipelineBarrier = fBarrier;
    dev.vk.CreatePipelineCache = fCreateCache;
    dev.vk.DestroyPipelineCache = fDestroyCache;
    dev.vk.GetPipelineCacheData = fCacheData;
    dev.dev = reinterpret_cast<VkDevice>(uintptr_t(0x3000));
    dev.memory.memoryTypeCount = 2;
    dev.memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    dev.memory.memoryTypes[1].propertyFlags
        = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    dev.caps = nvidiaCaps();
  }
  ~FakeRt() { g_dev = nullptr; }
};

// A uniform buffer, two textures of an array and an acceleration structure,
// each with the identity of its object.
std::vector<RtBinding> fourBindings()
{
  std::vector<RtBinding> b;
  b.push_back(RtBinding::uniformBuffer(0, fake<VkBuffer_T>(0x100)));
  b.back().identity = 1;
  b.push_back(RtBinding::sampledTexture(
      1, fake<VkImageView_T>(0x200), fake<VkSampler_T>(0x300), 0));
  b.back().identity = 2;
  b.back().samplerIdentity = 3;
  b.push_back(RtBinding::sampledTexture(
      1, fake<VkImageView_T>(0x210), fake<VkSampler_T>(0x300), 1));
  b.back().identity = 4;
  b.back().samplerIdentity = 3;
  b.push_back(RtBinding::tlas(2, fake<VkAccelerationStructureKHR_T>(0x400), 5));
  return b;
}
}

TEST_CASE("RT retire queue: what a device cannot destroy stays in the queue", "[rt][retire]")
{
  FakeRt f;
  RtRetireQueue q{2};
  auto a = RtBuffer::create(
      f.dev, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  auto b = RtBuffer::create(
      f.dev, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  REQUIRE(bool(a));
  REQUIRE(bool(b));
  q.retire(a, 0);
  q.retire(b, RtRetireQueue::NoSlot);
  CHECK(f.fake.liveBuffers == 2);

  // A device that cannot free them (none at all, or one without an entry
  // point): the buffers keep their handles, and the queue keeps the buffers.
  RtDevice noFree = f.dev;
  noFree.vk.FreeMemory = nullptr;
  q.beginFrame(noFree, 0, 1);
  CHECK(f.fake.liveBuffers == 2);
  CHECK(q.pending() == 2);
  q.drain(RtDevice{});
  CHECK(f.fake.liveBuffers == 2);
  CHECK(q.pending() == 2);

  // The next frame of a device that can destroys them, whatever its slot:
  // the frames they waited for are long over.
  q.beginFrame(f.dev, 1, 2);
  CHECK(f.fake.liveBuffers == 0);
  CHECK(q.empty());

  // And so does a drain.
  auto c = RtBuffer::create(
      f.dev, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  REQUIRE(bool(c));
  q.retire(c, RtRetireQueue::AllSlots);
  q.drain(noFree);
  CHECK(q.pending() == 1);
  q.drain(f.dev);
  CHECK(f.fake.liveBuffers == 0);
  CHECK(q.empty());
}

TEST_CASE("RT descriptors: a set is written once, then only where it changes", "[rt][descriptors]")
{
  FakeRt f;
  std::string error;
  auto bindings = fourBindings();
  RtDescriptorSets sets = RtDescriptorSets::create(f.dev, bindings, 2, &error);
  REQUIRE(bool(sets));

  // First write of a slot: every binding.
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  CHECK(f.fake.updateCalls == 1);
  REQUIRE(f.fake.writes.size() == 4);
  CHECK(f.fake.writes[0].dstBinding == 0);
  CHECK(f.fake.writes[2].dstBinding == 1);
  CHECK(f.fake.writes[2].dstArrayElement == 1);
  CHECK(f.fake.writes[3].descriptorType == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
  CHECK(f.fake.writtenHandles == std::vector<uint64_t>{0x100, 0x200, 0x210, 0x400});
  CHECK(sets.lastUsedSlot == 0);

  // The same bindings again: the device is not called at all.
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  CHECK(f.fake.updateCalls == 1);
  CHECK(f.fake.writes.size() == 4);
  CHECK(sets.descriptorsWritten == 4);
  CHECK(sets.descriptorsKept == 8);

  // The other slot has its own set, which nothing was written to yet.
  REQUIRE(sets.write(f.dev, 1, bindings, &error));
  CHECK(f.fake.updateCalls == 2);
  REQUIRE(f.fake.writes.size() == 8);
  CHECK(f.fake.writes[4].dstSet == sets.set(1));
  CHECK(sets.lastUsedSlot == 1);

  // One texture is replaced: one descriptor is written, in the slot that is
  // written; the other slot still has the old one and gets it in its turn.
  bindings[2].view = fake<VkImageView_T>(0x220);
  bindings[2].identity = 6;
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  CHECK(f.fake.updateCalls == 3);
  REQUIRE(f.fake.writes.size() == 9);
  CHECK(f.fake.writes[8].dstSet == sets.set(0));
  CHECK(f.fake.writes[8].dstBinding == 1);
  CHECK(f.fake.writes[8].dstArrayElement == 1);
  CHECK(f.fake.writtenHandles[8] == 0x220);
  REQUIRE(sets.write(f.dev, 1, bindings, &error));
  REQUIRE(f.fake.writes.size() == 10);
  CHECK(f.fake.writes[9].dstSet == sets.set(1));
  CHECK(f.fake.writtenHandles[9] == 0x220);
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  REQUIRE(sets.write(f.dev, 1, bindings, &error));
  CHECK(f.fake.writes.size() == 10);

  // A range or an offset is part of what a set points at.
  bindings[0].offset = 256;
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  REQUIRE(f.fake.writes.size() == 11);
  CHECK(f.fake.writes[10].dstBinding == 0);

  sets.destroy(f.dev);
}

TEST_CASE(
    "RT descriptors: the same handle value for another object is written again",
    "[rt][descriptors]")
{
  FakeRt f;
  std::string error;
  auto bindings = fourBindings();
  RtDescriptorSets sets = RtDescriptorSets::create(f.dev, bindings, 1, &error);
  REQUIRE(bool(sets));
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  REQUIRE(f.fake.writes.size() == 4);

  // The top level was destroyed and the device gave its handle value to a
  // new one: the set points at a structure that is gone.
  bindings[3].identity = 50;
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  REQUIRE(f.fake.writes.size() == 5);
  CHECK(f.fake.writes[4].dstBinding == 2);

  // So does a sampler of a combined binding.
  bindings[1].samplerIdentity = 51;
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  REQUIRE(f.fake.writes.size() == 6);
  CHECK(f.fake.writes[5].dstBinding == 1);
  CHECK(f.fake.writes[5].dstArrayElement == 0);

  // A binding that does not say which object it is cannot be told to be
  // unchanged: it is written every time, the others are not.
  bindings[3].identity = 0;
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  REQUIRE(f.fake.writes.size() == 8);
  CHECK(f.fake.writes[6].dstBinding == 2);
  CHECK(f.fake.writes[7].dstBinding == 2);

  RtBinding a = RtBinding::storageImage(3, fake<VkImageView_T>(0x900), 7);
  RtBinding b = a;
  CHECK_FALSE(rtBindingNeedsWrite(a, b));
  b.identity = 8;
  CHECK(rtBindingNeedsWrite(a, b));
  b = a;
  b.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  CHECK(rtBindingNeedsWrite(a, b));
  b = a;
  b.identity = 0;
  CHECK(rtBindingNeedsWrite(a, b));
  // The factories leave the identity unknown unless it is given.
  CHECK(RtBinding::tlas(0, fake<VkAccelerationStructureKHR_T>(1)).identity == 0);
  CHECK(RtBinding::storageImage(0, fake<VkImageView_T>(1)).identity == 0);
  CHECK(RtBinding::uniformBuffer(0, fake<VkBuffer_T>(1)).identity == 0);

  sets.destroy(f.dev);
}

TEST_CASE("RT descriptors: what is refused leaves the set as it was", "[rt][descriptors]")
{
  FakeRt f;
  std::string error;
  auto bindings = fourBindings();
  RtDescriptorSets sets = RtDescriptorSets::create(f.dev, bindings, 2, &error);
  REQUIRE(bool(sets));
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  const int calls = f.fake.updateCalls;

  // A missing handle, after a binding that changed: nothing is written.
  auto missing = bindings;
  missing[0].buffer = fake<VkBuffer_T>(0x110);
  missing[0].identity = 60;
  missing[3].accelerationStructure = VK_NULL_HANDLE;
  CHECK_FALSE(sets.write(f.dev, 0, missing, &error));
  CHECK_THAT(error, ContainsSubstring("binding 2 has no acceleration structure"));
  CHECK(f.fake.updateCalls == calls);
  // And the set is still known to point at the first buffer.
  REQUIRE(sets.write(f.dev, 0, bindings, &error));
  CHECK(f.fake.updateCalls == calls);

  // Another layout: an element missing, a binding of another kind, a binding
  // more. Each is compared with the layout, whatever was accepted before.
  auto fewer = bindings;
  fewer.erase(fewer.begin() + 2);
  CHECK_FALSE(sets.write(f.dev, 0, fewer, &error));
  CHECK_THAT(error, ContainsSubstring("layout"));
  CHECK_FALSE(sets.compatible(fewer));
  auto otherKind = bindings;
  otherKind[0].kind = RtBindingKind::StorageBuffer;
  CHECK_FALSE(sets.write(f.dev, 0, otherKind, &error));
  auto more = bindings;
  more.push_back(RtBinding::storageImage(3, fake<VkImageView_T>(0x500), 9));
  CHECK_FALSE(sets.write(f.dev, 0, more, &error));
  CHECK(f.fake.updateCalls == calls);

  // The same layout in another order is the same layout; the set is written
  // where the list differs from what it was given last.
  auto reordered = bindings;
  std::swap(reordered[0], reordered[3]);
  CHECK(sets.compatible(reordered));
  REQUIRE(sets.write(f.dev, 0, reordered, &error));
  CHECK(f.fake.updateCalls == calls + 1);
  REQUIRE(sets.write(f.dev, 0, reordered, &error));
  CHECK(f.fake.updateCalls == calls + 1);

  // No such slot.
  CHECK_FALSE(sets.write(f.dev, 2, bindings, &error));
  CHECK_FALSE(sets.write(f.dev, -1, bindings, &error));
  sets.destroy(f.dev);
}

TEST_CASE("RT descriptors: a layout of many bindings, given in any order", "[rt][descriptors]")
{
  // More bindings than the lists kept on the stack hold, last first.
  std::vector<RtBinding> bindings;
  for(uint32_t b = 100; b-- > 0;)
    bindings.push_back(RtBinding::uniformBuffer(b, VK_NULL_HANDLE));
  for(uint32_t e = 8; e-- > 0;)
    bindings.push_back(RtBinding::sampledImage(100, VK_NULL_HANDLE, e));
  std::string error;
  const auto layout = rtLayoutBindings(bindings, &error);
  REQUIRE(layout.size() == 101);
  for(uint32_t b = 0; b < 100; b++)
  {
    CHECK(layout[b].binding == b);
    CHECK(layout[b].descriptorCount == 1);
  }
  CHECK(layout[100].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  CHECK(layout[100].descriptorCount == 8);

  // An element far past the others is a missing element, not memory to find.
  bindings.push_back(RtBinding::sampledImage(100, VK_NULL_HANDLE, 0xFFFFFFF0u));
  CHECK(rtLayoutBindings(bindings, &error).empty());
  CHECK_THAT(error, ContainsSubstring("missing element"));
}

TEST_CASE("RT acceleration structures: only what is refitted is updatable", "[rt][as]")
{
  const auto refitted = rtBlasBuildFlags({.dynamic = true, .positionFetch = true});
  CHECK((refitted & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR));
  const auto rebuilt
      = rtBlasBuildFlags({.dynamic = true, .positionFetch = true, .rebuilt = true});
  CHECK_FALSE((rebuilt & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR));
  CHECK((rebuilt & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR));
  CHECK((rebuilt & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_KHR));
  CHECK_FALSE((rebuilt & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR));
  // Built once: for tracing, whatever `rebuilt` says.
  const auto once = rtBlasBuildFlags({.rebuilt = true});
  CHECK((once & VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR));
  CHECK_FALSE((once & VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR));
}

TEST_CASE("RT acceleration structures: a size limit is checked before anything is made", "[rt][as]")
{
  FakeRt f;
  RtTriangles tri;
  tri.vertices = 0x1000;
  tri.vertexCount = 3;
  tri.triangleCount = 1;
  const RtBlasGeometry geo{.triangles = {tri}};
  std::string error;

  // Too large: asked, not created.
  f.fake.structureSize = 1000;
  bool over = false;
  auto as = RtAccelerationStructure::createBlas(f.dev, geo, {}, &error, {}, 999, &over);
  CHECK_FALSE(bool(as));
  CHECK(over);
  CHECK(error.empty());
  CHECK(f.fake.sizeQueries == 1);
  CHECK(f.fake.buffersCreated == 0);
  CHECK(f.fake.liveStructures == 0);

  // It fits exactly.
  as = RtAccelerationStructure::createBlas(f.dev, geo, {}, &error, {}, 1000, &over);
  REQUIRE(bool(as));
  CHECK_FALSE(over);
  CHECK(as.size == 1000);
  CHECK(f.fake.buffersCreated == 1);
  CHECK(as.destroy(f.dev));
  CHECK(f.fake.liveBuffers == 0);

  // Without somewhere to say so, being over the limit is an error.
  as = RtAccelerationStructure::createBlas(f.dev, geo, {}, &error, {}, 10);
  CHECK_FALSE(bool(as));
  CHECK_THAT(error, ContainsSubstring("larger than it may be"));
  CHECK(f.fake.buffersCreated == 1);
}

TEST_CASE("RT acceleration structures: a compacted structure is not built again", "[rt][as]")
{
  RtAccelerationStructureBuilder builder;
  RtTriangles tri;
  tri.vertices = 0x1000;
  tri.vertexCount = 3;
  tri.triangleCount = 1;
  const RtBlasGeometry geo{.triangles = {tri}};
  RtAccelerationStructure blas;
  blas.handle = fake<VkAccelerationStructureKHR_T>(0x10);
  blas.capacity = {1};
  blas.compacted = true;
  std::string error;
  CHECK_FALSE(builder.addBlas(blas, geo, false, &error));
  CHECK_THAT(error, ContainsSubstring("compacted"));
  CHECK(builder.empty());

  // Top levels and bottom levels are both what the builder holds.
  RtAccelerationStructure tlas;
  tlas.handle = fake<VkAccelerationStructureKHR_T>(0x11);
  tlas.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  tlas.capacity = {4};
  REQUIRE(builder.addTlas(tlas, 0x9000, 2, &error));
  CHECK_FALSE(builder.empty());
  builder.discard();
  CHECK(builder.empty());
  blas.compacted = false;
  REQUIRE(builder.addBlas(blas, geo, false, &error));
  CHECK_FALSE(builder.empty());
  builder.discard();
  CHECK(builder.empty());
}

TEST_CASE("RT acceleration structures: the counts of the last build are those recorded", "[rt][as]")
{
  FakeRt f;
  RtRetireQueue retire{2};
  RtAccelerationStructureBuilder builder;
  const RtFrameCommands cmd{fake<VkCommandBuffer_T>(0x99), 0};
  std::string error;

  RtTriangles tri;
  tri.vertices = 0x1000;
  tri.vertexCount = 6;
  tri.triangleCount = 2;
  const RtBlasGeometry two{.triangles = {tri}};
  tri.vertexCount = 3;
  tri.triangleCount = 1;
  const RtBlasGeometry one{.triangles = {tri}};

  // A refitted structure, built with two triangles.
  RtAccelerationStructure blas;
  blas.handle = fake<VkAccelerationStructureKHR_T>(0x10);
  blas.flags = rtBlasBuildFlags({.dynamic = true});
  blas.capacity = {2};
  blas.buildScratchSize = 512;
  blas.updateScratchSize = 128;
  REQUIRE(builder.addBlas(blas, two, false, &error));
  // Queued is not built.
  CHECK(blas.lastBuilt.empty());
  CHECK_FALSE(blas.built);
  REQUIRE(builder.record(f.dev, cmd, retire, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &error));
  CHECK(blas.built);
  CHECK(blas.lastBuilt == std::vector<uint32_t>{2});

  // A build with one triangle that is queued and given up: the structure
  // still holds two, and an update with one is not an update of it.
  REQUIRE(builder.addBlas(blas, one, false, &error));
  builder.discard();
  CHECK(blas.lastBuilt == std::vector<uint32_t>{2});
  error.clear();
  CHECK_FALSE(builder.addBlas(blas, one, true, &error));
  CHECK_THAT(error, ContainsSubstring("same primitive counts"));
  CHECK(builder.empty());
  // The same when what was queued could not be recorded.
  REQUIRE(builder.addBlas(blas, one, false, &error));
  CHECK_FALSE(builder.record(RtDevice{}, RtFrameCommands{}, retire, 0, &error));
  CHECK(blas.lastBuilt == std::vector<uint32_t>{2});
  CHECK(builder.addBlas(blas, two, true, &error));

  // One build of a structure per batch: the second would write what the
  // first one writes, in the same command.
  error.clear();
  CHECK_FALSE(builder.addBlas(blas, two, true, &error));
  CHECK_THAT(error, ContainsSubstring("already queued"));
  builder.discard();
  // A batch given up, or recorded, is over.
  REQUIRE(builder.addBlas(blas, two, true, &error));
  REQUIRE(builder.record(f.dev, cmd, retire, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &error));
  CHECK(builder.addBlas(blas, two, true, &error));
  builder.discard();

  RtAccelerationStructure tlas;
  tlas.handle = fake<VkAccelerationStructureKHR_T>(0x11);
  tlas.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  tlas.capacity = {4};
  tlas.buildScratchSize = 512;
  REQUIRE(builder.addTlas(tlas, 0x9000, 3, &error));
  CHECK(tlas.lastBuilt.empty());
  error.clear();
  CHECK_FALSE(builder.addTlas(tlas, 0x9000, 2, &error));
  CHECK_THAT(error, ContainsSubstring("already queued"));
  REQUIRE(builder.record(f.dev, cmd, retire, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &error));
  CHECK(tlas.lastBuilt == std::vector<uint32_t>{3});

  builder.release(retire);
  retire.drain(f.dev);
  CHECK(f.fake.liveBuffers == 0);
}

TEST_CASE("RT acceleration structures: a top level refuses what does not fit in 24 bits", "[rt][as]")
{
  FakeRt f;
  RtRetireQueue retire{2};
  RtAccelerationStructureBuilder builder;
  RtTlas tlas;
  const RtFrameCommands cmd{fake<VkCommandBuffer_T>(0x99), 0};
  std::string error;

  std::vector<RtInstance> instances(3);
  instances[0].sbtOffset = 0;
  instances[1].sbtOffset = 2;
  instances[2].sbtOffset = 2;
  instances[2].customIndex = rtMaxInstanceField;
  REQUIRE(tlas.update(f.dev, cmd, instances, builder, retire, &error));
  CHECK_FALSE(builder.empty());
  // Counted while they were written.
  const auto counts = tlas.instancesPerSbtOffset();
  REQUIRE(counts.size() == 3);
  CHECK(counts[0] == 1);
  CHECK(counts[1] == 0);
  CHECK(counts[2] == 2);
  CHECK(std::vector<uint32_t>(counts.begin(), counts.end())
        == rtInstancesPerSbtOffset(instances));
  // The structure says which object it is, apart from its handle value.
  CHECK(RtTlas{}.identity() == 0);
  const uint64_t identity = tlas.identity();
  CHECK(identity != 0);
  {
    RtTlas other;
    RtAccelerationStructureBuilder otherBuilder;
    REQUIRE(other.update(f.dev, cmd, instances, otherBuilder, retire, &error));
    // The fake device gives every structure the same handle.
    CHECK(other.handle() == tlas.handle());
    CHECK(other.identity() != 0);
    CHECK(other.identity() != identity);
    otherBuilder.discard();
    other.release(retire);
  }
  const auto* written
      = reinterpret_cast<const VkAccelerationStructureInstanceKHR*>(f.fake.storage);
  CHECK(written[2].instanceCustomIndex == rtMaxInstanceField);
  CHECK(written[1].instanceShaderBindingTableRecordOffset == 2);
  builder.discard();

  // One bit more is another draw's index: refused, by name, nothing queued.
  instances[1].customIndex = rtMaxInstanceField + 1;
  CHECK_FALSE(tlas.update(f.dev, cmd, instances, builder, retire, &error));
  CHECK_THAT(error, ContainsSubstring("instance 1"));
  CHECK_THAT(error, ContainsSubstring("custom index"));
  CHECK_THAT(error, ContainsSubstring("24 bits"));
  CHECK(builder.empty());
  CHECK(tlas.instancesPerSbtOffset().empty());

  instances[1].customIndex = 0;
  instances[0].sbtOffset = 0x01000000u;
  CHECK_FALSE(tlas.update(f.dev, cmd, instances, builder, retire, &error));
  CHECK_THAT(error, ContainsSubstring("instance 0"));
  CHECK_THAT(error, ContainsSubstring("shader binding table offset"));
  CHECK(builder.empty());

  tlas.release(retire);
  retire.drain(f.dev);
  CHECK(f.fake.liveBuffers == 0);
  CHECK(f.fake.liveStructures == 0);
}

TEST_CASE("RT acceleration structures: a top level outlives the frames that traced it", "[rt][as]")
{
  // Three frames in flight. The structure is built in the frame of slot 0,
  // and traced, not built, by the frames of slots 1 and 2: nothing tells it
  // so. It is let go of while the frame of slot 2 is recorded, and the frame
  // of slot 1 may still be running when slot 0 begins again.
  FakeRt f;
  RtRetireQueue retire{3};
  RtAccelerationStructureBuilder builder;
  const std::vector<RtInstance> instances(3);
  std::string error;
  const auto frame = [&](int slot, uint64_t number) {
    retire.beginFrame(f.dev, slot, number);
    return RtFrameCommands{fake<VkCommandBuffer_T>(0x99), slot};
  };
  const auto build = [&](RtTlas& tlas, const RtFrameCommands& cmd, std::size_t count) {
    REQUIRE(tlas.update(
        f.dev, cmd, std::span{instances}.first(count), builder, retire, &error));
    REQUIRE(builder.record(
        f.dev, cmd, retire, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &error));
  };

  SECTION("released")
  {
    RtTlas tlas;
    build(tlas, frame(0, 1), 3);
    frame(1, 2);
    frame(2, 3);
    CHECK(f.fake.liveStructures == 1);
    tlas.release(retire);
    frame(0, 4);
    CHECK(f.fake.liveStructures == 1);
    frame(1, 5);
    CHECK(f.fake.liveStructures == 1);
    // Every slot has begun again: no frame that could have traced it runs.
    frame(2, 6);
    CHECK(f.fake.liveStructures == 0);
  }
  SECTION("replaced by a larger one")
  {
    RtTlas tlas;
    build(tlas, frame(0, 1), 3);
    frame(1, 2);
    const std::vector<RtInstance> more(tlas.capacity() + 1);
    const RtFrameCommands cmd = frame(2, 3);
    REQUIRE(tlas.update(f.dev, cmd, more, builder, retire, &error));
    REQUIRE(builder.record(
        f.dev, cmd, retire, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &error));
    CHECK(f.fake.liveStructures == 2);
    frame(0, 4);
    CHECK(f.fake.liveStructures == 2);
    frame(1, 5);
    frame(2, 6);
    CHECK(f.fake.liveStructures == 1);
    tlas.release(retire);
  }
  builder.release(retire);
  retire.drain(f.dev);
  CHECK(f.fake.liveStructures == 0);
  CHECK(f.fake.liveBuffers == 0);
}

TEST_CASE("RT acceleration structures: a capacity stays within the device's limit", "[rt][as]")
{
  // 17 instances on a device that takes 20: twice the 16 the first structure
  // is sized for is too many, the count is not.
  FakeRt f;
  f.dev.caps.maxInstanceCount = 20;
  RtRetireQueue retire{2};
  RtAccelerationStructureBuilder builder;
  RtTlas tlas;
  const RtFrameCommands cmd{fake<VkCommandBuffer_T>(0x99), 0};
  const std::vector<RtInstance> instances(21);
  std::string error;
  REQUIRE(tlas.update(f.dev, cmd, std::span{instances}.first(16), builder, retire, &error));
  CHECK(tlas.capacity() == 16);
  builder.discard();
  const bool grown
      = tlas.update(f.dev, cmd, std::span{instances}.first(17), builder, retire, &error);
  INFO(error);
  CHECK(grown);
  CHECK(tlas.capacity() == 20);
  builder.discard();
  CHECK_FALSE(tlas.update(f.dev, cmd, instances, builder, retire, &error));
  CHECK_THAT(error, ContainsSubstring("more instances than the device takes"));
  tlas.release(retire);
  retire.drain(f.dev);
}

TEST_CASE("RT acceleration structures: builds wait for every stage that can trace", "[rt][as]")
{
  // The structure is read by ray queries in one frame and by a ray tracing
  // pipeline in the next: the second build waits for the reader of the first.
  FakeRt f;
  RtRetireQueue retire{2};
  RtAccelerationStructureBuilder builder;
  RtTlas tlas;
  const std::vector<RtInstance> instances(3);
  std::string error;
  int slot = 0;
  for(const VkPipelineStageFlags readers :
      {VkPipelineStageFlags(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT),
       VkPipelineStageFlags(VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR)})
  {
    const RtFrameCommands cmd{fake<VkCommandBuffer_T>(0x99), slot++};
    f.fake.barrierSources.clear();
    REQUIRE(tlas.update(f.dev, cmd, instances, builder, retire, &error));
    REQUIRE(builder.record(f.dev, cmd, retire, readers, &error));
    REQUIRE_FALSE(f.fake.barrierSources.empty());
    const auto before = f.fake.barrierSources.front();
    CHECK((before & VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR) != 0);
    CHECK((before & VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT) != 0);
    CHECK((before & VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR) != 0);
  }
  tlas.release(retire);
  builder.release(retire);
  retire.drain(f.dev);
}

TEST_CASE("RT pipeline cache: a file above the limit is replaced", "[rt][pipeline]")
{
  FakeRt f;
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QString path = tmp.filePath("sub dir/vk-rt.bin");
  // The data of a cache of this device: its header, then `size` bytes.
  const auto data = [&](std::size_t size, char fill) {
    const uint32_t header[4]{
        16 + VK_UUID_SIZE, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, f.dev.vendorId,
        f.dev.deviceId};
    std::string s(reinterpret_cast<const char*>(header), sizeof(header));
    s.append(reinterpret_cast<const char*>(f.dev.pipelineCacheUuid), VK_UUID_SIZE);
    s.append(size, fill);
    return s;
  };
  const auto onDisk = [&] {
    QFile file{path};
    return file.open(QIODevice::ReadOnly) ? file.readAll().toStdString() : std::string{};
  };

  {
    f.fake.cacheData = data(0, 'a');
    auto cache = RtPipelineCache::create(f.dev, path);
    REQUIRE(bool(cache));
    CHECK(f.fake.cacheInitialSize == 0);
    f.fake.cacheData = data(5000, 'a');
    CHECK(cache.store(f.dev));
    CHECK_FALSE(cache.store(f.dev));
    CHECK(onDisk() == f.fake.cacheData);
    cache.destroy(f.dev);
  }
  // Within the limit: given to the device.
  {
    auto cache = RtPipelineCache::create(f.dev, path, 8000);
    CHECK(f.fake.cacheInitialSize == data(5000, 'a').size());
    CHECK(cache.loadedSize == data(5000, 'a').size());
    cache.destroy(f.dev);
  }
  // Above it: an empty cache, whose data takes the place of the file's.
  {
    f.fake.cacheData = data(0, 'b');
    auto cache = RtPipelineCache::create(f.dev, path, 4000);
    REQUIRE(bool(cache));
    CHECK(f.fake.cacheInitialSize == 0);
    CHECK(cache.loadedSize == 0);
    f.fake.cacheData = data(100, 'b');
    cache.storeInBackground(f.dev);
    // The writer has its own copy, and what was asked last stays.
    f.fake.cacheData = data(200, 'c');
    cache.storeInBackground(f.dev);
    cache.destroy(f.dev);
    const std::string last = f.fake.cacheData;
    f.fake.cacheData.clear();
    for(int i = 0; i < 500 && onDisk() != last; i++)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(onDisk() == last);
  }
}

TEST_CASE("RT acceleration structures: when a buffer that only grew is given back", "[rt][as]")
{
  using W = RtShrinkWindow;
  const VkDeviceSize big = VkDeviceSize(64) << 20;

  // Used at a tenth of its size for a whole window: replaced, by one and a
  // half times the most that was needed.
  W w;
  for(uint32_t i = 0; i + 1 < W::kFrames; i++)
    CHECK(w.note(big, i == 7 ? big / 10 : big / 100) == 0);
  CHECK(w.note(big, big / 100) == big / 10 + big / 20);
  // And the next window starts from nothing.
  CHECK(w.frames == 0);
  CHECK(w.most == 0);

  // One heavy frame in the window keeps it: the frames in which refitted
  // structures are built again need more than the others.
  for(uint32_t i = 0; i + 1 < W::kFrames; i++)
    CHECK(w.note(big, i == 100 ? big / 3 : 1) == 0);
  CHECK(w.note(big, 1) == 0);

  // Exactly a quarter is not "much too large".
  for(uint32_t i = 0; i + 1 < W::kFrames; i++)
    CHECK(w.note(big, big / W::kFraction) == 0);
  CHECK(w.note(big, big / W::kFraction) == 0);

  // Small buffers are left alone, however little of them is used.
  for(uint32_t i = 0; i < W::kFrames; i++)
    CHECK(w.note(W::kMinBytes, 1) == 0);

  // A buffer that was replaced by a larger one starts a new window.
  w.note(big, 1);
  w.reset();
  CHECK(w.frames == 0);
  // The window covers the longest wait of a refitted structure for its
  // rebuild.
  CHECK(W::kFrames >= 2 * kRtRefitsBeforeRebuild);
}

TEST_CASE("RT scene structures: when a refitted bottom level is built again", "[rt][as][scene]")
{
  // Never before kRtRefitsBeforeRebuild refits, never after twice that, and
  // not all meshes in the same frame.
  std::vector<int> seen(kRtRefitsBeforeRebuild, 0);
  for(uint64_t id = 1; id <= 4096; id++)
  {
    const uint32_t n = rtRefitsBeforeFirstRebuild(id);
    REQUIRE(n >= kRtRefitsBeforeRebuild);
    REQUIRE(n < 2 * kRtRefitsBeforeRebuild);
    CHECK(n == rtRefitsBeforeFirstRebuild(id));
    seen[n - kRtRefitsBeforeRebuild]++;
  }
  // 4096 meshes over 64 frames: 64 a frame on average; none of the frames
  // gets more than three times its share, none is left empty.
  for(int n : seen)
  {
    CHECK(n > 0);
    CHECK(n < 3 * 4096 / int(kRtRefitsBeforeRebuild));
  }
  // The tests of the refit path count refits over a few frames and expect no
  // build among them.
  CHECK(kRtRefitsBeforeRebuild >= 32);
}

TEST_CASE("RT scene structures: small structures are compacted under memory pressure", "[rt][as][scene]")
{
  RtSceneBudget budget;
  budget.memoryBytes = 1000;
  budget.compactionMinBytes = 160;
  // Half of the budget or less: the size the user asked for.
  CHECK(rtCompactionMinBytes(budget, 0) == 160);
  CHECK(rtCompactionMinBytes(budget, 500) == 160);
  // More: a sixteenth of it.
  CHECK(rtCompactionMinBytes(budget, 501) == 160 / kRtPressureCompactionDivisor);
  CHECK(rtCompactionMinBytes(budget, 5000) == 10);
  // "Never compact" stays never: the largest value divided is still larger
  // than any structure.
  budget.compactionMinBytes = ~uint64_t(0);
  CHECK(rtCompactionMinBytes(budget, 999) > (uint64_t(1) << 59));
}

TEST_CASE("RT pool: a structure given up keeps its block, the others are returned", "[rt][as][pool]")
{
  FakeRt f;
  {
    RtAsPool pool{f.dev, 1024, 1024};
    auto a = pool.allocate(1024);
    auto b = pool.allocate(1024);
    REQUIRE(bool(a));
    REQUIRE(bool(b));
    // A block each: the first is full.
    REQUIRE(a.piece.block != b.piece.block);
    CHECK(f.fake.liveBuffers == 2);

    // `a` holds a structure nobody will destroy: its buffer stays.
    pool.abandon(a);
    CHECK_FALSE(bool(a));
    CHECK(f.fake.liveBuffers == 2);
    // `b` is destroyed later, by a retire queue: its block goes then, with
    // the device the pool still has.
    pool.free(b);
    CHECK(f.fake.liveBuffers == 1);
    // And the pool still serves.
    auto c = pool.allocate(512);
    REQUIRE(bool(c));
    CHECK(f.fake.liveBuffers == 2);
    pool.free(c);
    CHECK(f.fake.liveBuffers == 1);
  }
  // The pool is gone; the abandoned block was not destroyed.
  CHECK(f.fake.liveBuffers == 1);
}

TEST_CASE("RT pool: a block that holds a structure nobody destroyed outlives the pool", "[rt][as][pool]")
{
  FakeRt f;
  RtTriangles tri;
  tri.vertices = 0x1000;
  tri.vertexCount = 3;
  tri.triangleCount = 1;
  const RtBlasGeometry geo{.triangles = {tri}};
  std::string error;
  {
    // A structure in a pool's block, and the pool kept alive by it alone:
    // what a retire queue holds once the cache that made it is gone.
    RtAccelerationStructure as = RtAccelerationStructure::createBlas(
        f.dev, geo, {}, &error, std::make_shared<RtAsPool>(f.dev, 4096, 4096));
    REQUIRE(bool(as));
    REQUIRE(as.pool.use_count() == 1);
    CHECK(f.fake.liveStructures == 1);
    CHECK(f.fake.liveBuffers == 1);
    // The structure goes away without having been destroyed (its queue was
    // never drained: the device was gone), and the pool with it.
  }
  // The device was not asked anything: the structure is still in the buffer.
  CHECK(f.fake.liveStructures == 1);
  CHECK(f.fake.liveBuffers == 1);
}

TEST_CASE("RT pipeline: a join that fails does not leave the operation unjoined", "[rt][pipeline]")
{
  FakeRt f;
  const auto op = fake<VkDeferredOperationKHR_T>(0x77);

  // The device refuses the first joins (out of memory): the operation is
  // joined again until it has a result.
  f.fake.joinErrors = 3;
  CHECK(rtJoinDeferredOperation(f.dev, op, 1) == VK_SUCCESS);
  CHECK(f.fake.joinCalls == 4);
  CHECK(f.fake.operationDone);

  // However many times it is refused.
  f.fake.joinErrors = 5;
  f.fake.joinCalls = 0;
  f.fake.operationDone = false;
  CHECK(rtJoinDeferredOperation(f.dev, op, 1) == VK_SUCCESS);
  CHECK(f.fake.joinCalls == 6);
}

TEST_CASE("RT pipeline: an operation whose joins all fail is given up", "[rt][pipeline]")
{
  FakeRt f;
  const auto op = fake<VkDeferredOperationKHR_T>(0x77);

  // The device refuses every join and the operation never has a result:
  // the caller gets the error of the joins instead of waiting for ever.
  f.fake.joinErrors = 1 << 30;
  CHECK(rtJoinDeferredOperation(f.dev, op, 1) == VK_ERROR_OUT_OF_HOST_MEMORY);
  CHECK_FALSE(f.fake.operationDone);
  CHECK(f.fake.joinCalls == int(kRtDeferredJoinFailures));
}

TEST_CASE("RT pipeline: a hit attribute larger than the device takes is refused by name", "[rt][pipeline]")
{
  FakeRt f;
  auto rt = sliceFixture();
  const std::vector<std::vector<uint32_t>> spirv(rt.stages.size(), std::vector<uint32_t>{1});
  f.dev.caps.maxRayHitAttributeSize = 32;
  rt.hit_attributes.push_back({"wide", "mat4", 64});
  rt.max_hit_attribute_size = 64;
  std::string error;
  const RtPipeline p = RtPipeline::create(
      f.dev, rt, spirv, fake<VkDescriptorSetLayout_T>(0x4000), &error);
  CHECK_FALSE(bool(p));
  CHECK_THAT(error, ContainsSubstring("\"wide\""));
  CHECK_THAT(error, ContainsSubstring("64 bytes"));
  CHECK_THAT(error, ContainsSubstring("at most 32"));
}

TEST_CASE("RT pipeline: a creation the device refuses says why and leaves nothing", "[rt][pipeline]")
{
  FakeRt f;
  const auto rt = sliceFixture();
  std::string error;

  // A stage without a module: refused before the device is asked anything.
  std::vector<std::vector<uint32_t>> spirv(rt.stages.size(), std::vector<uint32_t>{1, 2, 3});
  spirv.front().clear();
  RtPipeline p = RtPipeline::create(f.dev, rt, spirv, fake<VkDescriptorSetLayout_T>(0x4000), &error);
  CHECK_FALSE(bool(p));
  CHECK_THAT(error, ContainsSubstring("\"" + rt.stages.front().name + "\" has no SPIR-V"));
  CHECK(f.fake.modulesCreated == 0);
  CHECK(f.fake.pipelineCreations == 0);
  CHECK(f.fake.liveModules == 0);
  CHECK(f.fake.liveLayouts == 0);

  // The device refuses the pipeline: its answer is in the message, and the
  // modules and the layout made for it are destroyed.
  spirv.front() = {1, 2, 3};
  error.clear();
  p = RtPipeline::create(f.dev, rt, spirv, fake<VkDescriptorSetLayout_T>(0x4000), &error);
  CHECK_FALSE(bool(p));
  CHECK(f.fake.pipelineCreations == 1);
  CHECK_THAT(error, ContainsSubstring("vkCreateRayTracingPipelinesKHR failed"));
  CHECK_THAT(error, ContainsSubstring("VK_ERROR_OUT_OF_DEVICE_MEMORY"));
  CHECK(f.fake.modulesCreated == int(rt.stages.size()));
  CHECK(f.fake.liveModules == 0);
  CHECK(f.fake.liveLayouts == 0);
  CHECK(f.fake.liveBuffers == 0);
}

TEST_CASE("RT pipeline: hit stages counted from counts kept anywhere", "[rt][pipeline]")
{
  // The counts a top level kept while it wrote its instances
  // (RtTlas::instancesPerSbtOffset) are a span, not a list made for the call.
  const auto three = parse(std::filesystem::path{GFX_TEST_RAYTRACE_DIR} / "rts-materials.rt");
  const uint32_t counts[5]{6, 0, 3, 0, 2};
  const auto use = rtHitStageUse(three, counts);
  CHECK(use.stages == 3);
  CHECK(use.share == 6.f / 11.f);
}

TEST_CASE("RT instance groups: a row with a NaN is the row it was", "[rt][as][instances]")
{
  float model[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  model[12] = std::nanf("");
  const auto a = RtInstanceFill::group(model, 0, 4, 0, false, 1, 0xFF, 0, 0, 0x1000);
  const auto b = RtInstanceFill::group(model, 0, 4, 0, false, 1, 0xFF, 0, 0, 0x1000);
  // Uploaded once, not in every frame.
  CHECK(a == b);
  CHECK(std::vector<RtInstanceFill::Group>{a} == std::vector<RtInstanceFill::Group>{b});
  auto c = b;
  c.count = 5;
  CHECK_FALSE(a == c);
  c = b;
  c.model[0] = 2.f;
  CHECK_FALSE(a == c);
}

TEST_CASE("RT retire queue: an object that cannot be copied", "[rt][retire]")
{
  struct MoveOnly
  {
    std::unique_ptr<int> id;
    int* destroyed{};
    int* freed{};
    MoveOnly() = default;
    MoveOnly(int v, int* d, int* fr)
        : id{std::make_unique<int>(v)}
        , destroyed{d}
        , freed{fr}
    {
    }
    MoveOnly(MoveOnly&&) = default;
    MoveOnly& operator=(MoveOnly&&) = default;
    ~MoveOnly()
    {
      if(id && freed)
        ++*freed;
    }
    explicit operator bool() const noexcept { return bool(id); }
    void destroy(const RtDevice&)
    {
      if(id)
        *destroyed += *id;
    }
  };
  int destroyed = 0;
  int freed = 0;
  const RtDevice dev{};
  {
    RtRetireQueue q{2};
    MoveOnly a{1, &destroyed, &freed}, b{10, &destroyed, &freed};
    q.retire(a, 0);
    q.retire(b, 1);
    CHECK_FALSE(bool(a));
    CHECK(q.pending() == 2);
    // In the order they were retired, each once.
    q.beginFrame(dev, 0, 100);
    CHECK(destroyed == 1);
    CHECK(freed == 1);
    q.beginFrame(dev, 1, 101);
    CHECK(destroyed == 11);
    CHECK(freed == 2);
    CHECK(q.empty());

    // Kept entries stay in order across frames that destroy some of them.
    MoveOnly c{100, &destroyed, &freed}, d{1000, &destroyed, &freed},
        e{10000, &destroyed, &freed};
    q.retire(c, RtRetireQueue::AllSlots);
    q.retire(d, 0);
    q.retire(e, RtRetireQueue::AllSlots);
    q.beginFrame(dev, 0, 102);
    CHECK(destroyed == 1011);
    CHECK(q.pending() == 2);
    q.beginFrame(dev, 1, 103);
    CHECK(destroyed == 11111);
    CHECK(q.empty());
  }
  CHECK(freed == 5);
}

#else

TEST_CASE("RT components: not built", "[rt]")
{
  SKIP("built without SCORE_HAS_VULKAN_RAYTRACING (Vulkan headers older than 1.4.304)");
}

#endif
