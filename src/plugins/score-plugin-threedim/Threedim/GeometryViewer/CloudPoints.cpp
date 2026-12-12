#include "CloudPoints.hpp"

#include <score/tools/ThreadPool.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/math/safe_math.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <random>
#include <type_traits>

namespace Gfx::GeometryViewer
{
namespace
{
uint8_t toByte(float v)
{
  return uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255.f));
}

//! Null as well when `cancelled`, asked now and then, says that nobody wants
//! the points any more.
template <typename Cancelled>
std::shared_ptr<const CloudPoints>
convert(const ossia::primitive_cloud_component& c, const Cancelled& cancelled)
{
  using C = ossia::primitive_cloud_component::column;
  const auto* raw
      = c.raw_data ? ossia::get_if<ossia::buffer_data>(&c.raw_data->resource) : nullptr;
  if(!raw || !raw->data || c.row_stride == 0)
    return {};
  const auto* bytes = static_cast<const unsigned char*>(raw->data.get());
  const std::size_t stride = c.row_stride;
  const std::size_t rows
      = std::min<std::size_t>(c.primitive_count, std::size_t(raw->byte_size) / stride);
  auto find = [&](std::initializer_list<const char*> names) -> const C* {
    for(const char* name : names)
      for(const auto& col : c.columns)
        if(col.name == name && col.byte_offset + C::byte_size(col.type) <= stride)
          return &col;
    return nullptr;
  };
  auto value = [&](const C* col, std::size_t row) -> float {
    const unsigned char* at = bytes + row * stride + col->byte_offset;
    switch(col->type)
    {
      case C::f32: { float v; std::memcpy(&v, at, 4); return v; }
      case C::f64: { double v; std::memcpy(&v, at, 8); return float(v); }
      case C::u8: return float(*at);
      case C::i8: return float(int8_t(*at));
      case C::u16: { uint16_t v; std::memcpy(&v, at, 2); return float(v); }
      case C::i16: { int16_t v; std::memcpy(&v, at, 2); return float(v); }
      case C::u32: { uint32_t v; std::memcpy(&v, at, 4); return float(v); }
      case C::i32: { int32_t v; std::memcpy(&v, at, 4); return float(v); }
      default: return 0.f;
    }
  };
  const C* x = find({"x"});
  const C* y = find({"y"});
  const C* z = find({"z"});
  if(!x || !y || !z || rows == 0)
    return {};
  // Colours: the constant term of a splat's harmonics, or plain colours.
  const C* dc[3] = {find({"f_dc_0"}), find({"f_dc_1"}), find({"f_dc_2"})};
  const C* rgb[3] = {find({"red", "r", "diffuse_red"}), find({"green", "g", "diffuse_green"}),
                     find({"blue", "b", "diffuse_blue"})};
  const bool hasDc = dc[0] && dc[1] && dc[2];
  const bool hasRgb = rgb[0] && rgb[1] && rgb[2];
  const C* opacity = find({"opacity"});
  const C* alpha = find({"alpha"});
  const C* logScale[3] = {find({"scale_0"}), find({"scale_1"}), find({"scale_2"})};
  const C* linScale[3]
      = {find({"scale_linear_0"}), find({"scale_linear_1"}), find({"scale_linear_2"})};
  const bool hasLog = logScale[0] && logScale[1] && logScale[2];
  const bool hasLin = linScale[0] && linScale[1] && linScale[2];
  const bool splats = hasLog || hasLin;

  auto res = std::make_shared<CloudPoints>();
  res->source_count = rows;
  res->splats = splats;
  auto points = std::make_shared<std::vector<CloudPoint>>();
  const std::size_t step
      = std::max<std::size_t>(1, (rows + max_cloud_points - 1) / max_cloud_points);
  points->reserve(rows / step + 1);
  constexpr std::size_t rows_between_checks = 1 << 16;
  std::size_t next_check = 0;
  for(std::size_t row = 0; row < rows; row += step)
  {
    if(row >= next_check)
    {
      if(cancelled())
        return {};
      next_check = row + rows_between_checks;
    }
    CloudPoint pt;
    pt.position[0] = value(x, row);
    pt.position[1] = value(y, row);
    pt.position[2] = value(z, row);
    if(!ossia::safe_isfinite(pt.position[0]) || !ossia::safe_isfinite(pt.position[1])
       || !ossia::safe_isfinite(pt.position[2]))
      continue;
    float a = 1.f;
    if(opacity)
      a = 1.f / (1.f + std::exp(-value(opacity, row)));
    else if(alpha)
      a = alpha->type == C::u8 ? value(alpha, row) / 255.f : value(alpha, row);
    // A splat that is nearly transparent is haze, not a surface.
    if(splats && a < 0.15f)
      continue;
    float colour[3] = {0.8f, 0.8f, 0.8f};
    if(hasDc)
      for(int k = 0; k < 3; k++)
        colour[k] = 0.5f + 0.28209479f * value(dc[k], row);
    else if(hasRgb)
      for(int k = 0; k < 3; k++)
      {
        const float v = value(rgb[k], row);
        colour[k] = rgb[k]->type == C::u8 ? v / 255.f : rgb[k]->type == C::u16 ? v / 65535.f : v;
      }
    for(int k = 0; k < 3; k++)
      pt.rgba[k] = toByte(colour[k]);
    pt.rgba[3] = toByte(a);
    pt.width = 0.f;
    if(splats)
    {
      // A disc of the splat's two larger axes: one standard deviation each
      // way. The splats overlap far beyond that; drawn opaque, more of them
      // would hide one another.
      float s[3];
      for(int k = 0; k < 3; k++)
        s[k] = hasLog ? std::exp(std::clamp(value(logScale[k], row), -30.f, 30.f))
                      : std::abs(value(linScale[k], row));
      std::sort(s, s + 3);
      pt.width = 2.f * std::sqrt(s[1] * s[2]);
      if(!ossia::safe_isfinite(pt.width))
        pt.width = 0.f;
    }
    points->push_back(pt);
  }
  if(points->empty() || cancelled())
    return {};

  // Any first part of the points is an even thinning of all of them.
  std::mt19937 rng{20240229u};
  std::shuffle(points->begin(), points->end(), rng);

  // Where the bulk is, from a sample (the order is random already).
  const std::size_t sample = std::min<std::size_t>(points->size(), 200'000);
  std::vector<float> axis(sample);
  for(int k = 0; k < 3; k++)
  {
    for(std::size_t i = 0; i < sample; i++)
      axis[i] = (*points)[i].position[k];
    const std::size_t cut = sample >= 1000 ? sample / 100 : 0;
    std::nth_element(axis.begin(), axis.begin() + cut, axis.end());
    res->bounds.min[k] = axis[cut];
    std::nth_element(axis.begin(), axis.end() - 1 - cut, axis.end());
    res->bounds.max[k] = axis[sample - 1 - cut];
  }
  // A disc larger than a hundred-and-fiftieth of the scene hides the scene.
  float diagonal = 0.f;
  for(int k = 0; k < 3; k++)
    diagonal += (res->bounds.max[k] - res->bounds.min[k]) * (res->bounds.max[k] - res->bounds.min[k]);
  const float cap = 0.0066f * std::sqrt(diagonal);
  if(cap > 0.f)
    for(auto& p : *points)
      p.width = std::min(p.width, cap);

  // The same points as a primitive the renderers know how to draw.
  auto prim = std::make_shared<ossia::mesh_primitive>();
  auto buffer = std::make_shared<ossia::buffer_resource>();
  ossia::buffer_data data;
  data.data = std::shared_ptr<const void>(points, points->data());
  data.byte_size = int64_t(points->size() * sizeof(CloudPoint));
  data.usage_hint = ossia::buffer_data::usage::vertex_buffer;
  buffer->resource = std::move(data);
  buffer->dirty_index = 1;
  prim->vertex_buffers.push_back(std::move(buffer));
  using S = ossia::attribute_semantic;
  using F = ossia::vertex_format;
  auto attribute = [&](S semantic, F format, uint32_t offset) {
    ossia::vertex_attribute a;
    a.semantic = semantic;
    a.format = format;
    a.buffer_index = 0;
    a.byte_offset = offset;
    a.byte_stride = sizeof(CloudPoint);
    prim->attributes.push_back(a);
  };
  attribute(S::position, F::float3, 0);
  attribute(S::color0, F::unorm8x4, 12);
  if(splats)
    attribute(S::width, F::float1, 16);
  prim->topology = ossia::primitive_topology::points;
  prim->vertex_count = uint32_t(points->size());
  prim->bounds = res->bounds;
  prim->stable_id = ossia::mint_stable_id();
  res->primitive = std::move(prim);
  res->points = std::move(points);
  return res;
}

//! The rows of a cloud, when they are in memory
const ossia::buffer_data* rowsOf(const ossia::primitive_cloud_component& cloud) noexcept
{
  const auto* raw
      = cloud.raw_data ? ossia::get_if<ossia::buffer_data>(&cloud.raw_data->resource) : nullptr;
  return raw && raw->data ? raw : nullptr;
}

struct Key
{
  uint64_t data;
  int64_t size;
  int64_t dirty;
  uint64_t columns;
  uint64_t count;
  bool operator==(const Key&) const noexcept = default;
};

struct KeyHash
{
  std::size_t operator()(const Key& k) const noexcept
  {
    static_assert(std::has_unique_object_representations_v<Key>);
    return ossia::hash_bytes(&k, sizeof(k));
  }
};

/**
 * What is made, or being made, of the clouds of the application. Holds none
 * of it. The lock only covers a look up or an insertion, never a conversion.
 */
class Cache
{
public:
  struct Entry
  {
    //! Tells the rows from those of another cloud allocated at the address
    //! the first one had
    std::weak_ptr<const void> source;
    std::weak_ptr<const CloudPoints> points;
    std::weak_ptr<CloudRequest> request;
  };

  std::mutex mutex;

  //! With the lock held. Null when nothing is known of these rows.
  Entry* find(const Key& key, const std::shared_ptr<const void>& source)
  {
    auto it = m_entries.find(key);
    if(it == m_entries.end() || it->second.source.owner_before(source)
       || source.owner_before(it->second.source))
      return nullptr;
    return &it->second;
  }

  //! With the lock held. The entry of these rows, a new one if need be.
  Entry& get(const Key& key, const std::shared_ptr<const void>& source)
  {
    if(auto* known = find(key, source))
      return *known;
    for(auto it = m_entries.begin(); it != m_entries.end();)
    {
      const Entry& e = it->second;
      it = e.points.expired() && e.request.expired() ? m_entries.erase(it) : std::next(it);
    }
    return m_entries[key] = Entry{.source = source, .points = {}, .request = {}};
  }

private:
  ossia::hash_map<Key, Entry, KeyHash> m_entries;
};

Cache& cache()
{
  static Cache c;
  return c;
}

Key keyOf(
    const ossia::primitive_cloud_component& cloud, const ossia::buffer_data& rows) noexcept
{
  return Key{
      reinterpret_cast<uintptr_t>(rows.data.get()), rows.byte_size, cloud.raw_data->dirty_index, cloud.columns_hash,
      cloud.primitive_count};
}

template <typename Cancelled>
std::shared_ptr<const CloudPoints>
cachedPoints(const ossia::primitive_cloud_component& cloud, const Cancelled& cancelled)
{
  const auto* rows = rowsOf(cloud);
  if(!rows)
    return {};
  const Key key = keyOf(cloud, *rows);
  auto& c = cache();
  {
    std::lock_guard lock{c.mutex};
    if(auto* e = c.find(key, rows->data))
      if(auto alive = e->points.lock())
        return alive;
  }
  // Two threads asking at once for the same cloud both convert it, and the
  // first to finish wins.
  auto made = convert(cloud, cancelled);
  if(!made)
    return {};
  std::lock_guard lock{c.mutex};
  auto& entry = c.get(key, rows->data);
  if(auto alive = entry.points.lock())
    return alive;
  entry.points = made;
  return made;
}
}

std::shared_ptr<const CloudPoints>
cloudPoints(const ossia::primitive_cloud_component& cloud)
{
  return cachedPoints(cloud, [] { return false; });
}

std::shared_ptr<const CloudRequest>
requestCloudPoints(const ossia::primitive_cloud_component_ptr& cloud, bool start)
{
  const auto* rows = cloud ? rowsOf(*cloud) : nullptr;
  if(!rows)
    return {};
  const Key key = keyOf(*cloud, *rows);
  auto& c = cache();
  std::shared_ptr<CloudRequest> request;
  {
    std::lock_guard lock{c.mutex};
    if(auto* e = c.find(key, rows->data))
    {
      if(auto same = e->request.lock())
        return same;
      if(auto made = e->points.lock())
      {
        request = std::make_shared<CloudRequest>();
        request->points = std::move(made);
        request->done.store(true, std::memory_order_release);
        e->request = request;
        return request;
      }
    }
    if(!start)
      return {};
    request = std::make_shared<CloudRequest>();
    c.get(key, rows->data).request = request;
  }

  score::TaskPool::instance().post(
      [cloud = cloud, waiting = std::weak_ptr<CloudRequest>{request}]() mutable {
    // The pool keeps the task until it has another one to run: the cloud must
    // not stay with it
    const auto source = std::move(cloud);
    std::shared_ptr<const CloudPoints> points;
    try
    {
      if(!waiting.expired())
        points = cachedPoints(*source, [&] { return waiting.expired(); });
    }
    catch(...)
    {
      // More points than memory holds: nothing to draw
    }
    if(auto r = waiting.lock())
    {
      r->points = std::move(points);
      r->done.store(true, std::memory_order_release);
    }
  });
  return request;
}
}
