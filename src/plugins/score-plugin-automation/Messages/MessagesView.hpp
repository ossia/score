#pragma once
#include <Process/LayerView.hpp>
#include <Process/ZoomHelper.hpp>

#include <Messages/MessagesModel.hpp>

#include <score_plugin_automation_export.h>

#include <QPointer>

#include <functional>
#include <optional>
#include <vector>

#include <verdigris>

namespace Messages
{
class LaneTargets;
/**
 * A lane per address, over a strip with a mark per date: a State's worth of
 * messages. A value is a bar as long as it holds, an event is a diamond. Where
 * there are more messages than pixels, each column of pixels shows its last.
 */
class SCORE_PLUGIN_AUTOMATION_EXPORT View final : public Process::LayerView
{
  W_OBJECT(View)
public:
  View(const ProcessModel& model, QGraphicsItem* parent);
  ~View() override;

  //! Height of the strip of dates
  static constexpr double headerHeight = 10.;
  //! Below this a lane is hard to aim at and its address cannot be read:
  //! those that do not fit are scrolled to
  static constexpr double minLaneHeight = 16.;

  void setZoomRatio(ZoomRatio r);
  void reload();
  //! Those that are missing are shown as such
  void setTargets(const LaneTargets& t);

  //! Where a date dragged to goes
  std::function<TimeVal(TimeVal)> snap;

  double laneHeight() const noexcept;
  double laneTop(int lane) const noexcept;
  //! How far the lanes are scrolled, and how far they can be
  double scroll() const noexcept { return m_scroll; }
  double maxScroll() const noexcept;
  void setScroll(double y);
  double x(TimeVal date) const noexcept;
  TimeVal dateAt(double x) const noexcept;
  //! The lane under a point, by place in lanes()
  std::optional<int> laneAt(QPointF pos) const noexcept;
  //! The message drawn closest to a point, by place in messages()
  //! By its mark, or by the text of its value
  std::optional<int64_t> messageAt(QPointF pos) const noexcept;
  //! Where the value of the i-th message of a lane is written, from its mark on.
  //! Empty when there is no room for it.
  QRectF valueText(int lane, int64_t i) const;
  //! The date whose mark is under a point of the strip
  std::optional<TimeVal> stateAt(QPointF pos) const noexcept;

  //! Places in messages(), in order
  const std::vector<int64_t>& selection() const noexcept
  {
    return m_model.selectedMessages();
  }
  void select(std::vector<int64_t> messages);

  //! The marks drawn in a lane by the last paint
  int64_t marksDrawn() const noexcept { return m_marksDrawn; }

  void moveRequested(TimeVal delta, bool copy)
      E_SIGNAL(SCORE_PLUGIN_AUTOMATION_EXPORT, moveRequested, delta, copy)
  void activated(QPointF pos, QPoint screenPos)
      E_SIGNAL(SCORE_PLUGIN_AUTOMATION_EXPORT, activated, pos, screenPos)
  void dragOutRequested() E_SIGNAL(SCORE_PLUGIN_AUTOMATION_EXPORT, dragOutRequested)
  //! By the keyboard, by a number of pixels
  void nudgeRequested(int pixels)
      E_SIGNAL(SCORE_PLUGIN_AUTOMATION_EXPORT, nudgeRequested, pixels)

  //! The messages that the drag going on would replace, by place
  std::vector<int64_t> replaced() const;

private:
  struct LaneMarks
  {
    std::vector<int64_t> messages;
    double min{}, max{};
    bool numeric{};
  };
  enum class Drag : uint8_t
  {
    None,
    Pressed,
    Move,
    Band,
    Scroll,
    Out
  };

  void paint_impl(QPainter*) const override;
  void paintHeader(QPainter& p, double left, double right) const;
  void paintLane(QPainter& p, int lane, double left, double right) const;
  void paintSent(QPainter& p, int lane, double left, double right) const;
  void paintSelection(QPainter& p, double left, double right) const;
  void paintReplaced(QPainter& p, double left, double right) const;
  double playedEndX() const;
  void paintScrollBar(QPainter& p, double right) const;
  //! What the view shows of the layer: where the bar of a wide one is
  std::pair<double, double> visibleSpan() const;
  //! The handle of the scroll bar, empty when everything fits
  QRectF scrollHandle(double right) const noexcept;

  void scrollTo(double handleTop);
  //! Scrolls to the selected messages when none of them is seen
  void showSelection();

  void heightChanged(qreal) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent*) override;
  void wheelEvent(QGraphicsSceneWheelEvent*) override;

  void mousePressEvent(QGraphicsSceneMouseEvent*) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent*) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent*) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent*) override;
  void keyPressEvent(QKeyEvent*) override;
  void dragEnterEvent(QGraphicsSceneDragDropEvent*) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent*) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent*) override;
  void dropEvent(QGraphicsSceneDragDropEvent*) override;

  int64_t firstInLane(const LaneMarks& l, TimeVal date) const noexcept;
  //! What is written for the value of a message: the name of the scene it launches
  QString label(int lane, const ossia::value& v, int limit = 80) const;
  void selectBand();
  //! The message next to the selected one: in its lane, or in another
  void selectNext(int along, int lanes);

  const ProcessModel& m_model;
  QPointer<const LaneTargets> m_targets;
  std::vector<LaneMarks> m_lanes;
  mutable std::vector<QRectF> m_rects;
  mutable int64_t m_marksDrawn{};
  ZoomRatio m_zoom{};
  double m_scroll{};
  double m_scrollGrab{};
  QPointF m_press;
  QPointF m_current;
  TimeVal m_grabbed{};
  TimeVal m_delta{};
  //! What is being dropped, and where it would go
  std::vector<TimedMessage> m_incoming;
  TimeVal m_dropDate{};
  Drag m_drag{Drag::None};
  bool m_copies{};
};

//! A value in a few characters: `limit` at most, or so
SCORE_PLUGIN_AUTOMATION_EXPORT QString shortText(const ossia::value& v, int limit = 80);
}

