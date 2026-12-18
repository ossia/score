#include "Auth.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QRandomGenerator>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>

#if defined(FREESOUND_HAS_KEYCHAIN) && FREESOUND_HAS_KEYCHAIN
#include <qt6keychain/keychain.h>
#endif

#include <wobjectimpl.h>

#include <algorithm>
#include <array>
#include <utility>

W_OBJECT_IMPL(Freesound::Auth)

namespace Freesound
{
namespace
{
constexpr auto clientKey = "Freesound/ClientId";
constexpr auto rememberedKey = "Freesound/RememberedClient";
constexpr std::array<const char*, 3> legacyKeys{
    "Freesound/ClientSecret", "Freesound/AccessToken", "Freesound/RefreshToken"};
constexpr auto maxHeader = 8192;
constexpr auto maxTokenReply = 65536;
const auto base64url = QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals;


QByteArray nonce()
{
  quint32 words[8];
  QRandomGenerator::system()->fillRange(words);
  return QByteArray::fromRawData(reinterpret_cast<const char*>(words), sizeof(words))
      .toBase64(base64url);
}

bool printable(QByteArrayView b)
{
  return !b.empty() && b.size() <= 4096
         && std::all_of(b.begin(), b.end(), [](char c) { return c >= '!' && c <= '~'; });
}

#if defined(FREESOUND_HAS_KEYCHAIN) && FREESOUND_HAS_KEYCHAIN
template <typename Job>
Job* credentialJob(const QString& id, QObject* parent)
{
  auto job = new Job{QStringLiteral("org.ossia.score.freesound"), parent};
  job->setKey(
      QStringLiteral("org.ossia.score.freesound.refresh.")
      + QString::fromLatin1(
          QCryptographicHash::hash(id.toUtf8(), QCryptographicHash::Sha256).toHex()));
  job->setInsecureFallback(false);
  auto noPlaintext = new QSettings{
      QStringLiteral(":/freesound/no-plaintext-store"), QSettings::IniFormat, job};
  noPlaintext->setFallbacksEnabled(false);
  job->setSettings(noPlaintext);
  return job;
}
#endif
}

QString Auth::redirectUri()
{
  return QStringLiteral("http://127.0.0.1:17843/freesound/callback");
}

OAuth::Attempt OAuth::Attempt::create()
{
  return {nonce(), nonce()};
}

QUrl OAuth::Attempt::authorizeUrl(const QString& id) const
{
  const auto challenge = QCryptographicHash::hash(verifier, QCryptographicHash::Sha256)
                             .toBase64(base64url);
  QUrl url{QStringLiteral("https://freesound.org/apiv2/oauth2/authorize/")};
  const QByteArray query
      = "response_type=code&client_id=" + QUrl::toPercentEncoding(id)
        + "&redirect_uri=" + QUrl::toPercentEncoding(Auth::redirectUri())
        + "&code_challenge_method=S256&code_challenge=" + challenge + "&state=" + state;
  url.setQuery(QString::fromLatin1(query), QUrl::StrictMode);
  return url;
}

QByteArray OAuth::Attempt::exchangeForm(const QString& id, const QString& code) const
{
  return "grant_type=authorization_code&client_id=" + QUrl::toPercentEncoding(id)
         + "&redirect_uri=" + QUrl::toPercentEncoding(Auth::redirectUri())
         + "&code_verifier=" + verifier + "&code=" + QUrl::toPercentEncoding(code);
}

QByteArray OAuth::refreshForm(const QString& id, const QByteArray& refresh)
{
  return "grant_type=refresh_token&client_id=" + QUrl::toPercentEncoding(id)
         + "&refresh_token=" + refresh.toPercentEncoding();
}

OAuth::Callback OAuth::parseCallback(const QByteArray& headers, const QByteArray& state)
{
  if(headers.size() > maxHeader || !headers.endsWith("\r\n\r\n"))
    return {};
  const auto lines = headers.split('\n');
  const auto request = lines.front().trimmed().split(' ');
  if(request.size() != 3 || request[0] != "GET"
     || (request[2] != "HTTP/1.1" && request[2] != "HTTP/1.0"))
    return {};
  const QUrl registered{Auth::redirectUri()};
  int hosts = 0;
  for(auto it = lines.begin() + 1; it != lines.end(); ++it)
  {
    const auto colon = it->indexOf(':');
    if(colon > 0 && it->first(colon).compare("Host", Qt::CaseInsensitive) == 0)
    {
      if(it->sliced(colon + 1).trimmed() != registered.authority().toLatin1())
        return {};
      ++hosts;
    }
  }
  const auto& target = request[1];
  const auto sep = target.indexOf('?');
  const auto path = QByteArrayView{target}.first(sep < 0 ? target.size() : sep);
  if(hosts != 1 || path != registered.path().toLatin1() || target.contains('#'))
    return {};
  const QUrl url = QUrl::fromEncoded(target, QUrl::StrictMode);
  const QUrlQuery query{url};
  const auto states
      = query.allQueryItemValues(QStringLiteral("state"), QUrl::FullyDecoded);
  if(!url.isValid() || state.isEmpty() || states.size() != 1
     || states.front() != QString::fromLatin1(state))
    return {true, false, {}, QObject::tr("Freesound sign-in did not match this request.")};
  if(query.hasQueryItem(QStringLiteral("error")))
    return {true, true, {}, QObject::tr("Freesound authorization was not granted.")};
  const auto codes
      = query.allQueryItemValues(QStringLiteral("code"), QUrl::FullyDecoded);
  if(codes.size() != 1 || !printable(codes.front().toUtf8()))
    return {true, true, {}, QObject::tr("Freesound did not return a valid authorization code.")};
  return {true, true, codes.front(), {}};
}

OAuth::Tokens OAuth::parseTokens(const QByteArray& body)
{
  if(body.size() > maxTokenReply)
    return {};
  const auto obj = QJsonDocument::fromJson(body).object();
  const auto access = obj[QStringLiteral("access_token")].toString().toUtf8();
  const auto refresh = obj[QStringLiteral("refresh_token")].toString().toUtf8();
  const auto lifetime = obj[QStringLiteral("expires_in")].toInteger();
  const auto type = obj[QStringLiteral("token_type")];
  if(!printable(access) || !printable(refresh) || lifetime <= 0
     || (!type.isUndefined()
         && type.toString().compare(QStringLiteral("Bearer"), Qt::CaseInsensitive) != 0))
    return {};
  const qint64 ttl = std::min<qint64>(lifetime, 86400);
  return {access, refresh, QDeadlineTimer{(ttl - std::min<qint64>(60, ttl / 2)) * 1000}};
}

QString Auth::configuredClientId()
{
  return QSettings{}.value(clientKey).toString().trimmed();
}

QString Auth::deploymentClientId()
{
#ifdef SCORE_FREESOUND_CLIENT_ID
  return QString::fromUtf8(SCORE_FREESOUND_CLIENT_ID);
#else
  return {};
#endif
}

Auth::Auth(QObject* parent, QNetworkAccessManager* transport, Restore restore)
    : QObject{parent}
    , m_network{transport ? transport : new QNetworkAccessManager{this}}
    , m_isolated{transport != nullptr}
{
  m_id = configuredClientId();
  if(m_id.isEmpty())
    m_id = deploymentClientId();
  if(!m_isolated && restore == Restore::Yes)
    restoreSession();
}

Auth::~Auth()
{
  stopNetwork();
}

QString Auth::clientId() const
{
  return m_id;
}
bool Auth::connected() const
{
  return !m_tokens.refresh.isEmpty();
}
bool Auth::persistent() const
{
  return m_persistent;
}

void Auth::setClientId(const QString& value)
{
  const auto id = value.trimmed();
  const auto effective = id.isEmpty() ? deploymentClientId() : id;
  if(id.isEmpty())
    QSettings{}.remove(clientKey);
  else
    QSettings{}.setValue(clientKey, id);
  if(effective == m_id)
    return;
  forgetSession();
  m_id = effective;
  notify();
  cancel();
}

bool Auth::hasLegacyCredentials()
{
  QSettings settings;
  settings.setFallbacksEnabled(false);
  return std::any_of(legacyKeys.begin(), legacyKeys.end(), [&settings](auto key) {
    return settings.contains(key);
  });
}

void Auth::clearLegacyCredentials()
{
  QSettings settings;
  settings.setFallbacksEnabled(false);
  for(auto key : legacyKeys)
    settings.remove(key);
  settings.remove(QStringLiteral("Freesound/TokenExpiry"));
  settings.remove(QStringLiteral("Freesound/Username"));
}

void Auth::notify()
{
  QTimer::singleShot(0, this, [this] { changed(); });
}

void Auth::login(LoginCallback done)
{
  if(m_id.isEmpty())
    return done(tr("A registered Freesound public client ID is required."));
  if(m_login || m_reply)
    return done(tr("A Freesound account request is already in progress."));
  ++m_accountGeneration;
  m_login = std::move(done);
  m_listener = new QTcpServer{this};
  m_browserSockets = 0;
  m_listener->setProxy(QNetworkProxy::NoProxy);
  m_listener->setMaxPendingConnections(4);
  connect(m_listener, &QTcpServer::newConnection, this, &Auth::acceptBrowserConnection);
  if(!m_listener->listen(QHostAddress::LocalHost, quint16(QUrl{redirectUri()}.port())))
    return finish(
        tr("Close any other Freesound sign-in window and try again. The local sign-in "
           "address is unavailable."));
  QTimer::singleShot(180000, m_listener, [this, server = m_listener] {
    if(m_listener == server)
      finish(tr("Freesound sign-in timed out. Connect again."));
  });
  m_attempt = OAuth::Attempt::create();
  if(!QDesktopServices::openUrl(m_attempt.authorizeUrl(m_id)))
    finish(tr("Cannot open the system browser for Freesound sign-in."));
}

void Auth::acceptBrowserConnection()
{
  auto* server = m_listener;
  while(server && server->hasPendingConnections())
  {
    auto* socket = server->nextPendingConnection();
    if(m_browserSockets >= 4)
    {
      socket->abort();
      socket->deleteLater();
      continue;
    }
    ++m_browserSockets;
    connect(socket, &QObject::destroyed, server, [this, server] {
      if(m_listener == server)
        --m_browserSockets;
    });
    socket->setReadBufferSize(maxHeader + 1);
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    QTimer::singleShot(5000, socket, [socket] { socket->abort(); });
    connect(
        socket, &QTcpSocket::readyRead, this,
        [this, server, socket, headers = QByteArray{}]() mutable {
      if(server != m_listener)
        return;
      const auto from = std::max<qsizetype>(0, headers.size() - 3);
      headers += socket->read(maxHeader + 1 - headers.size());
      if(headers.size() > maxHeader)
        return socket->abort();
      const auto end = headers.indexOf("\r\n\r\n", from);
      if(end == -1)
        return;
      headers.truncate(end + 4);
      const auto callback = OAuth::parseCallback(headers, m_attempt.state);
      socket->disconnect(this);
      socket->setParent(this);
      socket->write(
          !callback.atRedirect
              ? "HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: "
                "0\r\n\r\n"
          : !callback.stateMatches
              ? "HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: "
                "0\r\n\r\n"
              : "HTTP/1.1 200 OK\r\nContent-Type: text/plain; "
                "charset=utf-8\r\nCache-Control: no-store\r\nConnection: "
                "close\r\n\r\nReturn to score to see the sign-in result.");
      socket->disconnectFromHost();
      if(!callback.atRedirect || !callback.stateMatches)
        return;
      closeListener();
      if(!callback.error.isEmpty())
        return finish(callback.error);
      auto form = m_attempt.exchangeForm(m_id, callback.code);
      m_attempt = {};
      requestToken(form, false);
    });
  }
}

void Auth::closeListener()
{
  if(auto server = std::exchange(m_listener, nullptr))
  {
    server->disconnect(this);
    server->close();
    server->deleteLater();
  }
}

void Auth::token(TokenCallback done)
{
  if(m_login || !connected())
    return done({}, tr("Connect to Freesound first."));
  if(!m_tokens.access.isEmpty() && !m_tokens.expiry.hasExpired())
    return done(m_tokens.access, {});
  m_waiting.push_back(std::move(done));
  if(!m_reply)
    requestToken(OAuth::refreshForm(m_id, m_tokens.refresh), true);
}

void Auth::requestToken(const QByteArray& form, bool refreshing)
{
  QNetworkRequest req{
      QUrl{QStringLiteral("https://freesound.org/apiv2/oauth2/access_token/")}};
  req.setHeader(
      QNetworkRequest::ContentTypeHeader,
      QStringLiteral("application/x-www-form-urlencoded"));
  req.setAttribute(
      QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
  req.setRawHeader("Accept-Encoding", "identity");
  req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
  req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
  auto reply = m_reply = m_network->post(req, form);
  reply->setReadBufferSize(maxTokenReply + 1);
  QTimer::singleShot(30000, reply, [guard = QPointer<Auth>{this}, reply] {
    if(guard && guard->m_reply == reply)
      guard->finish(tr("The Freesound token request timed out. Try again."));
  });
  connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
    if(reply->bytesAvailable() > maxTokenReply)
      finish(tr("The Freesound token response is too large."));
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply, refreshing] {
    m_reply = nullptr;
    reply->deleteLater();
    const auto status
        = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto body = reply->read(maxTokenReply + 1);
    if(status != 200 || reply->error() != QNetworkReply::NoError)
    {
      if(refreshing && (status == 400 || status == 401)
         && QJsonDocument::fromJson(body).object()[QStringLiteral("error")].toString()
                == QStringLiteral("invalid_grant"))
      {
        forgetSession();
        notify();
        return finish(
            tr("Freesound authorization has expired or was revoked. Connect again."));
      }
      if(status == 429)
        return finish(tr("Freesound's request limit was reached. Try again later."));
      return finish(
          tr("Freesound could not authorize this request. Check the connection and "
             "registered public client ID."));
    }
    auto tokens = OAuth::parseTokens(body);
    if(tokens.access.isEmpty())
      return finish(tr("Freesound returned an invalid token response. Connect again."));
    m_tokens = std::move(tokens);
    saveSession();
    if(!refreshing)
      notify();
    finish({});
  });
}

void Auth::stopNetwork()
{
  closeListener();
  m_attempt = {};
  if(auto reply = std::exchange(m_reply, nullptr))
  {
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
}

void Auth::finish(const QString& error)
{
  stopNetwork();
  auto login = std::exchange(m_login, {});
  auto waiting = std::exchange(m_waiting, {});
  const auto generation = m_accountGeneration;
  QPointer<Auth> guard{this};
  if(login)
    login(error);
  for(auto& done : waiting)
  {
    if(!guard)
      return;
    if(generation != m_accountGeneration)
      done({}, tr("Freesound account changed."));
    else
      done(error.isEmpty() ? m_tokens.access : QByteArray{}, error);
  }
}

void Auth::cancel()
{
  finish(tr("Freesound account request canceled."));
}

void Auth::logout()
{
  forgetSession();
  notify();
  cancel();
}

void Auth::forgetSession()
{
  ++m_accountGeneration;
#if defined(FREESOUND_HAS_KEYCHAIN) && FREESOUND_HAS_KEYCHAIN
  const bool mayHaveEntry
      = !m_isolated && !m_id.isEmpty()
        && (connected() || QSettings{}.value(rememberedKey).toString() == m_id);
#endif
  m_tokens = {};
  m_persistent = false;
  if(m_isolated)
    return;
  QSettings{}.remove(rememberedKey);
#if defined(FREESOUND_HAS_KEYCHAIN) && FREESOUND_HAS_KEYCHAIN
  if(mayHaveEntry)
    credentialJob<QKeychain::DeletePasswordJob>(m_id, QCoreApplication::instance())
        ->start();
#endif
}

void Auth::restoreSession()
{
#if defined(FREESOUND_HAS_KEYCHAIN) && FREESOUND_HAS_KEYCHAIN
  if(m_id.isEmpty() || QSettings{}.value(rememberedKey).toString() != m_id)
    return;
  auto job = credentialJob<QKeychain::ReadPasswordJob>(m_id, this);
  connect(
      job, &QKeychain::Job::finished, this,
      [this, job, generation = m_accountGeneration] {
    if(generation != m_accountGeneration)
      return;
    if(job->error() == QKeychain::NoError && printable(job->binaryData()))
    {
      m_tokens.refresh = job->binaryData();
      m_persistent = true;
    }
    else if(job->error() == QKeychain::EntryNotFound)
      QSettings{}.remove(rememberedKey);
    notify();
  });
  job->start();
#endif
}

void Auth::saveSession()
{
#if defined(FREESOUND_HAS_KEYCHAIN) && FREESOUND_HAS_KEYCHAIN
  if(m_isolated)
    return;
  auto job = credentialJob<QKeychain::WritePasswordJob>(m_id, this);
  job->setBinaryData(m_tokens.refresh);
  connect(
      job, &QKeychain::Job::finished, this,
      [this, job, generation = m_accountGeneration] {
    if(generation != m_accountGeneration)
      return;
    const bool saved = job->error() == QKeychain::NoError;
    if(saved)
      QSettings{}.setValue(rememberedKey, m_id);
    else
      QSettings{}.remove(rememberedKey);
    if(saved != m_persistent)
    {
      m_persistent = saved;
      notify();
    }
  });
  job->start();
#endif
}
}
