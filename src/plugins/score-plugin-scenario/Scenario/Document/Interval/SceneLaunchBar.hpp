#pragma once
#include <Scenario/Document/Interval/SceneTag.hpp>

#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <memory>
#include <vector>

namespace Scenario
{
class IntervalModel;

//! The scenes that the interval whose nodes are shown plays: a click launches one. It takes
//! no room when there is none.
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT SceneLaunchBar final : public QWidget
{
public:
  static constexpr int Height = 24;

  explicit SceneLaunchBar(QWidget* parent);

  //! Null: hidden
  void setInterval(const IntervalModel* interval);

  //! Empty for those that do not fit: a last button lists them
  const std::vector<SceneTag>& tags() const noexcept { return m_tags; }
  const QRectF& more() const noexcept { return m_more; }

private:
  void refresh();
  void layOut();
  void updateLooks();
  //! -1: none. The one that lists the others is after the last one.
  int tagAt(QPointF pos) const noexcept;
  //! `tag`: the one it is asked on
  void openMenu(QPoint global, int tag = -1);

  void paintEvent(QPaintEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void leaveEvent(QEvent*) override;
  void contextMenuEvent(QContextMenuEvent* event) override;
  bool event(QEvent* event) override;

  QPointer<const IntervalModel> m_shown;
  //! Whose scenes these are: itself or one around it
  QPointer<const IntervalModel> m_interval;
  std::unique_ptr<QObject> m_watch;
  std::vector<SceneTag> m_tags;
  QRectF m_more;
  QTimer m_blinking;
  int m_hovered{-1};
  int m_pressed{-1};
};
}
