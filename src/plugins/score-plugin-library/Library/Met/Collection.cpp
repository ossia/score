#include "Collection.hpp"
#include <Library/LocalMediaFile.hpp>

#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QObject>
#include <QTemporaryDir>

namespace Library::Met
{
namespace
{
QString clean(const QJsonObject& obj, const char* key)
{
  return obj.value(QLatin1String(key)).toString().simplified();
}
bool museumJpeg(const QUrl& url)
{
  const auto path = url.path();
  return url.isValid() && url.scheme() == QStringLiteral("https")
      && url.authority() == QStringLiteral("images.metmuseum.org") && !url.hasQuery() && !url.hasFragment()
      && path.startsWith(QStringLiteral("/CRDImages/")) && QDir::cleanPath(path) == path
      && !path.contains(QLatin1Char('\\')) && !path.contains(QLatin1Char('%'))
      && (path.endsWith(QStringLiteral(".jpg"), Qt::CaseInsensitive)
          || path.endsWith(QStringLiteral(".jpeg"), Qt::CaseInsensitive));
}
bool linked(const QFileInfo& info) { return isLinkedEntry(info); }
QString folder(const QString& root, bool create)
{
  return libraryChildFolder(libraryChildFolder(canonicalLibraryRoot(root, create), QStringLiteral("medias"), create),
                            QStringLiteral("Met"), create);
}
QJsonObject metadata(const Object& item)
{
  return {{"objectID", item.id}, {"isPublicDomain", item.publicDomain}, {"title", item.title},
          {"artistDisplayName", item.artist}, {"creditLine", item.creditLine},
          {"repository", item.museum}, {"rightsAndReproduction", item.restriction},
          {"metadataDate", item.metadataDate}, {"objectURL", item.page.toString()},
          {"primaryImage", item.image.toString()}};
}
QString creditText(const Object& item)
{
  return QStringLiteral("%1%2%3\n%4. %5\n%6\nOpen Access, CC0 1.0: %7")
      .arg(item.title, item.artist.isEmpty() ? QStringLiteral("\n") : QStringLiteral(" by "),
           item.artist.isEmpty() ? QStringLiteral("Artist not recorded") : item.artist,
           item.museum, item.creditLine, item.page.toString(), QString::fromLatin1(license));
}
QJsonObject identity(const Object& item, const QByteArray& hash, qint64 size)
{
  return {{"schema", 1}, {"provider", "Met"}, {"variant", "primaryImage"},
          {"licenseUrl", license}, {"sourceTerms", "https://www.metmuseum.org/information/terms-and-conditions"},
          {"metadata", metadata(item)}, {"size", size}, {"sha256", QString::fromLatin1(hash)},
          {"credit", creditText(item)}, {"path", "original.jpg"}};
}
QString revision(int id, const QJsonObject& record)
{
  const auto fingerprint = QCryptographicHash::hash(
      QJsonDocument{record}.toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
  return QString::number(id) + QLatin1Char('-') + QString::fromLatin1(fingerprint.toHex());
}
bool writeNew(const QString& path, const QByteArray& bytes)
{
  QFile file{path};
  return file.open(QIODevice::WriteOnly | QIODevice::NewOnly)
         && file.write(bytes) == bytes.size() && file.flush();
}
}

QUrl objectPage(int id)
{
  return QUrl{QStringLiteral("https://www.metmuseum.org/art/collection/search/%1").arg(id)};
}
int objectId(const QUrl& url)
{
  const int id = url.fileName().toInt();
  return id > 0 && url == objectPage(id) ? id : 0;
}
Object review(int requestedId, const QJsonObject& json)
{
  Object item;
  if(requestedId <= 0 || json["objectID"].toInt() != requestedId) return item;
  item.id = requestedId;
  item.publicDomain = json["isPublicDomain"].isBool() && json["isPublicDomain"].toBool();
  item.title = clean(json, "title");
  item.hasArtistField = json["artistDisplayName"].isString();
  item.artist = clean(json, "artistDisplayName");
  item.creditLine = clean(json, "creditLine");
  item.museum = clean(json, "repository");
  const auto restriction = json["rightsAndReproduction"];
  if(!restriction.isString() || !restriction.toString().trimmed().isEmpty())
    item.restriction = QObject::tr("Additional or unconfirmed reproduction terms");
  item.metadataDate = clean(json, "metadataDate");
  item.page = QUrl{json["objectURL"].toString(), QUrl::StrictMode};
  item.image = QUrl{json["primaryImage"].toString(), QUrl::StrictMode};
  const QUrl small{json["primaryImageSmall"].toString(), QUrl::StrictMode};
  if(item.blocker().isEmpty() && museumJpeg(small)
     && small.path().contains(QStringLiteral("/web-large/")))
    item.preview = small;
  return item;
}
QString Object::blocker() const
{
  if(id <= 0 || objectId(page) != id) return QObject::tr("Unverified Met collection record.");
  if(!publicDomain || !restriction.isEmpty()) return QObject::tr("Not cleared for Open Access image import.");
  if(title.isEmpty() || museum.isEmpty() || creditLine.isEmpty()) return QObject::tr("The museum record lacks the title, repository or credit line.");
  if(!hasArtistField || artist.size() > 2048 || title.size() > 2048
     || creditLine.size() > 2048 || museum.size() > 2048 || metadataDate.size() > 2048)
    return QObject::tr("Missing or unsupported artwork credit metadata.");
  if(!museumJpeg(image) || image.path().contains(QStringLiteral("/web-large/")))
    return QObject::tr("No eligible original JPEG supplied by The Met.");
  return {};
}
QImage decodePreview(const QByteArray& jpeg)
{
  if(jpeg.size() > previewLimit || !jpeg.startsWith("\xff\xd8") || !jpeg.endsWith("\xff\xd9"))
    return {};
  QBuffer buffer;
  buffer.setData(jpeg);
  buffer.open(QIODevice::ReadOnly);
  QImageReader decoder{&buffer, "jpeg"};
  decoder.setAutoDetectImageFormat(false);
  decoder.setAutoTransform(true);
  auto size = decoder.size();
  if(size.isEmpty() || qint64(size.width()) * size.height() > 16 * 1024 * 1024)
    return {};
  if(size.width() > 480 || size.height() > 480)
    size.scale(480, 480, Qt::KeepAspectRatio);
  if(size.isEmpty()) return {};
  decoder.setScaledSize(size);
  return decoder.read();
}
bool stillEligible(const Object& reviewed, const Object& resolved)
{
  return reviewed == resolved && resolved.blocker().isEmpty();
}
QString Object::credit() const
{
  return creditText(*this);
}

Evidence verify(const QString& path, const QString& root, std::stop_token stop)
{
  QFileInfo file{path};
  if(stop.stop_requested() || file.fileName() != QStringLiteral("original.jpg")) return {};
  const auto provider = folder(root, false);
  const QFileInfo location{file.absolutePath()};
  if(provider.isEmpty() || QFileInfo{location.absolutePath()}.canonicalFilePath() != provider || !location.isDir() || linked(location)
     || !file.isFile() || linked(file) || file.size() <= 0 || file.size() > imageLimit) return {};
  QFileInfo note{QDir{location.filePath()}, QStringLiteral(".receipt.json")};
  if(!note.isFile() || linked(note) || note.size() > 64 * 1024) return {};
  QFile receipt{note.filePath()};
  if(!receipt.open(QIODevice::ReadOnly)) return {};
  const auto data = receipt.read(64 * 1024 + 1);
  if(data.size() > 64 * 1024 || !receipt.atEnd()) return {};
  auto record = QJsonDocument::fromJson(data).object();
  const auto date = QDateTime::fromString(record.take("checkedAt").toString(), Qt::ISODateWithMs);
  const auto meta = record["metadata"].toObject();
  const auto item = review(meta["objectID"].toInt(), meta);
  const auto hash = record["sha256"].toString().toLatin1();
  if(!date.isValid() || hash.size() != 64 || !item.blocker().isEmpty()
     || record != identity(item, hash, file.size()) || location.fileName() != revision(item.id, record)) return {};
  QFile source{path};
  if(!source.open(QIODevice::ReadOnly)) return {};
  QCryptographicHash observed{QCryptographicHash::Sha256};
  char buf[64 * 1024];
  qint64 count = 0;
  while(!source.atEnd())
  {
    if(stop.stop_requested()) return {};
    const auto n = source.read(buf, sizeof(buf));
    if(n <= 0 || n > file.size() - count) return {};
    observed.addData(QByteArrayView{buf, qsizetype(n)});
    count += n;
  }
  if(count != file.size() || observed.result().toHex() != hash) return {};
  return {item.credit(), hash};
}

Result publish(const Object& item, const QByteArray& jpeg, const QString& root, std::stop_token stop)
{
  if(const auto refusal = item.blocker(); !refusal.isEmpty()) return {{}, refusal};
  auto cancelled = [] { return Result{{}, QObject::tr("Import cancelled.")}; };
  if(stop.stop_requested()) return cancelled();
  if(jpeg.size() < 4 || jpeg.size() > imageLimit || !jpeg.startsWith("\xff\xd8") || !jpeg.endsWith("\xff\xd9"))
    return {{}, QObject::tr("Not a complete JPEG within the 32 MiB import limit.")};
  QBuffer buffer;
  buffer.setData(jpeg);
  buffer.open(QIODevice::ReadOnly);
  QImageReader decoder{&buffer, "jpeg"};
  const QSize size = decoder.size();
  if(size.isEmpty() || qint64(size.width()) * size.height() > 32 * 1024 * 1024 || decoder.read().isNull())
    return {{}, QObject::tr("Corrupt or unsupported JPEG, or decoded size exceeds 32 megapixels.")};
  if(stop.stop_requested()) return cancelled();
  const auto hash = QCryptographicHash::hash(jpeg, QCryptographicHash::Sha256).toHex();
  auto record = identity(item, hash, jpeg.size());
  const auto provider = folder(root, true);
  if(provider.isEmpty()) return {{}, QObject::tr("Cannot create a safe Met media directory.")};
  const auto target = QDir{provider}.filePath(revision(item.id, record));
  const auto path = QDir{target}.filePath(QStringLiteral("original.jpg"));
  const QFileInfo destination{target};
  if(destination.exists() || linked(destination))
  {
    if(verify(path, root, stop).sha256 == hash) return {path, {}};
    return {{}, QObject::tr("An existing image or receipt at the import destination changed; nothing was replaced.")};
  }
  const auto canonicalRoot = canonicalLibraryRoot(root, false);
  QTemporaryDir stage{QDir{canonicalRoot}.filePath(QStringLiteral(".score-met-import-XXXXXX"))};
  record.insert(QStringLiteral("checkedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
  if(!stage.isValid() || !writeNew(stage.filePath(QStringLiteral("original.jpg")), jpeg)
     || !writeNew(stage.filePath(QStringLiteral(".receipt.json")), QJsonDocument{record}.toJson()))
    return {{}, QObject::tr("Cannot stage the image and its offline receipt.")};
  if(stop.stop_requested()) return cancelled();
  if(folder(root, false) != provider || QFileInfo{stage.path()}.canonicalFilePath() != stage.path())
  {
    stage.setAutoRemove(false);
    return {{}, QObject::tr("The User Library changed during import.")};
  }
  if(!QDir{}.rename(stage.path(), target)) return {{}, QObject::tr("Cannot publish the image and receipt. No existing image was replaced.")};
  stage.setAutoRemove(false);
  if(verify(path, root, stop).sha256 != hash)
    return {{}, QObject::tr("Cannot verify the published image and receipt.")};
  return {path, {}};
}
}
