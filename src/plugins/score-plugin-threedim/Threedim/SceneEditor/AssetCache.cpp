#include "AssetCache.hpp"

#include <QFile>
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
  auto view = extractViewGeometry(*res->state);
  res->boundsMin = view->boundsMin;
  res->boundsMax = view->boundsMax;
  // A wireframe that can be drawn line by line at every repaint: one
  // triangle in so many.
  constexpr std::size_t budget = 1500;
  const std::size_t triangles = view->triangles();
  const std::size_t step = std::max<std::size_t>(1, triangles / budget);
  for(std::size_t t = 0; t < triangles; t += step)
  {
    QVector3D p[3];
    for(int k = 0; k < 3; k++)
    {
      const auto& v = view->vertices[view->indices[3 * t + k]].position;
      p[k] = {v[0], v[1], v[2]};
    }
    res->edges.insert(res->edges.end(), {p[0], p[1], p[1], p[2], p[2], p[0]});
  }
  res->view = std::move(view);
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
