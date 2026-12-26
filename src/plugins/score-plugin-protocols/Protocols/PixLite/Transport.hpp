// SPDX-License-Identifier: MIT
#pragma once

#include <QNetworkAccessManager>
#include <QPointer>
#include <QTimer>

#include <verdigris>

class QNetworkReply;

namespace PixLite
{
// Fixed vendor endpoints. The client validates each response and its correlation.
class Transport : public QObject
{
  W_OBJECT(Transport)

public:
  explicit Transport(QObject* parent = nullptr);
  ~Transport() override;

  void probe(QString host, int port);
  W_SLOT(probe)
  void post(QString host, int port, QByteArray auth, QByteArray body, int apiMinor);
  void cancel();
  W_SLOT(cancel)

  void versionReady(QString payload) W_SIGNAL(versionReady, payload);
  void responseReady(QString payload) W_SIGNAL(responseReady, payload);
  void failed(QString reason) W_SIGNAL(failed, reason);

private:
  void fail(const QString& reason);
  void reportFailure(QString reason);
  void start(
      QString host, int port, int apiMinor, const QByteArray& auth,
      const QByteArray& body);
  QNetworkAccessManager m_network;
  QTimer m_deadline;
  QPointer<QNetworkReply> m_reply;
  QByteArray m_buffer;
  quint64 m_generation{};
  static constexpr qsizetype maxResponseBytes = 512 * 1024;
};
}
