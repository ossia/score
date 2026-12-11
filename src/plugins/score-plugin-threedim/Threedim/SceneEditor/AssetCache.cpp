#include "AssetCache.hpp"

#include <QFile>
#include <QMatrix4x4>
#include <QQuaternion>
#include <QThreadPool>

#include <wobjectimpl.h>

#include <atomic>
#include <cstring>

W_OBJECT_IMPL(Gfx::SceneEditor::AssetCache)
namespace Gfx::SceneEditor
{
namespace
{
std::atomic<AssetCache::Parser> g_parser{nullptr};

struct Describer
{
  LoadedAsset& out;
  //! One triangle in `step` goes to the wireframe.
  std::size_t step{1};
  std::size_t counter{};

  void extend(QVector3D p)
  {
    if(!out.hasBounds())
    {
      out.boundsMin = out.boundsMax = p;
      return;
    }
    out.boundsMin = {std::min(out.boundsMin.x(), p.x()), std::min(out.boundsMin.y(), p.y()),
                     std::min(out.boundsMin.z(), p.z())};
    out.boundsMax = {std::max(out.boundsMax.x(), p.x()), std::max(out.boundsMax.y(), p.y()),
                     std::max(out.boundsMax.z(), p.z())};
  }

  void primitive(const ossia::mesh_primitive& prim, const QMatrix4x4& m)
  {
    // A box that was never computed is inverted, or all zeros.
    const bool noBounds
        = prim.bounds.empty()
          || (std::memcmp(prim.bounds.min, prim.bounds.max, sizeof(prim.bounds.min)) == 0);
    if(!noBounds)
    {
      for(int i = 0; i < 8; i++)
        extend(m.map(QVector3D{
            (i & 1) ? prim.bounds.max[0] : prim.bounds.min[0],
            (i & 2) ? prim.bounds.max[1] : prim.bounds.min[1],
            (i & 4) ? prim.bounds.max[2] : prim.bounds.min[2]}));
    }

    // The positions, when they are in memory as three floats.
    if(prim.topology != ossia::primitive_topology::triangles)
      return;
    const ossia::vertex_attribute* pos{};
    for(const auto& a : prim.attributes)
      if(a.semantic == ossia::attribute_semantic::position
         && a.format == ossia::vertex_format::float3)
        pos = &a;
    if(!pos || pos->buffer_index >= prim.vertex_buffers.size())
      return;
    const auto& vb = prim.vertex_buffers[pos->buffer_index];
    const auto* vdata = vb ? ossia::get_if<ossia::buffer_data>(&vb->resource) : nullptr;
    if(!vdata || !vdata->data)
      return;
    const std::size_t stride = pos->byte_stride ? pos->byte_stride : 3 * sizeof(float);
    const auto* vbytes = static_cast<const unsigned char*>(vdata->data.get());
    auto point = [&](std::size_t i, QVector3D& p) {
      const std::size_t at = pos->byte_offset + (i + prim.first_vertex) * stride;
      if(at + 3 * sizeof(float) > std::size_t(vdata->byte_size))
        return false;
      float f[3];
      std::memcpy(f, vbytes + at, sizeof(f));
      p = m.map(QVector3D{f[0], f[1], f[2]});
      return true;
    };

    const ossia::buffer_data* idata{};
    std::size_t isize = 0;
    if(prim.index_type == ossia::index_format::uint32)
      isize = 4;
    else if(prim.index_type == ossia::index_format::uint16)
      isize = 2;
    if(isize && prim.index_buffer)
      idata = ossia::get_if<ossia::buffer_data>(&prim.index_buffer->resource);
    if(isize && (!idata || !idata->data))
      return;
    const auto* ibytes = idata ? static_cast<const unsigned char*>(idata->data.get()) : nullptr;
    auto index = [&](std::size_t k, std::size_t& i) {
      if(!ibytes)
      {
        i = k;
        return k < prim.vertex_count;
      }
      const std::size_t at = (k + prim.first_index) * isize;
      if(at + isize > std::size_t(idata->byte_size))
        return false;
      if(isize == 4)
      {
        uint32_t v;
        std::memcpy(&v, ibytes + at, 4);
        i = std::size_t(int64_t(v) + prim.vertex_offset);
      }
      else
      {
        uint16_t v;
        std::memcpy(&v, ibytes + at, 2);
        i = std::size_t(int64_t(v) + prim.vertex_offset);
      }
      return true;
    };

    const std::size_t count = ibytes ? prim.index_count : prim.vertex_count;
    for(std::size_t t = 0; t + 2 < count; t += 3)
    {
      const bool keep = (counter++ % step) == 0;
      if(!keep && !noBounds)
        continue;
      std::size_t i[3];
      QVector3D p[3];
      bool ok = true;
      for(int k = 0; k < 3 && ok; k++)
        ok = index(t + k, i[k]) && point(i[k], p[k]);
      if(!ok)
        continue;
      if(noBounds)
        for(auto& q : p)
          extend(q);
      if(keep)
        out.edges.insert(out.edges.end(), {p[0], p[1], p[1], p[2], p[2], p[0]});
    }
  }

  void node(const ossia::scene_node& n, QMatrix4x4 m, int depth)
  {
    if(!n.children || depth > 256)
      return;
    for(const auto& payload : *n.children)
    {
      if(auto* t = ossia::get_if<ossia::scene_transform>(&payload))
      {
        // A transform applies to what follows it in its node.
        m.translate(t->translation[0], t->translation[1], t->translation[2]);
        m.rotate(QQuaternion{t->rotation[3], t->rotation[0], t->rotation[1], t->rotation[2]});
        m.scale(t->scale[0], t->scale[1], t->scale[2]);
      }
      else if(auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&payload))
      {
        if(*mesh)
          for(const auto& prim : (*mesh)->primitives)
            primitive(prim, m);
      }
      else if(auto* child = ossia::get_if<ossia::scene_node_ptr>(&payload))
      {
        if(*child)
          node(**child, m, depth + 1);
      }
    }
  }
};

std::size_t countTriangles(const ossia::scene_node& n, int depth)
{
  std::size_t res = 0;
  if(!n.children || depth > 256)
    return res;
  for(const auto& payload : *n.children)
  {
    if(auto* mesh = ossia::get_if<ossia::mesh_component_ptr>(&payload))
    {
      if(*mesh)
        for(const auto& prim : (*mesh)->primitives)
          res += (prim.index_count ? prim.index_count : prim.vertex_count) / 3;
    }
    else if(auto* child = ossia::get_if<ossia::scene_node_ptr>(&payload))
    {
      if(*child)
        res += countTriangles(**child, depth + 1);
    }
  }
  return res;
}
}

void AssetCache::setParser(Parser p) noexcept
{
  g_parser = p;
}

std::shared_ptr<const LoadedAsset>
AssetCache::describe(std::shared_ptr<const ossia::scene_state> state)
{
  auto res = std::make_shared<LoadedAsset>();
  res->state = std::move(state);
  if(!res->state || !res->state->roots)
    return res;
  std::size_t triangles = 0;
  for(const auto& r : *res->state->roots)
    if(r)
      triangles += countTriangles(*r, 0);
  // A wireframe the view can draw at every repaint.
  constexpr std::size_t budget = 1500;
  Describer d{*res, std::max<std::size_t>(1, triangles / budget)};
  for(const auto& r : *res->state->roots)
    if(r)
      d.node(*r, {}, 0);
  return res;
}

std::shared_ptr<const LoadedAsset> AssetCache::load(const QString& path)
{
  // Nothing thrown leaves this function: it runs on a thread of the pool,
  // where an exception ends the application. A file can declare, or be,
  // more than memory holds: when it is read, parsed, or described.
  try
  {
    std::shared_ptr<const ossia::scene_state> state;
    const Parser parse = g_parser.load();
    QFile f{path};
    if(parse && f.open(QIODevice::ReadOnly))
    {
      const QByteArray bytes = f.readAll();
      const QByteArray name = path.toUtf8();
      state = parse(
          std::string_view{bytes.constData(), std::size_t(bytes.size())},
          std::string_view{name.constData(), std::size_t(name.size())});
    }
    return describe(std::move(state));
  }
  catch(...)
  {
    return describe({});
  }
}

AssetCache::AssetCache() = default;

AssetCache& AssetCache::instance()
{
  static AssetCache c;
  return c;
}

std::shared_ptr<const LoadedAsset> AssetCache::get(const QString& path)
{
  if(path.isEmpty())
    return {};
  if(auto it = m_assets.find(path); it != m_assets.end())
    return it->second;

  m_assets[path] = nullptr;
  QThreadPool::globalInstance()->start([this, path] {
    auto res = load(path);
    QMetaObject::invokeMethod(this, [this, path, res = std::move(res)] {
      // Unless it was asked again meanwhile through reload().
      auto it = m_assets.find(path);
      if(it != m_assets.end() && !it->second)
      {
        it->second = res;
        changed(path);
      }
    }, Qt::QueuedConnection);
  });
  return {};
}

void AssetCache::reload(const QString& path)
{
  // A load in flight keeps its entry: it will answer.
  auto it = m_assets.find(path);
  if(it != m_assets.end() && it->second)
  {
    m_assets.erase(it);
    get(path);
  }
}
}
