#pragma once

#include <QGraphicsItem>
#include <QPoint>
#include <QRect>

#include <score_plugin_curve_export.h>

#include <score/graphics/Envelope.hpp>

#include <verdigris>

class QGraphicsSceneContextMenuEvent;
class QGraphicsSimpleTextItem;
class QGraphicsSceneMouseEvent;
class QKeyEvent;
class QPainter;
class QStyleOptionGraphicsItem;
class QWidget;

namespace Curve
{
class Presenter;
class Model;
class SCORE_PLUGIN_CURVE_EXPORT View final
    : public QObject
    , public QGraphicsItem
{
  W_OBJECT(View)
  Q_INTERFACES(QGraphicsItem)
public:
  explicit View(QGraphicsItem* parent) noexcept;
  ~View() override;

  void setModel(Curve::Presenter* p, const Curve::Model* m) noexcept;
  void setDirectDraw(bool) noexcept;
  bool directDraw() const noexcept { return m_directDraw; }
  void setDefaultWidth(double w) noexcept;
  void setRect(const QRectF& theRect) noexcept;
  QRectF boundingRect() const override;

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  void setSelectionArea(const QRectF&) noexcept;
  QPixmap pixmap(const QRectF& area) noexcept;

  void setValueTooltip(QPointF pos, const QString&) noexcept;

public:
  void pressed(QPointF arg_1) E_SIGNAL(SCORE_PLUGIN_CURVE_EXPORT, pressed, arg_1)
  void moved(QPointF arg_1) E_SIGNAL(SCORE_PLUGIN_CURVE_EXPORT, moved, arg_1)
  void released(QPointF arg_1) E_SIGNAL(SCORE_PLUGIN_CURVE_EXPORT, released, arg_1)
  void doubleClick(QPointF arg_1) E_SIGNAL(SCORE_PLUGIN_CURVE_EXPORT, doubleClick, arg_1)

  void escPressed() E_SIGNAL(SCORE_PLUGIN_CURVE_EXPORT, escPressed)

  void keyPressed(int arg_1) E_SIGNAL(SCORE_PLUGIN_CURVE_EXPORT, keyPressed, arg_1)
  void keyReleased(int arg_1) E_SIGNAL(SCORE_PLUGIN_CURVE_EXPORT, keyReleased, arg_1)

  void contextMenuRequested(const QPoint& arg_1, const QPointF& arg_2)
      E_SIGNAL(SCORE_PLUGIN_CURVE_EXPORT, contextMenuRequested, arg_1, arg_2)

private:
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  bool sceneEvent(QEvent* event) override;

  void keyPressEvent(QKeyEvent* ev) override;
  void keyReleaseEvent(QKeyEvent* ev) override;

  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  void contextMenuEvent(QGraphicsSceneContextMenuEvent*) override;

  void drawEnvelope(QPainter& painter, QRectF exposed);

  Curve::Presenter* m_presenter{};
  const Curve::Model* m_model{};
  // Of the model's points, rebuilt on the next paint after a change.
  score::MinMaxPyramid m_pyramid;
  // Their abscissas, contiguous: searched on every paint.
  ossia::pod_vector<double> m_xs;
  //! The chains of segments of the curve, [first, last) in m_xs: a curve can
  //! have holes, which are not drawn across
  std::vector<std::pair<std::size_t, std::size_t>> m_chains;
  //! The points the curve is drawn through, kept from one rebuild to the next
  std::vector<QPointF> m_shape;
  bool m_pyramidDirty{true};
  QRectF m_rect; // The rect in which the whole curve must fit.
  QRectF m_selectArea;
  QPointF m_tooltipPos;
  QString m_tooltip;
  QGraphicsSimpleTextItem* m_tooltipItem{};
  double m_defaultW{};
  bool m_directDraw{false};
  bool m_pressed{false};
  QPointF m_lastScenePos;
};
}
