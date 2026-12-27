#include "TextInBox.hpp"

#include <QFontMetricsF>
#include <QPainter>
#include <QString>
#include <QTransform>

#include <algorithm>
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

QString fittingText(const QFont& font, const QString& text, double width)
{
  const QFontMetricsF metrics{font};
  // Of what is as wide as its box, the widths may differ by their rounding
  if(metrics.horizontalAdvance(text) <= width + 0.5)
    return text;
  constexpr int least = 3;
  if(auto res = metrics.elidedText(text, Qt::ElideRight, width); res.size() > least)
    return res;
  for(auto length = std::min<qsizetype>(text.size(), least + 2); length > 0; length--)
    if(auto res = text.left(length); metrics.horizontalAdvance(res) <= width + 0.5)
      return res;
  return {};
}

void drawTextIn(
    QPainter& p, const QRectF& box, Qt::Alignment align, const QString& text)
{
  if(const auto shown = fittingText(p.font(), text, box.width()); !shown.isEmpty())
    p.drawText(textIn(p.font(), p.deviceTransform(), box, align, shown), shown);
}
}
