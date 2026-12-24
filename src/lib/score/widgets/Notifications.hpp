#pragma once
#include <QDateTime>
#include <QObject>
#include <QString>

#include <score_lib_base_export.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <vector>
#include <verdigris>

namespace score
{
enum class NotificationKind : uint8_t
{
  Information,
  Warning,
  Error,
  //! Something under way, which replaces itself by one of the others when done
  Progress
};

struct NotificationAction
{
  QString text;
  //! Run from the event loop, in the GUI thread: it may open a dialog
  std::function<void()> run;
};

//! What a card in the corner of the main window says.
struct Notification
{
  //! What it is about: a later one with the same id takes its place, and
  //! dismissNotification() removes it. Its title and text when empty.
  QString id;
  QString title;
  QString text;
  //! At most two
  std::vector<NotificationAction> actions;
  //! From 0 to 1, for Progress; negative when unknown
  double progress{-1.};
  NotificationKind kind{NotificationKind::Information};
  //! Until it is closed or one of its actions chosen, as an error
  bool stays{};
};

//! Shows a notification, without waiting for anyone. From any thread.
SCORE_LIB_BASE_EXPORT void notify(Notification n);

//! The problem is solved, or the work over. From any thread.
SCORE_LIB_BASE_EXPORT void dismissNotification(const QString& id);

/**
 * @brief The notifications shown, and those of the session. GUI thread only.
 *
 * Without a main window to show them (tests, scripts, no GUI) they are logged
 * and kept here all the same.
 */
class SCORE_LIB_BASE_EXPORT Notifications final : public QObject
{
  W_OBJECT(Notifications)
public:
  struct Item
  {
    Notification content;
    QDateTime time;
    //! Changes each time it is posted again
    uint64_t serial{};
    int count{1};
  };
  struct Record
  {
    QString id;
    QString title;
    QString text;
    QDateTime time;
    int count{1};
    NotificationKind kind{};
  };
  static constexpr std::size_t maxRecords = 200;

  static Notifications& instance();

  void post(Notification n);
  void dismiss(const QString& id);
  //! Their actions may be code of plug-ins: before these are unloaded
  void clear();

  //! Oldest first
  const std::vector<Item>& active() const noexcept { return m_active; }
  const std::deque<Record>& history() const noexcept { return m_history; }

  void changed() E_SIGNAL(SCORE_LIB_BASE_EXPORT, changed)
  void historyChanged() E_SIGNAL(SCORE_LIB_BASE_EXPORT, historyChanged)

private:
  Notifications();
  ~Notifications() override;

  std::vector<Item> m_active;
  std::deque<Record> m_history;
  uint64_t m_serial{};
};
}
