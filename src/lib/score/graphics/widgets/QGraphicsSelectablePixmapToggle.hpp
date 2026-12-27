#pragma once
#include <score/graphics/widgets/Constants.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/widgets/Pixmap.hpp>

#include <QGraphicsItem>
#include <QGraphicsPixmapItem>
#include <QObject>

#include <score_lib_base_export.h>

#include <functional>
#include <verdigris>

class QMimeData;
namespace score
{
class SCORE_LIB_BASE_EXPORT QGraphicsDraggablePixmap final
    : public QObject
    , public PixmapIconItem
{
  W_OBJECT(QGraphicsDraggablePixmap)
  SCORE_GRAPHICS_ITEM_TYPE(180)

  QPixmap m_pressed, m_released;

public:
  QGraphicsDraggablePixmap(QPixmap pressed, QPixmap released, QGraphicsItem* parent);

  void setPixmaps(QPixmap pressed, QPixmap released);

  std::function<void(QMimeData&)> createDrag;
  std::function<void(Qt::MouseButton, QPointF)> click;

protected:
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

  bool m_didDrag{};
};
}
