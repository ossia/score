// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "CurvePointView.hpp"

#include <score/model/Skin.hpp>

#include "CurvePointModel.hpp"

#include <Curve/CurveStyle.hpp>

#include <score/model/Identifier.hpp>
#include <score/selection/Selectable.hpp>
#include <score/tools/Bind.hpp>

#include <QCursor>
#include <QPainter>
#include <qgraphicssceneevent.h>
#include <qnamespace.h>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Curve::PointView)
namespace Curve
{
static const qreal radius = 4;
static const QRectF ellipse{-radius, -radius, 2. * radius, 2. * radius};
static const QPolygonF ellipsePath{[] {
  QPainterPath p;
  p.addEllipse(ellipse);
  return p.simplified().toFillPolygon();
}()};
PointView::PointView(
    const PointModel* model, const Curve::Style& style, QGraphicsItem* parent)
    : QGraphicsItem{nullptr}
    , m_style{style}
{
  this->setZValue(2);
  // Before it is in the scene: an item of a scene under the mouse asks the
  // window system where the mouse is when its cursor is set, a round trip to
  // the display server for every point of a curve
  this->setCursor(score::Skin::instance().cursor(Qt::CrossCursor));
  this->setFlag(ItemIsFocusable, false);
  // Bad on retina. :(
  // this->setCacheMode(QGraphicsItem::DeviceCoordinateCache);
  this->setParentItem(parent);

  setModel(model);
}

void PointView::setModel(const PointModel* model)
{
  if(model == m_model)
    return;
  if(m_model)
    QObject::disconnect(&m_model->selection, nullptr, this, nullptr);

  m_model = model;
  if(m_model)
  {
    con(m_model->selection, &Selectable::changed, this, &PointView::setSelected);
    setSelected(m_model->selection.get());
  }
}

const PointModel& PointView::model() const
{
  return *m_model;
}

const Id<PointModel>& PointView::id() const
{
  return m_model->id();
}

QRectF PointView::boundingRect() const
{
  const qreal gripSize = radius * 2.;
  return {-gripSize, -gripSize, 2. * gripSize, 2. * gripSize};
}

void PointView::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  painter->setRenderHint(QPainter::Antialiasing, true);
  if(!m_selected && !m_lit)
  {
    painter->setPen(m_style.PenPoint);
    painter->setBrush(m_style.BrushPoint);
  }
  else
  {
    painter->setPen(m_style.PenPointSelected);
    painter->setBrush(m_style.BrushPointSelected);
  }

  if(m_lit)
  {
    auto around = m_style.PointSelected.color();
    around.setAlphaF(0.35f);
    const auto pen = painter->pen();
    const auto brush = painter->brush();
    painter->setPen(Qt::NoPen);
    painter->setBrush(around);
    painter->drawEllipse(QPointF{}, 7., 7.);
    painter->setPen(pen);
    painter->setBrush(brush);
  }
  painter->drawPolygon(ellipsePath);
  painter->setRenderHint(QPainter::Antialiasing, false);
}

void PointView::setSelected(bool selected)
{
  m_selected = selected;
  update();
}

void PointView::setLit(bool lit)
{
  if(std::exchange(m_lit, lit) != lit)
    update();
}

void PointView::enable()
{
  this->setVisible(true);
}

void PointView::disable()
{
  this->setVisible(false);
}

void PointView::contextMenuEvent(QGraphicsSceneContextMenuEvent* ev)
{
  contextMenuRequested(ev->screenPos(), ev->scenePos());
}
}
