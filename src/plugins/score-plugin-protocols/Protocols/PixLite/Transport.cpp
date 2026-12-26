// SPDX-License-Identifier: MIT
#include "Transport.hpp"

#include <QHostAddress>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QUrlQuery>

#include <wobjectimpl.h>

W_OBJECT_IMPL(PixLite::Transport)

namespace PixLite
{
Transport::Transport(QObject* parent)
    : QObject{parent}
    , m_network{this}
    , m_deadline{this}
{
  m_network.setProxy(QNetworkProxy::NoProxy);
  m_network.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
  m_deadline.setSingleShot(true);
  connect(&m_deadline, &QTimer::timeout, this, [this] {
    fail(QStringLiteral("Controller request timed out."));
  });
}

Transport::~Transport()
{
  cancel();
}

void Transport::cancel()
{
  ++m_generation;
  m_deadline.stop();
  auto reply = m_reply;
  m_reply = nullptr;
  m_buffer.clear();
  if(reply)
  {
    reply->abort();
    reply->deleteLater();
  }
}

void Transport::fail(const QString& reason)
{
  cancel();
  reportFailure(reason);
}

void Transport::reportFailure(QString reason)
{
  const auto generation = m_generation;
  QMetaObject::invokeMethod(this, [this, generation, reason = std::move(reason)] {
    if(generation == m_generation)
      failed(reason);
  }, Qt::QueuedConnection);
}

void Transport::probe(QString host, int port)
{
  start(std::move(host), port, 0, {}, {});
}

void Transport::post(
    QString host, int port, QByteArray auth, QByteArray body, int apiMinor)
{
  if(!auth.isEmpty())
  {
    bool valid = auth.size() == 43;
    for(const auto c : auth)
      valid = valid
              && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
                  || (c >= '0' && c <= '9') || c == '-' || c == '_');
    if(!valid)
    {
      fail(QStringLiteral("Invalid operator authentication token."));
      return;
    }
  }
  if(body.isEmpty() || body.size() > 4096)
  {
    fail(QStringLiteral("Invalid API request size."));
    return;
  }
  start(std::move(host), port, apiMinor, auth, body);
}

void Transport::start(
    QString host, int port, int apiMinor, const QByteArray& auth, const QByteArray& body)
{
  cancel();
  QHostAddress address;
  if(!address.setAddress(host) || address.protocol() != QAbstractSocket::IPv4Protocol
     || port < 1 || port > 65535)
  {
    reportFailure(QStringLiteral("Enter an IPv4 address and a port from 1 to 65535."));
    return;
  }

  const bool version = apiMinor == 0;
  QUrl url;
  url.setScheme(QStringLiteral("http"));
  url.setHost(address.toString());
  url.setPort(port);
  url.setPath(
      version ? QStringLiteral("/ver") : QStringLiteral("/v1.%1/").arg(apiMinor));
  if(!version)
  {
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("user"), QStringLiteral("oper"));
    if(!auth.isEmpty())
      query.addQueryItem(QStringLiteral("auth"), QString::fromLatin1(auth));
    url.setQuery(query);
  }
  QNetworkRequest request{url};
  request.setRawHeader("Connection", "close");
  request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
  request.setAttribute(
      QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  if(!version)
    request.setHeader(
        QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  auto reply = version ? m_network.get(request) : m_network.post(request, body);
  reply->setReadBufferSize(maxResponseBytes + 1);
  m_reply = reply;
  const auto generation = m_generation;

  connect(reply, &QNetworkReply::readyRead, this, [this, reply, generation] {
    if(generation != m_generation || reply != m_reply)
      return;
    if(reply->bytesAvailable() > maxResponseBytes - m_buffer.size())
    {
      fail(QStringLiteral("Controller response exceeds the size limit."));
      return;
    }
    m_buffer += reply->readAll();
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply, generation, version] {
    if(generation != m_generation || reply != m_reply)
      return;
    if(reply->bytesAvailable() > maxResponseBytes - m_buffer.size())
    {
      fail(QStringLiteral("Controller response exceeds the size limit."));
      return;
    }
    m_buffer += reply->readAll();
    m_deadline.stop();
    m_reply = nullptr;
    const auto status
        = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto mediaType = reply->header(QNetworkRequest::ContentTypeHeader)
                               .toString()
                               .section(';', 0, 0)
                               .trimmed();
    const auto error = reply->error();
    reply->deleteLater();
    if(error != QNetworkReply::NoError && status == 0)
    {
      reportFailure(
          QStringLiteral("Controller request failed. Check the network and HTTP port."));
      return;
    }
    if(status != 200)
    {
      reportFailure(QStringLiteral("Controller request returned HTTP %1.").arg(status));
      return;
    }
    if(error != QNetworkReply::NoError)
    {
      reportFailure(
          QStringLiteral("Controller request failed. Check the network and HTTP port."));
      return;
    }
    if(mediaType.compare(QStringLiteral("application/json"), Qt::CaseInsensitive) != 0)
    {
      reportFailure(QStringLiteral("Controller response is not JSON."));
      return;
    }
    // A client signal may remove the owning score device. Deliver outside the
    // reply's finished callback so that removal cannot destroy this manager and
    // its reply while Qt is still emitting finished. Cancellation invalidates
    // this queued completion just like a late network callback.
    const auto payload = QString::fromUtf8(m_buffer);
    QMetaObject::invokeMethod(this, [this, generation, version, payload] {
      if(generation != m_generation)
        return;
      if(version)
        versionReady(payload);
      else
        responseReady(payload);
    }, Qt::QueuedConnection);
  });
  m_deadline.start(5000);
}
}
