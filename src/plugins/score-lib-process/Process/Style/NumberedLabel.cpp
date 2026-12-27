#include "NumberedLabel.hpp"

#include <Process/Style/GridStyle.hpp>

#include <score/graphics/TextInBox.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <QFontMetricsF>
#include <QPainter>

#include <cmath>

namespace Process
{
namespace
{
constexpr double number_gap = 4.;
constexpr int least_letters = 3;

const QFont& nameFont()
{
  return score::Skin::instance().Medium8Pt;
}

//! It changes with the skin
const QFont& numberFont()
{
  static QFont from, bold;
  if(const auto& now = nameFont(); from != now)
  {
    from = now;
    bold = now;
    bold.setBold(true);
  }
  return bold;
}
}

QString numberedText(int number, const QString& name)
{
  const auto n = QString::number(number);
  return name.isEmpty() ? n : QStringLiteral("%1 - %2").arg(n, name);
}

double NumberedLabel::numberWidth(int number)
{
  return std::ceil(
      QFontMetricsF{numberFont()}.horizontalAdvance(QString::number(number)));
}

double NumberedLabel::nameLeft(int number)
{
  return numberWidth(number) + number_gap;
}

NumberedLabel::NumberedLabel(int n, const QString& text, double room)
    : number{QString::number(n)}
    , width{numberWidth(n)}
{
  if(text.isEmpty())
    return;
  const QFontMetricsF font{nameFont()};
  const double left = nameLeft(n);
  const double whole = std::ceil(font.horizontalAdvance(text));
  if(left + whole <= room)
  {
    name = text;
    width = left + whole;
  }
  else if(auto part = font.elidedText(text, Qt::ElideRight, room - left);
          part.size() > least_letters)
  {
    width = left + std::ceil(font.horizontalAdvance(part));
    name = std::move(part);
  }
}

//! Both on the line that the name has
static QPointF base(const QPainter& p, const QRectF& in)
{
  return score::textIn(nameFont(), p.deviceTransform(), in, Qt::AlignLeft, {});
}

void NumberedLabel::paintNumber(
    QPainter& p, const QRectF& in, const QColor& ground, const QColor& color) const
{
  if(number.isEmpty())
    return;
  p.setFont(numberFont());
  // As the name on what is lit, where few colors read
  const auto& style = GridStyle::instance();
  p.setPen(
      ground == style.on ? style.buttonText(true) : score::readable(color, ground, 4.5));
  p.drawText(base(p, in), number);
}

void NumberedLabel::paintName(QPainter& p, const QRectF& in, const QColor& ink) const
{
  if(name.isEmpty())
    return;
  const auto at = base(p, in);
  p.setFont(nameFont());
  p.setPen(ink);
  p.drawText(
      QPointF{
          at.x() + std::ceil(QFontMetricsF{numberFont()}.horizontalAdvance(number))
              + number_gap,
          at.y()},
      name);
}

void NumberedLabel::paint(
    QPainter& p, const QRectF& in, const QColor& ground, const QColor& color,
    const QColor& ink, Qt::Alignment align) const
{
  double x = in.x();
  if(align & Qt::AlignHCenter)
    x += std::round((in.width() - width) / 2.);
  else if(align & Qt::AlignRight)
    x = in.right() - width;
  const QRectF line{x, in.y(), width, in.height()};
  paintNumber(p, line, ground, color);
  paintName(p, line, ink);
}
}
