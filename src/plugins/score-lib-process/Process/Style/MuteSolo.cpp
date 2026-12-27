#include "MuteSolo.hpp"

#include <Process/Style/GridStyle.hpp>

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace Process
{
static constexpr double button = 15.;
static constexpr double min_button_height = 9.;
static constexpr double button_gap = 2.;
static constexpr double right_margin = 3.;
static constexpr double left_margin = 4.;
static constexpr double max_mark = 5.;

static double markSize(const QRectF& card) noexcept
{
  return std::clamp(
      std::min(card.height() - 2., std::floor((card.width() - 5.) / 2.)), 1., max_mark);
}

MuteSolo MuteSolo::place(const QRectF& card, bool top, bool mute, bool solo) noexcept
{
  const double side = std::min(button, card.height() - 2.);
  const QRectF last{
      card.right() - button - right_margin,
      top ? card.y() + 3. : card.y() + std::floor((card.height() - side) / 2.), button,
      side};
  const auto first = mute && solo ? last.translated(-button - button_gap, 0.) : last;
  if(side < min_button_height || first.x() < card.x() + left_margin)
    return {};
  return {.mute = mute ? first : QRectF{}, .solo = solo ? last : QRectF{}};
}

void MuteSolo::paintSoloMark(QPainter& p, const QRectF& card, const QColor& c)
{
  const double size = markSize(card);
  p.setPen(Qt::NoPen);
  p.setBrush(c);
  p.drawRect(QRectF{card.right() - size - 1., card.y() + 1., size, size});
}

void MuteSolo::paintMarks(
    QPainter& p, const QRectF& card, bool muteOn, bool soloOn) const
{
  const auto& c = GridStyle::instance().on;
  if(soloOn && solo.isEmpty())
    paintSoloMark(p, card, c);
  if(!muteOn || !mute.isEmpty())
    return;
  // Hollow, at the left of the one of the solo
  const double size = markSize(card);
  const QRectF at{card.right() - 2. * size - 2., card.y() + 1., size, size};
  if(size < 3.)
    return p.fillRect(at, c);
  p.setPen(QPen{c, 1.});
  p.setBrush(Qt::NoBrush);
  p.drawRect(at.adjusted(0.5, 0.5, -0.5, -0.5));
}

double MuteSolo::left(const QRectF& card, bool muteOn, bool soloOn) const noexcept
{
  double res = card.right() - right_margin;
  if((muteOn && mute.isEmpty()) || (soloOn && solo.isEmpty()))
    res -= 2. * max_mark + 2.;
  for(const auto& r : {mute, solo})
    if(!r.isEmpty())
      res = std::min(res, r.x() - 2.);
  return res;
}
}
