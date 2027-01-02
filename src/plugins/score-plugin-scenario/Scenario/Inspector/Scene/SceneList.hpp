#pragma once
#include <Scenario/Document/Interval/TriggerMark.hpp>

#include <QListWidget>
#include <QTimer>

#include <score_plugin_scenario_export.h>

#include <functional>

namespace Scenario
{
class IntervalModel;

//! One row per scene: its color, its name, a button that launches it. The color
//! and the button are used without selecting the row.
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT SceneList final : public QListWidget
{
public:
  enum class Part
  {
    None,
    Color,
    Name,
    Trigger,
    Launch
  };

  SceneList(const IntervalModel& interval, QWidget* parent);
  ~SceneList();

  void refresh();
  void refreshTriggers();
  TriggerLook trigger(int row) const;
  //! The scene under what is being dragged, -1 without one
  int dropRow() const noexcept { return m_dropRow; }
  //! In the coordinates of the viewport
  QRect partRect(int row, Part part) const;

  std::function<void(int row)> launch;
  std::function<void(int row)> remove;
  std::function<void(int row, QPoint global)> color;
  std::function<void(int row, int to)> move;
  std::function<void(int row, QPoint global)> menu;
  //! An address, a state, a control or processes
  std::function<void(int row, const QMimeData&)> drop;
  //! About what is under the mouse, empty once it is elsewhere
  std::function<void(const QString&)> tell;

private:
  QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override;
  bool event(QEvent* event) override;
  bool viewportEvent(QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void contextMenuEvent(QContextMenuEvent* event) override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dragLeaveEvent(QDragLeaveEvent* event) override;
  void dropEvent(QDropEvent* event) override;
  void setDropRow(int row);
  void refreshStatus();
  void setHovered(int row, Part part);

  struct Hit
  {
    int row{-1};
    Part part{};
    friend bool operator==(const Hit&, const Hit&) noexcept = default;
  };
  Hit hit(QPoint pos) const;
  static bool isButton(Part p) { return p == Part::Color || p == Part::Launch; }

  class Delegate;
  const IntervalModel& m_interval;
  std::vector<TriggerLook> m_triggers;
  QTimer m_blinking;
  Hit m_hovered, m_pressed;
  int m_dropRow{-1};
  bool m_droppable{};
};
}
