#include "Store.hpp"
#include <Library/LocalMediaFile.hpp>
#include <Library/Preview/TimeMedia.hpp>

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QTemporaryDir>
#include <QtEndian>

namespace Library::Photos
{
namespace
{
constexpr auto receiptName = ".receipt.json";
constexpr auto receiptLimit = 128 * 1024;
QString name(Provider p) { return p == Provider::Unsplash ? QStringLiteral("Unsplash") : QStringLiteral("Pexels"); }
QString license(Provider p)
{
  return p == Provider::Unsplash ? QStringLiteral("https://unsplash.com/license") : QStringLiteral("https://www.pexels.com/license/");
}
QString terms(Provider p)
{
  return p == Provider::Unsplash ? QStringLiteral("https://unsplash.com/api-terms") : QStringLiteral("https://www.pexels.com/api/terms-of-service/");
}
QString attribution(Provider p, const Item& i)
{
  return QStringLiteral("%1\n%2 by %3 on %4\n%5\n%6\nLicense: %7\nAPI terms: %8")
      .arg(i.title, i.video ? QStringLiteral("Video") : QStringLiteral("Photo"), i.creator, name(p),
           i.profile.toString(QUrl::FullyEncoded), i.page.toString(QUrl::FullyEncoded), license(p), terms(p));
}

bool linked(const QFileInfo& f) { return isLinkedEntry(f); }
QString providerFolder(Provider p, const QString& root, bool create)
{
  return libraryChildFolder(libraryChildFolder(canonicalLibraryRoot(root, create), QStringLiteral("medias"), create),
                            name(p), create);
}

QJsonObject metadata(const Item& i)
{
  return {{"id", i.id}, {"title", i.title}, {"creator", i.creator}, {"video", i.video},
          {"page", i.page.toString(QUrl::FullyEncoded)}, {"profile", i.profile.toString(QUrl::FullyEncoded)},
          {"thumb", i.thumb.toString(QUrl::FullyEncoded)}, {"preview", i.preview.toString(QUrl::FullyEncoded)},
          {"file", i.file.toString(QUrl::FullyEncoded)}, {"tracking", i.tracking.toString(QUrl::FullyEncoded)}};
}
Item itemFrom(const QJsonObject& o)
{
  const auto url = [&](const char* key) { return QUrl{o.value(QLatin1String(key)).toString(), QUrl::StrictMode}; };
  return {o.value("id").toString(), o.value("title").toString(), o.value("creator").toString(),
          url("page"), url("profile"), url("thumb"), url("preview"), url("file"), url("tracking"), o.value("video").toBool()};
}
QJsonObject identity(Provider p, const Item& i, const QString& filename, qint64 size, const QByteArray& hash)
{
  return {{"schema", 1}, {"provider", name(p)}, {"metadata", metadata(i)}, {"license", license(p)},
          {"terms", terms(p)}, {"credit", attribution(p, i)}, {"scope", "user-library"}, {"path", filename},
          {"size", size}, {"sha256", QString::fromLatin1(hash)}};
}
QString revision(const Item& i, const QJsonObject& receipt)
{
  const auto hash = QCryptographicHash::hash(QJsonDocument{receipt}.toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
  return i.id + u'-' + QString::fromLatin1(hash.toHex());
}

QByteArray digest(QFile& in, qint64 size, std::stop_token stop)
{
  QCryptographicHash hash{QCryptographicHash::Sha256};
  char buf[64 * 1024];
  qint64 count{};
  while(!stop.stop_requested())
  {
    const qint64 n = in.read(buf, sizeof(buf));
    if(n < 0 || n > size - count) break;
    if(n == 0) return count == size ? hash.result().toHex() : QByteArray{};
    hash.addData(QByteArrayView{buf, qsizetype(n)});
    count += n;
  }
  return {};
}

QString photoFilename(const QByteArray& bytes)
{
  QByteArray fmt;
  if(bytes.startsWith("\xff\xd8") && bytes.endsWith("\xff\xd9")) fmt = "jpeg";
  else if(bytes.startsWith("\x89PNG\r\n\x1a\n") && bytes.endsWith(QByteArrayView{"\0\0\0\0IEND\xae\x42\x60\x82", 12})) fmt = "png";
  else if(bytes.size() >= 12 && bytes.startsWith("RIFF") && QByteArrayView{bytes}.sliced(8, 4) == "WEBP"
          && quint64(qFromLittleEndian<quint32>(bytes.constData() + 4)) + 8 == quint64(bytes.size())) fmt = "webp";
  else return {};
  QBuffer buffer; buffer.setData(bytes); buffer.open(QIODevice::ReadOnly);
  QImageReader reader{&buffer, fmt};
  const QSize size = reader.size();
  if(size.isEmpty() || size.width() > 32768 || size.height() > 32768
     || qint64(size.width()) * size.height() > 32 * 1024 * 1024 || reader.read().isNull()) return {};
  return fmt == "jpeg" ? QStringLiteral("photo.jpg") : QStringLiteral("photo.") + QString::fromLatin1(fmt);
}

bool completeMp4(QByteArrayView bytes, std::stop_token stop)
{
  bool ftyp{}, moov{}, mdat{};
  int boxes{};
  while(!bytes.empty())
  {
    if(bytes.size() < 8 || ++boxes > 100000 || stop.stop_requested()) return false;
    quint64 size = qFromBigEndian<quint32>(bytes.data());
    const auto type = bytes.sliced(4, 4);
    int header = 8;
    if(size == 1)
    {
      if(bytes.size() < 16) return false;
      size = qFromBigEndian<quint64>(bytes.data() + 8); header = 16;
    }
    else if(size == 0) size = bytes.size();
    if(size < quint64(header) || size > quint64(bytes.size())) return false;
    if(type == "ftyp" && size >= quint64(header + 8)) ftyp = true;
    if(type == "moov" && size > quint64(header)) moov = true;
    if(type == "mdat" && size > quint64(header)) mdat = true;
    bytes = bytes.sliced(qsizetype(size));
  }
  return ftyp && moov && mdat;
}
}

MediaCredit credit(Provider p, const QString& path, const QString& root, std::stop_token stop)
{
  if(stop.stop_requested()) return {};
  const QFileInfo given{path};
  const QString filename = given.fileName();
  const bool video = filename == u"video.mp4";
  if(!video && filename != u"photo.jpg" && filename != u"photo.png" && filename != u"photo.webp") return {};
  if(linked(given)) return {};
  const QFileInfo file{given.canonicalFilePath()};
  const auto provider = providerFolder(p, root, false);
  const QFileInfo unit{file.absolutePath()};
  if(provider.isEmpty() || file.filePath().isEmpty() || unit.absolutePath() != provider || !unit.isDir()) return {};
  QFile note{unit.filePath() + u'/' + QString::fromLatin1(receiptName)};
  if(!openLocalMedia(note, receiptLimit)) return {};
  const auto bytes = note.read(receiptLimit + 1);
  if(bytes.size() > receiptLimit || !note.atEnd()) return {};
  const auto record = QJsonDocument::fromJson(bytes).object();
  const auto i = itemFrom(record.value("metadata").toObject());
  if(!validItem(p, i) || i.video != video || (p == Provider::Unsplash && i.tracking.isEmpty())) return {};
  const auto size = record.value("size").toInteger(-1);
  const auto hash = record.value("sha256").toString().toLatin1();
  if(size <= 0 || size != file.size() || hash.size() != 64 || record != identity(p, i, filename, size, hash)
     || unit.fileName() != revision(i, record)) return {};
  QFile media{file.filePath()};
  if(!openLocalMedia(media, video ? videoLimit : imageLimit) || digest(media, size, stop) != hash) return {};
  return {attribution(p, i), hash, false, {}};
}

QString publish(Provider p, const Item& i, const QByteArray& payload, const QString& root,
                QString& error, std::stop_token stop, bool sessionOfflineAuthorized)
{
  error.clear();
  const auto fail = [&](QString reason) { error = std::move(reason); return QString{}; };
  const auto cancelled = [&] { return fail(QObject::tr("Import cancelled.")); };
  if(stop.stop_requested()) return cancelled();
  if(!validItem(p, i)) return fail(QObject::tr("Invalid provider metadata or attribution."));
  const bool authorized = qgetenv("SCORE_UNSPLASH_OFFLINE_IMPORT") == "1"
                          || (sessionOfflineAuthorized && qEnvironmentVariableIsEmpty("SCORE_UNSPLASH_ACCESS_KEY"));
  if(p == Provider::Unsplash && (!authorized || i.tracking.isEmpty()))
    return fail(QObject::tr("Unsplash offline import requires operator authorization and a download tracking endpoint."));
  if(payload.isEmpty() || payload.size() > (i.video ? videoLimit : imageLimit))
    return fail(QObject::tr("Empty media or download exceeds the import size limit."));
  QString filename;
  if(i.video)
  {
    if(!completeMp4(payload, stop)) return fail(QObject::tr("The download is not a complete MP4 video."));
    filename = QStringLiteral("video.mp4");
  }
  else if((filename = photoFilename(payload)).isEmpty())
    return fail(QObject::tr("Invalid or oversized image. Expected JPEG, PNG or WebP (up to 32 megapixels)."));
  if(stop.stop_requested()) return cancelled();
  const auto provider = providerFolder(p, root, true);
  if(provider.isEmpty()) return fail(QObject::tr("Cannot open a safe User Library media folder."));
  QTemporaryDir stage{QDir{canonicalLibraryRoot(root, false)}.filePath(QStringLiteral(".score-photo-import-XXXXXX"))};
  if(!stage.isValid()) return fail(QObject::tr("Cannot create an import staging directory."));
  const QString mediaPath = stage.filePath(filename);
  QByteArray hash;
  {
    QFile media{mediaPath};
    if(!media.open(QIODevice::NewOnly | QIODevice::WriteOnly))
      return fail(QObject::tr("Cannot create the staged media file."));
    QCryptographicHash staged{QCryptographicHash::Sha256};
    QByteArrayView remaining{payload};
    while(!remaining.empty())
    {
      if(stop.stop_requested()) return cancelled();
      const auto part = remaining.first(qMin(remaining.size(), qsizetype(64 * 1024)));
      if(media.write(part.data(), part.size()) != part.size()) return fail(QObject::tr("Cannot stage the selected media."));
      staged.addData(part);
      remaining = remaining.sliced(part.size());
    }
    if(!media.flush()) return fail(QObject::tr("Cannot flush the staged media file."));
    hash = staged.result().toHex();
  }
  if(i.video)
  {
    const auto decoded = Preview::inspectVideo(mediaPath, false, stop);
    if(!decoded.blocker.isEmpty() || decoded.image.isNull())
      return fail(decoded.blocker.isEmpty() ? QObject::tr("Invalid video stream.") : decoded.blocker);
  }
  if(stop.stop_requested()) return cancelled();
  const auto record = identity(p, i, filename, payload.size(), hash);
  const auto target = QDir{provider}.filePath(revision(i, record));
  const auto finalPath = QDir{target}.filePath(filename);
  const QFileInfo existing{target};
  if(existing.exists() || linked(existing))
  {
    if(credit(p, finalPath, root, stop).sha256 == hash) return finalPath;
    return fail(QObject::tr("An existing file or receipt changed; nothing was replaced."));
  }
  {
    QFile note{stage.filePath(QString::fromLatin1(receiptName))};
    const auto bytes = QJsonDocument{record}.toJson(QJsonDocument::Compact);
    if(bytes.size() > receiptLimit || !note.open(QIODevice::NewOnly | QIODevice::WriteOnly)
       || note.write(bytes) != bytes.size() || !note.flush()) return fail(QObject::tr("Cannot stage the media receipt."));
  }
  if(providerFolder(p, root, false) != provider || QFileInfo{stage.path()}.canonicalFilePath() != stage.path())
  {
    stage.setAutoRemove(false);
    return fail(QObject::tr("User Library location changed during import."));
  }
  if(stop.stop_requested()) return cancelled();
  if(!QDir{}.rename(stage.path(), target)) return fail(QObject::tr("Cannot publish the selected media and its receipt."));
  stage.setAutoRemove(false);
  return finalPath;
}
}
