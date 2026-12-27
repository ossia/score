#pragma once
#include <score/graphics/widgets/Constants.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/widgets/Pixmap.hpp>

#include <QGraphicsItem>
#include <QGraphicsPixmapItem>
#include <QObject>

#include <score_lib_base_export.h>

#include <verdigris>

namespace score
{
class SCORE_LIB_BASE_EXPORT QGraphicsPixmapToggle final
    : public QObject
    , public PixmapIconItem
{
  W_OBJECT(QGraphicsPixmapToggle)
  SCORE_GRAPHICS_ITEM_TYPE(150)

  QPixmap m_pressed, m_released;
  bool m_toggled{};
  bool m_opens{};

public:
  QGraphicsPixmapToggle(QPixmap pressed, QPixmap released, QGraphicsItem* parent);

  void setPixmaps(QPixmap pressed, QPixmap released);

  void toggle();
  void setState(bool toggled);
  //! What it shows or hides is a window: it looks pressed as long as it is there
  void setOpens(bool opens);

public:
  void toggled(bool arg_1) E_SIGNAL(SCORE_LIB_BASE_EXPORT, toggled, arg_1)
  //! Right-click; the position is in screen coordinates
  void contextMenuRequested(QPoint pos)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, contextMenuRequested, pos)

private:
  void showState();

protected:
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
};
}
