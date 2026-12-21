#include "Original.hpp"

#include <score/tools/ProjectFiles.hpp>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QTemporaryFile>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef Q_OS_LINUX
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#ifdef Q_OS_DARWIN
#include <stdio.h>
#endif

namespace Freesound
{
namespace
{
constexpr int blockSize = 64 * 1024;
constexpr auto schema = "org.ossia.score.freesound.original/1";

bool safeDir(const QString& path, bool create)
{
  const QFileInfo info{path};
  if(info.isSymLink() || info.isJunction())
    return false;
  if(info.exists())
    return info.isDir();
  return create && (QDir{}.mkdir(path) || QFileInfo{path}.isDir())
         && !QFileInfo{path}.isSymLink() && !QFileInfo{path}.isJunction();
}

QString rootLocation(const QString& selected)
{
  QFileInfo target{selected};
  QFileInfo ancestor{target.absolutePath()};
  QStringList missing;
  while(!ancestor.exists())
  {
    if(ancestor.isSymLink() || ancestor.isJunction() || ancestor.isRoot())
      return {};
    missing.prepend(ancestor.fileName());
    ancestor = QFileInfo{ancestor.absolutePath()};
  }
  if(!ancestor.isDir())
    return {};
  QString resolved = ancestor.canonicalFilePath();
  if(resolved.isEmpty())
    return {};
  for(const auto& part : missing)
    resolved = QDir{resolved}.filePath(part);
  return target.isRoot() ? resolved : QDir{resolved}.filePath(target.fileName());
}

struct DirectoryId
{
  quint64 device{}, inode{};
  bool operator==(const DirectoryId&) const = default;
  static DirectoryId get(const QString& path)
  {
#ifdef Q_OS_UNIX
    struct stat st{};
    if(::lstat(QFile::encodeName(path).constData(), &st) == 0 && S_ISDIR(st.st_mode))
      return {quint64(st.st_dev), quint64(st.st_ino)};
#else
    const QFileInfo i{path};
    if(i.isDir() && !i.isSymLink() && !i.isJunction())
      return {1, quint64(i.birthTime().toMSecsSinceEpoch())};
#endif
    return {};
  }
};

struct Layout
{
  QString selected, resolved, media, metadata;
  explicit Layout(const QString& root)
  {
    const auto clean = QDir::cleanPath(root);
    if(!root.contains(QChar::Null) && !root.startsWith(':') && QDir::isAbsolutePath(root)
       && !QDir::fromNativeSeparators(root).split('/').contains(".."))
    {
      selected = clean;
      resolved = rootLocation(selected);
      if(resolved.isEmpty())
        return;
      media = QDir{resolved}.filePath("medias/Freesound");
      metadata = media + "/.metadata";
    }
  }
  bool ready(bool create) const
  {
    if(media.isEmpty() || resolved != rootLocation(selected))
      return false;
    if(create && !QDir{}.mkpath(QFileInfo{resolved}.absolutePath()))
      return false;
    return safeDir(resolved, create)
           && safeDir(QDir{resolved}.filePath("medias"), create)
           && safeDir(media, create) && safeDir(metadata, create);
  }
  auto directories() const
  {
    return std::array{
        DirectoryId::get(resolved), DirectoryId::get(media), DirectoryId::get(metadata)};
  }
  QString file(const QString& name) const { return media + '/' + name; }
  QString primary(qint64 id) const
  {
    return metadata + '/' + QString::number(id) + ".json";
  }
  QString secondary(const QString& name) const
  {
    return metadata + '/' + name + ".score-original.json";
  }
};

bool safeName(const QString& name, const QString& type)
{
  if(name.isEmpty() || name.startsWith('.') || name.endsWith('.') || name.endsWith(' ')
     || QFileInfo{name}.suffix().toLower() != type || name.toUtf8().size() > 232)
    return false;
  for(auto c : name)
    if(c.category() == QChar::Other_Control || c.category() == QChar::Other_Format
       || QStringLiteral("/\\:*?\"<>|").contains(c))
      return false;
  const auto stem = name.section('.', 0, 0).trimmed().toLower();
  return stem != "con" && stem != "nul" && stem != "aux" && stem != "prn"
         && !(
             stem.size() == 4 && (stem.startsWith("com") || stem.startsWith("lpt"))
             && stem[3] >= u'1' && stem[3] <= u'9');
}

QString pilotName(const Sound& s, bool legacy = false)
{
  static const QStringList types{"wav", "aif", "aiff", "flac", "ogg", "mp3", "m4a"};
  auto name = s.name;
  const auto suffix = QFileInfo{name}.suffix();
  if(types.contains(suffix.toLower()))
    name.chop(suffix.size() + 1);
  if(!legacy)
    name = name.mid(std::max(name.lastIndexOf('/'), name.lastIndexOf('\\')) + 1);
  name = score::sanitizeFileName(QStringLiteral("%1 - %2").arg(s.id).arg(name));
  if(!legacy)
    while(name.toUtf8().size() > 180)
      name.chop(1);
  return name + '.' + s.type;
}

QJsonObject identity(const Sound& s)
{
  QUrl artist{QStringLiteral("https://freesound.org")};
  artist.setPath(QStringLiteral("/people/%1/").arg(s.username));
  return {
      {"id", s.id},
      {"name", s.name},
      {"username", s.username},
      {"type", s.type},
      {"license", s.license.toString(QUrl::FullyEncoded)},
      {"url", s.page.toString(QUrl::FullyEncoded)},
      {"creator_url", artist.toString(QUrl::FullyEncoded)},
      {"filesize", s.size}};
}

QString alternateName(const Sound& s, const QString& base)
{
  const auto version = QCryptographicHash::hash(
                           QJsonDocument{identity(s)}.toJson(QJsonDocument::Compact),
                           QCryptographicHash::Sha256)
                           .toHex()
                           .left(16);
  return base.left(base.size() - s.type.size() - 1) + " [" + QString::fromLatin1(version)
         + "]." + s.type;
}

bool present(const QString& path)
{
  const QFileInfo i{path};
  return i.exists() || i.isSymLink() || i.isJunction();
}

bool openRegular(QFile& f)
{
#ifdef Q_OS_UNIX
  const int fd = ::open(
      QFile::encodeName(f.fileName()).constData(),
      O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if(fd < 0)
    return false;
  struct stat st{};
  if(::fstat(fd, &st) == 0 && S_ISREG(st.st_mode)
     && f.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle))
    return true;
  ::close(fd);
  return false;
#else
  const QFileInfo i{f};
  return i.isFile() && !i.isSymLink() && !i.isJunction() && f.open(QIODevice::ReadOnly);
#endif
}

QJsonObject readRecord(const QString& path)
{
  const QFileInfo i{path};
  if(!i.isFile() || i.isSymLink() || i.size() <= 0 || i.size() > blockSize)
    return {};
  QFile f{path};
  if(!openRegular(f))
    return {};
  const auto bytes = f.read(blockSize + 1);
  return bytes.size() <= blockSize ? QJsonDocument::fromJson(bytes).object()
                                   : QJsonObject{};
}

bool matches(const QJsonObject& r, const Sound& s)
{
  if(r.value("schema") != schema || r.value("provider") != "freesound"
     || r.value("variant") != "original" || r.value("bytes").toInteger() != s.size
     || !QDateTime::fromString(r.value("downloaded").toString(), Qt::ISODate).isValid())
    return false;
  const auto credit = r.value("credit").toString();
  if(credit != Original::credits(s)
     && credit != QStringLiteral("%1 — %2\nFreesound: %3\nLicense: %4")
                      .arg(s.name, s.username, s.page.toString(QUrl::FullyEncoded),
                           s.license.toString(QUrl::FullyEncoded)))
    return false;
  const auto sha = r.value("sha256").toString().toLatin1();
  if(sha.size() != 64 || !std::all_of(sha.begin(), sha.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  }))
    return false;
  const auto fields = identity(s);
  for(auto it = fields.begin(); it != fields.end(); ++it)
    if(r.value(it.key()) != it.value())
      return false;
  return true;
}

QString candidate(const Sound& s, const QJsonObject& primary, const Layout& layout)
{
  const auto saved = primary.value("file").toString();
  if(primary.value("id").toInteger() == s.id && safeName(saved, s.type)
     && (!primary.contains("schema") || matches(primary, s)))
    return saved;
  const auto historical = pilotName(s, true);
  if(safeName(historical, s.type) && present(layout.file(historical)))
    return historical;
  return pilotName(s);
}

bool four(const char* p, const char (&value)[5])
{
  return std::memcmp(p, value, 4) == 0;
}

bool audioFile(QFileDevice& f, const QString& type, qint64 size)
{
  if(size < 12 || !f.seek(0))
    return false;
  const auto first = f.read(64);
  if(first.size() < 12)
    return false;
  const char* h = first.constData();
  if(type == "wav" || type == "aif" || type == "aiff")
  {
    const bool wave = type == "wav";
    const bool rf64 = four(h, "RF64") || four(h, "BW64");
    if(wave ? (!(four(h, "RIFF") || rf64) || !four(h + 8, "WAVE"))
            : (!four(h, "FORM") || !(four(h + 8, "AIFF") || four(h + 8, "AIFC"))))
      return false;
    bool format = false, data = false;
    qint64 pos = 12;
    for(int i = 0; i < 4096 && pos <= size - 8; ++i)
    {
      char c[8];
      if(!f.seek(pos) || f.read(c, 8) != 8)
        return false;
      qint64 n
          = wave ? qFromLittleEndian<quint32>(c + 4) : qFromBigEndian<quint32>(c + 4);
      if(wave && rf64 && four(c, "data") && n == 0xffffffff)
        n = size - pos - 8;
      if(n > size - pos - 8)
        return false;
      format |= wave ? four(c, "fmt ") && n >= 16 : four(c, "COMM") && n >= 18;
      data |= wave ? four(c, "data") && n > 0 : four(c, "SSND") && n > 8;
      if(format && data)
        return true;
      pos += 8 + n + (n & 1);
    }
    return false;
  }
  if(type == "flac")
    return size > 42 && four(h, "fLaC") && (h[4] & 127) == 0 && h[5] == 0 && h[6] == 0
           && h[7] == 34;
  if(type == "ogg")
  {
    if(first.size() < 28 || !four(h, "OggS") || h[4] != 0 || !(h[5] & 2))
      return false;
    const int segments = quint8(h[26]);
    if(!segments || !f.seek(27))
      return false;
    const auto lacing = f.read(segments);
    int payload = 0;
    for(const char len : lacing)
      payload += quint8(len);
    if(lacing.size() != segments || payload < 5 || 27 + segments + payload > size)
      return false;
    const auto packet = f.read(std::min(payload, 8));
    return packet.startsWith("\x01vorbis") || packet.startsWith("OpusHead")
           || packet.startsWith("Speex   ")
           || packet.startsWith(
               "\x7f"
               "FLAC");
  }
  if(type == "mp3")
  {
    qint64 pos = 0;
    if(first.startsWith("ID3"))
    {
      if(quint8(h[3]) < 2 || quint8(h[3]) > 4)
        return false;
      for(int i = 6; i <= 9; ++i)
      {
        if(quint8(h[i]) > 127)
          return false;
        pos = (pos << 7) | quint8(h[i]);
      }
      pos += 10 + (h[3] == 4 && (h[5] & 0x10) ? 10 : 0);
    }
    unsigned char b[4];
    return pos < size - 4 && f.seek(pos) && f.read(reinterpret_cast<char*>(b), 4) == 4
           && b[0] == 0xff && (b[1] & 0xe0) == 0xe0 && (b[1] & 0x18) != 0x08
           && (b[1] & 0x06) == 0x02 && (b[2] >> 4) != 0x0f && (b[2] & 0x0c) != 0x0c;
  }
  if(type == "m4a" && four(h + 4, "ftyp"))
  {
    bool audio = false, video = false, media = false;
    int budget = 8192;
    auto boxes = [&](auto&& self, qint64 pos, qint64 end, int depth) -> bool {
      while(pos < end)
      {
        char b[16];
        if(--budget < 0 || end - pos < 8 || !f.seek(pos) || f.read(b, 8) != 8)
          return false;
        quint64 length = qFromBigEndian<quint32>(b);
        int header = 8;
        if(length == 1)
        {
          if(end - pos < 16 || f.read(b + 8, 8) != 8)
            return false;
          length = qFromBigEndian<quint64>(b + 8);
          header = 16;
        }
        else if(length == 0)
          length = end - pos;
        if(length < quint64(header) || length > quint64(end - pos))
          return false;
        const qint64 next = pos + qint64(length);
        if((depth == 0 && four(b + 4, "moov")) || (depth == 1 && four(b + 4, "trak"))
           || (depth == 2 && four(b + 4, "mdia")))
        {
          if(!self(self, pos + header, next, depth + 1))
            return false;
        }
        else if(depth == 3 && four(b + 4, "hdlr") && next - pos - header >= 12)
        {
          if(f.read(b, 12) != 12)
            return false;
          audio |= four(b + 8, "soun");
          video |= four(b + 8, "vide");
        }
        else if(depth == 0 && four(b + 4, "mdat") && length > quint64(header))
          media = true;
        pos = next;
      }
      return true;
    };
    return boxes(boxes, 0, size, 0) && media && audio && !video;
  }
  return false;
}

struct FileStamp
{
#ifdef Q_OS_UNIX
  quint64 device{}, inode{};
  qint64 changed{}, ns{};
  static FileStamp from(const struct stat& s)
  {
#ifdef Q_OS_DARWIN
    const auto t = s.st_ctimespec;
#else
    const auto t = s.st_ctim;
#endif
    return {quint64(s.st_dev), quint64(s.st_ino), qint64(t.tv_sec), qint64(t.tv_nsec)};
  }
  static FileStamp capture(QFile& f)
  {
    struct stat st{};
    return ::fstat(f.handle(), &st) == 0 ? from(st) : FileStamp{};
  }
  bool stillAt(const QString& path) const
  {
    struct stat st{};
    return inode && ::lstat(QFile::encodeName(path).constData(), &st) == 0
           && S_ISREG(st.st_mode) && *this == from(st);
  }
#else
  QDateTime changed, modified, birth;
  static FileStamp capture(QFile& f)
  {
    return {
        f.fileTime(QFileDevice::FileMetadataChangeTime),
        f.fileTime(QFileDevice::FileModificationTime),
        f.fileTime(QFileDevice::FileBirthTime)};
  }
  bool stillAt(const QString& path) const
  {
    const QFileInfo i{path};
    return modified.isValid() && i.isFile() && !i.isSymLink() && !i.isJunction()
           && modified == i.lastModified() && changed == i.metadataChangeTime()
           && birth == i.birthTime();
  }
#endif
  bool operator==(const FileStamp&) const = default;
};

void hashBytes(QCryptographicHash& hash, const char* data, qsizetype size)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
  hash.addData(QByteArrayView(data, size));
#else
  hash.addData(data, size);
#endif
}

bool verified(
    const QString& path, const Sound& s, const QJsonObject& rec,
    std::stop_token stop = {})
{
  const QFileInfo info{path};
  if(stop.stop_requested() || !matches(rec, s) || rec.value("file") != info.fileName()
     || info.isSymLink() || !info.isFile() || info.size() != s.size)
    return false;
  QFile f{path};
  if(!openRegular(f) || !audioFile(f, s.type, s.size) || !f.seek(0))
    return false;
  const auto stamp = FileStamp::capture(f);
  QCryptographicHash hash{QCryptographicHash::Sha256};
  std::array<char, blockSize> buf;
  for(qint64 remaining = s.size; remaining > 0;)
  {
    if(stop.stop_requested())
      return false;
    const auto count = f.read(buf.data(), std::min<qint64>(remaining, buf.size()));
    if(count <= 0)
      return false;
    hashBytes(hash, buf.data(), count);
    remaining -= count;
  }
  return f.atEnd() && hash.result().toHex() == rec.value("sha256").toString().toLatin1()
         && stamp.stillAt(path);
}

bool publish(
    QTemporaryFile& staged, const QString& path, DirectoryId staging,
    DirectoryId destination)
{
  if(!staged.flush())
    return false;
#ifndef Q_OS_UNIX
  if(DirectoryId::get(QFileInfo{path}.absolutePath()) != destination
     || DirectoryId::get(QFileInfo{staged.fileName()}.absolutePath()) != staging)
    return false;
  if(!staged.rename(path))
    return false;
  staged.setAutoRemove(false);
  return true;
#else
  struct Directory
  {
    int fd;
    explicit Directory(const QString& path)
        : fd{::open(
              QFile::encodeName(path).constData(),
              O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)}
    {
    }
    ~Directory()
    {
      if(fd >= 0)
        ::close(fd);
    }
    bool is(DirectoryId expected) const
    {
      struct stat s{};
      return fd >= 0 && ::fstat(fd, &s) == 0
             && DirectoryId{quint64(s.st_dev), quint64(s.st_ino)} == expected;
    }
  };
  const QFileInfo src{staged.fileName()}, dst{path};
  const Directory from{src.absolutePath()}, to{dst.absolutePath()};
  const auto sourceName = QFile::encodeName(src.fileName()),
             destName = QFile::encodeName(dst.fileName());
  struct stat file{}, entry{};
  if(!from.is(staging) || !to.is(destination) || ::fstat(staged.handle(), &file) != 0
     || ::fstatat(from.fd, sourceName.constData(), &entry, AT_SYMLINK_NOFOLLOW) != 0
     || entry.st_ino != file.st_ino || entry.st_dev != file.st_dev)
    return false;
#if defined(Q_OS_LINUX) && defined(SYS_renameat2) && defined(RENAME_NOREPLACE)
  if(::syscall(
         SYS_renameat2, from.fd, sourceName.constData(), to.fd, destName.constData(),
         RENAME_NOREPLACE)
     == 0)
  {
    staged.setAutoRemove(false);
    return true;
  }
#elif defined(Q_OS_DARWIN) && defined(RENAME_EXCL)
  if(::renameatx_np(
         from.fd, sourceName.constData(), to.fd, destName.constData(), RENAME_EXCL)
     == 0)
  {
    staged.setAutoRemove(false);
    return true;
  }
#endif
  return ::linkat(from.fd, sourceName.constData(), to.fd, destName.constData(), 0) == 0;
#endif
}

QString httpError(int status)
{
  switch(status)
  {
    case 401:
      return QObject::tr("Your Freesound session expired. Reconnect and try again.");
    case 403:
      return QObject::tr("Freesound denied permission to download this original.");
    case 404:
    case 410:
      return QObject::tr("This original is no longer available on Freesound.");
    case 429:
      return QObject::tr(
          "Freesound's download limit was reached. Wait before retrying.");
    default:
      return QObject::tr("Freesound did not return a complete original (HTTP %1).")
          .arg(status);
  }
}
}

QString Original::credits(const Sound& s)
{
  return QStringLiteral("%1 by %2\nFreesound: %3\nLicense: %4")
      .arg(
          s.name, s.username, s.page.toString(QUrl::FullyEncoded),
          s.license.toString(QUrl::FullyEncoded));
}

QString
Original::installedPath(const Sound& sound, const QString& root, std::stop_token stop)
{
  const Layout layout{root};
  if(stop.stop_requested() || !Catalog::mayImport(sound) || !layout.ready(false))
    return {};
  const auto primary = readRecord(layout.primary(sound.id));
  const auto name = candidate(sound, primary, layout);
  if(!safeName(name, sound.type))
    return {};
  for(const auto& file : {name, alternateName(sound, pilotName(sound))})
  {
    const auto path = layout.file(file);
    if(verified(path, sound, primary, stop)
       || verified(path, sound, readRecord(layout.secondary(file)), stop))
      return !stop.stop_requested() && layout.ready(false) ? path : QString{};
  }
  return {};
}

Library::MediaCredit
Original::mediaCreditForFile(const QString& file, const QString& root, std::stop_token stop)
{
  const Layout layout{root};
  const QFileInfo i{file};
  if(stop.stop_requested() || !i.isAbsolute()
     || QDir::fromNativeSeparators(file).contains("/../")
     || (i.absolutePath() != layout.media
         && i.absolutePath() != QDir{layout.selected}.filePath("medias/Freesound"))
     || !layout.ready(false) || !i.isFile() || i.isSymLink()
     || !safeName(i.fileName(), i.suffix().toLower()))
    return {};
  const qint64 id = i.fileName().section(" - ", 0, 0).toLongLong();
  auto check = [&](const QString& recPath) -> Library::MediaCredit {
    const auto r = readRecord(recPath);
    Sound s;
    s.id = r.value("id").toInteger();
    s.name = r.value("name").toString();
    s.username = r.value("username").toString();
    s.type = r.value("type").toString();
    s.license = QUrl{r.value("license").toString()};
    s.page = QUrl{r.value("url").toString()};
    s.size = r.value("filesize").toInteger();
    s.duration = r.value("duration").toDouble();
    if(!Catalog::mayImport(s) || !safeName(i.fileName(), s.type) || !verified(file, s, r, stop))
      return {};
    const auto license = Catalog::licenseName(s.license);
    return {credits(s), r.value("sha256").toString().toLatin1(),
            license == u"CC0 1.0" || license == u"CC BY 3.0" || license == u"CC BY 4.0", {}};
  };
  if(id > 0)
    if(auto result = check(layout.primary(id)); !result.credit.isEmpty())
      return result;
  return check(layout.secondary(i.fileName()));
}

struct Original::Transfer
{
  Sound sound;
  Layout layout;
  QByteArray token;
  Completion done;
  QString name;
  QFile existing;
  FileStamp existingStamp;
  std::array<DirectoryId, 3> directories;
  QTemporaryFile staged;
  QCryptographicHash hash{QCryptographicHash::Sha256};
  qint64 received{};
  int redirects{};
  bool accepted{};
  Transfer(const Sound& s, const QString& root, QByteArray t, Completion cb)
      : sound{s}
      , layout{root}
      , token{std::move(t)}
      , done{std::move(cb)}
      , staged{layout.metadata + "/.transfer-XXXXXX"}
  {
  }
};

Original::Original(QObject* parent, QNetworkAccessManager* transport)
    : QObject{parent}
    , m_network{transport ? *transport : *new QNetworkAccessManager{this}}
{
}
Original::~Original()
{
  cancel();
}

void Original::releaseReply()
{
  if(auto* reply = std::exchange(m_reply, nullptr))
  {
    reply->disconnect(this);
    if(reply->isRunning())
      reply->abort();
    reply->deleteLater();
  }
}

void Original::cancel()
{
  releaseReply();
  m_job.reset();
}

void Original::complete(QString path, QString error)
{
  auto done = std::move(m_job->done);
  cancel();
  if(done)
    done(std::move(path), std::move(error));
}

void Original::start(QByteArray token, const Sound& sound, QString root, Completion done)
{
  cancel();
  m_job = std::make_unique<Transfer>(sound, root, std::move(token), std::move(done));
  auto& j = *m_job;
  if(j.token.isEmpty() || !std::all_of(j.token.cbegin(), j.token.cend(), [](char c) {
    return c > 32 && c < 127;
  }))
    return complete({}, tr("Connect to Freesound before getting an original."));
  if(!Catalog::mayImport(sound))
    return complete(
        {}, tr("The sound's source, license, size or format does not permit an original "
               "download."));
  if(!j.layout.ready(true) || !j.staged.open())
    return complete({}, tr("The Freesound library path is unsafe or not writable."));
  const auto primary = readRecord(j.layout.primary(sound.id));
  j.directories = j.layout.directories();
  j.name = candidate(sound, primary, j.layout);
  if(!safeName(j.name, sound.type))
    return complete({}, tr("The original has an unsupported filename."));
  const auto otherRevision = [&](const QJsonObject& r) {
    return r.value("schema") == schema && r.value("file") == j.name
           && !matches(r, sound);
  };
  if(otherRevision(primary) || otherRevision(readRecord(j.layout.secondary(j.name))))
    j.name = alternateName(sound, pilotName(sound));
  else if(
      const auto alt = alternateName(sound, pilotName(sound));
      matches(readRecord(j.layout.secondary(alt)), sound))
    j.name = alt;
  const auto path = j.layout.file(j.name);
  const QFileInfo info{path};
  if(info.isSymLink() || info.isJunction() || (info.exists() && !info.isFile()))
    return complete({}, tr("A link or directory occupies the original's library path."));
  if(info.isFile() && info.size() == sound.size)
  {
    j.existing.setFileName(path);
    if(openRegular(j.existing))
      j.existingStamp = FileStamp::capture(j.existing);
  }
  request(
      QUrl{QStringLiteral("https://freesound.org/apiv2/sounds/%1/download/")
               .arg(sound.id)});
}

void Original::request(const QUrl& url)
{
  QNetworkRequest req{url};
  req.setAttribute(
      QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
  req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
  req.setAttribute(
      QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
  req.setAttribute(
      QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
  req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
  req.setRawHeader("Accept-Encoding", "identity");
  req.setTransferTimeout(30000);
  if(!m_job->token.isEmpty())
    req.setRawHeader("Authorization", QByteArray{"Bearer "} + m_job->token);
  auto* r = m_reply = m_network.get(req);
  r->setReadBufferSize(2 * blockSize);
  connect(r, &QNetworkReply::metaDataChanged, this, &Original::headers);
  connect(r, &QNetworkReply::readyRead, this, &Original::consume);
  connect(r, &QNetworkReply::finished, this, &Original::finished);
}

void Original::headers()
{
  auto* r = m_reply;
  const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if(!status)
    return;
  auto& j = *m_job;
  if(status == 301 || status == 302 || status == 303 || status == 307 || status == 308)
  {
    auto target = r->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
    if(target.isEmpty())
      target = QUrl::fromEncoded(r->rawHeader("Location"), QUrl::StrictMode);
    const auto url = target.isEmpty() ? QUrl{} : r->url().resolved(target);
    if(++j.redirects > 5 || !url.isValid() || url.scheme() != "https"
       || url.host().isEmpty() || url.authority().contains('@') || url.hasFragment()
       || j.received)
      return complete(
          {}, tr("Freesound returned an unsafe or excessive download redirect."));
    if(url.host() != r->url().host() || url.port(443) != r->url().port(443))
      j.token.clear();
    releaseReply();
    j.accepted = false;
    return request(url);
  }
  if(status != 200)
    return complete({}, httpError(status));
  const auto len = r->rawHeader("Content-Length");
  const auto encoding = r->rawHeader("Content-Encoding").trimmed().toLower();
  bool ok = false;
  if((!len.isEmpty() && (len.toLongLong(&ok) != j.sound.size || !ok))
     || (!encoding.isEmpty() && encoding != "identity")
     || r->hasRawHeader("Content-Range"))
    return complete(
        {}, tr("The original's response length or encoding differs from its file "
               "metadata."));
  const auto mime = r->rawHeader("Content-Type").split(';').value(0).trimmed().toLower();
  if(!mime.isEmpty() && !mime.startsWith("audio/") && mime != "application/octet-stream"
     && mime != "binary/octet-stream" && mime != "application/ogg"
     && mime != "application/x-flac")
    return complete(
        {}, tr("Freesound returned a non-audio response instead of an original."));
  j.accepted = true;
}

void Original::consume()
{
  if(!m_job->accepted)
    return;
  auto& j = *m_job;
  std::array<char, blockSize> buf, local;
  while(m_reply->bytesAvailable() > 0)
  {
    const auto n = m_reply->read(buf.data(), buf.size());
    if(n <= 0 || n > j.sound.size - j.received)
      return complete(
          {}, tr("The original exceeded its expected length or could not be read."));
    if(j.staged.write(buf.data(), n) != n)
      return complete(
          {},
          tr("Could not write the original. Check free space and library permissions."));
    if(j.existing.isOpen()
       && (j.existing.read(local.data(), n) != n
           || std::memcmp(local.data(), buf.data(), n)))
      j.existing.close();
    hashBytes(j.hash, buf.data(), n);
    j.received += n;
  }
}

void Original::finished()
{
  auto* r = m_reply;
  if(r->error() != QNetworkReply::NoError)
  {
    const auto status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    return complete(
        {}, status >= 400 ? httpError(status)
                          : tr("The original download was interrupted. Try again."));
  }
  if(!m_job->accepted)
  {
    if(!r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt())
      return complete({}, tr("No HTTP response for the original."));
    QPointer<Original> guard{this};
    headers();
    if(!guard || m_reply != r)
      return;
  }
  if(r->bytesAvailable() > 0)
  {
    QPointer<Original> guard{this};
    consume();
    if(!guard || m_reply != r)
      return;
  }
  auto& j = *m_job;
  if(j.received != j.sound.size || !j.staged.flush()
     || !audioFile(j.staged, j.sound.type, j.received))
    return complete(
        {}, tr("The downloaded bytes do not match the original audio format or size."));
  if(!j.layout.ready(false) || j.layout.directories() != j.directories)
    return complete({}, tr("The library path changed during download."));
  const auto hex = QString::fromLatin1(j.hash.result().toHex());
  auto path = j.layout.file(j.name);
  const QFileInfo info{path};
  const bool adopt = j.existing.isOpen() && j.existing.atEnd() && info.isFile()
                     && !info.isSymLink() && info.size() == j.received
                     && j.existingStamp.stillAt(path);
  j.existing.close();
  const auto primaryPath = j.layout.primary(j.sound.id);
  const auto primary = readRecord(primaryPath);
  QString recPath = primaryPath;
  if(j.name.section(" - ", 0, 0).toLongLong() != j.sound.id
     || (present(primaryPath)
         && !(matches(primary, j.sound) && primary.value("file") == j.name)))
    recPath = j.layout.secondary(j.name);
  if(!adopt && present(path))
  {
    if(present(recPath) || info.isSymLink() || !info.isFile())
      return complete(
          {}, tr("An existing original or its receipt differs. The local file was left "
                 "untouched."));
    j.name = alternateName(j.sound, pilotName(j.sound));
    path = j.layout.file(j.name);
    if(present(path))
      return complete(
          {}, tr("Both original filenames are occupied. No local file was changed."));
    recPath = j.layout.secondary(j.name);
  }
  if(present(recPath))
  {
    const auto rec = readRecord(recPath);
    if(!matches(rec, j.sound) || rec.value("sha256") != hex
       || rec.value("file") != j.name)
      return complete(
          {}, tr("The existing receipt differs. No local file was changed."));
  }
  else
  {
    auto rec = identity(j.sound);
    rec.insert("schema", schema);
    rec.insert("provider", "freesound");
    rec.insert("variant", "original");
    rec.insert("file", j.name);
    rec.insert("sha256", hex);
    rec.insert("bytes", j.received);
    rec.insert("duration", j.sound.duration);
    rec.insert("credit", credits(j.sound));
    rec.insert("downloaded", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    rec.insert("api_terms", "https://freesound.org/help/tos_api/");
    const auto bytes = QJsonDocument{rec}.toJson(QJsonDocument::Indented);
    QTemporaryFile staged{j.layout.metadata + "/.receipt-XXXXXX"};
    if(bytes.size() > blockSize || !staged.open() || staged.write(bytes) != bytes.size()
       || !publish(staged, recPath, j.directories[2], j.directories[2]))
      return complete(
          {},
          tr("Could not commit the original's credit receipt. No audio was published."));
  }
  if(!adopt && !publish(j.staged, path, j.directories[2], j.directories[1]))
    return complete(
        {}, tr("Could not publish the original without replacing a file. Check the "
               "library volume and retry."));
  complete(path, {});
}
}
