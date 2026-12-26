#pragma once
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <score_plugin_packagemanager_export.h>

#include <functional>
#include <optional>
#include <vector>
#include <verdigris>

namespace PM
{
struct Download
{
  //! What is downloaded: only once at a time
  QString key;
  QString name;
  //! Of package, for the panel that shows it
  QString kind;
  QUrl url;
  //! The folder it is extracted in. Those with the same one follow each other,
  //! in the order they were asked for: each one is installed before the next,
  //! and when one fails those after it are given up.
  QString destination;
  //! In bytes, when the server does not say; 0 when unknown
  qint64 expected{};
  //! With the files extracted: puts them where they go. Returns what more there
  //! is to say of the install, nothing if it failed and has been told.
  std::function<std::optional<QString>(const std::vector<QString>&)> install;
  //! With what went wrong, empty when it was cancelled
  std::function<void(const QString&)> failed;
  //! Whether something else shows it now
  std::function<bool()> shownElsewhere;
};

/**
 * @brief The archives being downloaded and extracted, with the notification
 * that shows them: a single one, whatever their number.
 */
class SCORE_PLUGIN_PACKAGEMANAGER_EXPORT Downloads final : public QObject
{
  W_OBJECT(Downloads)
public:
  Downloads();
  ~Downloads() override;

  //! The id of what says that this one failed, gone once it is tried again
  static QString failureNotification(const QString& name);

  //! False when it is under way already
  bool start(Download d);
  bool running(const QString& key) const;
  //! Whether something is, or will be, extracted in that folder
  bool extractsIn(const QString& destination) const;
  void cancelAll();

  //! Of all of them
  void progress(qint64 received, qint64 total) W_SIGNAL(progress, received, total);
  void progressOf(const QString& key, qint64 received, qint64 total)
      W_SIGNAL(progressOf, key, received, total);
  //! None is left
  void finished() W_SIGNAL(finished);

private:
  struct Running
  {
    Download download;
    //! Empty while it waits for its folder
    std::function<void()> cancel;
    qint64 received{};
    qint64 total{};
  };
  Running* find(const QString& key);
  void launch(const QString& key);
  void dropWaiting(const QString& destination);
  void end(const QString& key);
  void update();

  std::vector<Running> m_running;
  //! Since something is under way
  QStringList m_installed;
  QStringList m_remarks;
  //! Whether they are all files to browse, such as sounds
  bool m_media{true};
  QTimer m_nextUpdate;
};
}
