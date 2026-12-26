#include "Metering.hpp"

#include <ossia/detail/algorithms.hpp>

#include <QFont>
#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace score::metering
{
std::vector<Tick> decibelTicks(double lo, double hi)
{
  std::vector<Tick> t;
  for(double d : {12.,  9.,   6.,   3.,   0.,   -3.,  -6.,  -9.,  -12., -18.,  -24.,
                  -30., -36., -42., -48., -54., -60., -70., -80., -90., -100., -120.})
    if(d >= lo && d <= hi)
      t.push_back({d, d == 0 ? QStringLiteral("0") : QString::number(d)});
  return t;
}

Scale dbfsScale(double floor, double ceiling)
{
  return {floor, ceiling, -12, -3, QStringLiteral("dBFS"), decibelTicks(floor, ceiling)};
}

QColor zoneColor(double v, double warn, double over)
{
  if(v >= over)
    return overColor();
  if(v >= warn)
  {
    const double t = std::clamp((v - warn) / std::max(over - warn, 1e-9), 0., 1.);
    return QColor(int(200 + 50 * t), int(205 - 40 * t), 40);
  }
  return QColor(76, 175, 80);
}

QLinearGradient zoneGradient(
    double y_lo, double y_hi, double lo, double hi, double warn, double over, double alpha)
{
  QLinearGradient g{QPointF{0., y_lo}, QPointF{0., y_hi}};
  const double span = std::max(hi - lo, 1e-9);
  auto stop = [&](double v, QColor c) {
    c.setAlphaF(alpha);
    g.setColorAt(std::clamp((v - lo) / span, 0., 1.), c);
  };
  stop(lo, zoneColor(lo, warn, over));
  // Each zone edge inside the range: the colour just under it, then over it
  const double eps = 1e-6 * span;
  for(double edge : {warn, over})
    if(edge - eps > lo && edge < hi)
    {
      stop(edge - eps, zoneColor(edge - eps, warn, over));
      stop(edge, zoneColor(edge, warn, over));
    }
  stop(hi, zoneColor(hi, warn, over));
  return g;
}

void drawLabel(
    QPainter& p, const QRectF& r, int flags, const QString& text, const QColor& c,
    const QFont& font)
{
  p.setPen(c);
  p.setFont(font);
  if(!text.contains(QLatin1Char('\n'))
     && QFontMetricsF{font}.horizontalAdvance(text) > r.width() + 0.5)
    return;
  p.drawText(r, flags, text);
}

BarPainter::BarPainter(QPainter& p, const Scale& scale, const QRectF& area)
    : m_painter{p}
    , m_scale{scale}
    , m_area{area}
    , m_dimmed{zoneGradient(
          area.bottom(), area.top(), scale.lo, scale.hi, scale.warn, scale.over, 0.55)}
    , m_bright{zoneGradient(
          area.bottom(), area.top(), scale.lo, scale.hi, scale.warn, scale.over)}
{
}

double BarPainter::y(double value) const noexcept
{
  const double t
      = std::clamp((value - m_scale.lo) / (m_scale.hi - m_scale.lo), 0., 1.);
  return m_area.top() + m_area.height() * (1. - t);
}

void BarPainter::drawScale(double x, double width, double bottom, const QFont& font)
{
  // The roundest values first so that the steps stay even
  auto roundness = [](double v) {
    if(v == 0.)
      return 6;
    for(int k : {24, 12, 6, 3})
      if(std::fmod(std::abs(v), double(k)) == 0.)
        return k == 24 ? 5 : k == 12 ? 4 : k == 6 ? 3 : 2;
    return 1;
  };
  ossia::small_vector<const Tick*, 32> order;
  for(const auto& t : m_scale.ticks)
    order.push_back(&t);
  std::stable_sort(order.begin(), order.end(), [&](const Tick* a, const Tick* b) {
    return roundness(a->value) > roundness(b->value);
  });

  const double h = font.pixelSize() + 1.;
  const double spacing = h + 4.;
  m_marks.clear();
  for(const Tick* t : order)
  {
    const double ty = y(t->value);
    if(ty > bottom)
      continue;
    if(ossia::any_of(m_marks, [&](double o) { return std::abs(o - ty) < spacing; }))
      continue;
    m_marks.push_back(ty);
    drawLabel(
        m_painter, QRectF(x, ty - h / 2., width, h), Qt::AlignRight | Qt::AlignVCenter,
        t->label, textColor(), font);
  }
}

void BarPainter::fill(double x, double width, double value, const QBrush& brush)
{
  if(value <= m_scale.lo)
    return;
  const double top = y(value);
  m_painter.fillRect(QRectF(x, top, width, m_area.bottom() - top), brush);
}

void BarPainter::drawBar(double x, double width, const Bar& levels)
{
  m_painter.fillRect(QRectF(x, m_area.top(), width, m_area.height()), background());

  m_painter.setPen(QColor(255, 255, 255, 14));
  for(double mark : m_marks)
  {
    const double my = std::round(mark) + 0.5;
    m_painter.drawLine(QPointF{x, my}, QPointF{x + width, my});
  }

  const double inside = std::max(1., width - 2);
  if(levels.has_wide)
  {
    fill(x + 1, inside, levels.wide, m_dimmed);
    const double tw = width >= 6 ? std::max(1., width - 6) : width;
    fill(x + (width - tw) / 2., tw, levels.thin, m_bright);
  }
  else
  {
    fill(x + 1, inside, levels.thin, m_bright);
  }

  if(levels.hold > m_scale.lo)
    m_painter.fillRect(
        QRectF(x, y(levels.hold) - 1, width, 2),
        zoneColor(levels.hold, m_scale.warn, m_scale.over));
}

void BarPainter::drawClipMark(const QRectF& r, bool clipped)
{
  m_painter.fillRect(r, clipped ? overColor() : QColor(60, 60, 60));
}
}
