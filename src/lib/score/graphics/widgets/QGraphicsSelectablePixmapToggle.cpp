#include <score/graphics/widgets/QGraphicsSelectablePixmapToggle.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/CursorTheme.hpp>

#include <QApplication>
#include <QDrag>
#include <QGraphicsSceneMouseEvent>
#include <QGuiApplication>
#include <QMimeData>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::QGraphicsDraggablePixmap);

namespace score
{
QGraphicsDraggablePixmap::QGraphicsDraggablePixmap(
    QPixmap pressed, QPixmap released, QGraphicsItem* parent)
    : PixmapIconItem{released, parent}
    , m_pressed{std::move(pressed)}
    , m_released{std::move(released)}
{
}

void QGraphicsDraggablePixmap::setPixmaps(QPixmap pressed, QPixmap released)
{
  m_pressed = std::move(pressed);
  m_released = std::move(released);
  setPixmap(m_released);
}

void QGraphicsDraggablePixmap::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  m_didDrag = false;
  setPixmap(m_pressed);
  event->accept();
}

void QGraphicsDraggablePixmap::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  {
    auto min_dist = (event->screenPos() - event->buttonDownScreenPos(Qt::LeftButton))
                        .manhattanLength()
                    >= QApplication::startDragDistance();
    if(min_dist && this->createDrag)
    {
      m_didDrag = true;
      QMimeData* mime = new QMimeData;
      this->createDrag(*mime);

      auto drag = new QDrag{this};
      drag->setMimeData(mime);
      score::CursorTheme::instance().setDragCursors(*drag);
      drag->exec();
    }
  }

  event->accept();
}

void QGraphicsDraggablePixmap::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  if(!m_didDrag && this->click)
  {
    this->click(event->button(), event->screenPos());
  }
  m_didDrag = false;
  setPixmap(m_released);
  event->accept();
}
}
