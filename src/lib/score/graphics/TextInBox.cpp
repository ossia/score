#include "TextInBox.hpp"

#include <QFontMetricsF>
#include <QPainter>
#include <QTransform>

#include <cmath>

namespace score
{
double capitalsIn(const QFont& font, const QTransform& to)
{
  const double height = QFontMetricsF{font}.capHeight();
  // Hinting rounds it up
  return to.type() > QTransform::TxScale
             ? height
             : std::ceil(height * to.m22() - 0.1) / to.m22();
}

QPointF textIn(
    const QFont& font, const QTransform& to, const QRectF& box, Qt::Alignment align,
    const QString& text)
{
  const double width = QFontMetricsF{font}.horizontalAdvance(text);
  const double x = align & Qt::AlignRight  ? box.right() - width
                   : align & Qt::AlignLeft ? box.left()
                                           : box.center().x() - width / 2.;
  const double capitals = capitalsIn(font, to);
  if(to.type() > QTransform::TxScale)
    return {x, box.center().y() + capitals / 2.};

  const auto middle = to.map(QPointF{x, box.center().y()});
  return to.inverted().map(QPointF{
      std::round(middle.x()), std::ceil(middle.y() + capitals * to.m22() / 2. - 0.5)});
}

void drawTextIn(
    QPainter& p, const QRectF& box, Qt::Alignment align, const QString& text)
{
  if(!text.isEmpty())
    p.drawText(textIn(p.font(), p.deviceTransform(), box, align, text), text);
}
}
