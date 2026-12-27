#include <Process/Thumbnail.hpp>

namespace Process
{
ThumbnailPainter::~ThumbnailPainter() = default;
bool ThumbnailPainter::drawsImages() const noexcept
{
  return false;
}
bool ThumbnailPainter::isStill() const noexcept
{
  return false;
}
ThumbnailPainter::Crowded ThumbnailPainter::crowded() const noexcept
{
  return Crowded::Left;
}
bool ThumbnailPainter::paintStrip(
    QPainter&, const ProcessModel&, const QRectF&, const QRectF&, TimeVal, TimeVal) const
{
  return true;
}
bool ThumbnailPainter::paintImage(
    QPainter&, const ProcessModel&, const QRectF&, TimeVal, Qt::Alignment) const
{
  return true;
}
QString ThumbnailPainter::missingFile(const ProcessModel&) const
{
  return {};
}

ThumbnailPainterList::~ThumbnailPainterList() = default;

const ThumbnailPainter*
ThumbnailPainterList::find(const ProcessModel& proc) const noexcept
{
  for(auto& painter : *this)
    if(painter.matches(proc))
      return &painter;
  return nullptr;
}
}
