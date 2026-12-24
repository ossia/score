#include "Notifications.hpp"

#include <ossia/detail/algorithms.hpp>

#include <QCoreApplication>
#include <QDebug>
#include <QThread>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::Notifications)

namespace score
{
namespace
{
template <typename F>
void inGuiThread(F&& f)
{
  auto app = QCoreApplication::instance();
  if(!app)
    return;
  if(QThread::currentThread() == app->thread())
    f();
  else
    QMetaObject::invokeMethod(app, std::forward<F>(f), Qt::QueuedConnection);
}

void log(const Notification& n)
{
  const QString line
      = n.text.isEmpty() ? n.title : n.title + QStringLiteral(": ") + n.text;
  switch(n.kind)
  {
    case NotificationKind::Information:
      qInfo().noquote() << line;
      break;
    case NotificationKind::Warning:
    case NotificationKind::Error:
      qWarning().noquote() << line;
      break;
    case NotificationKind::Progress:
      break;
  }
}
}

void notify(Notification n)
{
  inGuiThread([n = std::move(n)]() mutable {
    Notifications::instance().post(std::move(n));
  });
}

void dismissNotification(const QString& id)
{
  inGuiThread([id] { Notifications::instance().dismiss(id); });
}

Notifications::Notifications() = default;
Notifications::~Notifications() = default;

Notifications& Notifications::instance()
{
  static Notifications self;
  return self;
}

void Notifications::post(Notification n)
{
  if(n.id.isEmpty())
    n.id = n.title + QChar('\n') + n.text;
  if(n.actions.size() > 2)
    n.actions.resize(2);
  log(n);

  const auto now = QDateTime::currentDateTime();
  const bool progress = n.kind == NotificationKind::Progress;

  auto it = ossia::find_if(m_active, [&](const Item& i) { return i.content.id == n.id; });
  // The same problem again, rather than the end of what was under way
  const bool again
      = it != m_active.end() && !progress && it->content.kind == n.kind;
  const int count = again ? it->count + 1 : 1;

  if(!progress)
  {
    const auto last = std::find_if(
        m_history.rbegin(), m_history.rend(),
        [&](const Record& r) { return r.id == n.id; });
    if(again && last != m_history.rend())
      m_history.erase(std::next(last).base());
    m_history.push_back({n.id, n.title, n.text, now, count, n.kind});
    if(m_history.size() > maxRecords)
      m_history.pop_front();
  }

  Item item{std::move(n), now, ++m_serial, count};
  if(it != m_active.end())
    *it = std::move(item);
  else
    m_active.push_back(std::move(item));

  changed();
  if(!progress)
    historyChanged();
}

void Notifications::dismiss(const QString& id)
{
  if(std::erase_if(m_active, [&](const Item& i) { return i.content.id == id; }) > 0)
    changed();
}

void Notifications::clear()
{
  if(m_active.empty())
    return;
  m_active.clear();
  changed();
}
}
