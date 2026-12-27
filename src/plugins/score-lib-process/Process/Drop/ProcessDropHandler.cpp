#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMetadata.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/File.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QCursor>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <memory>
namespace Process
{

ProcessDropHandler::ProcessDropHandler() { }

ProcessDropHandler::~ProcessDropHandler() { }

void ProcessDropHandler::getCustomDrops(
    std::vector<ProcessDropHandler::ProcessDrop>& drops, const QMimeData& mime,
    const score::DocumentContext& ctx) const noexcept
{
  // dropCustom is no longer noexcept (some overrides invoke parsers that
  // can throw on malformed input — see ProcessDropHandler.hpp). Catch
  // here so a throwing handler never escapes through the noexcept
  // public API and tears down the editor.
  try
  {
    dropCustom(drops, mime, ctx);
  }
  catch(const std::exception& e)
  {
    qWarning() << "ProcessDropHandler::dropCustom threw:" << e.what();
  }
  catch(...)
  {
    qWarning() << "ProcessDropHandler::dropCustom threw an unknown exception";
  }
}

void ProcessDropHandler::getMimeDrops(
    std::vector<ProcessDropHandler::ProcessDrop>& drops, const QMimeData& mime,
    const QString& fmt, const score::DocumentContext& ctx) const noexcept
{
  qDebug() << fmt << mime.data(fmt);
  auto df = DroppedFile{{}, mime.data(fmt)};
  dropData(drops, df, ctx);
}

void ProcessDropHandler::getFileDrops(
    std::vector<ProcessDropHandler::ProcessDrop>& drops, const QMimeData& mime,
    const score::FilePath& path, const score::DocumentContext& ctx) const noexcept
{
  // Check for handling through paths
  auto old_sz = drops.size();
  dropPath(drops, path, ctx);
  if(drops.size() != old_sz || onlyDropsPaths())
    return;

  // Fall back to manual handling
  if(QFile file{path.absolute}; file.open(QIODevice::ReadOnly))
  {
    dropData(drops, {path, file.readAll()}, ctx);
  }
}

QSet<QString> ProcessDropHandler::mimeTypes() const noexcept
{
  return {};
}

QSet<QString> ProcessDropHandler::fileExtensions() const noexcept
{
  return {};
}

bool ProcessDropHandler::accepts(const score::FilePath&) const noexcept
{
  return true;
}

std::vector<ProcessDropHandler::ConcreteKey>
ProcessDropHandler::supersedes() const noexcept
{
  return {};
}

bool ProcessDropHandler::onlyDropsPaths() const noexcept
{
  return false;
}

int ProcessDropHandler::tracksIn(
    const score::FilePath&, const score::DocumentContext&) const noexcept
{
  return 1;
}

UuidKey<Process::ProcessModel> ProcessDropHandler::processKey() const noexcept
{
  return {};
}

void ProcessDropHandler::dropCustom(
    std::vector<ProcessDropHandler::ProcessDrop>&, const QMimeData& data,
    const score::DocumentContext& ctx) const
{
}

void ProcessDropHandler::dropPath(
    std::vector<ProcessDropHandler::ProcessDrop>&, const score::FilePath& data,
    const score::DocumentContext& ctx) const noexcept
{
}

void ProcessDropHandler::dropData(
    std::vector<ProcessDropHandler::ProcessDrop>&, const DroppedFile& data,
    const score::DocumentContext& ctx) const noexcept
{
}

ProcessDropHandlerList::~ProcessDropHandlerList() { }

namespace
{
bool byKey(const ProcessDropHandler* lhs, const ProcessDropHandler* rhs) noexcept
{
  return lhs->concreteKey().impl() < rhs->concreteKey().impl();
}

std::optional<score::FilePath>
droppedFile(const QUrl& url, const score::DocumentContext& ctx)
{
  const QString path = url.toLocalFile();
  const QFileInfo f{path};
  if(!f.exists())
    return std::nullopt;
  return score::FilePath{
      .absolute = path,
      .relative = score::relativizeFilePath(path, ctx),
      .filename = f.fileName(),
      .basename = f.baseName()};
}
}

bool ProcessDropHandlerList::supportsFileExtension(const QString& suffix) const
{
  initCaches();
  return m_perFileExtension.find(suffix.toLower().toStdString())
         != m_perFileExtension.end();
}

bool ProcessDropHandlerList::canDrop(
    const QMimeData& mime, const score::DocumentContext& ctx) const noexcept
{
  initCaches();

  // Files are told apart below, whatever handler lists their format
  const std::string urls = "text/uri-list";
  for(const auto& fmt : mime.formats())
    if(const auto format = fmt.toStdString();
       format != urls && m_perMimeTypes.contains(format))
      return true;

#if defined(__EMSCRIPTEN__)
  // They have no path before getDrop has copied them
  return mime.hasUrls();
#else
  return ossia::any_of(mime.urls(), [&](const QUrl& url) {
    // The page of a shader
    if(!url.isLocalFile())
      return m_perMimeTypes.contains(urls);
    const auto file = droppedFile(url, ctx);
    return file && !candidates(*file).empty();
  });
#endif
}

std::vector<ProcessDropHandler::ProcessDrop> ProcessDropHandlerList::getDrop(
    const QMimeData& originalMime, const score::DocumentContext& ctx,
    const DropChooser& choose, bool* cancelled) const noexcept
{
  std::vector<ProcessDropHandler::ProcessDrop> res;
  if(cancelled)
    *cancelled = false;

  initCaches();

#if defined(__EMSCRIPTEN__)
  // On wasm, Qt writes dropped files to a transient /qt/tmp/ dir and deletes
  // them immediately after this callback returns. Move each dropped file into
  // score's persistent import area up front and rewrite the URLs, so BOTH the
  // custom-drop path (which re-reads mime.urls() itself, e.g. Sound) and the
  // file-extension path see a path that survives the drop and can be re-opened
  // later (undo/redo, reload of the process).
  QMimeData stagedMime;
  bool didStage = false;
  {
    QList<QUrl> newUrls;
    for(const QUrl& url : originalMime.urls())
    {
      // On the JSPI build (which we use), Qt hands dropped files a
      // "weblocalfile:/N/name" URL backed by the JS File object; QUrl::toLocalFile()
      // is empty but QFile can read it through QWasmFileEngine. On non-asyncify
      // builds files land at /qt/tmp instead. In both cases read the bytes here
      // (while the source is alive) and copy them into a real, persistent MEMFS
      // path so the fopen-based decoders (ffmpeg / sndfile) can open them later.
      QString src;
      if(const QString local = url.toLocalFile();
         !local.isEmpty() && QFileInfo::exists(local))
        src = local;
      else if(url.scheme() == QLatin1String("weblocalfile"))
        src = url.toString();

      if(!src.isEmpty())
      {
        if(QFile f{src}; f.open(QIODevice::ReadOnly))
        {
          const QByteArray bytes = f.readAll();
          f.close();
          QString name = url.fileName();
          if(name.isEmpty())
            name = QFileInfo{src}.fileName();
          if(QString staged = score::stageImportedFile(name, bytes); !staged.isEmpty())
          {
            newUrls.push_back(QUrl::fromLocalFile(staged));
            didStage = true;
            continue;
          }
        }
      }
      newUrls.push_back(url);
    }
    if(didStage)
    {
      for(const QString& fmt : originalMime.formats())
        stagedMime.setData(fmt, originalMime.data(fmt));
      stagedMime.setUrls(newUrls);
    }
  }
  const QMimeData& mime = didStage ? stagedMime : originalMime;
#else
  const QMimeData& mime = originalMime;
#endif

  auto handleCustomDrop = [&](Process::ProcessDropHandler& handler) {
    auto before = res.size();
    handler.getCustomDrops(res, mime, ctx);
    auto after = res.size();
    return after != before;
  };

  // Look for drop handlers with the available MIME types
  for(const auto& fmt : mime.formats())
  {
    if(auto it = m_perMimeTypes.find(fmt.toStdString()); it != m_perMimeTypes.end())
    {
      auto& handler = *it->second;

      // First check if a custom drop is in order, which handles everything.
      if(handleCustomDrop(handler))
        return res;

      // Then fall back to the normal mime data drop
      handler.getMimeDrops(res, mime, fmt, ctx);
    }
  }

  if(!res.empty())
  {
    // qDebug() << "handled through getMimeDrops";
    return res;
  }

  // The files, each with the handlers that accept it
  struct File
  {
    QUrl url;
    score::FilePath path;
    QString extension;
    std::vector<const ProcessDropHandler*> handlers;
  };
  const QList<QUrl> urls = mime.urls();
  std::vector<File> files;
  files.reserve(urls.size());
  for(const auto& url : urls)
  {
    auto p = droppedFile(url, ctx);
    if(!p)
      continue;
    auto handlers = candidates(*p);
    if(handlers.empty())
      continue;
    auto extension = QFileInfo{p->absolute}.suffix().toLower();
    files.push_back(
        {url, std::move(*p), std::move(extension), std::move(handlers)});
  }

  // One question per extension that several handlers take, whatever the
  // number of its files
  std::vector<DropQuestion> questions;
  for(const auto& file : files)
  {
    if(file.handlers.size() < 2)
      continue;
    auto q = ossia::find_if(
        questions, [&](const DropQuestion& q) { return q.extension == file.extension; });
    if(q == questions.end())
    {
      questions.push_back({file.extension, 0, {}});
      q = questions.end() - 1;
    }
    q->files++;
    for(auto* h : file.handlers)
      if(!ossia::contains(q->candidates, h))
        q->candidates.push_back(h);
  }
  for(auto& q : questions)
    std::ranges::sort(q.candidates, byKey);

  if(choose)
  {
    for(const auto& q : questions)
    {
      const ProcessDropHandler* chosen = choose(q);
      if(!chosen)
      {
        if(cancelled)
          *cancelled = true;
        return {};
      }
      for(auto& file : files)
        if(file.extension == q.extension && ossia::contains(file.handlers, chosen))
          file.handlers = {chosen};
    }
  }

  // In the order of the files. A handler that reads the drop as a whole
  // (sound files, images) does so once, where its first file is, and sees
  // only its own files; the others make each file where it is.
  struct Tried
  {
    const ProcessDropHandler* handler{};
    bool whole{};
  };
  std::vector<Tried> tried;
  tried.reserve(files.size());
  for(const auto& file : files)
  {
    for(auto* h : file.handlers)
    {
      auto t = ossia::find_if(tried, [h](const Tried& t) { return t.handler == h; });
      if(t == tried.end())
      {
        QList<QUrl> own;
        for(const auto& f : files)
          if(ossia::contains(f.handlers, h))
            own.push_back(f.url);

        QMimeData subset;
        const bool all = own.size() == urls.size();
        if(!all)
        {
          for(const auto& fmt : mime.formats())
            if(fmt != QStringLiteral("text/uri-list"))
              subset.setData(fmt, mime.data(fmt));
          subset.setUrls(own);
        }

        const auto before = res.size();
        h->getCustomDrops(res, all ? mime : subset, ctx);
        tried.push_back({h, res.size() != before});
        t = tried.end() - 1;
      }

      if(!t->whole)
        h->getFileDrops(res, mime, file.path, ctx);
    }
  }

  if(cancelled && res.empty())
    *cancelled = ossia::any_of(
        tried, [](const Tried& t) { return t.handler->onlyDropsPaths(); });
  return res;
}

std::vector<const ProcessDropHandler*>
ProcessDropHandlerList::candidates(const score::FilePath& path) const noexcept
{
  initCaches();
  std::vector<const ProcessDropHandler*> res;
  const auto ext = QFileInfo{path.absolute}.suffix().toLower().toStdString();
  const auto it = m_perFileExtension.find(ext);
  if(it == m_perFileExtension.end())
    return res;

  for(auto* h : it->second)
    if(h->accepts(path))
      res.push_back(h);
  if(res.size() < 2)
    return res;

  // The handlers are in a hash map: an order that does not depend on it
  std::ranges::sort(res, byKey);

  // A handler goes when another one that accepts the file supersedes it
  std::vector<const ProcessDropHandler*> kept;
  kept.reserve(res.size());
  for(auto* h : res)
  {
    const bool superseded = ossia::any_of(res, [h](const ProcessDropHandler* other) {
      return other != h && ossia::contains(other->supersedes(), h->concreteKey());
    });
    if(!superseded)
      kept.push_back(h);
  }

  // Handlers that supersede each other: a mistake in their declarations,
  // left to the user rather than settled arbitrarily
  if(kept.empty())
  {
    qWarning() << "Drop: the handlers of" << QString::fromStdString(ext)
               << "supersede each other";
    return res;
  }
  return kept;
}

QMenu* makeDropChooserMenu(const DropQuestion& q, const score::DocumentContext& ctx)
{
  auto* menu = new QMenu;
  const auto& factories = ctx.app.interfaces<ProcessFactoryList>();

  const QString what
      = q.files > 1 ? QObject::tr("%1 .%2 files").arg(q.files).arg(q.extension)
                    : QObject::tr("the .%1 file").arg(q.extension);
  auto* title = menu->addAction(QObject::tr("Import %1 as").arg(what));
  title->setEnabled(false);
  menu->addSeparator();

  struct Item
  {
    QString name;
    QIcon icon;
    int index{};
  };
  std::vector<Item> items;
  items.reserve(q.candidates.size());
  for(std::size_t i = 0; i < q.candidates.size(); i++)
  {
    Item item;
    item.index = int(i);
    if(auto* fact = factories.get(q.candidates[i]->processKey()))
    {
      item.name = fact->prettyName();
      item.icon = getCategoryIcon(fact->category().section(QChar('/'), 0, 0));
    }
    if(item.name.isEmpty())
      item.name = QObject::tr("Unnamed process %1").arg(i + 1);
    items.push_back(std::move(item));
  }
  std::ranges::stable_sort(items, [](const Item& l, const Item& r) {
    return QString::localeAwareCompare(l.name, r.name) < 0;
  });
  for(const auto& item : items)
    menu->addAction(item.icon, item.name)->setData(item.index);
  return menu;
}

DropChooser dropChooserMenu(const score::DocumentContext& ctx)
{
  return [&ctx](const DropQuestion& q) -> const ProcessDropHandler* {
    std::unique_ptr<QMenu> menu{makeDropChooserMenu(q, ctx)};
    const QAction* act = menu->exec(QCursor::pos());
    if(!act)
      return nullptr;
    bool ok{};
    const int i = act->data().toInt(&ok);
    if(!ok || i < 0 || i >= int(q.candidates.size()))
      return nullptr;
    return q.candidates[i];
  };
}

std::optional<TimeVal> ProcessDropHandlerList::getMaxDuration(
    const std::vector<ProcessDropHandler::ProcessDrop>& res)
{
  using drop_t = Process::ProcessDropHandler::ProcessDrop;
  SCORE_ASSERT(!res.empty());

  auto max_t
      = std::max_element(res.begin(), res.end(), [](const drop_t& l, const drop_t& r) {
          return l.duration < r.duration;
        });

  return max_t->duration;
}

void ProcessDropHandlerList::initCaches() const
{
  if(m_lastCacheSize != this->size())
  {
    m_perMimeTypes.clear();
    m_perFileExtension.clear();

    for(auto& handler : *this)
    {
      // Extensions are matched without case: a handler that lists "mid" and
      // "MID" is there once for "mid", else a dropped file becomes two
      // processes.
      for(const auto& ext : handler.fileExtensions())
      {
        auto& handlers = m_perFileExtension[ext.toLower().toStdString()];
        if(!ossia::contains(handlers, &handler))
          handlers.push_back(&handler);
      }

      for(const auto& ext : handler.mimeTypes())
      {
        m_perMimeTypes[ext.toLower().toStdString()] = &handler;
      }
    }
  }
}
}
