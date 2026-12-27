#pragma once
#include <score/graphics/widgets/Constants.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/widgets/Pixmap.hpp>

#include <QBasicTimer>
#include <QGraphicsItem>
#include <QObject>

#include <score_lib_base_export.h>

#include <verdigris>

namespace score
{
class SCORE_LIB_BASE_EXPORT QGraphicsPixmapButton final
    : public QObject
    , public PixmapIconItem
{
  W_OBJECT(QGraphicsPixmapButton)
  SCORE_GRAPHICS_ITEM_TYPE(130)
  QPixmap m_pressed, m_released;
  QBasicTimer m_blinking;
  bool m_releasedInside{};

public:
  QGraphicsPixmapButton(QPixmap pressed, QPixmap released, QGraphicsItem* parent);

  void setPixmaps(QPixmap pressed, QPixmap released);

public:
  void clicked() E_SIGNAL(SCORE_LIB_BASE_EXPORT, clicked)

  //! Whether it has to be released where it is pressed to be clicked
  void setReleasedInside(bool b) noexcept { m_releasedInside = b; }

  //! What it does was asked, and waits to happen.
  void setBlinking(bool b);
  [[nodiscard]] bool blinking() const noexcept { return m_blinking.isActive(); }

protected:
  void timerEvent(QTimerEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
};
}
