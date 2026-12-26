#include <Gfx/Graph/SceneEmitters.hpp>

#include <ossia/math/safe_math.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>

namespace score::gfx
{
void buildAliasTable(
    std::span<const float> weights, std::vector<SceneEmitterAliasGPU>& table,
    std::vector<float>& probabilities)
{
  std::vector<double> scaled;
  std::vector<uint32_t> under, over;
  buildAliasTable(weights, table, probabilities, scaled, under, over);
}

void buildAliasTable(
    std::span<const float> weights, std::vector<SceneEmitterAliasGPU>& table,
    std::vector<float>& probabilities, std::vector<double>& scaled,
    std::vector<uint32_t>& under, std::vector<uint32_t>& over)
{
  const std::size_t n = weights.size();
  table.assign(n, SceneEmitterAliasGPU{});
  probabilities.assign(n, 0.f);
  if(n == 0)
    return;

  double total = 0.;
  for(const float w : weights)
    if(ossia::safe_isfinite(w) && w > 0.f)
      total += w;
  for(std::size_t i = 0; i < n; i++)
  {
    const float w = weights[i];
    probabilities[i] = total > 0.
                           ? float(
                                 (ossia::safe_isfinite(w) && w > 0.f ? double(w) : 0.)
                                 / total)
                           : float(1. / double(n));
    table[i].alias = uint32_t(i);
  }

  // Each row holds one n-th of the probability: the rows that have less than
  // that are topped up by one that has more.
  scaled.assign(n, 0.);
  under.clear();
  over.clear();
  for(std::size_t i = 0; i < n; i++)
  {
    scaled[i] = double(probabilities[i]) * double(n);
    (scaled[i] < 1. ? under : over).push_back(uint32_t(i));
  }
  while(!under.empty() && !over.empty())
  {
    const uint32_t s = under.back();
    const uint32_t l = over.back();
    under.pop_back();
    table[s].q = float(scaled[s]);
    table[s].alias = l;
    scaled[l] -= 1. - scaled[s];
    if(scaled[l] < 1.)
    {
      over.pop_back();
      under.push_back(l);
    }
  }
  // What is left holds exactly its share, up to rounding.
  for(const uint32_t i : under)
    table[i].q = 1.f;
  for(const uint32_t i : over)
    table[i].q = 1.f;
}

float buildTriangleAreaCdf(
    const void* positions, std::size_t positionStride, std::size_t vertexCount,
    std::span<const uint32_t> indices, std::vector<float>& cdf)
{
  const std::size_t triangles = indices.size() / 3;
  cdf.assign(triangles, 0.f);
  if(triangles == 0)
    return 0.f;

  const auto* base = static_cast<const unsigned char*>(positions);
  const auto vertex = [&](uint32_t i, double out[3]) {
    float f[3];
    std::memcpy(f, base + std::size_t(i) * positionStride, sizeof(f));
    out[0] = f[0];
    out[1] = f[1];
    out[2] = f[2];
  };
  std::vector<double> running(triangles);
  double total = 0.;
  for(std::size_t t = 0; t < triangles; t++)
  {
    const uint32_t i0 = indices[3 * t], i1 = indices[3 * t + 1], i2 = indices[3 * t + 2];
    double area = 0.;
    if(positions && i0 < vertexCount && i1 < vertexCount && i2 < vertexCount)
    {
      double a[3], b[3], c[3];
      vertex(i0, a);
      vertex(i1, b);
      vertex(i2, c);
      const double e1[3]{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
      const double e2[3]{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
      const double x = e1[1] * e2[2] - e1[2] * e2[1];
      const double y = e1[2] * e2[0] - e1[0] * e2[2];
      const double z = e1[0] * e2[1] - e1[1] * e2[0];
      area = 0.5 * std::sqrt(x * x + y * y + z * z);
      if(!ossia::safe_isfinite(area))
        area = 0.;
    }
    total += area;
    running[t] = total;
  }
  if(total <= 0.)
  {
    for(std::size_t t = 0; t < triangles; t++)
      cdf[t] = float(double(t + 1) / double(triangles));
    return 0.f;
  }
  for(std::size_t t = 0; t < triangles; t++)
    cdf[t] = float(running[t] / total);
  // Whatever the rounding: a search for u < 1 ends on a triangle.
  for(std::size_t t = triangles; t-- > 0;)
  {
    if(running[t] < total)
      break;
    cdf[t] = 1.f;
  }
  return float(total);
}

void buildTriangleAreaVectors(
    const void* positions, std::size_t positionStride, std::size_t vertexCount,
    std::span<const uint32_t> indices, std::vector<float>& vectors)
{
  const std::size_t triangles = indices.size() / 3;
  vectors.assign(triangles * 3, 0.f);
  if(!positions)
    return;
  const auto* base = static_cast<const unsigned char*>(positions);
  const auto vertex = [&](uint32_t i, double out[3]) {
    float f[3];
    std::memcpy(f, base + std::size_t(i) * positionStride, sizeof(f));
    out[0] = f[0];
    out[1] = f[1];
    out[2] = f[2];
  };
  for(std::size_t t = 0; t < triangles; t++)
  {
    const uint32_t i0 = indices[3 * t], i1 = indices[3 * t + 1], i2 = indices[3 * t + 2];
    if(i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
      continue;
    double a[3], b[3], c[3];
    vertex(i0, a);
    vertex(i1, b);
    vertex(i2, c);
    const double e1[3]{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const double e2[3]{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    const double v[3]{
        0.5 * (e1[1] * e2[2] - e1[2] * e2[1]), 0.5 * (e1[2] * e2[0] - e1[0] * e2[2]),
        0.5 * (e1[0] * e2[1] - e1[1] * e2[0])};
    if(ossia::safe_isfinite(v[0]) && ossia::safe_isfinite(v[1])
       && ossia::safe_isfinite(v[2]))
      for(int k = 0; k < 3; k++)
        vectors[3 * t + k] = float(v[k]);
  }
}

float buildWorldAreaCdf(
    std::span<const float> vectors, const float m[16], std::vector<float>& cdf)
{
  const std::size_t triangles = vectors.size() / 3;
  cdf.assign(triangles, 0.f);
  if(triangles == 0)
    return 0.f;
  // (L a) x (L b) = cof(L) (a x b): the columns of the cofactor matrix are
  // the cross products of the columns of L, two by two.
  const double c0[3]{m[0], m[1], m[2]}, c1[3]{m[4], m[5], m[6]}, c2[3]{m[8], m[9], m[10]};
  const auto cross = [](const double a[3], const double b[3], double out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
  };
  double k0[3], k1[3], k2[3];
  cross(c1, c2, k0);
  cross(c2, c0, k1);
  cross(c0, c1, k2);
  std::vector<double> running(triangles);
  double total = 0.;
  for(std::size_t t = 0; t < triangles; t++)
  {
    const double x = vectors[3 * t], y = vectors[3 * t + 1], z = vectors[3 * t + 2];
    const double w[3]{
        k0[0] * x + k1[0] * y + k2[0] * z, k0[1] * x + k1[1] * y + k2[1] * z,
        k0[2] * x + k1[2] * y + k2[2] * z};
    const double area = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
    if(ossia::safe_isfinite(area))
      total += area;
    running[t] = total;
  }
  if(!(total > 0.))
  {
    for(std::size_t t = 0; t < triangles; t++)
      cdf[t] = float(double(t + 1) / double(triangles));
    return 0.f;
  }
  for(std::size_t t = 0; t < triangles; t++)
    cdf[t] = float(running[t] / total);
  // The last triangle that has an area ends the table, exactly.
  for(std::size_t t = triangles; t-- > 0;)
  {
    const bool last = t == 0 ? running[0] > 0. : running[t] > running[t - 1];
    cdf[t] = 1.f;
    if(last)
      break;
  }
  return float(total);
}

bool scalesUniformly(const float m[16]) noexcept
{
  const double c[3][3]{{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}};
  const auto dot = [&](int a, int b) {
    return c[a][0] * c[b][0] + c[a][1] * c[b][1] + c[a][2] * c[b][2];
  };
  const double l0 = dot(0, 0), l1 = dot(1, 1), l2 = dot(2, 2);
  const double hi = std::max({l0, l1, l2}), lo = std::min({l0, l1, l2});
  if(!(lo > 0.) || !ossia::safe_isfinite(hi))
    return true; // degenerate: nothing better to say than the mesh's own shares
  // Squared lengths within 2 %, columns at right angles within 1 %.
  if(hi > lo * 1.02)
    return false;
  const double limit = 0.01 * hi;
  return std::abs(dot(0, 1)) < limit && std::abs(dot(0, 2)) < limit
         && std::abs(dot(1, 2)) < limit;
}

float areaScaleOf(const float m[16]) noexcept
{
  const double det = double(m[0]) * (double(m[5]) * m[10] - double(m[6]) * m[9])
                     - double(m[4]) * (double(m[1]) * m[10] - double(m[2]) * m[9])
                     + double(m[8]) * (double(m[1]) * m[6] - double(m[2]) * m[5]);
  if(!ossia::safe_isfinite(det))
    return 0.f;
  return float(std::pow(std::abs(det), 2. / 3.));
}

void areaShapeOf(const float m[16], float shape[6]) noexcept
{
  const double c[3][3]{{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}};
  const auto dot = [&](int a, int b) {
    return c[a][0] * c[b][0] + c[a][1] * c[b][1] + c[a][2] * c[b][2];
  };
  shape[0] = float(dot(0, 0));
  shape[1] = float(dot(1, 1));
  shape[2] = float(dot(2, 2));
  shape[3] = float(dot(0, 1));
  shape[4] = float(dot(0, 2));
  shape[5] = float(dot(1, 2));
}

bool sameAreaShape(const float a[6], const float b[6]) noexcept
{
  float scale = 0.f;
  for(int k = 0; k < 3; k++)
    scale = std::max({scale, std::abs(a[k]), std::abs(b[k])});
  if(!ossia::safe_isfinite(scale))
    return false;
  const float limit = 1e-5f * scale;
  for(int k = 0; k < 6; k++)
    if(!(std::abs(a[k] - b[k]) <= limit))
      return false;
  return true;
}

namespace
{
void linearOf(const float* model, float linear[9]) noexcept
{
  const float l[9]{model[0], model[1], model[2], model[4], model[5],
                   model[6], model[8], model[9], model[10]};
  std::memcpy(linear, l, sizeof(l));
}
}

float SceneEmitterTables::weightOf(const Row& row, const SceneEmitterInput& in) const noexcept
{
  if(!in.traceable)
    return 0.f;
  const float area = in.mesh ? in.mesh->area : 1.f;
  return (row.world ? row.world_area : area * areaScaleOf(in.model)) * in.luminance
         * in.group_scale;
}

void SceneEmitterTables::clear()
{
  emitters.clear();
  alias.clear();
  cdf.clear();
  m_rows.clear();
  m_weights.clear();
  m_probabilities.clear();
}

void SceneEmitterTables::rebuild(std::span<const SceneEmitterInput> inputs)
{
  emitters.assign(1, SceneEmitterGPU{}); // the header's place
  cdf.clear();
  m_rows.clear();
  m_weights.clear();
  m_rows.reserve(inputs.size());
  m_weights.reserve(inputs.size());

  // Where the table of a mesh that several draws share starts: few of them,
  // looked for in the rows already made.
  const auto sharedOffset = [&](uint64_t mesh_id, std::size_t upTo) -> uint32_t {
    for(std::size_t k = 0; k < upTo; k++)
      if(!m_rows[k].own_table && inputs[k].mesh_id == mesh_id
         && emitters[k + 1].cdf_offset != 0xFFFFFFFFu)
        return emitters[k + 1].cdf_offset;
    return 0xFFFFFFFFu;
  };

  for(std::size_t i = 0; i < inputs.size(); i++)
  {
    const SceneEmitterInput& in = inputs[i];
    SceneEmitterGPU e;
    e.draw = in.draw;
    e.tri_count = in.tri_count;
    e.instance_count = in.instance_count;
    Row row;
    row.draw = in.draw;
    row.tri_count = in.tri_count;
    linearOf(in.model, row.linear);
    areaShapeOf(in.model, row.shape);
    row.luminance = in.luminance;
    row.group_scale = in.group_scale;
    row.traceable = in.traceable;
    if(const SceneEmitterMesh* m = in.mesh)
    {
      if(m->area_vectors.size() == std::size_t(in.tri_count) * 3
         && m->cdf.size() == in.tri_count)
      {
        // Its own table (not the mesh's, shared: the tables then keep their
        // size when a transform starts or stops scaling unevenly, which
        // happens between two rebuilds). For a transform that does not scale
        // every direction alike, the shares in world space.
        e.cdf_offset = uint32_t(cdf.size());
        row.own_table = true;
        if(!scalesUniformly(in.model))
        {
          const float area = buildWorldAreaCdf(m->area_vectors, in.model, m_scratchCdf);
          m_trianglesWalked += in.tri_count;
          if(area > 0.f)
          {
            cdf.insert(cdf.end(), m_scratchCdf.begin(), m_scratchCdf.end());
            row.world_area = area;
            row.world = true;
          }
        }
        if(!row.world)
          cdf.insert(cdf.end(), m->cdf.begin(), m->cdf.end());
      }
      else if(m->cdf.size() == in.tri_count)
      {
        const uint32_t known = sharedOffset(in.mesh_id, i);
        if(known != 0xFFFFFFFFu)
        {
          e.cdf_offset = known;
        }
        else
        {
          e.cdf_offset = uint32_t(cdf.size());
          cdf.insert(cdf.end(), m->cdf.begin(), m->cdf.end());
        }
      }
    }
    emitters.push_back(e);
    m_weights.push_back(weightOf(row, in));
    m_rows.push_back(row);
  }
  finish();
  // Something to bind when nothing emits.
  if(cdf.empty())
    cdf.push_back(1.f);
}

void SceneEmitterTables::finish()
{
  buildAliasTable(
      m_weights, alias, m_probabilities, m_aliasScaled, m_aliasSmall, m_aliasLarge);
  m_aliasBuilds++;
  SceneEmitterHeaderGPU header;
  header.count = uint32_t(m_weights.size());
  // The floats of the triangle tables; the float that stands for none is
  // not one of them.
  uint32_t floats = 0;
  for(std::size_t i = 0; i < m_rows.size(); i++)
    if(emitters[i + 1].cdf_offset != 0xFFFFFFFFu)
      floats = std::max(floats, emitters[i + 1].cdf_offset + m_rows[i].tri_count);
  header.cdf_count = floats;
  for(std::size_t i = 0; i < m_weights.size(); i++)
  {
    emitters[i + 1].probability
        = m_probabilities[i] / float(std::max(emitters[i + 1].instance_count, 1u));
    header.total_weight += ossia::safe_isfinite(m_weights[i]) ? m_weights[i] : 0.f;
  }
  std::memcpy(&emitters[0], &header, sizeof(header));
  if(alias.empty())
    alias.emplace_back();
}

bool SceneEmitterTables::refresh(
    std::span<const SceneEmitterInput> inputs, std::vector<Range>& cdfChanged)
{
  if(inputs.size() != m_rows.size() || emitters.size() != m_rows.size() + 1)
    return false;
  for(std::size_t i = 0; i < inputs.size(); i++)
    if(inputs[i].draw != m_rows[i].draw || inputs[i].tri_count != m_rows[i].tri_count)
      return false;

  bool weightsChanged = false;
  for(std::size_t i = 0; i < inputs.size(); i++)
  {
    const SceneEmitterInput& in = inputs[i];
    Row& row = m_rows[i];
    float linear[9];
    linearOf(in.model, linear);
    if(std::memcmp(linear, row.linear, sizeof(linear)) == 0 && in.luminance == row.luminance
       && in.group_scale == row.group_scale && in.traceable == row.traceable)
      continue;

    const bool reshaped = std::memcmp(linear, row.linear, sizeof(linear)) != 0;
    std::memcpy(row.linear, linear, sizeof(linear));
    row.luminance = in.luminance;
    row.group_scale = in.group_scale;
    row.traceable = in.traceable;

    const SceneEmitterMesh* m = in.mesh;
    const uint32_t offset = emitters[i + 1].cdf_offset;
    if(reshaped && row.own_table && m && offset != 0xFFFFFFFFu
       && std::size_t(offset) + row.tri_count <= cdf.size()
       && m->cdf.size() == row.tri_count
       && m->area_vectors.size() == std::size_t(row.tri_count) * 3)
    {
      float shape[6];
      areaShapeOf(in.model, shape);
      bool world = false;
      if(!scalesUniformly(in.model))
      {
        // Turned or moved, with the same stretch: the triangles keep their
        // areas, and the block what it holds.
        if(row.world && sameAreaShape(shape, row.shape))
        {
          world = true;
        }
        else
        {
          const float area = buildWorldAreaCdf(m->area_vectors, in.model, m_scratchCdf);
          m_trianglesWalked += row.tri_count;
          if(area > 0.f)
          {
            std::copy(m_scratchCdf.begin(), m_scratchCdf.end(), cdf.begin() + offset);
            cdfChanged.push_back({offset, row.tri_count});
            row.world_area = area;
            std::memcpy(row.shape, shape, sizeof(shape));
            world = true;
          }
        }
      }
      if(!world && row.world)
      {
        std::copy(m->cdf.begin(), m->cdf.end(), cdf.begin() + offset);
        cdfChanged.push_back({offset, row.tri_count});
      }
      row.world = world;
    }

    const float weight = weightOf(row, in);
    if(std::memcmp(&weight, &m_weights[i], sizeof(float)) != 0)
    {
      m_weights[i] = weight;
      weightsChanged = true;
    }
  }
  if(weightsChanged)
    finish();
  return weightsChanged;
}

}
