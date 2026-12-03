// The emitter tables kept between frames (SceneEmitterTables,
// Gfx/Graph/SceneEmitters.hpp): what a change of transform, material or
// traceability costs, and that what it leaves is what a rebuild makes. No GPU.
#include <Gfx/Graph/SceneEmitters.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>

using namespace score::gfx;
using Catch::Approx;

namespace
{
// A strip of `quads` unit squares along x in the plane z = 0, the first of
// them twice as tall: 2 quads triangles of unequal areas.
SceneEmitterMesh strip(int quads)
{
  std::vector<float> positions;
  std::vector<uint32_t> indices;
  for(int q = 0; q < quads; q++)
  {
    const float x = float(q), h = q == 0 ? 2.f : 1.f;
    const uint32_t base = uint32_t(positions.size() / 3);
    for(const float v : {x, 0.f, 0.f, x + 1.f, 0.f, 0.f, x + 1.f, h, 0.f, x, h, 0.f})
      positions.push_back(v);
    for(const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
      indices.push_back(base + i);
  }
  SceneEmitterMesh m;
  m.vertex_count = uint32_t(positions.size() / 3);
  m.index_count = uint32_t(indices.size());
  m.area = buildTriangleAreaCdf(positions.data(), 12, m.vertex_count, indices, m.cdf);
  buildTriangleAreaVectors(positions.data(), 12, m.vertex_count, indices, m.area_vectors);
  return m;
}

struct Model
{
  float m[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

Model placed(float tx, float ty, float tz, float sx = 1.f, float sy = 1.f, float sz = 1.f)
{
  Model r;
  r.m[0] = sx;
  r.m[5] = sy;
  r.m[10] = sz;
  r.m[12] = tx;
  r.m[13] = ty;
  r.m[14] = tz;
  return r;
}

// `in` turned by `angle` about z, at the same place.
Model turned(const Model& in, float angle)
{
  const float c = std::cos(angle), s = std::sin(angle);
  Model r = in;
  for(int col = 0; col < 3; col++)
  {
    const float x = in.m[col * 4], y = in.m[col * 4 + 1];
    r.m[col * 4] = c * x - s * y;
    r.m[col * 4 + 1] = s * x + c * y;
  }
  return r;
}

SceneEmitterInput input(
    uint32_t draw, const SceneEmitterMesh& mesh, uint64_t meshId, const Model& model,
    float luminance)
{
  SceneEmitterInput in;
  in.draw = draw;
  in.tri_count = mesh.index_count / 3;
  in.mesh_id = meshId;
  in.mesh = &mesh;
  in.model = model.m;
  in.luminance = luminance;
  return in;
}

// What the alias table picks each row with.
std::vector<double> picked(const std::vector<SceneEmitterAliasGPU>& table)
{
  const std::size_t n = table.size();
  std::vector<double> p(n, 0.);
  for(std::size_t i = 0; i < n; i++)
  {
    p[i] += double(table[i].q) / double(n);
    p[table[i].alias] += (1. - double(table[i].q)) / double(n);
  }
  return p;
}

template <typename T>
bool sameBytes(const std::vector<T>& a, const std::vector<T>& b)
{
  return a.size() == b.size()
         && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

void requireSameTables(const SceneEmitterTables& a, const SceneEmitterTables& b)
{
  CHECK(sameBytes(a.emitters, b.emitters));
  CHECK(sameBytes(a.alias, b.alias));
  CHECK(sameBytes(a.cdf, b.cdf));
}

SceneEmitterHeaderGPU headerOf(const SceneEmitterTables& t)
{
  SceneEmitterHeaderGPU h;
  REQUIRE(!t.emitters.empty());
  std::memcpy(&h, &t.emitters[0], sizeof(h));
  return h;
}
}

TEST_CASE("emitter tables: a rebuild lays out a header, a row and a triangle table per draw", "[rt][emitters]")
{
  const SceneEmitterMesh small = strip(1), large = strip(3);
  const Model a = placed(0, 0, 0), b = placed(5, 0, 0);
  const std::vector<SceneEmitterInput> in{
      input(4, small, 1, a, 1.f), input(7, large, 2, b, 2.f)};

  SceneEmitterTables t;
  t.rebuild(in);

  REQUIRE(t.emitters.size() == 3);
  REQUIRE(t.alias.size() == 2);
  REQUIRE(t.cdf.size() == 2 + 6);
  const auto h = headerOf(t);
  CHECK(h.count == 2);
  CHECK(h.cdf_count == 8);
  // Areas 2 and 4, luminances 1 and 2.
  CHECK(h.total_weight == Approx(2. * 1. + 4. * 2.));
  CHECK(t.emitters[1].draw == 4);
  CHECK(t.emitters[1].tri_count == 2);
  CHECK(t.emitters[1].cdf_offset == 0);
  CHECK(t.emitters[1].instance_count == 0);
  CHECK(t.emitters[2].draw == 7);
  CHECK(t.emitters[2].tri_count == 6);
  CHECK(t.emitters[2].cdf_offset == 2);
  CHECK(t.emitters[1].probability == Approx(0.2));
  CHECK(t.emitters[2].probability == Approx(0.8));
  const auto p = picked(t.alias);
  CHECK(p[0] == Approx(0.2).margin(1e-6));
  CHECK(p[1] == Approx(0.8).margin(1e-6));
  // The last float of each table is 1.
  CHECK(t.cdf[1] == 1.f);
  CHECK(t.cdf[7] == 1.f);
  // No transform stretches: nothing but the meshes' own tables.
  CHECK(t.trianglesWalked() == 0);
}

TEST_CASE("emitter tables: nothing emits", "[rt][emitters]")
{
  SceneEmitterTables t;
  t.rebuild({});
  // Something to bind.
  REQUIRE(t.emitters.size() == 1);
  REQUIRE(t.alias.size() == 1);
  REQUIRE(t.cdf.size() == 1);
  const auto h = headerOf(t);
  CHECK(h.count == 0);
  CHECK(h.cdf_count == 0);
  CHECK(h.total_weight == 0.f);

  std::vector<SceneEmitterTables::Range> ranges;
  CHECK_FALSE(t.refresh({}, ranges));
  CHECK(ranges.empty());
}

TEST_CASE("emitter tables: an emitter that only moves costs nothing", "[rt][emitters]")
{
  const SceneEmitterMesh mesh = strip(64);
  const SceneEmitterMesh other = strip(2);
  // One of them stretched: its triangles were looked at by the rebuild.
  Model a = placed(0, 0, 0, 3.f, 1.f, 1.f), b = placed(5, 0, 0);
  SceneEmitterTables t;
  t.rebuild(std::vector<SceneEmitterInput>{
      input(0, mesh, 1, a, 1.f), input(1, other, 2, b, 1.f)});
  REQUIRE(t.trianglesWalked() == 128);
  const SceneEmitterTables before = t;
  const uint64_t aliasBuilds = t.aliasBuilds();

  // Both translated.
  a = placed(-3, 2, 9, 3.f, 1.f, 1.f);
  b = placed(1, 1, 1);
  std::vector<SceneEmitterTables::Range> ranges;
  const bool rows = t.refresh(
      std::vector<SceneEmitterInput>{input(0, mesh, 1, a, 1.f), input(1, other, 2, b, 1.f)},
      ranges);
  CHECK_FALSE(rows);
  CHECK(ranges.empty());
  CHECK(t.trianglesWalked() == 128);
  CHECK(t.aliasBuilds() == aliasBuilds);
  requireSameTables(t, before);
}

TEST_CASE("emitter tables: a turned emitter keeps its triangle table", "[rt][emitters]")
{
  const SceneEmitterMesh mesh = strip(32);
  const Model stretched = placed(0, 0, 0, 1.f, 4.f, 1.f);
  const Model even = placed(2, 0, 0, 2.f, 2.f, 2.f);
  SceneEmitterTables t;
  t.rebuild(std::vector<SceneEmitterInput>{
      input(0, mesh, 1, stretched, 1.f), input(1, mesh, 1, even, 1.f)});
  REQUIRE(t.trianglesWalked() == 64);
  const std::vector<float> cdf = t.cdf;
  const auto total = headerOf(t).total_weight;

  // Turned about z, where they are: the triangles keep their areas.
  const Model s2 = turned(stretched, 0.7f), e2 = turned(even, -1.1f);
  std::vector<SceneEmitterTables::Range> ranges;
  t.refresh(
      std::vector<SceneEmitterInput>{input(0, mesh, 1, s2, 1.f), input(1, mesh, 1, e2, 1.f)},
      ranges);
  CHECK(ranges.empty());
  CHECK(t.trianglesWalked() == 64);
  CHECK(sameBytes(t.cdf, cdf));
  CHECK(headerOf(t).total_weight == Approx(total).epsilon(1e-4));
}

TEST_CASE("emitter tables: a stretch rewrites the triangle table of that draw only", "[rt][emitters]")
{
  const SceneEmitterMesh mesh = strip(8);
  const SceneEmitterMesh other = strip(100);
  const Model still = placed(4, 0, 0);
  Model a = placed(0, 0, 0);
  SceneEmitterTables t;
  t.rebuild(std::vector<SceneEmitterInput>{
      input(0, other, 2, still, 1.f), input(1, mesh, 1, a, 1.f)});
  REQUIRE(t.trianglesWalked() == 0);
  REQUIRE(t.emitters[2].cdf_offset == 200);
  const uint64_t aliasBuilds = t.aliasBuilds();

  // Starts stretching along y: the tall first quad weighs more.
  a = placed(0, 0, 0, 1.f, 5.f, 1.f);
  std::vector<SceneEmitterTables::Range> ranges;
  const std::vector<SceneEmitterInput> stretched{
      input(0, other, 2, still, 1.f), input(1, mesh, 1, a, 1.f)};
  CHECK(t.refresh(stretched, ranges));
  REQUIRE(ranges.size() == 1);
  CHECK(ranges[0].first == 200);
  CHECK(ranges[0].count == 16);
  // The sixteen triangles of the draw that changed, not the two hundred of
  // the other.
  CHECK(t.trianglesWalked() == 16);
  CHECK(t.aliasBuilds() == aliasBuilds + 1);

  // What a rebuild for the same draws makes.
  SceneEmitterTables fresh;
  fresh.rebuild(stretched);
  requireSameTables(t, fresh);

  // Stops stretching: the mesh's own shares again, without a look at the
  // triangles.
  a = placed(1, 0, 0);
  ranges.clear();
  const std::vector<SceneEmitterInput> back{
      input(0, other, 2, still, 1.f), input(1, mesh, 1, a, 1.f)};
  CHECK(t.refresh(back, ranges));
  REQUIRE(ranges.size() == 1);
  CHECK(ranges[0].first == 200);
  CHECK(t.trianglesWalked() == 16);
  SceneEmitterTables plain;
  plain.rebuild(back);
  requireSameTables(t, plain);
}

TEST_CASE("emitter tables: a material's emission changes the weights, not the tables' size", "[rt][emitters]")
{
  const SceneEmitterMesh mesh = strip(4);
  const Model a = placed(0, 0, 0), b = placed(9, 0, 0);
  SceneEmitterTables t;
  t.rebuild(std::vector<SceneEmitterInput>{
      input(0, mesh, 1, a, 1.f), input(1, mesh, 1, b, 3.f)});
  const std::size_t rows = t.emitters.size(), floats = t.cdf.size();
  const std::vector<float> cdf = t.cdf;
  CHECK(t.emitters[2].probability == Approx(0.75));

  // The second one stops emitting: it keeps its row, and is never picked.
  std::vector<SceneEmitterTables::Range> ranges;
  CHECK(t.refresh(
      std::vector<SceneEmitterInput>{input(0, mesh, 1, a, 1.f), input(1, mesh, 1, b, 0.f)},
      ranges));
  CHECK(ranges.empty());
  CHECK(t.emitters.size() == rows);
  CHECK(t.cdf.size() == floats);
  CHECK(sameBytes(t.cdf, cdf));
  CHECK(t.emitters[1].probability == 1.f);
  CHECK(t.emitters[2].probability == 0.f);
  CHECK(picked(t.alias)[1] == 0.);
  CHECK(headerOf(t).count == 2);
  CHECK(headerOf(t).total_weight == Approx(mesh.area));
  CHECK(t.trianglesWalked() == 0);

  // And emits again.
  CHECK(t.refresh(
      std::vector<SceneEmitterInput>{input(0, mesh, 1, a, 1.f), input(1, mesh, 1, b, 1.f)},
      ranges));
  CHECK(t.emitters[2].probability == Approx(0.5));
}

TEST_CASE("emitter tables: a draw no ray can meet has no weight", "[rt][emitters]")
{
  const SceneEmitterMesh mesh = strip(4);
  const Model a = placed(0, 0, 0), b = placed(9, 0, 0);
  auto first = input(0, mesh, 1, a, 1.f);
  auto second = input(1, mesh, 1, b, 5.f);
  SceneEmitterTables t;
  t.rebuild(std::vector<SceneEmitterInput>{first, second});
  CHECK(t.emitters[2].probability > 0.8f);

  // Left out of the acceleration structure.
  second.traceable = false;
  std::vector<SceneEmitterTables::Range> ranges;
  CHECK(t.refresh(std::vector<SceneEmitterInput>{first, second}, ranges));
  CHECK(t.emitters[2].probability == 0.f);
  CHECK(t.emitters[1].probability == 1.f);
  CHECK(picked(t.alias)[1] == 0.);
  CHECK(headerOf(t).total_weight == Approx(mesh.area));

  // A rebuild that knows it already gives the same tables.
  SceneEmitterTables fresh;
  fresh.rebuild(std::vector<SceneEmitterInput>{first, second});
  requireSameTables(t, fresh);

  // Built at last.
  second.traceable = true;
  CHECK(t.refresh(std::vector<SceneEmitterInput>{first, second}, ranges));
  CHECK(t.emitters[2].probability > 0.8f);
  CHECK(ranges.empty());
}

TEST_CASE("emitter tables: an instance group is one row, weighed by its instances", "[rt][emitters]")
{
  const SceneEmitterMesh mesh = strip(1);
  const Model a = placed(0, 0, 0), b = placed(3, 0, 0);
  auto single = input(0, mesh, 1, a, 1.f);
  auto group = input(1, mesh, 1, b, 1.f);
  group.instance_count = 3;
  // Three instances at twice the size: four times the area each.
  group.group_scale = 3.f * 4.f;
  SceneEmitterTables t;
  t.rebuild(std::vector<SceneEmitterInput>{single, group});
  CHECK(t.emitters[2].instance_count == 3);
  // 12 : 1, and the probability of one instance of the three.
  CHECK(headerOf(t).total_weight == Approx(13. * mesh.area));
  CHECK(t.emitters[1].probability == Approx(1. / 13.));
  CHECK(t.emitters[2].probability == Approx(12. / 13. / 3.));
}

TEST_CASE("emitter tables: other draws are not refreshed", "[rt][emitters]")
{
  const SceneEmitterMesh mesh = strip(2);
  const Model a = placed(0, 0, 0);
  SceneEmitterTables t;
  t.rebuild(std::vector<SceneEmitterInput>{input(0, mesh, 1, a, 1.f)});
  const SceneEmitterTables before = t;
  std::vector<SceneEmitterTables::Range> ranges;
  // Another draw, another count: the caller has to rebuild.
  CHECK_FALSE(t.refresh(std::vector<SceneEmitterInput>{input(3, mesh, 1, a, 9.f)}, ranges));
  CHECK_FALSE(t.refresh(
      std::vector<SceneEmitterInput>{input(0, mesh, 1, a, 9.f), input(1, mesh, 1, a, 9.f)},
      ranges));
  requireSameTables(t, before);
}

TEST_CASE("emitter tables: the shape of a transform, whatever way it turns", "[rt][emitters]")
{
  const Model m = placed(1, 2, 3, 2.f, 0.5f, 3.f);
  float shape[6], other[6];
  areaShapeOf(m.m, shape);
  CHECK(shape[0] == Approx(4.));
  CHECK(shape[1] == Approx(0.25));
  CHECK(shape[2] == Approx(9.));
  CHECK(shape[3] == Approx(0.).margin(1e-6));

  areaShapeOf(turned(placed(-7, 0, 1, 2.f, 0.5f, 3.f), 2.2f).m, other);
  CHECK(sameAreaShape(shape, other));
  areaShapeOf(placed(1, 2, 3, 2.f, 0.6f, 3.f).m, other);
  CHECK_FALSE(sameAreaShape(shape, other));
  const float nan[6]{NAN, 1, 1, 0, 0, 0};
  CHECK_FALSE(sameAreaShape(nan, nan));
}
