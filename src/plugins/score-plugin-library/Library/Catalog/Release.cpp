#include <Library/Catalog/Release.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QtEndian>

#ifdef SCORE_CATALOG_OPENSSL
#include <openssl/evp.h>
#endif

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

#ifndef SCORE_CATALOG_PUBLIC_KEYS
#define SCORE_CATALOG_PUBLIC_KEYS ""
#endif
#ifndef SCORE_CATALOG_HTTPS_BASE
#define SCORE_CATALOG_HTTPS_BASE ""
#endif

namespace Library::CatalogRelease
{
namespace
{
constexpr int channelLimit = 8192, directoryLimit = 256 * 1024, shardLimit = 16 * 1024 * 1024;
constexpr int catalogLimit = 64 * 1024 * 1024, maxRows = 100000, maxShards = 128;
constexpr int maxSequence = std::numeric_limits<int>::max();

bool hex(const QByteArray& s, qsizetype n)
{
  return s.size() == n && std::all_of(s.begin(), s.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}

QList<QByteArray> pins()
{
  auto keys = QByteArray(SCORE_CATALOG_PUBLIC_KEYS).split(',');
  if(keys.size() > 8)
    return {};
  for(auto& key : keys)
  {
    if(!hex(key, 64))
      return {};
    key = QByteArray::fromHex(key);
  }
  return keys;
}

QString cryptoUnavailable()
{
#ifndef SCORE_CATALOG_OPENSSL
  return QStringLiteral("Catalog update verification was not built (OpenSSL Ed25519 unavailable).");
#else
  if(pins().isEmpty())
    return QStringLiteral("No valid distributor catalog public-key pins configured.");
  return {};
#endif
}

bool verified(const QByteArray& payload, const QByteArray& signature)
{
#ifdef SCORE_CATALOG_OPENSSL
  const auto keys = pins();
  for(const auto& k : keys)
  {
    auto* key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr,
        reinterpret_cast<const unsigned char*>(k.constData()), k.size());
    auto* ctx = EVP_MD_CTX_new();
    const bool ok = key && ctx && EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, key) == 1
        && EVP_DigestVerify(ctx, reinterpret_cast<const unsigned char*>(signature.constData()), signature.size(),
                           reinterpret_cast<const unsigned char*>(payload.constData()), payload.size()) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    if(ok)
      return true;
  }
#else
  Q_UNUSED(payload);
  Q_UNUSED(signature);
#endif
  return false;
}

QUrl origin()
{
  const QUrl u(QStringLiteral(SCORE_CATALOG_HTTPS_BASE), QUrl::StrictMode);
  if(!u.isValid() || u.scheme() != "https" || u.host().isEmpty() || !u.path().endsWith('/')
     || !u.userInfo().isEmpty() || u.hasFragment() || u.hasQuery())
    return {};
  return u;
}

int number(QJsonValue v, int limit)
{
  const double d = v.toDouble(-1.);
  return d >= 1. && d <= limit && d == std::floor(d) ? static_cast<int>(d) : -1;
}

struct Object
{
  QByteArray sha;
  int size{}, rawSize{};
  bool parse(const QJsonValue& v, int limit)
  {
    const auto o = v.toObject();
    sha = o.value("sha256").toString().toLatin1();
    size = number(o.value("size"), limit);
    rawSize = number(o.value("rawSize"), limit);
    return hex(sha, 64) && size > 0 && rawSize > 0;
  }
};

struct Channel
{
  Object index;
  QByteArray payload, sha;
  int size{}, seq{};

  QString parse(const QByteArray& envelope)
  {
    const auto outer = QJsonDocument::fromJson(envelope).object();
    const auto sig = outer.value("signature").toString().toLatin1();
    payload = QByteArray::fromBase64(outer.value("payload").toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if(payload.isEmpty() || !hex(sig, 128) || !verified(payload, QByteArray::fromHex(sig)))
      return QStringLiteral("Catalog channel has an untrusted or invalid Ed25519 signature.");
    const auto doc = QJsonDocument::fromJson(payload).object();
    seq = number(doc.value("sequence"), maxSequence);
    sha = doc.value("catalogSha256").toString().toLatin1();
    size = number(doc.value("catalogSize"), catalogLimit);
    if(doc.value("type").toString() != "org.ossia.score.catalog.channel"
       || number(doc.value("schema"), 1) != 1 || number(doc.value("minReader"), 1) != 1
       || seq < 0 || !hex(sha, 64) || size < 0 || !index.parse(doc.value("index"), directoryLimit))
      return QStringLiteral("Unsupported catalog channel schema, reader version or size limits.");
    return {};
  }
};

QString cachePath(const QString& root)
{
  if(root.isEmpty() || !QDir::isAbsolutePath(root) || !QFileInfo(root).isDir())
    return {};
  const auto assets = QDir(root).absoluteFilePath(QStringLiteral("library-assets"));
  const auto cache = assets + "/catalog";
  if(QFileInfo(assets).isSymLink() || QFileInfo(cache).isSymLink() || QFileInfo(cache + "/objects").isSymLink())
    return {};
  return cache;
}

QByteArray readFile(const QString& path, int limit)
{
  QFile f(path);
  if(!QFileInfo(path).isFile() || !f.open(QIODevice::ReadOnly) || f.size() > limit)
    return {};
  auto bytes = f.read(limit + 1);
  if(bytes.size() > limit || !f.atEnd() || f.error() != QFileDevice::NoError)
    return {};
  return bytes;
}

bool save(const QString& path, QByteArrayView bytes)
{
  if(QFileInfo(path).isSymLink())
    return false;
  QSaveFile f(path);
  return f.open(QIODevice::WriteOnly) && f.write(bytes.data(), bytes.size()) == bytes.size() && f.commit();
}

QString checkedFile(const QString& cache, const Channel& ch)
{
  const QString path = cache + '/' + QString::fromLatin1(ch.sha) + ".json";
  QFile f(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if(QFileInfo(path).isFile() && f.open(QIODevice::ReadOnly) && f.size() == ch.size)
  {
    char buffer[64 * 1024];
    int remaining = ch.size;
    while(remaining > 0)
    {
      const auto n = f.read(buffer, std::min(remaining, static_cast<int>(sizeof(buffer))));
      if(n <= 0)
        return {};
      hash.addData(QByteArrayView(buffer, n));
      remaining -= static_cast<int>(n);
    }
    if(f.atEnd() && hash.result().toHex() == ch.sha)
      return path;
  }
  return {};
}

struct State
{
  Channel channel;
  QByteArray etag;
  QString source;
  int retiredFloor{};

  QString load(const QString& cache, bool allowSignerReplacement = false)
  {
    const QString name = cache + "/state.json";
    if(!QFileInfo::exists(name))
      return {};
    const auto state = QJsonDocument::fromJson(readFile(name, 3 * channelLimit)).object();
    const auto envelope = QByteArray::fromBase64(state.value("channel").toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if(envelope.isEmpty() || envelope.size() > channelLimit)
      return allowSignerReplacement ? QString{} : QStringLiteral("Invalid saved catalog state.");
    etag = state.value("etag").toString().toLatin1();
    source = state.value("source").toString();
    const auto error = channel.parse(envelope);
    if(!error.isEmpty() && allowSignerReplacement)
    {
      retiredFloor = std::max(0, number(QJsonDocument::fromJson(channel.payload).object().value("sequence"), maxSequence));
      channel = {};
      etag.clear();
      source.clear();
      return {};
    }
    return error;
  }
};

bool safeTag(const QByteArray& value)
{
  return !value.isEmpty() && value.size() <= 256 && std::all_of(value.begin(), value.end(), [](char c) {
    return c >= '!' && c <= '~';
  });
}

struct Fetch
{
  QString local, error;
  QUrl base;
  std::stop_token stop;
  QElapsedTimer clock;
  std::unique_ptr<QNetworkAccessManager> manager;
  bool notModified{};
  QByteArray replyTag;

  bool cancelled()
  {
    if(stop.stop_requested() || clock.elapsed() > 120000)
      error = QStringLiteral("Catalog refresh cancelled or timed out.");
    return !error.isEmpty();
  }

  QByteArray get(const QString& relative, int cap, const QByteArray& etag = {})
  {
    if(cancelled())
      return {};
    if(!local.isEmpty())
    {
      auto data = readFile(QDir(local).filePath(relative), cap);
      if(data.isEmpty())
        error = QStringLiteral("Missing, unreadable or oversized release file: ") + relative;
      return data;
    }
    if(!manager)
      manager = std::make_unique<QNetworkAccessManager>();
    QNetworkRequest req(base.resolved(QUrl(relative)));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setRawHeader("Accept-Encoding", "identity");
    if(safeTag(etag))
      req.setRawHeader("If-None-Match", etag);
    req.setTransferTimeout(15000);
    std::unique_ptr<QNetworkReply> reply(manager->get(req));
    reply->setReadBufferSize(64 * 1024);
    QByteArray data;
    auto drain = [&] {
      if(reply->bytesAvailable() > cap - data.size() || reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > cap)
      {
        error = QStringLiteral("Catalog response exceeds its byte limit.");
        reply->abort();
      }
      else if(error.isEmpty())
        data += reply->readAll();
    };
    QEventLoop loop;
    QTimer cancel;
    QObject::connect(&cancel, &QTimer::timeout, &loop, [&] { if(cancelled()) reply->abort(); });
    QObject::connect(reply.get(), &QNetworkReply::readyRead, &loop, drain);
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    cancel.start(100);
    if(!reply->isFinished())
      loop.exec();
    if(error.isEmpty())
      drain();
    if(!error.isEmpty())
      return {};
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if(reply->error() != QNetworkReply::NoError || (status != 200 && (status != 304 || !safeTag(etag))))
    {
      error = QStringLiteral("Catalog request failed (HTTP %1): %2").arg(status).arg(reply->errorString());
      return {};
    }
    notModified = status == 304;
    replyTag = reply->rawHeader("ETag");
    return data;
  }
};

QByteArray object(Fetch& source, const QString& cache, const Object& ref)
{
  const auto relative = QStringLiteral("objects/") + QString::fromLatin1(ref.sha);
  const auto path = cache + '/' + relative;
  auto blob = readFile(path, ref.size);
  const auto valid = [&] {
    return blob.size() == ref.size && QCryptographicHash::hash(blob, QCryptographicHash::Sha256).toHex() == ref.sha;
  };
  const bool hit = valid();
  if(!hit)
  {
    blob = source.get(relative, ref.size);
    if(!source.error.isEmpty())
      return {};
    if(!valid())
    {
      source.error = QStringLiteral("Catalog object digest or length mismatch: ") + relative;
      return {};
    }
  }
  QByteArray framed(4, Qt::Uninitialized);
  qToBigEndian<quint32>(quint32(ref.rawSize), framed.data());
  framed += blob;
  const auto raw = qUncompress(framed);
  if(raw.size() != ref.rawSize)
  {
    source.error = QStringLiteral("Invalid or oversized compressed catalog object.");
    return {};
  }
  if(!hit && !save(path, blob))
  {
    source.error = QStringLiteral("Cannot store verified catalog object.");
    return {};
  }
  return raw;
}

bool validRows(const QByteArray& raw, QSet<QString>& ids)
{
  if(!raw.startsWith('[') || !raw.endsWith(']'))
    return false;
  const auto rows = QJsonDocument::fromJson(raw).array();
  if(rows.isEmpty() || rows.size() + ids.size() > maxRows)
    return false;
  for(const auto& value : rows)
  {
    const auto row = value.toObject();
    const auto id = row.value("id").toString();
    const auto kind = row.value("kind").toString();
    if((kind != "preset" && kind != "dataset" && kind != "candidate")
       || id.isEmpty() || id.size() > 255 || id.startsWith('-') || ids.contains(id)
       || row.value("name").toString().trimmed().isEmpty())
      return false;
    for(QChar c : id)
      if(!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-')
        return false;
    ids.insert(id);
  }
  return true;
}

Result activate(const QString& root, Fetch& source)
{
  const auto cache = cachePath(root);
  if(cache.isEmpty() || !QDir().mkpath(cache + "/objects"))
    return {{}, QStringLiteral("Cannot open catalog cache under this library root.")};
  QLockFile lock(cache + "/refresh.lock");
  lock.setStaleLockTime(0);
  if(!lock.tryLock(0))
    return {{}, QStringLiteral("Another catalog refresh is active.")};
  State old;
  if(auto error = old.load(cache, true); !error.isEmpty())
    return {{}, error};
  const auto current = old.channel.seq > 0 ? checkedFile(cache, old.channel) : QString{};
  const auto url = source.base.toString(QUrl::FullyEncoded);
  source.clock.start();
  const auto envelope = source.get(QStringLiteral("channel.json"), channelLimit,
      !current.isEmpty() && old.source == url ? old.etag : QByteArray{});
  if(!source.error.isEmpty())
    return {{}, source.error};
  if(source.notModified)
    return {current, {}};
  const auto etag = safeTag(source.replyTag) ? QString::fromLatin1(source.replyTag) : QString{};
  Channel next;
  if(auto error = next.parse(envelope); !error.isEmpty())
    return {{}, error};
  if(next.seq <= old.retiredFloor || next.seq < old.channel.seq
     || (next.seq == old.channel.seq && next.payload != old.channel.payload))
    return {{}, QStringLiteral("Rejected stale release or conflicting catalog sequence.")};
  const auto finalPath = cache + '/' + QString::fromLatin1(next.sha) + ".json";
  if(QFileInfo(finalPath).isSymLink())
    return {{}, QStringLiteral("Unsafe catalog cache file.")};
  if(current.isEmpty() || old.channel.payload != next.payload)
  {
    auto directory = QJsonDocument::fromJson(object(source, cache, next.index)).object();
    if(!source.error.isEmpty())
      return {{}, source.error};
    const auto header = directory.value("header").toString().toUtf8();
    const auto stub = QJsonDocument::fromJson(header + "]}").object();
    const auto list = directory.value("shards");
    if(number(directory.value("schema"), 1) != 1 || !header.endsWith(",\"items\":[")
       || number(stub.value("schema"), 1) != 1 || !stub.value("items").isArray()
       || !list.isArray() || list.toArray().size() > maxShards)
      return {{}, QStringLiteral("Invalid catalog index directory.")};
    QSaveFile out(finalPath);
    if(!out.open(QIODevice::WriteOnly))
      return {{}, out.errorString()};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    int size = 0;
    const auto append = [&](QByteArrayView bytes) {
      if(bytes.size() > next.size - size || out.write(bytes.data(), bytes.size()) != bytes.size())
        return false;
      hash.addData(bytes);
      size += bytes.size();
      return true;
    };
    if(!append(header))
      return {{}, QStringLiteral("Cannot write catalog header within its byte limit.")};
    QSet<QString> ids;
    const auto shards = list.toArray();
    int wireBudget = catalogLimit + 1024 * 1024;
    for(const auto& v : shards)
    {
      Object ref;
      if(!ref.parse(v, shardLimit) || ref.rawSize - 2 > next.size - size || ref.size > wireBudget)
        return {{}, QStringLiteral("Invalid catalog shard limits.")};
      wireBudget -= ref.size;
      if(source.cancelled())
        return {{}, source.error};
      const auto raw = object(source, cache, ref);
      if(!source.error.isEmpty())
        return {{}, source.error};
      if(!ids.isEmpty() && !append(","))
        return {{}, QStringLiteral("Cannot append catalog shard.")};
      if(!validRows(raw, ids) || !append(QByteArrayView(raw).sliced(1, raw.size() - 2)))
        return {{}, QStringLiteral("Invalid catalog rows or assembled size limit exceeded.")};
    }
    if(!append("]}") || size != next.size || hash.result().toHex() != next.sha)
      return {{}, QStringLiteral("Assembled catalog digest or length mismatch.")};
    if(!out.commit())
      return {{}, out.errorString()};
  }
  if(source.cancelled())
    return {{}, source.error};
  const QJsonObject state{{"channel", QString::fromLatin1(envelope.toBase64())}, {"etag", etag}, {"source", url}};
  if(!save(cache + "/state.json", QJsonDocument(state).toJson(QJsonDocument::Compact)))
    return {{}, QStringLiteral("Could not activate verified catalog; previous state was retained.")};
  return {finalPath, {}};
}
}

QString updateUnavailableReason()
{
  if(auto reason = cryptoUnavailable(); !reason.isEmpty())
    return reason;
  if(origin().isEmpty())
    return QStringLiteral("No approved distributor HTTPS catalog origin configured.");
  return {};
}

Result checkedIndex(const QString& root)
{
  const auto cache = cachePath(root);
  if(cache.isEmpty() || !QFileInfo::exists(cache + "/state.json"))
    return {};
  if(auto error = cryptoUnavailable(); !error.isEmpty())
    return {{}, error};
  State state;
  if(auto error = state.load(cache); !error.isEmpty())
    return {{}, error};
  const auto path = checkedFile(cache, state.channel);
  if(path.isEmpty())
    return {{}, QStringLiteral("Cached catalog is missing or damaged.")};
  return {path, {}};
}

Result refresh(const QString& root, std::stop_token stop)
{
  if(auto error = updateUnavailableReason(); !error.isEmpty())
    return {{}, error};
  Fetch fetch;
  fetch.base = origin();
  fetch.stop = stop;
  return activate(root, fetch);
}

Result refreshDirectory(const QString& root, const QString& directory, std::stop_token stop)
{
  if(auto error = cryptoUnavailable(); !error.isEmpty())
    return {{}, error};
  if(directory.isEmpty() || !QFileInfo(directory).isDir())
    return {{}, QStringLiteral("Invalid local release directory.")};
  Fetch fetch;
  fetch.local = QDir(directory).absolutePath();
  fetch.stop = stop;
  return activate(root, fetch);
}
}
