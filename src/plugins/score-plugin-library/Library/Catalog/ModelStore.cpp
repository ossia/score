#include "ModelStore.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QDateTime>
#include <QTimer>

#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>

#if SCORE_MODEL_STORE_LIBARCHIVE
#include <archive.h>
#include <archive_entry.h>
#endif

namespace Library::ModelStore
{
namespace
{
const QString jobs = QStringLiteral("library-assets/jobs");
const QString layouts = QStringLiteral("library-assets/layouts/");
const QString pack = QStringLiteral("packages/library-explorer");
const QByteArray owner = "ossia score: managed Discover preset package v1\n";
constexpr qint64 metadataLimit = 16 * 1024 * 1024;
constexpr qint64 fileLimit = 128LL * 1024 * 1024 * 1024;
constexpr qint64 blockSize = 256 * 1024;
struct Failure { QString message; };
void need(bool ok, const QString& message)
{
  if(!ok) throw Failure{message};
}
void checkpoint(std::stop_token stop) { need(!stop.stop_requested(), "Cancelled"); }
QByteArray json(const QJsonObject& o) { return QJsonDocument{o}.toJson(QJsonDocument::Compact); }
QString digest(QByteArrayView data)
{
  return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}
bool isDigest(const QString& s)
{
  static const QRegularExpression pattern{"\\A[0-9a-f]{64}\\z"};
  return pattern.match(s).hasMatch();
}
QString idOf(const QJsonObject& o)
{
  static const QRegularExpression pattern{"\\A[a-z0-9][a-z0-9-]{0,119}\\z"};
  const auto id = o.value("id").toString();
  need(pattern.match(id).hasMatch(), "Invalid catalog ID");
  return id;
}
QStringList components(const QString& p)
{
  static const QRegularExpression bad{R"([<>:"\\|?*\x00-\x1f\x7f])"};
  static const QRegularExpression device{R"(\A(con|prn|aux|nul|conin\$|conout\$|(com|lpt)[1-9¹²³])(\.|\z))",
                                          QRegularExpression::CaseInsensitiveOption};
  need(p.size() <= 4096 && !bad.match(p).hasMatch(), "Unsafe path: " + p);
  auto parts = p.split('/');
  for(const auto& s : parts)
    need(!s.isEmpty() && !s.endsWith('.') && !s.endsWith(' ') && s.toUtf8().size() <= 255
             && !device.match(s).hasMatch(), "Unsafe path: " + p);
  return parts;
}
bool link(const QFileInfo& f) { return f.isSymLink() || f.isJunction(); }
QString rootPath(const QString& root)
{
  const QFileInfo f{root};
  need(!root.isEmpty() && f.isAbsolute() && f.isDir() && !link(f), "Choose an existing library directory");
  return f.canonicalFilePath();
}
QString dest(const QString& root, const QString& rel)
{
  auto path = root;
  const auto parts = components(rel);
  for(qsizetype i = 0; i < parts.size(); ++i)
  {
    path += '/' + parts[i];
    QFileInfo f{path};
    need(!link(f) && (!f.exists() || (i + 1 == parts.size() ? (f.isFile() || f.isDir()) : f.isDir())),
         "Unsafe store path: " + path);
  }
  return path;
}
QString directory(const QString& root, const QString& rel)
{
  auto p = dest(root, rel);
  need(QDir{}.mkpath(p), "Cannot create directory: " + p);
  return dest(root, rel);
}
QString source(const QString& packages, const QString& rel, bool directory = false)
{
  auto parts = components(rel);
  need(directory || parts.size() >= 2, "Expected a package-relative source");
  if(packages.isEmpty()) return {};
  const QFileInfo p{packages};
  need(p.isAbsolute(), "Select an absolute packages directory");
  const auto anchor = QFileInfo{p.absoluteFilePath() + '/' + parts.takeFirst()}.canonicalFilePath();
  if(anchor.isEmpty()) return {};
  auto path = anchor;
  for(const auto& s : parts)
  {
    const QFileInfo f{path + '/' + s};
    path = f.canonicalFilePath();
    if(path.isEmpty()) { need(!link(f), "Broken source link: " + rel); return {}; }
    need(path.startsWith(anchor + '/'), "Source escapes selected package: " + rel);
  }
  need(directory ? QFileInfo{path}.isDir() : QFileInfo{path}.isFile(), "Incorrect source file type: " + rel);
  return path;
}
QByteArray smallFile(const QString& path)
{
  QFile f{path};
  need(f.open(QIODevice::ReadOnly), "Cannot read metadata: " + path);
  const auto size = f.size();
  need(size >= 0 && size <= metadataLimit, "Invalid metadata length: " + path);
  const auto b = f.read(size + 1);
  need(b.size() == size, "Metadata changed while reading: " + path);
  return b;
}
QJsonObject readObject(const QString& path)
{
  const auto doc = QJsonDocument::fromJson(smallFile(path));
  need(doc.isObject(), "Invalid JSON record: " + path);
  return doc.object();
}
void save(const QString& path, const QByteArray& bytes)
{
  QSaveFile f{path};
  need(f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit(), "Cannot publish: " + path);
}
void unlinkFile(const QString& path)
{
  if(QFileInfo::exists(path)) need(QFile::remove(path), "Cannot remove: " + path);
}
struct Lock { QString sha; qint64 size; };
Lock locked(const QJsonObject& o)
{
  Lock l{o.value("sha256").toString(), o.value("size").toInteger(-1)};
  need(isDigest(l.sha) && l.size >= 0 && l.size <= fileLimit, "Missing or invalid byte lock");
  return l;
}
QString blobName(const QString& sha) { return "library-assets/blobs/" + sha.left(2) + '/' + sha; }
QUrl https(const QString& s)
{
  const QUrl u{s, QUrl::StrictMode};
  need(u.isValid() && u.scheme() == "https" && !u.host().isEmpty() && u.userInfo().isEmpty()
           && !u.hasFragment() && !u.hasQuery(), "Expected a pinned, credential-free HTTPS origin");
  return u;
}
struct Member
{
  QString path, source;
  Lock bytes;
  QUrl url;
  QJsonObject archive;
};
struct Recipe
{
  QString id, kind, revision, layout;
  QMap<QString, Member> files;
  QSet<QString> dirs;
  QByteArray preset;
};
Recipe recipe(const QJsonObject& item)
{
  Recipe r;
  r.id = idOf(item);
  components(r.id);
  need(item.value("blockers").isArray() && item.value("blockers").toArray().isEmpty(), "This entry has unresolved blockers");
  r.kind = item.value("kind").toString();
  need(r.kind == "preset" || r.kind == "dataset", "Not an installable catalog item");
  need(json(item).size() <= metadataLimit, "Oversized manifest");
  QHash<QString, QString> spellings;
  QHash<QString, qint64> lengths;
  const auto members = item.value("members").toArray();
  need(!members.isEmpty() && members.size() <= 100000, "Invalid layout member count");
  for(const auto& v : members)
  {
    auto o = v.toObject();
    Member m{o.value("path").toString(), o.value("source").toString(), locked(o), {}, o.value("archive").toObject()};
    if(!m.source.isEmpty()) need(components(m.source).size() >= 2, "Missing source package");
    if(o.contains("url")) m.url = https(o.value("url").toString());
    if(o.contains("archive"))
    {
      need(!m.archive.isEmpty() && m.url.isEmpty(), "Ambiguous archive route");
      locked(m.archive);
      https(m.archive.value("url").toString());
      components(m.archive.value("member").toString());
      auto format = m.archive.value("format").toString();
      need(format == "tar.gz" || format == "zip", "Unsupported archive format");
    }
    need(!r.files.contains(m.path) && !r.dirs.contains(m.path), "Duplicate layout path: " + m.path);
    QString prefix;
    for(const auto& s : components(m.path))
    {
      if(!prefix.isEmpty()) { need(!r.files.contains(prefix), "File/directory conflict"); r.dirs.insert(prefix); prefix += '/'; }
      prefix += s;
      const auto key = prefix.normalized(QString::NormalizationForm_C).toCaseFolded();
      need(spellings.value(key, prefix) == prefix, "Case-colliding layout paths");
      spellings.insert(key, prefix);
    }
    need(lengths.value(m.bytes.sha, m.bytes.size) == m.bytes.size, "Conflicting blob sizes");
    lengths.insert(m.bytes.sha, m.bytes.size);
    r.files.insert(m.path, m);
  }
  QCryptographicHash hash{QCryptographicHash::Sha256};
  for(const auto& m : r.files)
    hash.addData(QJsonDocument{QJsonArray{m.path, m.bytes.size, m.bytes.sha}}.toJson(QJsonDocument::Compact));
  r.layout = QString::fromLatin1(hash.result().toHex());
  auto seal = [&] {
    r.revision = digest(json({{"id", r.id}, {"kind", r.kind}, {"layout", r.layout},
                              {"preset", r.preset.isNull() ? QString{} : digest(r.preset)}}));
    return r;
  };
  if(r.kind == "dataset") return seal();
  auto preset = item.value("preset").toObject();
  auto key = item.value("factory").toObject();
  need(!key.value("Uuid").toString().isEmpty() && preset.value("Key").toObject() == key
           && preset.value("Name").isString() && preset.value("Preset").isArray() && !preset.contains("PresetData")
           && isDigest(item.value("presetSha256").toString()) && components(item.value("presetPath").toString()).size() >= 2,
       "Invalid catalog preset");
  need(item.value("bindings").isArray(), "Missing preset bindings");
  auto records = preset.value("Preset").toArray();
  QHash<qint64, QJsonObject> bindings;
  const auto specs = item.value("bindings").toArray();
  for(const auto& v : specs)
  {
    const auto b = v.toObject();
    const auto inlet = b.value("inlet").toInteger(-1);
    auto path = b.value("path").toString();
    need(inlet >= 0 && !bindings.contains(inlet) && b.value("value").isString()
             && (r.files.contains(path) || r.dirs.contains(path)), "Invalid or duplicate preset binding");
    bindings.insert(inlet, b);
  }
  QSet<qint64> matched;
  for(qsizetype i = 0; i < records.size(); ++i)
  {
    auto rec = records.at(i).toArray();
    if(rec.size() < 2) continue;
    const auto inlet = rec.at(0).toInteger(-1);
    auto b = bindings.constFind(inlet);
    if(b == bindings.cend()) continue;
    auto value = rec.at(1).toObject();
    need(!matched.contains(inlet) && value.value("String") == b->value("value"), "Preset binding did not match exactly");
    matched.insert(inlet);
    const QString relocated = "<LIBRARY>:" + layouts + r.layout + '/' + b->value("path").toString();
    value["String"] = relocated;
    rec[1] = value;
    records[i] = rec;
  }
  need(matched.size() == bindings.size(), "Missing bound inlet");
  preset["Preset"] = records;
  r.preset = json(preset);
  return seal();
}
bool stream(QFile& in, const Lock& l, std::stop_token stop, QIODevice* out = nullptr)
{
  if(!in.open(QIODevice::ReadOnly) || in.size() != l.size) return false;
  QCryptographicHash hash{QCryptographicHash::Sha256};
  std::array<char, blockSize> block;
  qint64 left = l.size;
  while(left > 0)
  {
    checkpoint(stop);
    const auto n = in.read(block.data(), std::min(left, blockSize));
    if(n <= 0) return false;
    hash.addData(QByteArrayView{block.data(), n});
    if(out) need(out->write(block.data(), n) == n, "Failed to write staged bytes");
    left -= n;
  }
  char more;
  checkpoint(stop);
  return in.read(&more, 1) == 0 && hash.result().toHex() == l.sha.toLatin1();
}
bool matches(const QString& path, const Lock& l, std::stop_token stop)
{
  QFile f{path};
  return !path.isEmpty() && QFileInfo{path}.isFile() && stream(f, l, stop);
}
const auto immutable = QFileDevice::ReadOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther;
bool writable(const QString& path)
{
  return bool(QFileInfo{path}.permissions() & (QFile::WriteOwner | QFile::WriteGroup | QFile::WriteOther));
}
void copyChecked(const QString& from, const QString& to, const Lock& bytes, std::stop_token stop)
{
  QFile f{from};
  QSaveFile out{to};
  need(out.open(QIODevice::WriteOnly), "Cannot stage: " + to);
  need(stream(f, bytes, stop, &out), "Size or SHA-256 mismatch: " + from);
  f.close();
  need(out.setPermissions(immutable) && out.commit(), "Cannot commit immutable file: " + to);
}
QString checkedBlob(const QString& root, const Member& m)
{
  const auto rel = blobName(m.bytes.sha);
  directory(root, rel.section('/', 0, -2));
  return dest(root, rel);
}
QStorageInfo volume(const QString& path)
{
  auto p = path;
  while(!QFileInfo::exists(p)) p = QFileInfo{p}.absolutePath();
  const QStorageInfo info{p};
  need(info.isValid() && info.isReady(), "Cannot determine available space for: " + path);
  return info;
}
void requireSpace(const QString& path, qint64 bytes)
{
  need(volume(path).bytesAvailable() >= bytes, "Insufficient space on volume for: " + path);
}
bool strongTag(const QByteArray& tag)
{
  if(tag.size() < 2 || tag.size() > 512 || tag.front() != '"' || tag.back() != '"') return false;
  for(auto c : QByteArrayView{tag}.sliced(1, tag.size() - 2))
    if(static_cast<unsigned char>(c) < 0x21 || c == '"' || c == 0x7f) return false;
  return true;
}
QString download(const QString& root, const QUrl& origin, const Lock& bytes, std::stop_token stop, qint64& budget)
{
  const QString prefix = jobs + "/transfers/" + bytes.sha;
  directory(root, jobs + "/transfers");
  const auto part = dest(root, prefix + ".part");
  const auto meta = dest(root, prefix + ".json");
  const QJsonObject identity{{"origin", origin.toString(QUrl::FullyEncoded)}, {"size", bytes.size}, {"sha256", bytes.sha}};
  QByteArray tag;
  if(QFileInfo::exists(meta))
  {
    auto record = readObject(meta);
    tag = record.take("etag").toString().toLatin1();
    if(record != identity || !strongTag(tag)) tag.clear();
  }
  if(QFileInfo::exists(part) && QFileInfo{part}.size() == bytes.size && matches(part, bytes, stop)) return part;
  qint64 offset = QFileInfo{part}.size();
  if(offset <= 0 || offset >= bytes.size || tag.isEmpty()) { unlinkFile(part); unlinkFile(meta); offset = 0; }
  if(budget >= 0)
  {
    need(budget >= bytes.size, "Download exceeds reviewed transfer plan; review the plan again");
    budget -= bytes.size;
  }
  requireSpace(part, bytes.size - offset);
  QNetworkAccessManager manager;
  QUrl url = origin;
  int redirects{};
  for(;;)
  {
    checkpoint(stop);
    QNetworkRequest req{url};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setRawHeader("Accept-Encoding", "identity");
    req.setTransferTimeout(30000);
    if(offset) { req.setRawHeader("Range", "bytes=" + QByteArray::number(offset) + "-"); req.setRawHeader("If-Range", tag); }
    std::unique_ptr<QNetworkReply> reply{manager.get(req)};
    reply->setReadBufferSize(blockSize);
    QEventLoop loop;
    QTimer tick;
    QObject::connect(&tick, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply.get(), &QNetworkReply::metaDataChanged, &loop, &QEventLoop::quit);
    QObject::connect(reply.get(), &QIODevice::readyRead, &loop, &QEventLoop::quit);
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    tick.start(100);
    auto status = [&] { return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(); };
    while(!status() && !reply->isFinished()) { checkpoint(stop); loop.exec(); }
    const int code = status();
    if(code >= 300 && code < 400)
    {
      const auto to = url.resolved(reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
      need(++redirects <= 5 && to.isValid() && to.scheme() == "https" && !to.host().isEmpty() && to.userInfo().isEmpty(),
           "Unsafe HTTPS redirect");
      url = to;
      continue;
    }
    if(code == 429 || code == 503)
    {
      const auto retry = reply->rawHeader("Retry-After").left(100);
      throw Failure{"Source temporarily unavailable" + (retry.isEmpty() ? QString{} : ": Retry-After " + QString::fromLatin1(retry))};
    }
    if(code == 401 || code == 403) throw Failure{"Access denied. Supply the verified file locally."};
    auto etag = reply->rawHeader("ETag");
    if(offset)
    {
      const QByteArray range = "bytes " + QByteArray::number(offset) + '-' + QByteArray::number(bytes.size - 1)
                               + '/' + QByteArray::number(bytes.size);
      if(code == 200 || code == 416 || (code == 206 && (etag != tag || reply->rawHeader("Content-Range") != range)))
      {
        unlinkFile(part); unlinkFile(meta);
        offset = 0; tag.clear();
        if(code != 200) { url = origin; continue; }
      }
    }
    need(code == (offset ? 206 : 200), "HTTPS transfer failed (status " + QString::number(code) + ')');
    const auto length = reply->rawHeader("Content-Length");
    bool ok{};
    need(length.isEmpty() || (length.toLongLong(&ok) == bytes.size - offset && ok), "Wrong HTTP content length");
    const auto encoding = reply->rawHeader("Content-Encoding").toLower();
    need(encoding.isEmpty() || encoding == "identity", "Refusing encoded transfer");
    if(!offset && strongTag(etag))
    {
      auto record = identity;
      record["etag"] = QString::fromLatin1(etag);
      save(meta, json(record));
    }
    QFile file{part};
    if(offset)
    {
      std::error_code ec;
      need(std::filesystem::hard_link_count(QFileInfo{part}.filesystemFilePath(), ec) == 1 && !ec,
           "Cannot append to a linked partial download");
    }
    need(file.open(offset ? QIODevice::WriteOnly | QIODevice::Append : QIODevice::WriteOnly | QIODevice::NewOnly)
             && file.size() == offset, "Cannot stage download");
    std::array<char, blockSize> buf;
    qint64 total = offset;
    for(;;)
    {
      checkpoint(stop);
      if(reply->bytesAvailable())
      {
        const auto n = reply->read(buf.data(), std::min(blockSize, bytes.size - total + 1));
        need(n > 0 && n <= bytes.size - total && file.write(buf.data(), n) == n, "Download exceeds lock or write failed");
        total += n;
      }
      else if(reply->isFinished()) break;
      else loop.exec();
    }
    need(file.flush(), "Cannot flush download");
    file.close();
    need(reply->error() == QNetworkReply::NoError && total == bytes.size, "Incomplete HTTPS transfer");
    if(!matches(part, bytes, stop))
    {
      unlinkFile(part); unlinkFile(meta);
      throw Failure{"Downloaded SHA-256 does not match catalog"};
    }
    return part;
  }
}
struct Acquisition
{
  Plan summary;
  QHash<QString, const Member*> missing;
  QHash<QString, QString> local;
};
Acquisition prepare(const Recipe& r, const QString& packages, const QString& root, std::stop_token stop)
{
  Acquisition a;
  QSet<QString> cached;
  for(const auto& m : r.files)
  {
    checkpoint(stop);
    a.summary.logicalBytes += m.bytes.size;
    if(cached.contains(m.bytes.sha)) continue;
    if(!a.missing.contains(m.bytes.sha))
    {
      const auto blob = dest(root, blobName(m.bytes.sha));
      if(matches(blob, m.bytes, stop))
      {
        cached.insert(m.bytes.sha); a.summary.cachedBytes += m.bytes.size;
        if(writable(blob))
        {
          a.missing.insert(m.bytes.sha, &m);
          a.local.insert(m.bytes.sha, blob);
        }
        continue;
      }
      a.missing.insert(m.bytes.sha, &m);
    }
    if(a.local.contains(m.bytes.sha)) continue;
    auto src = m.source.isEmpty() ? QString{} : source(packages, m.source);
    if(!src.isEmpty())
    {
      need(QFileInfo{src}.size() == m.bytes.size, "Selected source has wrong size: " + m.source);
      a.local.insert(m.bytes.sha, src);
      a.missing[m.bytes.sha] = &m;
    }
    else if(!m.url.isEmpty() || !m.archive.isEmpty()) a.missing[m.bytes.sha] = &m;
  }
  QSet<QString> transports;
  QHash<QString, qint64> volumes;
  auto reserve = [&](const QString& path, qint64 size) {
    if(!size) return;
    const auto disk = volume(path);
    auto& sum = volumes[disk.rootPath()];
    sum += size;
    need(sum <= disk.bytesAvailable(), "Insufficient space on volume: " + disk.rootPath());
    a.summary.peakBytes += size;
  };
  for(auto* m : a.missing)
  {
    reserve(dest(root, blobName(m->bytes.sha)), m->bytes.size);
    if(a.local.contains(m->bytes.sha)) continue;
    need(!m->url.isEmpty() || !m->archive.isEmpty(), "Select packages containing: " + m->source);
#if !SCORE_MODEL_STORE_LIBARCHIVE
    need(m->archive.isEmpty(), "This build cannot extract locked archives");
#endif
    const auto route = m->archive.isEmpty() ? m->bytes : locked(m->archive);
    if(!transports.contains(route.sha))
    {
      const auto part = dest(root, jobs + "/transfers/" + route.sha + ".part");
      if(!matches(part, route, stop))
      {
        a.summary.networkBytes += route.size;
        reserve(part, route.size);
      }
      transports.insert(route.sha);
    }
  }
  for(const auto& m : r.files)
  {
    const auto projected = dest(root, layouts + r.layout + '/' + m.path);
    std::error_code ec;
    if(!cached.contains(m.bytes.sha) || !QFileInfo::exists(projected) || writable(projected)
       || !std::filesystem::equivalent(QFileInfo{projected}.filesystemFilePath(),
                                       QFileInfo{dest(root, blobName(m.bytes.sha))}.filesystemFilePath(), ec))
      reserve(projected, m.bytes.size);
  }
  return a;
}
#if SCORE_MODEL_STORE_LIBARCHIVE
void unpack(const QString& root, const QString& path, const QJsonObject& route, const Recipe& r,
            const Acquisition& a, std::stop_token stop)
{
  QMap<QString, const Member*> expected;
  QSet<QString> dirs, seen;
  for(const auto& m : r.files)
  {
    if(m.archive.isEmpty() || m.archive.value("sha256") != route.value("sha256")) continue;
    need(m.archive.value("size") == route.value("size") && m.archive.value("format") == route.value("format"), "Conflicting archive lock");
    auto name = m.archive.value("member").toString();
    need(!expected.contains(name) || expected[name]->bytes.sha == m.bytes.sha, "Conflicting member lock");
    expected[name] = &m;
    while(name.contains('/')) { name = name.section('/', 0, -2); dirs.insert(name); }
  }
  std::unique_ptr<archive, decltype(&archive_read_free)> ar{archive_read_new(), archive_read_free};
  need(bool(ar), "Cannot initialize archive reader");
  if(route.value("format") == "zip") archive_read_support_format_zip(ar.get());
  else { archive_read_support_filter_gzip(ar.get()); archive_read_support_format_tar(ar.get()); }
  QFile input{path};
  need(input.open(QIODevice::ReadOnly) && archive_read_open_fd(ar.get(), input.handle(), blockSize) == ARCHIVE_OK, "Invalid locked archive");
  archive_entry* entry{};
  int status;
  std::array<char, blockSize> buf;
  while((status = archive_read_next_header(ar.get(), &entry)) == ARCHIVE_OK)
  {
    checkpoint(stop);
    auto raw = archive_entry_pathname_utf8(entry);
    need(raw, "Archive contains an invalid pathname");
    auto name = QString::fromUtf8(raw);
    const bool dir = archive_entry_filetype(entry) == AE_IFDIR;
    if(dir && name.endsWith('/')) name.chop(1);
    components(name);
    const auto key = name.normalized(QString::NormalizationForm_C).toCaseFolded();
    need(!seen.contains(key) && !archive_entry_symlink(entry) && !archive_entry_hardlink(entry),
         "Duplicate or linked archive member: " + name);
    seen.insert(key);
    if(dir) { need(dirs.contains(name) && archive_entry_size(entry) == 0, "Unexpected archive directory"); continue; }
    need(expected.contains(name) && archive_entry_filetype(entry) == AE_IFREG && archive_entry_sparse_count(entry) == 0,
         "Unexpected archive member: " + name);
    const auto* m = expected.take(name);
    need(archive_entry_size(entry) == m->bytes.size, "Archive member length mismatch: " + name);
    const bool publish = a.missing.contains(m->bytes.sha) && !a.local.contains(m->bytes.sha);
    std::unique_ptr<QSaveFile> out;
    if(publish)
    {
      const auto blob = checkedBlob(root, *m);
      requireSpace(blob, m->bytes.size);
      out = std::make_unique<QSaveFile>(blob);
      need(out->open(QIODevice::WriteOnly), "Cannot stage archive member");
    }
    QCryptographicHash hash{QCryptographicHash::Sha256};
    qint64 left = m->bytes.size;
    for(;;)
    {
      checkpoint(stop);
      const auto n = archive_read_data(ar.get(), buf.data(), std::min(blockSize, left + 1));
      need(n >= 0 && n <= left, "Archive expansion exceeds lock");
      if(!n) break;
      hash.addData(QByteArrayView{buf.data(), n});
      need(!out || out->write(buf.data(), n) == n, "Cannot write archive member");
      left -= n;
    }
    need(!left && hash.result().toHex() == m->bytes.sha.toLatin1(), "Archive member SHA-256 mismatch");
    if(out) need(out->setPermissions(immutable) && out->commit(), "Cannot publish archive member");
  }
  need(status == ARCHIVE_EOF && expected.isEmpty(), "Invalid or incomplete archive");
}
#endif
void acquire(const Recipe& r, const Acquisition& a, const QString& root, std::stop_token stop, qint64 budget)
{
  QSet<QString> extracted;
  for(auto* m : a.missing)
  {
    checkpoint(stop);
    const auto destBlob = checkedBlob(root, *m);
    requireSpace(destBlob, m->bytes.size);
    const auto src = a.local.value(m->bytes.sha);
    if(!src.isEmpty()) copyChecked(src, destBlob, m->bytes, stop);
    else
    {
      const bool archive = !m->archive.isEmpty();
      const auto route = archive ? locked(m->archive) : m->bytes;
      if(archive && extracted.contains(route.sha)) continue;
      auto part = download(root, archive ? https(m->archive.value("url").toString()) : m->url, route, stop, budget);
      if(archive)
      {
#if SCORE_MODEL_STORE_LIBARCHIVE
        unpack(root, part, m->archive, r, a, stop);
        extracted.insert(route.sha);
#else
        throw Failure{"Archive support is unavailable"};
#endif
      }
      else copyChecked(part, destBlob, m->bytes, stop);
      unlinkFile(part); unlinkFile(dest(root, jobs + "/transfers/" + route.sha + ".json"));
    }
  }
}
QString projection(const QString& root, const Recipe& r) { return dest(root, layouts + r.layout); }
void layoutContents(const QString& dir, const Recipe& r, std::stop_token stop, const QString& prefix = {})
{
  QDirIterator it{dir, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                  QDirIterator::Subdirectories};
  while(it.hasNext())
  {
    checkpoint(stop);
    it.next();
    const auto f = it.fileInfo();
    const QString path = prefix + f.filePath().mid(dir.size() + 1);
    need(!link(f) && (f.isDir() ? r.dirs.contains(path) : f.isFile() && r.files.contains(path)),
         "Unlisted file in layout; install an exact subset: " + path);
  }
}
void makeMember(const QString& root, const QString& dir, const Member& m, std::stop_token stop)
{
  if(m.path.contains('/')) directory(dir, m.path.section('/', 0, -2));
  const auto out = dest(dir, m.path);
  const auto blob = dest(root, blobName(m.bytes.sha));
  if(!QFileInfo::exists(out) && !writable(blob))
  {
    std::error_code ec;
    std::filesystem::create_hard_link(QFileInfo{blob}.filesystemFilePath(), QFileInfo{out}.filesystemFilePath(), ec);
    if(!ec) return;
  }
  requireSpace(out, m.bytes.size);
  copyChecked(blob, out, m.bytes, stop);
}
QString layoutStamp(const QString& root, const Recipe& r)
{
  return dest(root, jobs + "/layouts/" + r.layout + ".json");
}
void materialize(const QString& root, const Recipe& r, std::stop_token stop)
{
  const auto base = directory(root, "library-assets/layouts");
  const auto final = projection(root, r);
  directory(root, jobs + "/layouts");
  const auto stamp = layoutStamp(root, r);
  const QJsonObject identity{{"schema", 1}, {"layout", r.layout}};
  if(QFileInfo::exists(final))
  {
    need(QFileInfo{final}.isDir() && QFileInfo::exists(stamp) && readObject(stamp) == identity,
         "Layout directory is not owned by Discover");
    layoutContents(final, r, stop);
    for(const auto& m : r.files)
    {
      const auto path = dest(final, m.path);
      if(writable(path) || !matches(path, m.bytes, stop)) makeMember(root, final, m, stop);
    }
    return;
  }
  QTemporaryDir stage{base + "/.stage-XXXXXX"};
  need(stage.isValid(), "Cannot create layout staging directory");
  for(const auto& m : r.files)
  {
    checkpoint(stop);
    makeMember(root, stage.path(), m, stop);
  }
  checkpoint(stop);
  save(stamp, json(identity));
  need(QDir{}.rename(stage.path(), final), "Cannot publish immutable layout");
  stage.setAutoRemove(false);
}
bool namespaceOwned(const QString& root)
{
  auto marker = dest(root, pack + "/.discover-managed");
  return QFileInfo{marker}.isFile() && smallFile(marker) == owner;
}
void reserveNamespace(const QString& root)
{
  directory(root, "packages");
  const auto target = dest(root, pack);
  if(!QFileInfo::exists(target))
  {
    QTemporaryDir stage{dest(root, "packages/.discover-XXXXXX")};
    need(stage.isValid(), "Cannot reserve managed package");
    save(dest(stage.path(), ".discover-managed"), owner);
    need(QDir{}.rename(stage.path(), target), "Package namespace already taken");
    stage.setAutoRemove(false);
  }
  need(namespaceOwned(root), "The library-explorer package belongs to someone else");
  directory(root, pack + "/presets");
}
QString presetName(const QString& root, const QString& id)
{
  return dest(root, pack + "/presets/" + id + ".scp");
}
QString receiptName(const QString& root, const QString& id)
{
  return dest(root, jobs + "/receipts/" + id + ".json");
}
QString pendingName(const QString& root, const QString& id)
{
  return dest(root, jobs + "/pending/" + id + ".json");
}
QString manifestName(const QString& root, const QString& rev)
{
  need(isDigest(rev), "Invalid receipt revision");
  return dest(root, jobs + "/manifests/" + rev + ".json");
}
void checkReceipt(const QJsonObject& record, const QString& id)
{
  const bool preset = record.value("kind") == "preset";
  need(record.value("schema") == 1 && idOf(record) == id && isDigest(record.value("revision").toString())
           && isDigest(record.value("layout").toString()) && (preset || record.value("kind") == "dataset")
           && (!preset || isDigest(record.value("presetSha256").toString())), "Invalid managed receipt");
}
QJsonObject receipt(const QString& root, const QString& id)
{
  const auto path = receiptName(root, id);
  if(!QFileInfo::exists(path)) return {};
  const auto rec = readObject(path);
  checkReceipt(rec, id);
  return rec;
}
QJsonObject frozen(const QString& root, const QJsonObject& rec)
{
  need(!rec.isEmpty(), "No managed revision");
  const auto rev = rec.value("revision").toString();
  const auto item = QJsonDocument::fromJson(smallFile(manifestName(root, rev))).object();
  need(item.value("id") == rec.value("id") && recipe(item).revision == rev, "Damaged revision lock");
  return item;
}
QString activeHash(const QString& root, const QString& id)
{
  const auto path = presetName(root, id);
  return QFileInfo::exists(path) ? digest(smallFile(path)) : QString{};
}
void setReceipt(const QString& root, const QString& id, const QJsonObject& rec)
{
  const auto path = receiptName(root, id);
  if(rec.isEmpty()) unlinkFile(path);
  else save(path, json(rec));
}
QStringList reconcile(const QString& root)
{
  QStringList unresolved;
  const auto dir = dest(root, jobs + "/pending");
  for(const auto& name : QDir{dir}.entryList({"*.json"}, QDir::Files | QDir::System | QDir::Hidden))
  try
  {
    const auto id = name.chopped(5);
    const auto path = pendingName(root, id);
    const auto txn = readObject(path);
    need(txn.value("schema") == 1 && idOf(txn) == id && namespaceOwned(root), "Invalid preset journal");
    const auto old = txn.value("old").toObject(), next = txn.value("next").toObject();
    if(!old.isEmpty()) checkReceipt(old, id);
    if(!next.isEmpty()) checkReceipt(next, id);
    const auto before = txn.value("before").toString(), after = next.value("presetSha256").toString();
    need((before.isEmpty() || before == old.value("presetSha256").toString())
             && (!old.isEmpty() || !next.isEmpty()), "Invalid journal transition");
    const auto current = receipt(root, id);
    need(current == old || current == next, "Receipt changed during interrupted publication");
    const auto actual = activeHash(root, id);
    if(actual == after) setReceipt(root, id, next);
    else if(actual == before) setReceipt(root, id, old);
    else throw Failure{"Published preset changed during interruption; retained journal and original: " + id};
    unlinkFile(path);
  }
  catch(const Failure& f)
  {
    unresolved.append(f.message);
  }
  return unresolved;
}
void discard(const QString& path)
{
  if(QFile::remove(path) || !QFileInfo::exists(path)) return;
  QFile::setPermissions(path, QFile::permissions(path) | QFile::WriteOwner);
  QFile::remove(path);
}
QStringList entries(const QString& dir, const QString& pattern, QDir::Filters kind)
{
  return QDir{dir}.entryList({pattern}, kind | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
}
void sweep(const QString& root)
{
  const auto purge = [&](const QString& rel, const QString& pattern) {
    const auto dir = dest(root, rel);
    for(const auto& name : entries(dir, pattern, QDir::Dirs))
      if(const QFileInfo f{dir + '/' + name}; !link(f)) QDir{f.filePath()}.removeRecursively();
  };
  purge("library-assets/layouts", ".stage-*");
  const auto transfers = dest(root, jobs + "/transfers");
  const auto expiry = QDateTime::currentDateTimeUtc().addDays(-7);
  for(const auto& name : entries(transfers, "*", QDir::Files))
    if(const QFileInfo f{transfers + '/' + name}; !link(f) && f.lastModified().toUTC() < expiry)
      discard(f.filePath());
  const auto blobs = dest(root, "library-assets/blobs");
  for(const auto& shard : entries(blobs, "*", QDir::Dirs))
  {
    const auto dir = dest(root, "library-assets/blobs/" + shard);
    for(const auto& name : entries(dir, "*", QDir::Files))
      if(!isDigest(name)) discard(dest(dir, name));
  }
  purge("packages", ".discover-*");
}
struct Writer
{
  QLockFile lock;
  QStringList unresolved;
  explicit Writer(const QString& root, bool required = true)
      : lock{(directory(root, jobs), dest(root, jobs + "/writer.lock"))}
  {
    lock.setStaleLockTime(0);
    const bool held = lock.tryLock(0);
    need(held || !required, "Another writer is using this library");
    if(!held) return;
    unresolved = reconcile(root);
    try { sweep(root); }
    catch(const Failure&) { }
  }
};
struct References
{
  QSet<QString> revisions, layouts, blobs, routes;
  void add(const QString& root, const QJsonObject& rec)
  {
    revisions.insert(rec.value("revision").toString());
    layouts.insert(rec.value("layout").toString());
    const auto r = recipe(frozen(root, rec));
    for(const auto& m : r.files)
    {
      blobs.insert(m.bytes.sha);
      routes.insert(m.bytes.sha);
      if(!m.archive.isEmpty()) routes.insert(locked(m.archive).sha);
    }
  }
};
void collectGarbage(const QString& root, const References& removed)
{
  References keep;
  const auto receipts = dest(root, jobs + "/receipts");
  for(const auto& name : entries(receipts, "*.json", QDir::Files))
    keep.add(root, receipt(root, name.chopped(5)));
  const auto pending = dest(root, jobs + "/pending");
  for(const auto& name : entries(pending, "*.json", QDir::Files))
  {
    const auto txn = readObject(pendingName(root, name.chopped(5)));
    for(const auto& key : {"old", "next"})
      if(const auto rec = txn.value(key).toObject(); !rec.isEmpty()) keep.add(root, rec);
  }
  const auto stamps = dest(root, jobs + "/layouts");
  for(const auto& name : entries(stamps, "*.json", QDir::Files))
  {
    const auto layout = name.chopped(5);
    if(!isDigest(layout) || keep.layouts.contains(layout)) continue;
    const auto dir = dest(root, layouts + layout);
    if(QFileInfo{dir}.isDir())
    {
      const auto trash = dest(root, layouts + ".stage-" + layout);
      need(!QFileInfo::exists(trash) && QDir{}.rename(dir, trash), "Cannot retire layout: " + layout);
      unlinkFile(dest(stamps, name));
      QDir{trash}.removeRecursively();
    }
    else unlinkFile(dest(stamps, name));
  }
  const auto blobs = dest(root, "library-assets/blobs");
  for(const auto& shard : entries(blobs, "*", QDir::Dirs))
  {
    const auto dir = dest(root, "library-assets/blobs/" + shard);
    for(const auto& name : entries(dir, "*", QDir::Files))
      if(isDigest(name) && !keep.blobs.contains(name)) discard(dest(dir, name));
    QDir{blobs}.rmdir(shard);
  }
  const auto manifests = dest(root, jobs + "/manifests");
  for(const auto& name : entries(manifests, "*.json", QDir::Files))
    if(isDigest(name.chopped(5)) && !keep.revisions.contains(name.chopped(5))) discard(dest(manifests, name));
  for(const auto& sha : removed.routes)
    if(!keep.routes.contains(sha))
      for(const auto& suffix : {".part", ".json"})
        discard(dest(root, jobs + "/transfers/" + sha + suffix));
}
QString checkPointer(const QString& root, const QString& id, const QJsonObject& old)
{
  const auto before = activeHash(root, id);
  need(before.isEmpty() || (!old.isEmpty() && before == old.value("presetSha256").toString()),
       "Refusing to replace an unrelated or edited preset: " + id);
  return before;
}
void publish(const QString& root, const QString& id, const QJsonObject& old, const QJsonObject& next,
             const QByteArray& preset)
{
  need(!QFileInfo::exists(pendingName(root, id)), "Publication requires recovery: " + id);
  directory(root, jobs + "/receipts");
  if(old.value("kind") == "dataset" || next.value("kind") == "dataset")
  {
    setReceipt(root, id, next);
    return;
  }
  need(namespaceOwned(root), "Managed namespace is missing");
  const auto before = checkPointer(root, id, old);
  directory(root, jobs + "/pending");
  const auto pending = pendingName(root, id);
  save(pending, json({{"schema", 1}, {"id", id}, {"old", old}, {"next", next}, {"before", before}}));
  if(next.isEmpty()) unlinkFile(presetName(root, id));
  else if(before != next.value("presetSha256").toString()) save(presetName(root, id), preset);
  setReceipt(root, id, next);
  unlinkFile(pending);
}
QString installLocked(const QString& root, const QString& packages, const QJsonObject& item, std::stop_token stop, qint64 budget)
{
  const auto r = recipe(item);
  need(!QFileInfo::exists(pendingName(root, r.id)), "Publication requires recovery: " + r.id);
  const auto old = receipt(root, r.id);
  need(old.isEmpty() || old.value("kind") == r.kind, "Item kind changed; refusing to replace managed item");
  if(r.kind == "preset") { reserveNamespace(root); checkPointer(root, r.id, old); }
  const auto a = prepare(r, packages, root, stop);
  need(budget < 0 || a.summary.networkBytes <= budget, "Download exceeds reviewed transfer plan; review the plan again");
  acquire(r, a, root, stop, budget);
  materialize(root, r, stop);
  directory(root, jobs + "/manifests");
  const auto manifest = manifestName(root, r.revision);
  save(manifest, json(item));
  QJsonObject rec{{"schema", 1}, {"id", r.id}, {"kind", r.kind}, {"revision", r.revision}, {"layout", r.layout}};
  if(r.kind == "preset") rec["presetSha256"] = digest(r.preset);
  checkpoint(stop);
  publish(root, r.id, old, rec, r.preset);
  return r.kind == "preset" ? presetName(root, r.id) : projection(root, r);
}
template <typename F> Result result(F fn)
{
  try { return {fn(), {}}; }
  catch(const Failure& f) { return {{}, f.message}; }
}
}

Plan plan(const QJsonObject& item, const QString& packages, const QString& libraryRoot, std::stop_token stop)
{
  try
  {
    checkpoint(stop);
    const auto r = recipe(item);
    const auto a = prepare(r, packages, rootPath(libraryRoot), stop);
    for(auto it = a.local.begin(); it != a.local.end(); ++it)
      need(matches(it.value(), a.missing[it.key()]->bytes, stop), "Selected source SHA-256 does not match: " + it.value());
    return a.summary;
  }
  catch(const Failure& f) { Plan p; p.error = f.message; return p; }
}
Plan repairPlan(const QJsonObject& item, const QString& packages, const QString& libraryRoot, std::stop_token stop)
{
  try
  {
    const auto root = rootPath(libraryRoot);
    return plan(frozen(root, receipt(root, idOf(item))), packages, root, stop);
  }
  catch(const Failure& f) { Plan p; p.error = f.message; return p; }
}
Result install(const QJsonObject& item, const QString& packages, const QString& libraryRoot, std::stop_token stop, qint64 budget)
{
  return result([&] {
    checkpoint(stop);
    const auto root = rootPath(libraryRoot);
    Writer writer{root};
    return installLocked(root, packages, item, stop, budget);
  });
}
Result existing(const QJsonObject& item, const QString& packages, std::stop_token stop)
{
  return result([&] {
    checkpoint(stop);
    const auto r = recipe(item);
    QHash<QString, QString> resolved;
    QString base;
    for(const auto& m : r.files)
    {
      checkpoint(stop);
      const auto path = source(packages, m.source);
      need(matches(path, m.bytes, stop), "External member missing or changed: " + m.source);
      resolved.insert(m.path, path);
      if(r.kind == "dataset")
      {
        need(path.endsWith('/' + m.path), "Install the dataset subset to obtain its exact layout");
        const auto dir = path.chopped(m.path.size() + 1);
        need(!dir.isEmpty() && (base.isEmpty() || base == dir), "Install the dataset subset to obtain its exact layout");
        base = dir;
      }
    }
    if(r.kind == "dataset") { layoutContents(base, r, stop); return base; }
    const auto specs = item.value("bindings").toArray();
    for(const auto& v : specs)
    {
      const auto b = v.toObject();
      const auto placed = b.value("path").toString(), value = b.value("value").toString();
      const QString libPrefix = QStringLiteral("<LIBRARY>:packages/"), presetPrefix = QStringLiteral("<PRESET>:");
      QString rel;
      if(value.startsWith(libPrefix)) rel = value.sliced(libPrefix.size());
      else if(value.startsWith(presetPrefix))
        rel = QDir::cleanPath(item.value("presetPath").toString().section('/', 0, -2) + '/' + value.sliced(presetPrefix.size()));
      else throw Failure{"Use managed import to relocate this preset's original paths"};
      const auto dir = r.dirs.contains(placed);
      const auto target = source(packages, rel, dir);
      need(!target.isEmpty(), "External binding does not resolve: " + rel);
      if(!dir) need(target == resolved.value(placed), "External binding points to a different file");
      else
      {
        layoutContents(target, r, stop, placed + '/');
        for(auto it = r.files.lowerBound(placed + '/'); it != r.files.end() && it.key().startsWith(placed + '/'); ++it)
          need(resolved.value(it.key()) == target + it.key().sliced(placed.size()), "External directory differs from the locked layout");
      }
    }
    const auto path = source(packages, item.value("presetPath").toString());
    need(!path.isEmpty(), "External preset is missing");
    const auto original = smallFile(path);
    need(digest(original) == item.value("presetSha256").toString()
             && QJsonDocument::fromJson(original).object() == item.value("preset").toObject(), "External preset changed");
    return QDir{packages}.filePath(item.value("presetPath").toString());
  });
}
Result verify(const QJsonObject& item, const QString& libraryRoot, std::stop_token stop)
{
  return result([&] {
    checkpoint(stop);
    const auto root = rootPath(libraryRoot), id = idOf(item);
    const auto rec = receipt(root, id);
    need(!QFileInfo::exists(pendingName(root, id)), "Publication requires recovery");
    const auto r = recipe(frozen(root, rec));
    const auto dir = projection(root, r);
    need(r.layout == rec.value("layout").toString() && QFileInfo{dir}.isDir(), "Managed layout missing or changed");
    layoutContents(dir, r, stop);
    for(const auto& m : r.files)
      need(matches(dest(dir, m.path), m.bytes, stop), "Missing or changed layout file: " + m.path);
    if(r.kind == "dataset") return dir;
    need(namespaceOwned(root) && activeHash(root, id) == digest(r.preset)
             && digest(r.preset) == rec.value("presetSha256").toString(), "Managed preset missing or changed");
    return presetName(root, id);
  });
}
Result repair(const QJsonObject& item, const QString& packages, const QString& libraryRoot, std::stop_token stop, qint64 budget)
{
  return result([&] {
    checkpoint(stop);
    const auto root = rootPath(libraryRoot);
    Writer writer{root};
    return installLocked(root, packages, frozen(root, receipt(root, idOf(item))), stop, budget);
  });
}
Result remove(const QJsonObject& item, const QString& libraryRoot)
{
  return result([&] {
    const auto root = rootPath(libraryRoot), id = idOf(item);
    Writer writer{root};
    const auto old = receipt(root, id);
    need(!old.isEmpty(), "No managed item to remove");
    References removed;
    try { removed.add(root, old); }
    catch(const Failure&) { }
    publish(root, id, old, {}, {});
    try { collectGarbage(root, removed); }
    catch(const Failure&) { }
    return QString{};
  });
}
Result recover(const QString& libraryRoot)
{
  return result([&] {
    const auto root = rootPath(libraryRoot);
    if(!QFileInfo::exists(dest(root, jobs))) return QString{};
    Writer writer{root, QFileInfo::exists(dest(root, jobs + "/pending"))};
    need(writer.unresolved.isEmpty(), writer.unresolved.join('\n'));
    return QString{};
  });
}
bool hasReceipt(const QJsonObject& item, const QString& libraryRoot)
{
  try { return !receipt(rootPath(libraryRoot), idOf(item)).isEmpty(); }
  catch(const Failure&) { return false; }
}
QString installedPath(const QJsonObject& item, const QString& libraryRoot)
{
  return result([&] {
    const auto root = rootPath(libraryRoot), id = idOf(item);
    const auto rec = receipt(root, id);
    if(rec.isEmpty() || QFileInfo::exists(pendingName(root, id)) || recipe(item).revision != rec.value("revision").toString())
      return QString{};
    auto dir = dest(root, layouts + rec.value("layout").toString());
    if(!QFileInfo{dir}.isDir()) return QString{};
    if(rec.value("kind") == "dataset") return dir;
    return namespaceOwned(root) && activeHash(root, id) == rec.value("presetSha256").toString()
               ? presetName(root, id) : QString{};
  }).path;
}
}
