#include "DiscoverImport.hpp"

#include "DiscoverAsset.hpp"
#include "LocalMediaFile.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QTimer>

#include <optional>
#include <utility>

namespace Library
{
namespace
{
QString mediaFolder(const QString& root, const DiscoverAsset& asset, bool create)
{
  QString path = canonicalLibraryRoot(root, create);
  for(const QString& part : {QStringLiteral("medias"), QString::fromUtf8(asset.provider),
                             QString::fromUtf8(asset.id), QStringLiteral(".metadata")})
    path = libraryChildFolder(path, part, create);
  return path.isEmpty() ? QString{} : QFileInfo{path}.path();
}

QString receiptPath(const QString& folder, const DiscoverAsset& a)
{
  return folder + QStringLiteral("/.metadata/") + QString::fromUtf8(a.id) + QStringLiteral(".json");
}

QJsonObject provenance(const DiscoverAsset& a)
{
  const auto relativePath = QStringLiteral("medias/%1/%2/%3")
                                .arg(QString::fromUtf8(a.provider), QString::fromUtf8(a.id),
                                     QString::fromUtf8(a.fileName));
  return {{"version", 1}, {"provider", a.provider}, {"id", a.id}, {"name", a.name},
          {"path", relativePath}, {"sourceUrl", a.sourceUrl}, {"downloadUrl", a.downloadUrl},
          {"creator", a.creator}, {"licenseUrl", a.licenseUrl}, {"size", a.size},
          {"sha256", a.sha256}, {"attribution", a.attribution}};
}

bool allowedRedirect(const QUrl& url)
{
  if(!url.isValid() || url.scheme() != QStringLiteral("https") || !url.userInfo().isEmpty()
     || (url.port() != -1 && url.port() != 443))
    return false;
  const auto host = url.host(QUrl::FullyEncoded).toLower();
  for(const QString& domain : {QStringLiteral("hf.co"), QStringLiteral("huggingface.co")})
    if(host == domain || host.endsWith(QStringLiteral(".") + domain))
      return true;
  return false;
}

struct Receipt
{
  enum State { Missing, Managed, Conflict } state;
  qint64 modifiedMs{};
};

Receipt readReceipt(const QString& path, const QJsonObject& expected)
{
  const QFileInfo info{path};
  if(isLinkedEntry(info))
    return {Receipt::Conflict};
  if(!info.exists())
    return {Receipt::Missing};
  constexpr int maxBytes = 16 * 1024;
  if(!info.isFile() || info.size() > maxBytes)
    return {Receipt::Conflict};
  QFile f{path};
  if(!f.open(QIODevice::ReadOnly))
    return {Receipt::Conflict};
  auto obj = QJsonDocument::fromJson(f.read(maxBytes + 1)).object();
  const auto stamp = obj.take(QStringLiteral("modifiedMs"));
  if(!f.atEnd() || !stamp.isDouble() || stamp != QJsonValue{stamp.toInteger()}
     || obj != expected)
    return {Receipt::Conflict};
  return {Receipt::Managed, stamp.toInteger()};
}

bool storeReceipt(const QString& path, QJsonObject expected, qint64 modifiedMs)
{
  const auto old = readReceipt(path, expected);
  if(old.state == Receipt::Conflict)
    return false;
  if(old.state == Receipt::Managed && old.modifiedMs == modifiedMs)
    return true;
  expected.insert(QStringLiteral("modifiedMs"), modifiedMs);
  const auto json = QJsonDocument{expected}.toJson();
  if(old.state == Receipt::Managed)
  {
    QSaveFile f{path};
    return f.open(QIODevice::WriteOnly) && f.write(json) == json.size() && f.commit();
  }
  QTemporaryFile f{path + QStringLiteral(".XXXXXX")};
  if(!f.open() || f.write(json) != json.size() || !f.flush() || !f.rename(path))
    return false;
  f.setAutoRemove(false);
  return true;
}
}

QString DiscoverImport::installedPath(const DiscoverAsset& a, const QString& root)
{
  const auto folder = mediaFolder(root, a, false);
  if(folder.isEmpty())
    return {};
  const QFileInfo file{QDir{folder}, QString::fromUtf8(a.fileName)};
  if(isLinkedEntry(file) || !file.isFile() || !file.isReadable() || file.size() != a.size)
    return {};
  const auto receipt = readReceipt(receiptPath(folder, a), provenance(a));
  if(receipt.state != Receipt::Managed || receipt.modifiedMs != file.lastModified().toMSecsSinceEpoch())
    return {};
  return file.filePath();
}

struct DiscoverImport::Job final : QObject
{
  Job(DiscoverImport& o, const DiscoverAsset& a, const QString& r, Finished cb)
      : QObject{&o}, owner{o}, asset{a}, root{r}, finished{std::move(cb)}
  {
    QTimer::singleShot(0, this, &Job::begin);
  }

  ~Job() override
  {
    releaseReply();
    discardStage();
  }

  void discardStage()
  {
    if(staged && QFileInfo{folder}.canonicalFilePath() != folder)
      staged->setAutoRemove(false);
    staged.reset();
  }

  void releaseReply()
  {
    if(auto* r = std::exchange(reply, nullptr))
    {
      r->disconnect(this);
      if(!r->isFinished())
        r->abort();
      r->deleteLater();
    }
  }

  void finish(QString local, QString error)
  {
    releaseReply();
    discardStage();
    existing.close();
    QTimer::singleShot(0, this, [this, local = std::move(local), error = std::move(error)] {
      auto cb = std::move(finished);
      owner.m_job = nullptr;
      setParent(nullptr);
      deleteLater();
      if(cb)
        cb(local, error);
    });
  }

  void fail(const QString& error) { finish({}, error); }

  void begin()
  {
    folder = mediaFolder(root, asset, true);
    if(folder.isEmpty())
      return fail(tr("Cannot create a safe %1 folder in the selected User Library.")
                      .arg(QString::fromUtf8(asset.provider)));
    file = QDir{folder}.filePath(QString::fromUtf8(asset.fileName));
    receipt = receiptPath(folder, asset);
    if(readReceipt(receipt, record).state == Receipt::Conflict)
      return fail(tr("An unrelated or invalid receipt exists at %1. Move it aside to import.").arg(receipt));
    const QFileInfo info{file};
    if(isLinkedEntry(info) || (info.exists() && (!info.isFile() || info.size() != asset.size)))
      return collision(info.filePath());
    if(info.exists())
    {
      existing.setFileName(info.filePath());
      if(!existing.open(QIODevice::ReadOnly))
        return fail(existing.errorString());
      originalStamp = info.lastModified();
      return verifyExisting();
    }

    const QUrl url{QString::fromUtf8(asset.downloadUrl)};
    if(!url.isValid() || url.scheme() != QStringLiteral("https") || url.host().isEmpty()
       || !url.userInfo().isEmpty())
      return fail(tr("The catalog does not provide a valid HTTPS download URL."));
    if(!openStage()) return;
    if(!owner.m_network)
      owner.m_network = new QNetworkAccessManager{&owner};
    request(url);
  }

  bool openStage()
  {
    staged.emplace(folder + QStringLiteral("/.score-download-XXXXXX"));
    if(staged->open()) return true;
    fail(staged->errorString());
    return false;
  }

  void request(const QUrl& url)
  {
    QNetworkRequest req{url};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setRawHeader("Accept-Encoding", "identity");
    req.setTransferTimeout(30000);
    reply = owner.m_network->get(req);
    reply->setReadBufferSize(chunkSize);
    connect(reply, &QIODevice::readyRead, this, [this] {
      if(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200)
        receive();
      else if(reply->bytesAvailable() >= chunkSize)
        fail(tr("The download server returned an oversized error response."));
    });
    connect(reply, &QNetworkReply::finished, this, &Job::downloaded);
  }

  void collision(const QString& path = {})
  {
    fail(tr("A different file already exists at %1. It was not replaced.").arg(path.isEmpty() ? file : path));
  }

  void verifyExisting()
  {
    char data[chunkSize];
    const auto n = existing.read(data, sizeof(data));
    if(n < 0)
      return fail(existing.errorString());
    if(n > asset.size - received)
      return collision(existing.fileName());
    hash.addData(QByteArrayView{data, qsizetype(n)});
    received += n;
    if(n && !existing.atEnd())
      return QTimer::singleShot(0, this, &Job::verifyExisting);
    if(received != asset.size || hash.result().toHex() != asset.sha256)
      return collision(existing.fileName());
    publish();
  }

  bool receive()
  {
    char data[chunkSize];
    while(reply->bytesAvailable() > 0)
    {
      const auto n = reply->read(data, sizeof(data));
      if(n <= 0 || n > asset.size - received)
      {
        fail(tr("The download is unreadable or exceeds its catalog size."));
        return false;
      }
      if(staged->write(data, n) != n)
      {
        fail(staged->errorString());
        return false;
      }
      hash.addData(QByteArrayView{data, qsizetype(n)});
      received += n;
    }
    return true;
  }

  void downloaded()
  {
    if(reply->error() != QNetworkReply::NoError)
      return fail(reply->errorString());
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if(!redirected
       && (status == 301 || status == 302 || status == 303 || status == 307 || status == 308))
    {
      const auto next = reply->url().resolved(
          reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
      if(allowedRedirect(next))
      {
        redirected = true;
        releaseReply();
        return request(next);
      }
    }
    if(status != 200)
      return fail(tr("The download server returned HTTP %1.").arg(status));
    if(!receive())
      return;
    if(received != asset.size || hash.result().toHex() != asset.sha256)
      return fail(tr("The download does not match its catalog size and SHA-256."));
    publish();
  }

  void publish()
  {
    if(mediaFolder(root, asset, false) != folder || readReceipt(receipt, record).state == Receipt::Conflict)
      return fail(tr("The library folder or receipt changed during import."));
    QFileInfo info{file};
    if(isLinkedEntry(info))
      return collision();
    if(staged)
    {
      if(info.exists())
        return collision();
      if(!staged->flush() || !staged->rename(file))
        return fail(tr("Cannot publish %1: %2").arg(file, staged->errorString()));
      staged->setAutoRemove(false);
      staged.reset();
      info.refresh();
    }
    else if(info.lastModified() != originalStamp)
      return collision();
    if(isLinkedEntry(info) || !info.isFile() || info.size() != asset.size)
      return collision();
    if(!storeReceipt(receipt, record, info.lastModified().toMSecsSinceEpoch()))
      return fail(tr("Cannot save the receipt at %1. The media was kept; retry to verify it in place.").arg(receipt));
    finish(file, {});
  }

  static constexpr int chunkSize = 64 * 1024;
  DiscoverImport& owner;
  const DiscoverAsset& asset;
  QString root, folder, file, receipt;
  Finished finished;
  QJsonObject record = provenance(asset);
  QCryptographicHash hash{QCryptographicHash::Sha256};
  qint64 received{};
  QNetworkReply* reply{};
  bool redirected{};
  std::optional<QTemporaryFile> staged;
  QFile existing;
  QDateTime originalStamp;
};

DiscoverImport::DiscoverImport(QObject* parent, QNetworkAccessManager* network)
    : QObject{parent}, m_network{network}
{
}

DiscoverImport::~DiscoverImport()
{
  cancel();
}

void DiscoverImport::start(const DiscoverAsset& asset, const QString& root, Finished finished)
{
  cancel();
  m_job = new Job{*this, asset, root, std::move(finished)};
}

void DiscoverImport::cancel()
{
  delete std::exchange(m_job, nullptr);
}
}
