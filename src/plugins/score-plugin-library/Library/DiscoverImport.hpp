#pragma once
#include <QObject>
#include <QString>

#include <functional>

class QNetworkAccessManager;

namespace Library
{
struct DiscoverAsset;

class DiscoverImport final : public QObject
{
public:
  //! A supplied network manager must outlive this object and share its thread.
  explicit DiscoverImport(QObject* parent = nullptr, QNetworkAccessManager* network = nullptr);
  ~DiscoverImport() override;

  using Finished = std::function<void(QString localPath, QString error)>;
  //! Calls finished once, asynchronously, unless cancelled. The asset must outlive the job.
  void start(const DiscoverAsset& asset, const QString& userLibraryPath, Finished finished);
  void cancel();

  //! Offline receipt, size and timestamp check; start() also verifies the bytes.
  static QString installedPath(const DiscoverAsset& asset, const QString& userLibraryPath);

private:
  struct Job;
  Job* m_job{};
  QNetworkAccessManager* m_network{};
};
}
