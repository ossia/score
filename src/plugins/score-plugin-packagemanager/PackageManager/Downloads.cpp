#include "Downloads.hpp"

#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/ProcessWidget.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/widgets/Notifications.hpp>

#include <core/view/Window.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QLocale>
#include <QPointer>

#include <utility>

#include <wobjectimpl.h>
#include <zipdownloader.hpp>
W_OBJECT_IMPL(PM::Downloads)

namespace PM
{
static QString downloadsNotification()
{
  return QStringLiteral("package.downloads");
}

QString Downloads::failureNotification(const QString& name)
{
  return QStringLiteral("package.failed.") + name;
}

static void showProcesses()
{
  if(auto panel = score::GUIAppContext().findPanel<Library::ProcessPanel>())
    panel->processWidget().raisePanel();
}

static void showFiles()
{
  const auto& ctx = score::GUIAppContext();
  score::PanelDelegate* panel = ctx.findPanel<Library::UserPanel>();
  if(auto view = qobject_cast<score::View*>(ctx.mainWindow); view && panel)
    view->showPanel(panel->widget());
}

Downloads::Downloads()
{
  m_nextUpdate.setSingleShot(true);
  m_nextUpdate.setInterval(100);
  connect(&m_nextUpdate, &QTimer::timeout, this, &Downloads::update);
}

Downloads::~Downloads() = default;

Downloads::Running* Downloads::find(const QString& key)
{
  const auto it
      = ossia::find_if(m_running, [&](const Running& r) { return r.download.key == key; });
  return it != m_running.end() ? &*it : nullptr;
}

bool Downloads::running(const QString& key) const
{
  return ossia::any_of(
      m_running, [&](const Running& r) { return r.download.key == key; });
}

bool Downloads::extractsIn(const QString& destination) const
{
  return ossia::any_of(m_running, [&](const Running& r) {
    return r.download.destination == destination;
  });
}

bool Downloads::start(Download d)
{
  if(running(d.key))
    return false;

  score::dismissNotification(failureNotification(d.name));
  const QString key = d.key;
  const qint64 expected = d.expected;
  const bool wait = extractsIn(d.destination);
  m_running.push_back({.download = std::move(d), .cancel = {}, .total = expected});

  if(!wait)
    launch(key);
  update();
  return true;
}

void Downloads::launch(const QString& key)
{
  const auto& d = find(key)->download;
  const QUrl url = d.url;
  const QString destination = d.destination;
  const qint64 expected = d.expected;

  // The downloads are the application's: they can outlive this
  auto cancel = zdl::download_and_extract(
      url, destination,
      [self = QPointer{this}, this, key](const std::vector<QString>& files) {
    if(!self)
      return;
    // A copy: installing can start another one, which moves them
    const auto r = find(key);
    if(!r)
      return;
    const auto download = r->download;
    // Asked before: what shows it stops when it is told of the end
    const bool elsewhere = download.shownElsewhere && download.shownElsewhere();
    const auto remark = download.install(files);
    // A package of several archives is installed with the last one
    const auto same = ossia::count_if(m_running, [&](const Running& r) {
      return r.download.destination == download.destination;
    });
    if(remark && same == 1)
    {
      if(!elsewhere && !m_installed.contains(download.name))
      {
        m_installed.push_back(download.name);
        m_media &= download.kind == QStringLiteral("media");
      }
      if(!remark->isEmpty())
        m_remarks.push_back(*remark);
    }
    if(!remark)
      dropWaiting(download.destination);
    end(key);
  }, [self = QPointer{this}, this, key, expected](qint64 received, qint64 total) {
    if(!self)
      return;
    if(auto r = find(key))
    {
      r->received = received;
      r->total = total >= received ? total : expected;
      progressOf(key, received, r->total);
      // The network tells it many times a second; the end is told at once
      if(r->total > 0 && received >= r->total)
        update();
      else if(!m_nextUpdate.isActive())
        m_nextUpdate.start();
    }
  }, [self = QPointer{this}, this, key](const QString& error) {
    if(!self)
      return;
    const auto r = find(key);
    if(!r)
      return;
    const auto failed = r->download.failed;
    // Before it is told, which can start them all again
    dropWaiting(QString{r->download.destination});
    failed(error);
    end(key);
  });
  // It may only end from the event loop
  find(key)->cancel = std::move(cancel);
}

void Downloads::cancelAll()
{
  // Those which wait have nothing to undo: the one before them does it, in the
  // same folder
  std::erase_if(m_running, [](const Running& r) { return !r.cancel; });

  // The others end through their error callback
  std::vector<std::function<void()>> all;
  all.reserve(m_running.size());
  for(const auto& r : m_running)
    all.push_back(r.cancel);
  for(const auto& f : all)
    f();
}

void Downloads::dropWaiting(const QString& destination)
{
  std::erase_if(m_running, [&](const Running& r) {
    return !r.cancel && r.download.destination == destination;
  });
}

void Downloads::end(const QString& key)
{
  if(const auto it = ossia::find_if(
         m_running, [&](const Running& r) { return r.download.key == key; });
     it != m_running.end())
  {
    const QString destination = it->download.destination;
    m_running.erase(it);
    const auto next = ossia::find_if(m_running, [&](const Running& r) {
      return !r.cancel && r.download.destination == destination;
    });
    if(next != m_running.end())
      launch(QString{next->download.key});
  }

  if(!m_running.empty())
  {
    update();
    return;
  }

  m_nextUpdate.stop();
  const auto names = std::exchange(m_installed, {});
  const auto remarks = std::exchange(m_remarks, {});
  const bool media = std::exchange(m_media, true);
  if(names.isEmpty())
  {
    score::dismissNotification(downloadsNotification());
  }
  else
  {
    QStringList text = remarks;
    if(names.size() > 1)
      text.push_front(names.join(QStringLiteral(", ")));
    score::notify(
        {.id = downloadsNotification(),
         .title = names.size() == 1
                      ? tr("%1 is installed").arg(names.front())
                      : tr("%n packages are installed", nullptr, int(names.size())),
         .text = text.join(QChar('\n')),
         .actions = {{tr("Show in library"), media ? showFiles : showProcesses}},
         // Such as a restart to do: more than a word
         .kind = remarks.isEmpty() ? score::NotificationKind::Information
                                   : score::NotificationKind::Warning});
  }
  finished();
}

void Downloads::update()
{
  m_nextUpdate.stop();
  if(m_running.empty())
    return;

  qint64 received = 0, total = 0;
  bool known = true;
  QStringList names;
  for(const auto& r : m_running)
  {
    received += r.received;
    total += r.total;
    known &= r.total > 0;
    if((!r.download.shownElsewhere || !r.download.shownElsewhere())
       && !names.contains(r.download.name))
      names.push_back(r.download.name);
  }
  known &= total > 0;
  if(known)
    progress(received, total);

  if(names.isEmpty())
  {
    score::dismissNotification(downloadsNotification());
    return;
  }

  const QLocale locale;
  QString text;
  if(known && received >= total)
    text = tr("Installing…");
  else if(known)
    text = tr("%1 of %2").arg(
        locale.formattedDataSize(received, 1, QLocale::DataSizeTraditionalFormat),
        locale.formattedDataSize(total, 1, QLocale::DataSizeTraditionalFormat));
  else if(received > 0)
    text = locale.formattedDataSize(received, 1, QLocale::DataSizeTraditionalFormat);

  score::notify(
      {.id = downloadsNotification(),
       .title = names.size() == 1
                    ? tr("Downloading %1").arg(names.front())
                    : tr("Downloading %n packages", nullptr, int(names.size())),
       .text = text,
       .actions = {{tr("Cancel"), [this] { cancelAll(); }}},
       .progress = known && received < total ? double(received) / double(total) : -1.,
       .kind = score::NotificationKind::Progress});
}
}
