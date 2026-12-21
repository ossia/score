#include "Catalog.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QStringList>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Freesound
{
namespace
{
constexpr int pageSize = 25;
constexpr int maxPage = 400;
constexpr qint64 maxResponse = 512 * 1024;
const auto fields
    = QStringLiteral("id,name,username,type,license,url,previews,images,filesize,duration");

bool cleanHttps(const QUrl& url, QStringView host)
{
  return url.isValid() && url.scheme() == u"https" && url.authority() == host
         && !url.hasQuery() && !url.hasFragment();
}

bool printable(const QString& text, qsizetype max)
{
  return !text.isEmpty() && text.size() <= max && !text.trimmed().isEmpty()
         && std::none_of(text.cbegin(), text.cend(), [](QChar ch) {
    return ch.category() == QChar::Other_Control || ch.category() == QChar::Other_Format
           || ch.category() == QChar::Separator_Line
           || ch.category() == QChar::Separator_Paragraph;
  });
}

bool validAuthor(const QString& name)
{
  return printable(name, 256) && name != u"." && name != u".." && !name.contains('/')
         && !name.contains('\\');
}

qint64 sourceId(const QUrl& url, const QString* expectedAuthor = nullptr)
{
  if(!cleanHttps(url, u"freesound.org"))
    return 0;
  static const QRegularExpression pattern{
      QStringLiteral("\\A/(?:s|people/([^/]+)/sounds)/([1-9][0-9]{0,18})/\\z")};
  const auto path = url.path(QUrl::FullyEncoded);
  const auto match = pattern.match(path);
  if(!match.hasMatch())
    return 0;
  if(match.capturedStart(1) >= 0)
  {
    const auto author = QUrl::fromPercentEncoding(match.capturedView(1).toLatin1());
    if(!validAuthor(author) || (expectedAuthor && *expectedAuthor != author))
      return 0;
    QUrl canonical;
    canonical.setPath(
        QStringLiteral("/people/%1/sounds/%2/").arg(author, match.captured(2)));
    if(canonical.path(QUrl::FullyEncoded) != path)
      return 0;
  }
  return match.capturedView(2).toLongLong();
}

bool canonicalPage(const Sound& sound)
{
  return sound.id > 0 && validAuthor(sound.username)
         && sourceId(sound.page, &sound.username) == sound.id;
}

bool isPreview(const QUrl& url, qint64 id)
{
  if(!cleanHttps(url, u"cdn.freesound.org"))
    return false;
  static const QRegularExpression pattern{
      QStringLiteral("\\A/previews/[0-9]+/([0-9]+)_[0-9]+-hq\\.ogg\\z")};
  const auto match = pattern.match(url.path(QUrl::FullyEncoded));
  return match.hasMatch() && match.capturedView(1).toLongLong() == id;
}

bool isWaveform(const QUrl& url, qint64 id)
{
  if(!cleanHttps(url, u"cdn.freesound.org"))
    return false;
  static const QRegularExpression pattern{
      QStringLiteral(R"(\A/displays/(0|[1-9][0-9]*)/([1-9][0-9]*)_[1-9][0-9]*_wave_bw_M\.png\z)")};
  const auto match = pattern.match(url.path(QUrl::FullyEncoded));
  bool bucketValid{};
  return match.hasMatch() && match.capturedView(2).toLongLong() == id
         && match.capturedView(1).toLongLong(&bucketValid) == id / 1000 && bucketValid;
}

Sound parseSound(const QJsonObject& obj)
{
  Sound s;
  s.id = obj.value("id").toInteger();
  s.name = obj.value("name").toString();
  s.username = obj.value("username").toString();
  s.type = obj.value("type").toString().toLower();
  s.duration = obj.value("duration").toDouble(-1.);
  s.size = obj.value("filesize").toInteger();
  if(s.id <= 0 || !printable(s.name, 1024) || !printable(s.username, 256)
     || !printable(s.type, 32) || s.duration < 0. || !std::isfinite(s.duration)
     || s.size <= 0)
    return {};

  s.page = QUrl{obj.value("url").toString(), QUrl::StrictMode};
  if(!canonicalPage(s))
    s.page.clear();
  QUrl license{obj.value("license").toString(), QUrl::StrictMode};
  if(license.scheme() == u"http")
    license.setScheme(QStringLiteral("https"));
  if(!Catalog::licenseName(license).isEmpty())
    s.license = std::move(license);

  QUrl preview{
      obj.value("previews").toObject().value("preview-hq-ogg").toString(),
      QUrl::StrictMode};
  if(isPreview(preview, s.id))
    s.preview = std::move(preview);
  QUrl waveform{
      obj.value("images").toObject().value("waveform_m").toString(), QUrl::StrictMode};
  if(isWaveform(waveform, s.id))
    s.waveform = std::move(waveform);
  return s;
}

bool validToken(const QByteArray& token)
{
  return !token.isEmpty() && token.size() <= 4096
         && std::all_of(token.cbegin(), token.cend(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
           || c == '-' || c == '.' || c == '_' || c == '~' || c == '+' || c == '/'
           || c == '=';
  });
}

QString throttled(qint64 seconds)
{
  return QObject::tr("Freesound request limit reached. Try again in %1 seconds.")
      .arg(seconds);
}

qint64 retrySeconds(const QNetworkReply& reply)
{
  const auto value = reply.rawHeader("Retry-After");
  bool ok = false;
  qint64 seconds = value.toLongLong(&ok);
  if(!ok)
  {
    const auto deadline
        = QDateTime::fromString(QString::fromLatin1(value), Qt::RFC2822Date);
    seconds = deadline.isValid() ? QDateTime::currentDateTimeUtc().secsTo(deadline) : 60;
  }
  return std::clamp<qint64>(seconds, 1, 86400);
}
}

Catalog::Catalog(QObject* parent, QNetworkAccessManager* transport)
    : QObject{parent}
    , m_network{transport ? *transport : *new QNetworkAccessManager{this}}
{
}

Catalog::~Catalog()
{
  cancel();
}

qint64 Catalog::soundIdFromUrl(const QUrl& url)
{
  return sourceId(url);
}

bool Catalog::matchesSoundUrl(const QUrl& input, const Sound& resolved)
{
  return canonicalPage(resolved) && sourceId(input, &resolved.username) == resolved.id;
}

QString Catalog::licenseName(const QUrl& url)
{
  if(!cleanHttps(url, u"creativecommons.org"))
    return {};
  const auto path = url.path(QUrl::FullyEncoded);
  if(path == u"/publicdomain/zero/1.0/")
    return QStringLiteral("CC0 1.0");
  if(path == u"/licenses/by/3.0/")
    return QStringLiteral("CC BY 3.0");
  if(path == u"/licenses/by/4.0/")
    return QStringLiteral("CC BY 4.0");
  if(path == u"/licenses/by-nc/3.0/")
    return QStringLiteral("CC BY-NC 3.0");
  if(path == u"/licenses/by-nc/4.0/")
    return QStringLiteral("CC BY-NC 4.0");
  return {};
}

bool Catalog::mayImport(const Sound& s)
{
  return s.size > 0 && s.size <= maxOriginalBytes && printable(s.name, 1024)
         && canonicalPage(s) && !licenseName(s.license).isEmpty()
         && std::find(fileTypes.begin(), fileTypes.end(), s.type) != fileTypes.end();
}

bool Catalog::mayShowWaveform(const Sound& s, bool noncommercial)
{
  const QString license = licenseName(s.license);
  return canonicalPage(s) && isWaveform(s.waveform, s.id) && !license.isEmpty()
         && (noncommercial || !license.startsWith(u"CC BY-NC"));
}

void Catalog::cancel()
{
  if(auto* reply = std::exchange(m_reply, nullptr))
  {
    disconnect(reply, nullptr, this, nullptr);
    reply->abort();
    reply->deleteLater();
  }
}

void Catalog::request(
    const QByteArray& token, QUrl url,
    std::function<void(const QJsonObject&, QString)> done)
{
  if(!validToken(token))
    return done({}, tr("A valid Freesound login is required."));
  if(!m_rateLimit.hasExpired())
    return done({}, throttled((m_rateLimit.remainingTime() + 999) / 1000));

  QNetworkRequest req{url};
  req.setRawHeader("Authorization", "Bearer " + token);
  req.setRawHeader("Accept", "application/json");
  req.setAttribute(
      QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
  req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
  req.setTransferTimeout(20000);
  auto* reply = m_reply = m_network.get(req);
  reply->setReadBufferSize(maxResponse + 1);
  const auto bound = [reply] {
    if(reply->bytesAvailable() > maxResponse
       || reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > maxResponse)
    {
      reply->setProperty("catalogOversize", true);
      reply->abort();
    }
  };
  connect(reply, &QNetworkReply::metaDataChanged, this, bound);
  connect(reply, &QNetworkReply::readyRead, this, bound);
  connect(reply, &QNetworkReply::finished, this, [this, reply, done = std::move(done)] {
    if(reply != m_reply)
      return;
    m_reply = nullptr;
    reply->deleteLater();
    const int status
        = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if(status == 429)
    {
      const auto seconds = retrySeconds(*reply);
      m_rateLimit.setRemainingTime(seconds * 1000);
      return done({}, throttled(seconds));
    }
    if(reply->property("catalogOversize").toBool()
       || reply->bytesAvailable() > maxResponse)
      return done({}, tr("Freesound returned too much metadata."));
    if(status == 401 || status == 403)
      return done({}, tr("Freesound denied access. Reconnect your account."));
    if(status == 404)
      return done({}, tr("This Freesound result is no longer available."));
    if(status >= 300 && status < 400)
      return done(
          {},
          tr("Freesound redirected the API request; no credentials were forwarded."));
    if(status && status != 200)
      return done(
          {}, tr("Freesound could not complete the request (HTTP %1).").arg(status));
    if(reply->error() != QNetworkReply::NoError || status != 200)
      return done({}, tr("Could not reach Freesound: %1").arg(reply->errorString()));
    const auto document = QJsonDocument::fromJson(reply->readAll());
    if(!document.isObject())
      return done({}, tr("Freesound returned invalid JSON metadata."));
    done(document.object(), {});
  });
}

void Catalog::search(
    QByteArray token, QString text, const SearchFilters& filters, QString sort, int page,
    std::function<void(Page, QString)> done)
{
  cancel();
  if(page < 1 || page > maxPage || text.size() > 512)
    return done({}, tr("Freesound search text or page is out of range."));
  if(sort.isEmpty())
    sort = QStringLiteral("score");
  if(sort != u"score" && sort != u"duration_asc" && sort != u"duration_desc"
     && sort != u"created_asc" && sort != u"created_desc" && sort != u"downloads_asc"
     && sort != u"downloads_desc" && sort != u"rating_asc" && sort != u"rating_desc")
    return done({}, tr("Unknown Freesound sort option."));

  QUrlQuery query;
  QStringList clauses;
  if(filters.license == u"CC0")
    clauses << QStringLiteral("license:\"Creative Commons 0\"");
  else if(filters.license == u"CC BY")
    clauses << QStringLiteral("license:\"Attribution\"");
  else if(filters.license == u"CC BY-NC")
    clauses << QStringLiteral("license:\"Attribution NonCommercial\"");
  else if(!filters.license.isEmpty())
    return done({}, tr("Unknown Freesound license filter."));
  if(!filters.type.isEmpty())
  {
    if(std::find(fileTypes.begin(), fileTypes.end(), filters.type) == fileTypes.end())
      return done({}, tr("Unknown Freesound file type."));
    clauses << QStringLiteral("type:") + filters.type;
  }
  const auto min = filters.minMilliseconds, max = filters.maxMilliseconds;
  if(min < 0 || max < 0 || (max && min > max))
    return done({}, tr("Use a minimum duration no greater than the maximum."));
  if(min || max)
  {
    const auto seconds = [](int ms) {
      return ms ? QString::number(ms / 1000., 'f', 3) : QStringLiteral("*");
    };
    clauses << QStringLiteral("duration:[%1 TO %2]").arg(seconds(min), seconds(max));
  }
  if(!clauses.isEmpty())
    query.addQueryItem("filter", clauses.join(QLatin1Char(' ')));
  query.addQueryItem("query", QString::fromLatin1(QUrl::toPercentEncoding(text)));
  query.addQueryItem("sort", sort);
  query.addQueryItem("fields", fields);
  query.addQueryItem("page", QString::number(page));
  query.addQueryItem("page_size", QString::number(pageSize));
  QUrl url{QStringLiteral("https://freesound.org/apiv2/search/")};
  url.setQuery(query);
  request(
      token, std::move(url),
      [page, done = std::move(done)](const QJsonObject& obj, QString error) {
    if(!error.isEmpty())
      return done({}, std::move(error));
    const auto results = obj.value("results");
    const auto rows = results.toArray();
    const auto next = obj.value("next");
    if(!results.isArray() || rows.size() > pageSize
       || (!next.isNull() && !next.isString()))
      return done({}, tr("Freesound returned an invalid results page."));
    Page result;
    result.sounds.reserve(rows.size());
    for(const auto& item : rows)
    {
      auto sound = parseSound(item.toObject());
      if(!sound.id)
        return done({}, tr("Freesound returned incomplete sound metadata."));
      result.sounds.push_back(std::move(sound));
    }
    result.more = page < maxPage && !next.toString().isEmpty();
    done(std::move(result), {});
  });
}

void Catalog::resolve(
    QByteArray token, qint64 id, std::function<void(Sound, QString)> done)
{
  cancel();
  if(id <= 0)
    return done({}, tr("Invalid Freesound sound ID."));
  QUrl url{QStringLiteral("https://freesound.org/apiv2/sounds/%1/").arg(id)};
  QUrlQuery query;
  query.addQueryItem("fields", fields);
  url.setQuery(query);
  request(
      token, std::move(url),
      [id, done = std::move(done)](const QJsonObject& obj, QString error) {
    if(!error.isEmpty())
      return done({}, std::move(error));
    auto sound = parseSound(obj);
    if(sound.id != id)
      return done({}, tr("Freesound returned missing or mismatched sound metadata."));
    done(std::move(sound), {});
  });
}
}
