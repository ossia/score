#include "SnapLine.hpp"

#include <score/model/Skin.hpp>

#include <QEvent>
#include <QGraphicsScene>
#include <QKeyEvent>
#include <QPen>

#include <cmath>

namespace Scenario
{
SnapLine::SnapLine(QGraphicsItem& over)
    : QGraphicsLineItem{&over}
{
  constexpr double over_all = 1e6;
  setZValue(over_all);
  setAcceptedMouseButtons(Qt::NoButton);
  setVisible(false);
}

void SnapLine::show(double x)
{
  QPen pen{score::Skin::instance().Gray.color(), 1., Qt::DashLine};
  pen.setCosmetic(true);
  setPen(pen);
  x = std::round(x) + 0.5;
  setLine(x, 0., x, parentItem()->boundingRect().bottom());
  if(isVisible())
    return;
  setVisible(true);
  if(auto s = scene())
    s->installEventFilter(this);
}

void SnapLine::hide()
{
  if(!isVisible())
    return;
  setVisible(false);
  if(auto s = scene())
    s->removeEventFilter(this);
}

bool SnapLine::eventFilter(QObject*, QEvent* event)
{
  const bool ends
      = event->type() == QEvent::GraphicsSceneMouseRelease
        || (event->type() == QEvent::KeyPress
            && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape);
  if(ends)
    hide();
  return false;
}
}
