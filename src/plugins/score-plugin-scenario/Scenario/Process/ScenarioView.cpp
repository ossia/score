// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioView.hpp"

#include <Process/LayerView.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>

#include <QApplication>
#include <score/model/Skin.hpp>

#include <QColor>
#include <QDrag>
#include <QGraphicsItem>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QPen>
#include <QPointer>
#include <QWidget>
#include <qnamespace.h>

#include <wobjectimpl.h>

namespace Scenario
{
ScenarioView::ScenarioView(QGraphicsItem* parent)
    : LayerView{parent}
{
  this->setFlags(ItemIsSelectable | ItemIsFocusable | ItemClipsChildrenToShape);
  setAcceptDrops(true);

  this->setZValue(1);
}

ScenarioView::~ScenarioView() = default;

void ScenarioView::paint_impl(QPainter* painter) const
{
  painter->setRenderHint(QPainter::Antialiasing, false);
  auto& skin = score::Skin::instance();
  if(m_lock)
  {
    painter->setBrush({skin.Warn3.color(), Qt::DiagCrossPattern});
    painter->drawRect(boundingRect());
  }

  if(m_selectArea != QRectF{})
  {
    const QColor sel = skin.Light.color();
    QColor fill = sel;
    fill.setAlpha(40);

    painter->setPen(QPen{sel, 2, Qt::DashLine, Qt::SquareCap, Qt::BevelJoin});
    painter->setBrush(fill);
    painter->drawRect(m_selectArea);
  }

  if(m_snapLine)
  {
    painter->setPen(QPen{skin.Gray.color(), 1, Qt::DashLine});

    double x = *m_snapLine;
    painter->drawLine(x, 0, x, height());
  }

  if(m_dragLine)
  {
    painter->setRenderHint(QPainter::Antialiasing, true);
    const QRectF& rec = *m_dragLine;
    painter->setPen(QPen{skin.Gray.color(), 2, Qt::DashLine});
    painter->drawLine(rec.topLeft(), rec.bottomLeft());
    painter->drawLine(rec.bottomLeft(), rec.bottomRight());
    painter->drawEllipse(rec.bottomRight(), 3., 3.);
    painter->setRenderHint(QPainter::Antialiasing, false);

    painter->drawText(rec.adjusted(5, -15, 0, -3), Qt::TextDontClip, m_dragText);
  }
}

void ScenarioView::drawDragLine(QPointF left, QPointF right, const QString& txt)
{
  m_dragLine = QRectF(left, right);
  m_dragText = txt;
  update();
}

void ScenarioView::stopDrawDragLine()
{
  m_dragLine = std::nullopt;
  update();
}

void ScenarioView::movedAsked(const QPointF& p)
{
  QRectF r{m_previousPoint.x(), m_previousPoint.y(), 1, 1};
  ensureVisible(mapRectFromScene(r), 30, 30);
  moved(p);

  // we use the last pos, because if not there's a larsen and crash
  m_previousPoint = p;
}

void ScenarioView::setSnapLine(std::optional<double> s)
{
  if(m_snapLine != s)
  {
    m_snapLine = s;
    update();
  }
}

void ScenarioView::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  m_moving = false;
  if(event->button() == Qt::LeftButton && !(qApp->keyboardModifiers() & Qt::ALT))
  {
    pressed(event->scenePos());
  }

  event->accept();
}

void ScenarioView::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  if(qApp->keyboardModifiers() & Qt::ALT)
  {
    JSONReader r;
    copySelectedScenarioElements(r, m_scenario->model());
    if(!r.empty())
    {
      const QPointer self{this};
      auto d = new QDrag{qApp->activeWindow()};
      auto m = new QMimeData;
      m->setData(score::mime::scenariodata(), r.toByteArray());
      d->setMimeData(m);
      d->exec();
      if(!self)
        return;
    }
  }
  else
  {
    if(m_moving
       || (event->buttonDownScreenPos(Qt::LeftButton) - event->screenPos())
                  .manhattanLength()
              > QApplication::startDragDistance())
    {
      m_moving = true;
      moved(event->scenePos());
    }
  }
  event->accept();
}

void ScenarioView::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  m_moving = false;
  released(event->scenePos());
  event->accept();
}

void ScenarioView::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->button() == Qt::LeftButton)
    doubleClicked(event->pos());

  event->accept();
}

void ScenarioView::keyPressEvent(QKeyEvent* event)
{
  QGraphicsItem::keyPressEvent(event);

  switch(event->key())
  {
    case Qt::Key_Escape:
      escPressed();
      break;
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Left:
    case Qt::Key_Right:
      keyPressed(event->key());
    default:
      break;
  }

  event->accept();
}

void ScenarioView::keyReleaseEvent(QKeyEvent* event)
{
  QGraphicsItem::keyReleaseEvent(event);

  switch(event->key())
  {
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Left:
    case Qt::Key_Right:
      keyReleased(event->key());
    default:
      break;
  }
  event->accept();
}

void ScenarioView::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  dragEnter(event->pos(), *event->mimeData());

  event->accept();
}

void ScenarioView::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  dragMove(event->pos(), *event->mimeData());

  event->accept();
}

void ScenarioView::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  dragLeave(event->pos(), *event->mimeData());

  event->accept();
}

void ScenarioView::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  dropReceived(event->pos(), *event->mimeData());

  event->accept();
}
}
