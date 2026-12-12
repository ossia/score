// Merge Geometries keeps each input's transform.
//
// A primitive's Position/Rotation/Scale reaches the next node as a
// transform3d on the edge, next to its geometry_spec. The merged output must carry each input's CPU
// positions and normals in that input's transformed space, leave identity
// inputs sharing their buffers, and leave the upstream buffers untouched.
//
// CPU only: the renderer runs on a RenderList without a device.

#include "GfxCpuRenderList.hpp"

#include <Gfx/Graph/MergeGeometriesNode.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstring>
#include <memory>

using namespace score::gfx;
using Catch::Approx;

namespace
{
// One triangle: positions (binding 0) then normals (binding 1), one buffer.
ossia::geometry_spec makeTriangle()
{
  const float data[18] = {
      0, 0, 0, 1, 0, 0, 0, 1, 0, // positions
      0, 0, 1, 0, 0, 1, 0, 0, 1, // normals
  };
  auto* bytes = new unsigned char[sizeof(data)];
  std::memcpy(bytes, data, sizeof(data));

  ossia::geometry g;
  g.buffers.push_back(
      {ossia::geometry::cpu_buffer{
           std::shared_ptr<void>(bytes, [](void* p) { delete[] (unsigned char*)p; }),
           int64_t(sizeof(data))},
       true});
  g.bindings.push_back({12, ossia::geometry::binding::per_vertex, 0});
  g.bindings.push_back({12, ossia::geometry::binding::per_vertex, 0});
  ossia::geometry::attribute pos;
  pos.binding = 0;
  pos.location = 0;
  pos.format = ossia::geometry::attribute::float3;
  pos.semantic = ossia::attribute_semantic::position;
  ossia::geometry::attribute nrm = pos;
  nrm.binding = 1;
  nrm.location = 1;
  nrm.semantic = ossia::attribute_semantic::normal;
  g.attributes.push_back(pos);
  g.attributes.push_back(nrm);
  g.input.push_back({0, 0});
  g.input.push_back({0, 36});
  g.vertices = 3;
  g.topology = ossia::geometry::triangles;
  g.cull_mode = ossia::geometry::none;
  g.front_face = ossia::geometry::counter_clockwise;
  g.bounds = {{0, 0, 0}, {1, 1, 0}};

  ossia::geometry_spec spec;
  spec.meshes = std::make_shared<ossia::mesh_list>();
  spec.meshes->meshes.push_back(std::move(g));
  spec.filters = std::make_shared<ossia::geometry_filter_list>();
  return spec;
}

const float* floats(const ossia::geometry& g)
{
  auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&g.buffers[0].data);
  REQUIRE(cpu);
  return static_cast<const float*>(cpu->raw_data.get());
}

// Column-major translate(tx, 0, 0) * rotateZ(90 deg) * scale(s).
ossia::transform3d makeTransform(float tx, float s)
{
  ossia::transform3d t;
  const float m[16] = {0, s, 0, 0, -s, 0, 0, 0, 0, 0, s, 0, tx, 0, 0, 1};
  std::copy_n(m, 16, t.matrix);
  return t;
}
}

TEST_CASE("Merge Geometries applies each input's transform", "[gfx][merge]")
{
  MergeGeometriesNode merge;
  score::test::gfx::CpuRenderList cpu{merge};
  REQUIRE(cpu.valid());
  auto& r = cpu.renderer;

  const auto a = makeTriangle();
  const auto b = makeTriangle();
  const char keyA{}, keyB{};

  r->process(0, a, &keyA);
  r->process(0, makeTransform(2.f, 0.5f));
  r->process(1, b, &keyB);
  cpu.frame();

  const auto* out = cpu.published();
  REQUIRE(out);
  REQUIRE(out->meshes);
  REQUIRE(out->meshes->meshes.size() == 2);

  SECTION("transformed input")
  {
    const auto& g = out->meshes->meshes[0];
    const float* f = floats(g);
    // (1,0,0) -> scale 0.5 -> rotate 90 -> (0, 0.5, 0) -> translate -> (2, 0.5, 0)
    CHECK(f[3] == Approx(2.f));
    CHECK(f[4] == Approx(0.5f));
    CHECK(f[5] == Approx(0.f).margin(1e-6));
    // (0,1,0) -> (-0.5, 0, 0) + (2,0,0)
    CHECK(f[6] == Approx(1.5f));
    CHECK(f[7] == Approx(0.f).margin(1e-6));
    // Origin moves to the translation.
    CHECK(f[0] == Approx(2.f));
    // Normals stay unit length and follow the rotation (+Z stays +Z).
    for(int v = 0; v < 3; v++)
    {
      CHECK(f[9 + 3 * v] == Approx(0.f).margin(1e-6));
      CHECK(f[9 + 3 * v + 2] == Approx(1.f));
    }
    CHECK(g.bounds.min[0] == Approx(1.5f));
    CHECK(g.bounds.max[0] == Approx(2.f));
    CHECK(g.bounds.max[1] == Approx(0.5f));
  }

  SECTION("identity input shares its buffer")
  {
    const auto& g = out->meshes->meshes[1];
    CHECK(floats(g) == floats(b.meshes->meshes[0]));
    CHECK(floats(g)[3] == 1.f);
  }

  SECTION("upstream buffers are untouched")
  {
    const float* f = floats(a.meshes->meshes[0]);
    CHECK(f[0] == 0.f);
    CHECK(f[3] == 1.f);
    CHECK(f[4] == 0.f);
  }

  SECTION("a new transform re-bakes the output")
  {
    r->process(0, makeTransform(-1.f, 1.f));
    cpu.frame();
    const auto* out2 = cpu.published();
    REQUIRE(out2);
    const float* f = floats(out2->meshes->meshes[0]);
    CHECK(f[0] == Approx(-1.f));
    CHECK(f[3] == Approx(-1.f));
    CHECK(f[4] == Approx(1.f));
  }

}

namespace
{
// A producer as the ones built on avendish are: it publishes in every frame,
// and the mark of a buffer is set in the frame its bytes were rewritten and
// clear in the others (avnd/binding/ossia/geometry.hpp, update_buffer).
// Positions and normals in buffer 0, indices in buffer 1.
struct Producer
{
  ossia::geometry_spec spec = makeTriangle();
  char key{};
  bool wrote{true};

  Producer()
  {
    auto& g = spec.meshes->meshes[0];
    auto* indices = new uint32_t[3]{0, 1, 2};
    g.buffers.push_back(
        {ossia::geometry::cpu_buffer{
             std::shared_ptr<void>(indices, [](void* p) { delete[] (uint32_t*)p; }),
             int64_t(3 * sizeof(uint32_t))},
         true});
    g.index.buffer = 1;
    g.index.format = decltype(g.index)::uint32;
    g.indices = 3;
  }

  // The second vertex's x, rewritten where it is.
  void write(float x)
  {
    auto& g = spec.meshes->meshes[0];
    auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&g.buffers[0].data);
    static_cast<float*>(cpu->raw_data.get())[3] = x;
    wrote = true;
  }

  void publish(NodeRenderer& r, int port)
  {
    auto& g = spec.meshes->meshes[0];
    g.buffers[0].dirty = wrote;
    // The indices are written once.
    g.buffers[1].dirty = g.buffers[1].dirty && wrote;
    wrote = false;
    r.process(port, spec, &key);
  }
};

struct Marks
{
  bool bakedVertices, bakedIndices, sharedVertices, sharedIndices;
  bool none() const noexcept
  {
    return !bakedVertices && !bakedIndices && !sharedVertices && !sharedIndices;
  }
};

Marks marks(const ossia::geometry_spec& out)
{
  const auto& m = out.meshes->meshes;
  return {m[0].buffers[0].dirty, m[0].buffers[1].dirty, m[1].buffers[0].dirty,
          m[1].buffers[1].dirty};
}

// What a rasterizer does once it has uploaded a mesh (RenderList::acquireMesh).
void takeMarks(const ossia::geometry_spec& out)
{
  for(auto& g : out.meshes->meshes)
    for(auto& b : g.buffers)
      b.dirty = false;
}
}

TEST_CASE(
    "Merge Geometries marks its buffers in the frames their bytes change",
    "[gfx][merge]")
{
  // A buffer's mark tells whoever reads the geometry that its bytes were
  // rewritten: a rasterizer uploads it again, a ray tracing node hashes it
  // to know whether to build its acceleration structure again. A mark that
  // stays makes them do so in every frame.
  MergeGeometriesNode merge;
  score::test::gfx::CpuRenderList cpu{merge};
  REQUIRE(cpu.valid());
  auto& r = *cpu.renderer;

  Producer baked, shared;
  r.process(0, makeTransform(2.f, 0.5f));
  const auto frame = [&] {
    baked.publish(r, 0);
    shared.publish(r, 1);
    cpu.frame();
    const auto* out = cpu.published();
    REQUIRE(out);
    REQUIRE(out->meshes);
    REQUIRE(out->meshes->meshes.size() == 2);
    REQUIRE(out->meshes->meshes[0].buffers.size() == 2);
    REQUIRE(out->meshes->meshes[1].buffers.size() == 2);
    return *out;
  };

  // Everything is new in the first frame.
  auto out = frame();
  const auto first = out.meshes;
  {
    const Marks m = marks(out);
    CHECK(m.bakedVertices);
    CHECK(m.sharedVertices);
  }

  SECTION("nothing written: the marks go in the next frame, the list stays")
  {
    for(int i = 0; i < 4; i++)
    {
      out = frame();
      INFO("frame " << i + 2);
      CHECK(out.meshes == first);
      const Marks m = marks(out);
      CHECK_FALSE(m.bakedVertices);
      CHECK_FALSE(m.bakedIndices);
      CHECK_FALSE(m.sharedVertices);
      CHECK_FALSE(m.sharedIndices);
    }
  }

  SECTION("a transformed input rewritten in place: marked for that frame")
  {
    frame();
    frame();
    baked.write(3.f);
    out = frame();
    {
      // (3, 0, 0) -> scale 0.5 -> rotate 90 -> (0, 1.5, 0) -> translate
      const float* f = floats(out.meshes->meshes[0]);
      CHECK(f[3] == Approx(2.f));
      CHECK(f[4] == Approx(1.5f));
      const Marks m = marks(out);
      CHECK(m.bakedVertices);
      // Nobody wrote these.
      CHECK_FALSE(m.bakedIndices);
      CHECK_FALSE(m.sharedVertices);
      CHECK_FALSE(m.sharedIndices);
    }
    const auto written = out.meshes;
    for(int i = 0; i < 3; i++)
    {
      out = frame();
      CHECK(out.meshes == written);
      CHECK(marks(out).none());
      CHECK(floats(out.meshes->meshes[0])[4] == Approx(1.5f));
    }
  }

  SECTION("a shared input rewritten in place: its current mark, not an old copy")
  {
    frame();
    frame();
    shared.write(5.f);
    out = frame();
    {
      CHECK(floats(out.meshes->meshes[1]) == floats(shared.spec.meshes->meshes[0]));
      CHECK(floats(out.meshes->meshes[1])[3] == 5.f);
      const Marks m = marks(out);
      CHECK(m.sharedVertices);
      CHECK_FALSE(m.sharedIndices);
      // The other input's bytes are what they were.
      CHECK_FALSE(m.bakedVertices);
      CHECK_FALSE(m.bakedIndices);
    }
    for(int i = 0; i < 3; i++)
    {
      out = frame();
      CHECK(marks(out).none());
    }
  }

  SECTION("a reader that took the marks gets them again at the next write")
  {
    // A rasterizer on the merged geometry clears the marks of what it
    // uploaded; the next rewrite must reach it.
    takeMarks(out);
    out = frame();
    CHECK(marks(out).none());

    baked.write(3.f);
    out = frame();
    CHECK(marks(out).bakedVertices);
    takeMarks(out);
    out = frame();
    CHECK(marks(out).none());

    shared.write(5.f);
    out = frame();
    CHECK(marks(out).sharedVertices);
    takeMarks(out);
    out = frame();
    CHECK(marks(out).none());

    // Written in two frames in a row: marked in both.
    baked.write(4.f);
    shared.write(6.f);
    out = frame();
    CHECK(marks(out).bakedVertices);
    CHECK(marks(out).sharedVertices);
    takeMarks(out);
    baked.write(5.f);
    shared.write(7.f);
    out = frame();
    CHECK(marks(out).bakedVertices);
    CHECK(marks(out).sharedVertices);
    CHECK(floats(out.meshes->meshes[0])[4] == Approx(2.5f));
    CHECK(floats(out.meshes->meshes[1])[3] == 7.f);
  }
}

TEST_CASE("Merge Geometries with one input takes back its marks too", "[gfx][merge]")
{
  MergeGeometriesNode merge;
  score::test::gfx::CpuRenderList cpu{merge};
  REQUIRE(cpu.valid());
  auto& r = *cpu.renderer;

  const bool transformed = GENERATE(true, false);
  CAPTURE(transformed);
  Producer in;
  if(transformed)
    r.process(0, makeTransform(2.f, 0.5f));
  const auto frame = [&] {
    in.publish(r, 0);
    cpu.frame();
    const auto* out = cpu.published();
    REQUIRE(out);
    REQUIRE(out->meshes);
    REQUIRE(out->meshes->meshes.size() == 1);
    REQUIRE(out->meshes->meshes[0].buffers.size() == 2);
    return *out;
  };
  const auto marked = [](const ossia::geometry_spec& out) {
    return out.meshes->meshes[0].buffers[0].dirty || out.meshes->meshes[0].buffers[1].dirty;
  };

  auto out = frame();
  CHECK(marked(out));
  const auto first = out.meshes;
  for(int i = 0; i < 3; i++)
  {
    out = frame();
    CHECK(out.meshes == first);
    CHECK_FALSE(marked(out));
  }

  in.write(3.f);
  out = frame();
  CHECK(out.meshes->meshes[0].buffers[0].dirty);
  CHECK(floats(out.meshes->meshes[0])[transformed ? 4 : 3] == Approx(transformed ? 1.5f : 3.f));
  const auto written = out.meshes;
  for(int i = 0; i < 3; i++)
  {
    out = frame();
    CHECK(out.meshes == written);
    CHECK_FALSE(marked(out));
  }
}

TEST_CASE(
    "Merge Geometries sees a write whose marks another reader took first",
    "[gfx][merge]")
{
  // The marks of a producer's buffers are read by everything its geometry is
  // wired into. A rasterizer on the same producer clears them once it has
  // uploaded the mesh (RenderList::acquireMesh), which may be after the
  // geometry was handed to this node and before this node's update: the
  // write is then known only from what the buffers said when they arrived.
  MergeGeometriesNode merge;
  score::test::gfx::CpuRenderList cpu{merge};
  REQUIRE(cpu.valid());
  auto& r = *cpu.renderer;

  const bool transformed = GENERATE(true, false);
  const bool withOther = GENERATE(false, true);
  CAPTURE(transformed, withOther);
  Producer in, other;
  if(transformed)
    r.process(0, makeTransform(2.f, 0.5f));
  const auto frame = [&] {
    in.publish(r, 0);
    if(withOther)
      other.publish(r, 1);
    // The other reader of the producer, between delivery and update.
    takeMarks(in.spec);
    cpu.frame();
    const auto* out = cpu.published();
    REQUIRE(out);
    REQUIRE(out->meshes);
    REQUIRE(out->meshes->meshes.size() == (withOther ? 2u : 1u));
    return *out;
  };
  // (3, 0, 0) -> scale 0.5 -> rotate 90 -> (0, 1.5, 0) -> translate
  const auto written = [&](const ossia::geometry_spec& out) {
    return transformed ? floats(out.meshes->meshes[0])[4] : floats(out.meshes->meshes[0])[3];
  };

  auto out = frame();
  for(int i = 0; i < 3; i++)
    out = frame();
  const auto settled = out.meshes;
  const auto settledIndex = out.meshes->dirty_index;
  out = frame();
  // Nothing written: nothing made again.
  CHECK(out.meshes == settled);

  in.write(3.f);
  out = frame();
  CHECK(written(out) == Approx(transformed ? 1.5f : 3.f));
  // Whoever reads the merged geometry is told.
  CHECK((out.meshes != settled || out.meshes->dirty_index != settledIndex
         || out.meshes->meshes[0].buffers[0].dirty));
  const auto after = out.meshes;
  for(int i = 0; i < 3; i++)
  {
    out = frame();
    CHECK(out.meshes == after);
    CHECK(written(out) == Approx(transformed ? 1.5f : 3.f));
  }
}

TEST_CASE(
    "Merge Geometries keeps its list when GPU buffers stay marked", "[gfx][merge]")
{
  // The Scene Preprocessor publishes its GPU buffers marked and never takes
  // the marks back. A mark on a GPU buffer is nothing to this node: the
  // buffer is passed as it is, or baked by a pass that follows the buffer's
  // content version. A new list in every frame has everything downstream
  // look its geometry up again in every frame.
  MergeGeometriesNode merge;
  score::test::gfx::CpuRenderList cpu{merge};
  REQUIRE(cpu.valid());
  auto& r = *cpu.renderer;

  const int inputs = GENERATE(1, 2);
  CAPTURE(inputs);

  // Never dereferenced: without a transform the buffer is passed on.
  static int handle;
  ossia::geometry_spec gpu = makeTriangle();
  gpu.meshes->meshes[0].buffers[0]
      = {.data = ossia::geometry::gpu_buffer{&handle, 72}, .dirty = true};
  char key{};
  Producer other;

  const auto frame = [&] {
    r.process(0, gpu, &key);
    if(inputs == 2)
      other.publish(r, 1);
    cpu.frame();
    const auto* out = cpu.published();
    REQUIRE(out);
    REQUIRE(out->meshes);
    return *out;
  };

  auto out = frame();
  out = frame();
  const auto settled = out.meshes;
  for(int i = 0; i < 4; i++)
  {
    out = frame();
    INFO("frame " << i + 3);
    CHECK(out.meshes == settled);
    // The producer's mark, as it is now.
    CHECK(out.meshes->meshes[0].buffers[0].dirty);
  }
}
