#include "AssetCache.hpp"

#include <score/document/DocumentContext.hpp>
#include <score/tools/FilePath.hpp>

#include <core/document/Document.hpp>

#include <QFile>
#include <QFileInfo>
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

FileStamp FileStamp::of(const QString& path)
{
  const QFileInfo f{path};
  return f.exists() ? FileStamp{f.size(), f.lastModified()} : FileStamp{};
}

std::shared_ptr<const LoadedAsset>
AssetCache::describe(std::shared_ptr<const ossia::scene_state> state, FileStamp stamp)
{
  auto res = std::make_shared<LoadedAsset>();
  res->stamp = std::move(stamp);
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
  // As it is before it is read: written meanwhile, it is another one.
  const FileStamp stamp = FileStamp::of(path);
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
    return describe(std::move(state), stamp);
  }
  catch(...)
  {
    return describe({}, stamp);
  }
}

QString AssetPaths::operator()(const QString& stored)
{
  if(const QString& document = m_context.document.metadata().fileName();
     document != m_document)
  {
    m_document = document;
    m_files.clear();
  }
  auto [it, isNew] = m_files.try_emplace(stored);
  if(isNew)
    it->second = score::locateFilePath(stored, m_context);
  return it->second;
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
  {
    if(it->second.loading)
      return {};
    if(auto asset = it->second.asset.lock())
      return asset;
  }

  m_assets[path] = {.asset = {}, .loading = true};
  QThreadPool::globalInstance()->start([this, path] {
    auto res = load(path);
    QMetaObject::invokeMethod(this, [this, path, res = std::move(res)] {
      m_assets[path] = {.asset = res, .loading = false};
      changed(path);
      // The entries of the files nobody has any more.
      std::erase_if(m_assets, [](const auto& kv) {
        return !kv.second.loading && kv.second.asset.expired();
      });
    }, Qt::QueuedConnection);
  });
  return {};
}

void AssetCache::reload(const QString& path)
{
  // A load in flight keeps its entry: it will answer.
  auto it = m_assets.find(path);
  if(it != m_assets.end() && !it->second.loading)
  {
    m_assets.erase(it);
    get(path);
  }
}

void AssetCache::reloadIfChanged(const QString& path)
{
  if(auto it = m_assets.find(path); it != m_assets.end())
    if(const auto asset = it->second.asset.lock(); asset && asset->stamp != FileStamp::of(path))
      reload(path);
}
}
