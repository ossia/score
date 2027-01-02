#include "DragPicture.hpp"

#include <QDrag>
#include <QPixmap>

namespace Process
{
void setDragPicture(QDrag& drag, const QPixmap& picture)
{
  static constexpr QSizeF most{96., 64.};
  static constexpr QPoint beside{-14, -14};
  if(picture.isNull())
    return;
  const qreal dpr = picture.devicePixelRatio();
  auto shown = picture;
  if(const auto size = picture.deviceIndependentSize();
     size.width() > most.width() || size.height() > most.height())
  {
    shown = picture.scaled(
        (most * dpr).toSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    shown.setDevicePixelRatio(dpr);
  }
  drag.setPixmap(shown);
  drag.setHotSpot(beside);
}
}
