// The tables emissive geometry is sampled through (Gfx/Graph/SceneEmitters.hpp):
// the alias table over the emitters and the area table over an emitter's
// triangles. No GPU.
#include <Gfx/Graph/SceneEmitters.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numeric>
#include <random>

using namespace score::gfx;
using Catch::Approx;

namespace
{
// What the table picks each row with: row i keeps q[i] of its n-th, and
// gives the rest to its alias.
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
}

TEST_CASE("emitters: the alias table picks each row with its share of the weight", "[rt][emitters]")
{
  const std::vector<std::vector<float>> cases{
      {1.f},
      {1.f, 1.f, 1.f, 1.f},
      {1.f, 3.f},
      {0.5f, 0.f, 4.f, 1.5f, 0.f, 10.f, 0.01f},
      {1e-6f, 1e6f, 1.f},
  };
  for(const auto& weights : cases)
  {
    std::vector<SceneEmitterAliasGPU> table;
    std::vector<float> probabilities;
    buildAliasTable(weights, table, probabilities);
    REQUIRE(table.size() == weights.size());
    REQUIRE(probabilities.size() == weights.size());

    const double total = std::accumulate(weights.begin(), weights.end(), 0.);
    const auto p = picked(table);
    double sum = 0.;
    double sumP = 0.;
    for(std::size_t i = 0; i < weights.size(); i++)
    {
      INFO("row " << i << " of " << weights.size());
      CHECK(table[i].q >= 0.f);
      CHECK(table[i].q <= 1.f);
      CHECK(table[i].alias < weights.size());
      CHECK(p[i] == Approx(weights[i] / total).margin(1e-6));
      CHECK(probabilities[i] == Approx(weights[i] / total).margin(1e-6));
      // A row without weight is never picked.
      if(weights[i] == 0.f)
        CHECK(p[i] == 0.);
      sum += p[i];
      sumP += probabilities[i];
    }
    CHECK(sum == Approx(1.).margin(1e-9));
    CHECK(sumP == Approx(1.).margin(1e-5));
  }
}

TEST_CASE("emitters: the alias table, sampled", "[rt][emitters]")
{
  const std::vector<float> weights{2.f, 0.f, 5.f, 1.f, 12.f};
  std::vector<SceneEmitterAliasGPU> table;
  std::vector<float> probabilities;
  buildAliasTable(weights, table, probabilities);

  // The shader's pick: row floor(u n), kept when the fraction is under q.
  std::mt19937 rng{1234};
  std::uniform_real_distribution<double> uni{0., 1.};
  std::vector<int> hits(weights.size(), 0);
  const int draws = 400000;
  for(int k = 0; k < draws; k++)
  {
    const double x = uni(rng) * double(weights.size());
    std::size_t i = std::min(std::size_t(x), weights.size() - 1);
    if(x - double(i) >= table[i].q)
      i = table[i].alias;
    hits[i]++;
  }
  for(std::size_t i = 0; i < weights.size(); i++)
  {
    INFO("row " << i);
    CHECK(double(hits[i]) / draws == Approx(weights[i] / 20.).margin(0.004));
  }
  CHECK(hits[1] == 0);
}

TEST_CASE("emitters: weights that are not weights", "[rt][emitters]")
{
  std::vector<SceneEmitterAliasGPU> table;
  std::vector<float> probabilities;

  buildAliasTable({}, table, probabilities);
  CHECK(table.empty());
  CHECK(probabilities.empty());

  // Nothing emits: equally likely, so that a pick is still a row.
  const std::vector<float> zeros{0.f, 0.f, 0.f};
  buildAliasTable(zeros, table, probabilities);
  for(std::size_t i = 0; i < 3; i++)
  {
    CHECK(probabilities[i] == Approx(1. / 3.));
    CHECK(table[i].q == Approx(1.f));
  }

  const std::vector<float> odd{-1.f, std::nanf(""), 2.f, INFINITY};
  buildAliasTable(odd, table, probabilities);
  const auto p = picked(table);
  CHECK(p[0] == 0.);
  CHECK(p[1] == 0.);
  CHECK(p[2] == Approx(1.));
  CHECK(p[3] == 0.);
}

TEST_CASE("emitters: a triangle with a vertex that is not a number", "[rt][emitters]")
{
  const float nan = std::nanf("");
  const float positions[]{0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, nan, 0, 0};
  const std::vector<uint32_t> indices{0, 1, 2, 0, 1, 4, 0, 2, 3};
  std::vector<float> cdf;
  // It has no area, and the others keep theirs.
  CHECK(buildTriangleAreaCdf(positions, 12, 5, indices, cdf) == Approx(1.f));
  REQUIRE(cdf.size() == 3);
  CHECK(cdf[0] == Approx(0.5f));
  CHECK(cdf[1] == Approx(0.5f));
  CHECK(cdf[2] == 1.f);
}

TEST_CASE("emitters: the triangle table is the running share of the area", "[rt][emitters]")
{
  // A 4 x 1 strip cut in three: areas 0.5, 0.5, 3 (the last is a quad's
  // worth in one triangle pair's place: 1 x 1 / 2, 1 x 1 / 2, then 3 x 2 / 2).
  const float positions[]{0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 4, 0, 0, 1, 2, 0};
  const std::vector<uint32_t> indices{0, 1, 2, 0, 2, 3, 1, 4, 5};
  std::vector<float> cdf;
  const float area = buildTriangleAreaCdf(positions, 12, 6, indices, cdf);
  REQUIRE(cdf.size() == 3);
  CHECK(area == Approx(4.f));
  CHECK(cdf[0] == Approx(0.125f));
  CHECK(cdf[1] == Approx(0.25f));
  CHECK(cdf[2] == 1.f);

  // Padded positions (the arena's 16 byte slots) give the same.
  std::vector<float> padded;
  for(int v = 0; v < 6; v++)
    padded.insert(padded.end(), {positions[3 * v], positions[3 * v + 1], positions[3 * v + 2], 9.f});
  std::vector<float> cdf16;
  CHECK(buildTriangleAreaCdf(padded.data(), 16, 6, indices, cdf16) == Approx(4.f));
  CHECK(cdf16 == cdf);
}

TEST_CASE("emitters: the triangle table is monotonic and ends at 1", "[rt][emitters]")
{
  std::mt19937 rng{99};
  std::uniform_real_distribution<float> uni{-3.f, 3.f};
  for(int round = 0; round < 20; round++)
  {
    const int vertices = 8 + round * 7;
    std::vector<float> positions(std::size_t(vertices) * 3);
    for(auto& f : positions)
      f = uni(rng);
    std::vector<uint32_t> indices;
    for(int t = 0; t < 5 + round * 13; t++)
      for(int k = 0; k < 3; k++)
        indices.push_back(uint32_t(rng() % uint32_t(vertices)));
    // Some triangles without area, the last one among them.
    indices[3] = indices[4];
    indices[indices.size() - 1] = indices[indices.size() - 2];

    std::vector<float> cdf;
    const float area = buildTriangleAreaCdf(positions.data(), 12, vertices, indices, cdf);
    REQUIRE(cdf.size() == indices.size() / 3);
    CHECK(area > 0.f);
    float previous = 0.f;
    for(const float c : cdf)
    {
      CHECK(c >= previous);
      CHECK(c <= 1.f);
      previous = c;
    }
    CHECK(cdf.back() == 1.f);
    // A triangle without area has no share: its entry is its predecessor's.
    CHECK(cdf[1] == cdf[0]);
  }
}

TEST_CASE("emitters: meshes without area, and bad indices", "[rt][emitters]")
{
  std::vector<float> cdf;
  CHECK(buildTriangleAreaCdf(nullptr, 12, 0, {}, cdf) == 0.f);
  CHECK(cdf.empty());

  // No area at all: every triangle as likely as the next.
  const float line[]{0, 0, 0, 1, 0, 0, 2, 0, 0};
  const std::vector<uint32_t> two{0, 1, 2, 2, 1, 0};
  CHECK(buildTriangleAreaCdf(line, 12, 3, two, cdf) == 0.f);
  REQUIRE(cdf.size() == 2);
  CHECK(cdf[0] == Approx(0.5f));
  CHECK(cdf[1] == 1.f);

  // An index past the vertices: that triangle counts for nothing.
  const float tri[]{0, 0, 0, 2, 0, 0, 0, 2, 0};
  const std::vector<uint32_t> bad{0, 1, 2, 0, 1, 7};
  CHECK(buildTriangleAreaCdf(tri, 12, 3, bad, cdf) == Approx(2.f));
  CHECK(cdf[0] == 1.f);
  CHECK(cdf[1] == 1.f);
}

TEST_CASE("emitters: how much a transform scales areas", "[rt][emitters]")
{
  const float identity[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1};
  CHECK(areaScaleOf(identity) == Approx(1.f));
  const float twice[16]{2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1};
  CHECK(areaScaleOf(twice) == Approx(4.f));
  // A mirror scales areas like its absolute value.
  const float mirror[16]{-3, 0, 0, 0, 0, 3, 0, 0, 0, 0, 3, 0, 0, 0, 0, 1};
  CHECK(areaScaleOf(mirror) == Approx(9.f));
  const float flat[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
  CHECK(areaScaleOf(flat) == 0.f);
}

TEST_CASE("emitters: the triangle table of a mesh under a transform", "[rt][emitters]")
{
  // Two triangles: one in the plane z = 0 (area 0.5), one in the plane
  // x = 0 (area 0.5).
  const float pos[]{0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
  const std::vector<uint32_t> idx{0, 1, 2, 0, 2, 3};
  std::vector<float> vectors, cdf;
  buildTriangleAreaVectors(pos, 12, 4, idx, vectors);
  REQUIRE(vectors.size() == 6);
  CHECK(vectors[2] == Approx(0.5f));
  CHECK(vectors[3] == Approx(0.5f));

  // As it is: half and half.
  const float identity[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1};
  CHECK(buildWorldAreaCdf(vectors, identity, cdf) == Approx(1.f));
  CHECK(cdf[0] == Approx(0.5f));
  CHECK(cdf[1] == 1.f);
  CHECK(scalesUniformly(identity));

  // Flattened along z by 100: the first triangle keeps its area, the second
  // has a hundredth of it.
  const float slab[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0.01f, 0, 0, 0, 0, 1};
  CHECK(buildWorldAreaCdf(vectors, slab, cdf) == Approx(0.505f));
  CHECK(cdf[0] == Approx(0.5f / 0.505f));
  CHECK(cdf[1] == 1.f);
  CHECK(!scalesUniformly(slab));

  // A rotation with a uniform scale changes no share.
  const float turned[16]{0, 2, 0, 0, -2, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1};
  CHECK(scalesUniformly(turned));
  CHECK(buildWorldAreaCdf(vectors, turned, cdf) == Approx(4.f));
  CHECK(cdf[0] == Approx(0.5f));

  // A shear is not a uniform scale.
  const float shear[16]{1, 0, 0, 0, 0.5f, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  CHECK(!scalesUniformly(shear));

  // No triangle, no area.
  CHECK(buildWorldAreaCdf({}, identity, cdf) == 0.f);
  CHECK(cdf.empty());
}
