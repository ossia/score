#include "Catalog.hpp"
#include <Library/LocalMediaFile.hpp>
#include <Library/Preview/Scene.hpp>

#include <QBuffer>
#include <QCryptographicHash>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>
#include <utility>

namespace Library::ToxSam
{
namespace
{
#include "Index.inc"
constexpr auto dedication = "https://creativecommons.org/publicdomain/zero/1.0/";
constexpr auto receipt = ".receipt.json";
constexpr auto receiptLimit = 8192;
QString assetPath(const Asset& a, bool preview)
{
  return QStringLiteral("projects/%1/%2%3").arg(QLatin1String(projects[a.collection].name),
      QLatin1String(a.name), QLatin1String(preview ? "_thumbnail.png" : ".glb"));
}
QString source(const Asset& a)
{
  QUrl result{QStringLiteral("https://github.com")};
  result.setPath(QStringLiteral("/ToxSam/cc0-models-Polygonal-Mind/blob/%1/%2")
                     .arg(QLatin1String(archiveRevision), assetPath(a, false)));
  return result.toString(QUrl::FullyEncoded);
}
QString filename(const Asset& a) { return QLatin1String(a.name) + QStringLiteral(".glb"); }

void beginBlob(QCryptographicHash& hash, int size)
{
  hash.addData("blob ");
  hash.addData(QByteArray::number(size));
  hash.addData(QByteArrayView{"\0", 1});
}
QString providerFolder(const QString& root, bool create)
{
  return libraryChildFolder(libraryChildFolder(canonicalLibraryRoot(root, create), QStringLiteral("medias"), create),
                            QStringLiteral("ToxSam"), create);
}
QString creditText(const Asset& a)
{
  const auto& p = projects[a.collection];
  return QStringLiteral("%1 by %2 (%3), via ToxSam\n%4\n%5: %6")
      .arg(QLatin1String(a.name), QLatin1String(p.creator), QLatin1String(p.name),
           source(a), QLatin1String(p.license), QLatin1String(dedication));
}
QJsonObject record(const Asset& a, const QByteArray& sha256)
{
  const auto& p = projects[a.collection];
  return {{"version", 1}, {"id", a.id}, {"provider", "ToxSam"}, {"collection", p.id},
          {"creator", p.creator}, {"license", p.license}, {"licenseUrl", dedication},
          {"source", source(a)}, {"registryRevision", registryRevision},
          {"filename", filename(a)}, {"size", a.size}, {"gitBlob", a.blob},
          {"sha256", QString::fromLatin1(sha256)}, {"credit", creditText(a)}};
}
QString inspect(const QString& path, std::stop_token stop)
{
  const auto scene = Preview::inspectScene(path, stop);
  if(!scene.blocker.isEmpty()) return scene.blocker;
  if(scene.image.isNull() || !scene.companions.isEmpty())
    return QObject::tr("Import requires self-contained GLB mesh geometry without companion files.");
  return {};
}
}

std::span<const Collection> collections() { return projects; }
std::span<const Asset> assets() { return models; }
QList<int> search(int collection, const QString& words)
{
  const auto terms = words.simplified().split(' ', Qt::SkipEmptyParts);
  QList<int> result;
  for(int i = 0; i < int(std::size(models)); ++i)
  {
    const auto& a = models[i];
    if(collection >= 0 && a.collection != collection) continue;
    const auto has = [&](const QString& term) {
      for(const auto* field : {a.name, a.id, a.tags, projects[a.collection].name})
        if(QLatin1StringView{field}.contains(term, Qt::CaseInsensitive)) return true;
      return false;
    };
    if(std::all_of(terms.cbegin(), terms.cend(), has)) result.push_back(i);
  }
  return result;
}
QUrl url(const Asset& a, bool preview)
{
  QUrl result{QStringLiteral("https://raw.githubusercontent.com")};
  result.setPath(QStringLiteral("/ToxSam/cc0-models-Polygonal-Mind/%1/%2")
                     .arg(QLatin1String(archiveRevision), assetPath(a, preview)));
  return result;
}
QString attribution(const Asset& a)
{
  return creditText(a);
}
QString blocker(const Asset& a)
{
  if(QLatin1String(projects[a.collection].license) != u"CC0")
    return QObject::tr("This collection has no supported asset license.");
  if(a.size <= 0 || a.size > modelLimit)
    return QObject::tr("Model exceeds the 16 MiB geometry inspection limit; preview only.");
  return {};
}
QImage previewImage(const Asset& a, const QByteArray& png)
{
  if(png.size() != a.previewSize || png.size() > previewLimit) return {};
  QCryptographicHash hash{QCryptographicHash::Sha1};
  beginBlob(hash, a.previewSize);
  hash.addData(png);
  if(hash.result().toHex() != a.previewBlob) return {};
  QBuffer buffer;
  buffer.setData(png); buffer.open(QIODevice::ReadOnly);
  QImageReader reader{&buffer, "png"};
  const auto size = reader.size();
  if(size.isEmpty() || size.width() > 2048 || size.height() > 2048) return {};
  if(size.width() > 512 || size.height() > 512)
    reader.setScaledSize(size.scaled(512, 512, Qt::KeepAspectRatio));
  return reader.read();
}

MediaCredit verify(const QString& path, const QString& root, std::stop_token stop)
{
  const QFileInfo given{path};
  if(stop.stop_requested() || given.suffix() != u"glb" || isLinkedEntry(given)) return {};
  const QFileInfo file{given.canonicalFilePath()};
  const QFileInfo unit{file.absolutePath()};
  const auto provider = providerFolder(root, false);
  if(provider.isEmpty() || file.filePath().isEmpty() || unit.absolutePath() != provider) return {};
  const auto id = unit.fileName();
  const auto* it = std::find_if(std::begin(models), std::end(models), [&](const Asset& a) { return id == QLatin1String(a.id); });
  if(it == std::end(models) || !blocker(*it).isEmpty() || filename(*it) != file.fileName() || file.size() != it->size) return {};
  QFile note{QDir{unit.filePath()}.filePath(QLatin1String(receipt))};
  if(!openLocalMedia(note, receiptLimit)) return {};
  const auto doc = QJsonDocument::fromJson(note.read(receiptLimit + 1)).object();
  if(!note.atEnd()) return {};
  QFile media{file.filePath()};
  if(!openLocalMedia(media, it->size)) return {};
  QCryptographicHash git{QCryptographicHash::Sha1}, hash{QCryptographicHash::Sha256};
  beginBlob(git, it->size);
  char buf[64 * 1024];
  int count{};
  while(!stop.stop_requested())
  {
    const auto n = media.read(buf, sizeof(buf));
    if(n < 0 || n > it->size - count) return {};
    if(!n) break;
    const QByteArrayView chunk{buf, qsizetype(n)};
    git.addData(chunk); hash.addData(chunk); count += int(n);
  }
  const auto digest = hash.result().toHex();
  if(stop.stop_requested() || count != it->size || git.result().toHex() != it->blob
     || doc != record(*it, digest) || !inspect(file.filePath(), stop).isEmpty()) return {};
  return {attribution(*it), digest, true, {}};
}

Result publish(int index, const QByteArray& glb, const QString& root, std::stop_token stop)
{
  const auto fail = [](QString error) { return Result{{}, std::move(error)}; };
  const auto cancelled = [&] { return fail(QObject::tr("Import cancelled.")); };
  if(stop.stop_requested()) return cancelled();
  if(index < 0 || index >= int(std::size(models))) return fail(QObject::tr("Unknown catalog model."));
  const auto& a = models[index];
  if(auto why = blocker(a); !why.isEmpty()) return fail(std::move(why));
  if(glb.size() != a.size) return fail(QObject::tr("Download does not match the catalog file size."));
  const auto provider = providerFolder(root, true);
  if(provider.isEmpty()) return fail(QObject::tr("Cannot create a safe User Library media folder."));
  const auto target = QDir{provider}.filePath(QLatin1String(a.id));
  const auto destination = QDir{target}.filePath(filename(a));
  QTemporaryDir stage{QDir{provider}.filePath(QStringLiteral(".score-model-XXXXXX"))};
  if(!stage.isValid()) return fail(QObject::tr("Cannot create a staging directory for the model."));
  const auto stagedPath = stage.filePath(filename(a));
  QCryptographicHash git{QCryptographicHash::Sha1}, hash{QCryptographicHash::Sha256};
  beginBlob(git, a.size);
  {
    QFile f{stagedPath};
    if(!f.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return fail(f.errorString());
    QByteArrayView rest{glb};
    while(!rest.empty())
    {
      if(stop.stop_requested()) return cancelled();
      const auto part = rest.first(std::min(rest.size(), qsizetype(64 * 1024)));
      if(f.write(part.data(), part.size()) != part.size()) return fail(f.errorString());
      git.addData(part); hash.addData(part);
      rest = rest.sliced(part.size());
    }
    if(!f.flush()) return fail(f.errorString());
  }
  if(git.result().toHex() != a.blob) return fail(QObject::tr("Download does not match the pinned Git blob."));
  if(auto error = inspect(stagedPath, stop); !error.isEmpty()) return fail(std::move(error));
  if(stop.stop_requested()) return cancelled();
  const auto digest = hash.result().toHex();
  const auto json = QJsonDocument{record(a, digest)}.toJson();
  {
    QFile f{stage.filePath(QLatin1String(receipt))};
    if(!f.open(QIODevice::WriteOnly | QIODevice::NewOnly) || f.write(json) != json.size() || !f.flush()) return fail(f.errorString());
  }
  if(providerFolder(root, false) != provider || QFileInfo{stage.path()}.canonicalFilePath() != stage.path())
  {
    stage.setAutoRemove(false);
    return fail(QObject::tr("Library location changed during import."));
  }
  if(stop.stop_requested()) return cancelled();
  const QFileInfo existing{target};
  if(existing.exists() || isLinkedEntry(existing))
  {
    if(verify(destination, root, stop).sha256 == digest) return {destination, {}};
    return fail(QObject::tr("An existing model or its receipt differs. Nothing was replaced."));
  }
  if(!QDir{}.rename(stage.path(), target)) return fail(QObject::tr("Cannot publish the selected model and receipt."));
  stage.setAutoRemove(false);
  return {destination, {}};
}
}
