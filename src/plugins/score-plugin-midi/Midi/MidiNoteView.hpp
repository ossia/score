#pragma once
#include <Midi/MidiNote.hpp>

#include <QGraphicsItem>

namespace Midi
{
class View;
class Presenter;
class NoteView final : public QGraphicsItem
{
  Q_INTERFACES(QGraphicsItem)
public:
  const Note& note;

  NoteView(const Note& n, Presenter& presenter, View* parent);

  void setWidth(qreal w) noexcept
  {
    if(m_width != w)
    {
      prepareGeometryChange();
      m_width = w;
    }
  }

  void setHeight(qreal h) noexcept
  {
    if(m_height != h)
    {
      prepareGeometryChange();
      m_height = h;
    }
  }

  QRectF rect() const noexcept { return {0, 0, m_width, m_height}; }
  QRectF boundingRect() const override;
  QPainterPath shape() const override;
  bool contains(const QPointF& pos) const override;
  bool collidesWithPath(
      const QPainterPath& path, Qt::ItemSelectionMode mode) const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  QRectF computeRect() const noexcept;
  QPointF closestPos(QPointF note) const noexcept;
  //! Where the note starts once magnetism has applied to `x`.
  double snappedX(double x) const noexcept;
  //! The width that puts the note's end where magnetism takes it.
  double snappedWidth(double width) const noexcept;

private:
  bool canEdit() const;
  bool atEnd(QPointF pos) const;
  enum class Lit : uint8_t
  {
    None,
    Note,
    End
  };
  void light(Lit lit);
  QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;
  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

  Presenter& m_presenter;

  float m_width{};
  float m_height{};

  enum Action
  {
    None,
    Move,
    Scale,
    ChangeVelocity,
    Duplicate
  } m_action{};
  //! The pointer went further than a click from where it was pressed
  bool m_dragging{};
  Lit m_lit{};
};
}
