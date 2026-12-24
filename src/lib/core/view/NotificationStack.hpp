#pragma once
#include <QBasicTimer>
#include <QObject>

#include <score_lib_base_export.h>

#include <cstddef>
#include <cstdint>
#include <vector>

class QWidget;
namespace score
{
class NotificationCard;
class NotificationMore;

/**
 * @brief The cards of the notifications, in the bottom right corner of a part
 * of a window.
 *
 * They take neither the focus nor the place of anything. Errors stay until
 * they are closed or solved, the others go after some time: not while the mouse
 * or the focus is on them, nor under a dialog.
 */
class SCORE_LIB_BASE_TEST_EXPORT NotificationStack final : public QObject
{
public:
  static constexpr int maxCards = 3;

  //! `corner` is a widget of `window`
  NotificationStack(QWidget& window, QWidget& corner);
  ~NotificationStack() override;

  //! Those shown, from the top one
  std::vector<QWidget*> cards() const;
  //! How long the notifications that go by themselves stay, for the tests
  void setTimeScale(double s) noexcept { m_timeScale = s; }

private:
  bool eventFilter(QObject* obj, QEvent* ev) override;
  void timerEvent(QTimerEvent* ev) override;

  void refresh();
  void place();
  void showMore();
  void raise();

  QWidget& m_window;
  QWidget& m_corner;
  //! In the order of the notifications: the first is the lowest
  std::vector<NotificationCard*> m_cards;
  NotificationMore* m_more{};
  //! Of those with a place, once there is no room for all
  std::size_t m_first{};
  double m_timeScale{1.};
  QBasicTimer m_timer;
  bool m_expanded{};
};
}
