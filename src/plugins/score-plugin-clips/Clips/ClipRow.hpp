#pragma once
#include <Scenario/Document/Interval/FullView/IntervalRow.hpp>

#include <Clips/Commands/OngoingEdit.hpp>
#include <Clips/FadeLine.hpp>
#include <Clips/Track/TrackClip.hpp>

#include <score_plugin_clips_export.h>

#include <optional>
#include <vector>

namespace Clips
{
class ClipRow;

//! Over the slots of an open clip: its fades and its volume while the clip is pointed
//! at or selected, and what its loop repeats after its content. The mouse only takes
//! the fades, where nothing of the content is under it.
class SCORE_PLUGIN_CLIPS_TEST_EXPORT ClipOverSlots final : public QGraphicsItem
{
public:
  static constexpr int Type = 90082;

  ClipOverSlots(ClipRow& row, QGraphicsItem* parent);

  int type() const override { return Type; }
  void setSlots(std::vector<Scenario::IntervalRow::SlotArea> areas);
  void changed();

  [[nodiscard]] FadeLine line() const;
  [[nodiscard]] bool showsLine() const noexcept { return m_shown; }
  //! What is taken at this position. With \p bends, a point bends its slope.
  [[nodiscard]] FadePoint pick(QPointF pos, bool bends) const;
  [[nodiscard]] FadePoint lit() const noexcept { return m_lit; }
  //! What was clicked last: lit until something else is
  void setPicked(FadePoint point);
  [[nodiscard]] FadePoint picked() const noexcept { return m_picked; }
  //! From where the loop is repeated after the content
  [[nodiscard]] std::optional<double> turnsFrom() const;

  //! In the scene. None once it is out of it.
  void setMouse(std::optional<QPointF> pos);
  void updateLine();

  QRectF boundingRect() const override { return m_rect; }
  bool contains(const QPointF& pos) const override;
  bool collidesWithPath(
      const QPainterPath& path, Qt::ItemSelectionMode mode) const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

private:
  void paintTurns(QPainter& p, const QRectF& seen) const;
  void light(FadePoint point);
  //! A note, a point, a cable...
  [[nodiscard]] bool contentAt(QPointF scenePos) const;

  bool sceneEvent(QEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  ClipRow& m_row;
  std::vector<Scenario::IntervalRow::SlotArea> m_areas;
  QRectF m_rect;
  std::optional<QPointF> m_mouse;
  FadePoint m_lit{};
  FadePoint m_picked{};
  bool m_shown{};
  //! While the scene is asked what is there, this item is not
  mutable bool m_looking{};
};

//! In the ruler of an open clip: flags where it starts and ends in its content, and
//! the bar of its loop. What is at its default value is only drawn when it is pointed
//! at: such a clip looks like any interval.
class SCORE_PLUGIN_CLIPS_TEST_EXPORT ClipRow final : public Scenario::IntervalRow
{
public:
  static constexpr int Type = 90081;

  ClipRow(const ClipModel& clip, QGraphicsItem* parent);
  ~ClipRow() override;

  int type() const override { return Type; }
  void setZoomRatio(ZoomRatio ratio) override;
  void setWidth(double width) override;
  [[nodiscard]] TimeVal lastDate() const override;
  void setSlots(std::vector<SlotArea> areas) override;
  void setFloating(bool floating) override;
  [[nodiscard]] ClipOverSlots& overSlots() const noexcept { return *m_over; }

  enum class Part : uint8_t
  {
    None,
    //! Over the slots
    Fade,
    Start,
    End,
    //! Only when it loops
    LoopStart,
    LoopEnd,
    //! The bar, which moves both
    Loop,
    //! Between the flags
    Content
  };
  //! The nearest one, and the first in the list of those as near
  [[nodiscard]] Part hit(QPointF pos) const;
  //! Where the handle is taken. Empty if there is none.
  [[nodiscard]] QRectF handle(Part part) const;
  //! Whether it is drawn without being pointed at
  [[nodiscard]] bool marked(Part part) const;
  //! What the clip plays, unrolled when it loops
  [[nodiscard]] QRectF window() const;

  QRectF boundingRect() const override;
  bool contains(const QPointF& pos) const override;
  bool collidesWithPath(
      const QPainterPath& path, Qt::ItemSelectionMode mode) const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

private:
  friend class ClipOverSlots;
  bool eventFilter(QObject* watched, QEvent* event) override;
  void hover(QPointF pos);
  void light(Part part);
  //! \p fade: what is dragged of the fades, over the slots
  void press(Part part, QPointF pos, FadePoint fade = FadePoint::None);
  void move(QGraphicsSceneMouseEvent* event);
  void release();
  void cancel();
  void ungrabbed();
  void drag(QPointF pos);
  void reset(FadePoint point);
  //! What Delete takes of the fades: what is lit, if there is something of it
  [[nodiscard]] FadePoint removable() const;
  void toggleLoop();
  //! Where nothing of the clip takes the mouse
  [[nodiscard]] bool isBackground(QPointF scenePos) const;
  void selectClip();
  [[nodiscard]] bool anyMark() const;
  //! The condition or the trigger of an end of the interval
  [[nodiscard]] bool signAt(QPointF pos) const;
  template <typename F>
  [[nodiscard]] bool anySignature(const F& f) const;
  [[nodiscard]] bool signatureAt(double x) const;
  [[nodiscard]] QString help(Part part) const;

  //! Of a clip of a launcher, only the settings mean something
  [[nodiscard]] Placement placement() const;
  void place(EditBuilder& edit, const Placement& p) const;
  //! From a length here to one where the clip is
  [[nodiscard]] TimeVal played(TimeVal content) const noexcept;
  [[nodiscard]] TimeVal snapped(TimeVal date) const;

  bool sceneEvent(QEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  struct Dragged
  {
    Placement from;
    QPointF origin;
    FadeLine line;
    Part part{};
    FadePoint fade{};
    bool moved{};
  };

  const ClipModel& m_clip;
  ClipOverSlots* m_over{};
  OngoingEdit m_edit;
  std::optional<Dragged> m_dragged;
  double m_width{};
  ZoomRatio m_ratio{1.};
  Part m_lit{};
  //! Of a click on the background, in the screen
  std::optional<QPoint> m_pressed;
  bool m_floating{};
};

class ClipRowFactory final : public Scenario::IntervalRowFactory
{
  SCORE_CONCRETE("b7a7b3b2-5c0e-4a55-9a9d-1f3f1f0c6f52")
  Scenario::IntervalRow*
  make(const Scenario::IntervalModel& interval, QGraphicsItem* parent) const override;
};
}
