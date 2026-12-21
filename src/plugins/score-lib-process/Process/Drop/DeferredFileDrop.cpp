#include <Process/Drop/DeferredFileDrop.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QCoreApplication>
#include <QFileInfo>
#include <QPointer>
#include <QThread>
#include <QUrl>

#include <memory>
#include <utility>

namespace Process
{
namespace
{
class DeferredFile final : public QMimeData
{
public:
  DeferredFile(QObject& source, QString ext, std::function<void(FileDropReady)> start)
      : owner{&source}, suffix{std::move(ext)}, acquire{std::move(start)}
  {
    setData(QStringLiteral("application/x-score-deferred-file"), {});
  }

  QPointer<QObject> owner;
  QString suffix;
  mutable std::function<void(FileDropReady)> acquire;
};
}

QMimeData* makeDeferredFileDrop(
    QObject& owner, QString suffix, std::function<void(FileDropReady)> acquire)
{
  return new DeferredFile{owner, std::move(suffix).toLower(), std::move(acquire)};
}

QString deferredFileDropSuffix(const QMimeData& mime)
{
  if(auto* file = dynamic_cast<const DeferredFile*>(&mime); file && file->owner)
    return file->suffix;
  return {};
}

bool commitDeferredFileDrop(const QMimeData& mime, const QObject& target, LocalFileDrop drop)
{
  auto* file = dynamic_cast<const DeferredFile*>(&mime);
  if(!file || !file->owner || !file->acquire || !drop)
    return false;

  auto start = std::exchange(file->acquire, {});
  auto complete = [owner = file->owner, target = QPointer<const QObject>{&target},
                   delivery = std::make_shared<LocalFileDrop>(std::move(drop))](
                      const QString& path) {
    auto deliver = std::exchange(*delivery, {});
    if(!deliver || !owner || !target || path.isEmpty())
      return;
    const QFileInfo info{path};
    if(!info.isAbsolute() || !info.isFile() || !info.isReadable())
      return;

    QMimeData local;
    local.setUrls({QUrl::fromLocalFile(path)});
    deliver(local);
  };
  start([complete = std::move(complete)](QString path) {
    auto* app = QCoreApplication::instance();
    if(!app)
      return;
    if(QThread::currentThread() != app->thread())
      QMetaObject::invokeMethod(
          app, [complete, path = std::move(path)] { complete(path); },
          Qt::QueuedConnection);
    else
      complete(path);
  });
  return true;
}

bool commitDeferredFileDrop(
    const QMimeData& mime, const QObject& target, const score::DocumentContext& ctx,
    LocalFileDrop drop)
{
  if(ctx.app.documents.currentDocument() != &ctx.document)
    return false;
  return commitDeferredFileDrop(
      mime, target, [doc = QPointer{&ctx.document}, &app = ctx.app,
                     offered = deferredFileDropSuffix(mime),
                     drop = std::move(drop)](const QMimeData& local) {
    if(!doc || app.documents.currentDocument() != doc)
      return;
    const auto resolved = QFileInfo{local.urls().front().toLocalFile()}.suffix().toLower();
    if(resolved == offered
       || app.interfaces<ProcessDropHandlerList>().sameFileHandlers(offered, resolved))
      drop(local);
  });
}
}
