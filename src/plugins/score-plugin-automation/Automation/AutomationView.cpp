// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "AutomationView.hpp"

#include <State/MessageListSerialization.hpp>

#include <Process/LayerView.hpp>

#include <score/model/Skin.hpp>

#include <QGraphicsItem>
#include <QGraphicsSceneDragDropEvent>
#include <QMimeData>
#include <QPainter>
#include <qnamespace.h>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Automation::LayerView)
namespace Automation
{
LayerView::LayerView(QGraphicsItem* parent)
    : Process::LayerView{parent}
{
  setZValue(1);
  setFlags(
      ItemClipsToShape | ItemClipsChildrenToShape | ItemIsSelectable | ItemIsFocusable);
  setAcceptDrops(true);
}

LayerView::~LayerView() { }

void LayerView::paint_impl(QPainter* painter) const { }

void LayerView::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  if(event->mimeData()->hasFormat(score::mime::messagelist()))
    event->accept();
  else
    Process::LayerView::dragEnterEvent(event);
}

void LayerView::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  if(event->mimeData()->hasFormat(score::mime::messagelist()))
    dropReceived(event->pos(), *event->mimeData());
  else
    Process::LayerView::dropEvent(event);
}

QPixmap LayerView::pixmap(const QRectF& area) noexcept
{
  if(m_curveView)
    return m_curveView->pixmap(area);
  else
    return QPixmap();
}
}
