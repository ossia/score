#pragma once

#include <Freesound/Catalog.hpp>
#include <Library/MediaCredit.hpp>

#include <memory>
#include <stop_token>

namespace Freesound
{
class Original final : public QObject
{
public:
  //! A supplied manager must outlive this object and share its thread.
  explicit Original(
      QObject* parent = nullptr, QNetworkAccessManager* transport = nullptr);
  ~Original() override;

  using Completion = std::function<void(QString path, QString error)>;
  void start(QByteArray token, const Sound&, QString userLibraryPath, Completion done);
  void cancel();

  //! These hash the file: call them from a worker thread.
  static QString
  installedPath(const Sound&, const QString& userLibraryPath, std::stop_token stop = {});
  static Library::MediaCredit mediaCreditForFile(
      const QString& file, const QString& userLibraryPath, std::stop_token stop = {});
  static QString credits(const Sound&);

private:
  struct Transfer;
  std::unique_ptr<Transfer> m_job;
  QNetworkAccessManager& m_network;
  QNetworkReply* m_reply{};
  void request(const QUrl&);
  void releaseReply();
  void headers();
  void consume();
  void finished();
  void complete(QString path, QString error);
};
}
