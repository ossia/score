#include <Process/Thumbnail.hpp>

#include <QBrush>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace Process
{
void fillPixels(QPainter& painter, std::span<const QRectF> boxes, const QBrush& brush)
{
  const auto& to = painter.deviceTransform();
  const auto edges = [](double from, double size, double scale, double offset) {
    const double a = std::floor(from * scale + offset + 0.5);
    const double b
        = std::max(a + 1., std::floor((from + size) * scale + offset + 0.5));
    return std::pair{(a - offset) / scale, (b - a) / scale};
  };
  const bool antialiased = painter.testRenderHint(QPainter::Antialiasing);
  painter.setRenderHint(QPainter::Antialiasing, false);
  for(const auto& box : boxes)
  {
    const auto [x, w] = edges(box.x(), box.width(), to.m11(), to.dx());
    const auto [y, h] = edges(box.y(), box.height(), to.m22(), to.dy());
    painter.fillRect(QRectF{x, y, w, h}, brush);
  }
  painter.setRenderHint(QPainter::Antialiasing, antialiased);
}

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
