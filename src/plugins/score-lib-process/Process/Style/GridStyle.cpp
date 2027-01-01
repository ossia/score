#include "GridStyle.hpp"

#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <score/graphics/TextInBox.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/Pixmap.hpp>

#include <QFontMetricsF>
#include <QPaintDevice>
#include <QPainter>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace Process
{
QColor mix(const QColor& a, const QColor& b, double t) noexcept
{
  return QColor::fromRgbF(
      a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
      a.blueF() + (b.blueF() - a.blueF()) * t, a.alphaF() + (b.alphaF() - a.alphaF()) * t);
}

const GridStyle& GridStyle::instance()
{
  static GridStyle s;
  const auto& skin = score::Skin::instance();
  if(s.m_loadIndex != skin.LoadIndex)
    s.reload(skin);
  return s;
}

void GridStyle::reload(const score::Skin& skin)
{
  m_loadIndex = skin.LoadIndex;
  background = skin.Background1.main.brush.color();
  accent = skin.Base4.main.brush.color();
  light = skin.Light.main.brush.color();
  cell[0] = skin.Emphasis2.main.brush.color();
  cell[1] = mix(background, cell[0], 0.6);
  quiet[0] = mix(background, cell[0], 0.62);
  quiet[1] = mix(background, cell[0], 0.38);
  input[0] = mix(background, light, background.lightness() < 128 ? 0.3 : 0.24);
  input[1] = mix(input[0], background, 0.15);
  on = iconColor(IconState::On, background);
  hover = mix(cell[0], light, 0.55);
  hoveredButton = mix(cell[0], hover, 0.4);
  label = mix(cell[0], light, 0.65);
  header = mix(background, cell[0], 0.45);
  selectedHeader = mix(header, light, 0.08);
  selection = skin.Base2.main.brush.color();
  fieldBackground = skin.Background2.main.brush.color();
  fieldOrigin = mix(fieldBackground, cell[0], 0.6);
  // It keeps its value, but it plays nothing: barely off the background.
  offBar = mix(fieldBackground, accent, 0.1);

  // Future places sit on the canvas. Keep their corners quieter than those
  // on filled cells, even when the ink has to get darker to stand out.
  const auto later = mix(background, light, 0.16);
  m_restCell = score::readable(
      mix(background, light, 0.35), cell[1], 1.4 * score::contrast(later, background));
  const auto add = addColor(background);
  m_fitsLater = score::readable(mix(background, add, 0.75), background, 4.55);
  const double contrast = score::contrast(m_fitsLater, background);
  m_fitsCell = score::readable(
      score::readable(add, cell[1], 1.05 * contrast), background, 1.3 * contrast);
}

QColor GridStyle::selectedCell(const QColor& c) const noexcept
{
  return mix(c, selection, 0.25);
}

QColor GridStyle::selectedStep(const QColor& c) const noexcept
{
  return mix(c, selection, 0.55);
}

GridStyle::Tint GridStyle::tint(const QColor& color, bool lit) const noexcept
{
  return {
      .body = mix(background, color, lit ? 0.42 : 0.24),
      .title = mix(background, color, lit ? 0.6 : 0.42),
      .border = mix(background, color, 0.6),
      .content = mix(color, light, lit ? 0.35 : 0.1)};
}

void GridStyle::button(
    QPainter& p, const QRectF& r, const QString& text, bool on, const QColor& onColor,
    bool hovered, double right) const
{
  p.setPen(Qt::NoPen);
  p.setBrush(on ? onColor : hovered ? hoveredButton : cell[0]);
  p.drawRoundedRect(r, 2., 2.);
  p.setPen(buttonText(on));
  score::drawTextIn(p, r.adjusted(0., 0., -right, 0.), Qt::AlignHCenter, text);
}

QColor GridStyle::buttonText(bool on) const noexcept
{
  return on ? score::Skin::instance().Dark.main.brush.color() : label;
}

QColor GridStyle::playing(const QColor& ground) const noexcept
{
  return iconColor(IconState::On, ground);
}

void GridStyle::playingMark(
    QPainter& p, const QRectF& tab, bool shown, bool next) const
{
  const QColor color = shown  ? buttonText(true)
                       : next ? Style::instance().EventPending().main.brush.color()
                              : playing(cell[0]);
  const QRectF line{tab.x() + 2., tab.bottom() - 2., tab.width() - 4., 2.};
  if(!next)
    return p.fillRect(line, color);
  constexpr double dash = 3.;
  for(double x = line.x(); x < line.right(); x += 2. * dash)
    p.fillRect(QRectF{x, line.y(), std::min(dash, line.right() - x), 2.}, color);
}

void GridStyle::value(
    QPainter& p, const QRectF& r, const QString& text, bool hovered, bool own) const
{
  p.setPen(Qt::NoPen);
  p.setBrush(hovered ? hoveredButton : cell[0]);
  p.drawRoundedRect(r, 2., 2.);
  p.setPen(own ? score::Skin::instance().Light.main.pen1 : QPen{label});
  score::drawTextIn(
      p, r.adjusted(3., 0., -3., 0.), Qt::AlignHCenter,
      QFontMetricsF{p.font()}.elidedText(text, Qt::ElideRight, r.width() - 6.));
}

void GridStyle::stepValue(QPainter& p, const QRectF& r, const QString& text) const
{
  if(QFontMetricsF{p.font()}.horizontalAdvance(text) + 2. > r.width())
    return;
  p.setPen(light);
  score::drawTextIn(p, r, Qt::AlignHCenter, text);
}

void GridStyle::heightValue(
    QPainter& p, const QRectF& block, const QString& text, bool pressed) const
{
  const auto w = p.fontMetrics().horizontalAdvance(text) + 4;
  if(w > block.width() && !pressed)
    return;
  const QRectF label{block.x(), block.y(), double(w), std::min(block.height(), 12.)};
  p.fillRect(label, background);
  p.setPen(light);
  score::drawTextIn(p, label, Qt::AlignHCenter, text);
}

void GridStyle::slider(QPainter& p, const QRectF& r, double from, double to) const
{
  p.fillRect(r, cell[0]);
  const auto [a, b] = std::minmax({std::clamp(from, 0., 1.), std::clamp(to, 0., 1.)});
  const double x = std::round(r.x() + a * r.width());
  p.fillRect(
      QRectF{x, r.y(), std::max(1., std::round((b - a) * r.width())), r.height()},
      accent);
}

void GridStyle::add(QPainter& p, const QRectF& r, score::ButtonTile tile) const
{
  const auto& icon = Pixmaps::instance().add;
  const QSizeF size = icon.deviceIndependentSize();
  const QPointF at{
      std::round(r.center().x() - size.width() / 2.),
      std::round(r.center().y() - size.height() / 2.)};
  score::paintButtonTile(
      p, QRectF{at, size}.adjusted(1., 1., -1., -1.) & r,
      score::Skin::instance().WidgetPalette, tile);
  score::drawIcon(p, at, icon);
}

QRectF GridStyle::emptyPlaceRect(const QRectF& r) noexcept
{
  constexpr double w = 96., h = 56.;
  if(r.width() < 3. * w || r.height() < 1.5 * h)
    return r;
  return {
      std::round(r.center().x() - w / 2.), std::round(r.center().y() - h / 2.), w, h};
}

void GridStyle::emptyArea(
    QPainter& p, const QRectF& r, const QString& text, Place place) const
{
  frame(p, r, place);
  const auto font = score::Skin::instance().Medium10Pt;
  const QFontMetricsF metrics{font};
  constexpr double icon = 16., gap = 4.;
  const double w = icon + gap + metrics.horizontalAdvance(text);
  if(r.width() < w + 16. || r.height() < icon + 2.)
    return;
  const QRectF all{
      std::round(r.center().x() - w / 2.), std::round(r.center().y() - icon / 2.), w,
      icon};
  add(p, {all.topLeft(), QSizeF{icon, icon}}, score::ButtonTile::None);
  p.setFont(font);
  p.setPen(place == Place::Rest ? light : addColor(background));
  score::drawTextIn(p, all.adjusted(icon + gap, 0., 8., 0.), Qt::AlignLeft, text);
}

void GridStyle::replaced(QPainter& p, const QRectF& r) const
{
  constexpr double line = 2., dash = 6., gap = 4.;
  // Whole ones at both ends of each side
  const auto side = [&](double length, const auto& fill) {
    const int gaps = std::max(0, int(std::round((length - dash) / (dash + gap))));
    const double period = gaps > 0 ? (length - dash) / gaps : length;
    for(int i = 0; i <= gaps; i++)
      fill(std::round(i * period), std::min(dash, length));
  };
  side(r.width(), [&](double at, double length) {
    p.fillRect(QRectF{r.left() + at, r.top(), length, line}, accent);
    p.fillRect(QRectF{r.left() + at, r.bottom() - line, length, line}, accent);
  });
  side(r.height(), [&](double at, double length) {
    p.fillRect(QRectF{r.left(), r.top() + at, line, length}, accent);
    p.fillRect(QRectF{r.right() - line, r.top() + at, line, length}, accent);
  });
}

static void paintBorder(QPainter& p, const QRectF& r, double radius, const QColor& color)
{
  const auto toPixels = p.deviceTransform();
  const auto on = toPixels.mapRect(r);
  const QRectF out{
      QPointF{std::round(on.left()), std::round(on.top())},
      QPointF{std::round(on.right()), std::round(on.bottom())}};
  if(out.width() < 1. || out.height() < 1.)
    return;
  const double line
      = std::max(1., p.device() ? std::floor(p.device()->devicePixelRatio()) : 1.);
  const double corner = radius * std::abs(toPixels.m11()) - line / 2.;

  // On the pixels of the screen: as thin and as sharp at any zoom
  p.save();
  p.setWorldTransform(toPixels.inverted() * p.worldTransform());
  p.setOpacity(1.);
  if(corner > 0. && out.width() > 2. * line && out.height() > 2. * line)
  {
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen{color, line});
    p.drawRoundedRect(
        out.adjusted(line / 2., line / 2., -line / 2., -line / 2.), corner, corner);
  }
  else
  {
    const double w = std::min(line, out.width()), h = std::min(line, out.height());
    p.fillRect(QRectF{out.x(), out.y(), out.width(), h}, color);
    p.fillRect(QRectF{out.x(), out.bottom() - h, out.width(), h}, color);
    p.fillRect(QRectF{out.x(), out.y(), w, out.height()}, color);
    p.fillRect(QRectF{out.right() - w, out.y(), w, out.height()}, color);
  }
  p.restore();
}

void GridStyle::selected(QPainter& p, const QRectF& r, double radius)
{
  paintBorder(p, r, radius, instance().selection);
}

void GridStyle::current(QPainter& p, const QRectF& r, double radius)
{
  const auto& style = instance();
  paintBorder(p, r, radius, mix(style.background, style.light, 0.45));
}

void GridStyle::played(QPainter& p, const QRectF& r, double radius)
{
  paintBorder(
      p, r, radius,
      score::readable(
          Style::instance().IntervalPlayFill().main.brush.color(), instance().cell[0],
          2.));
}

QColor GridStyle::frame(QPainter& p, const QRectF& r, Place place) const
{
  const QColor color = place == Place::Rest      ? mix(background, light, 0.35)
                       : place == Place::RestLater ? mix(background, light, 0.16)
                       : place == Place::RestCell  ? m_restCell
                       : place == Place::Hovered   ? light
                       : place == Place::FitsCell  ? m_fitsCell
                       : place == Place::FitsLater ? m_fitsLater
                                                   : addColor(background);
  const bool antialiased = p.testRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::Antialiasing, false);
  if(place == Place::Lands)
  {
    p.fillRect(r, mix(background, color, 0.3));
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen{color, 2., Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin});
    p.drawRect(r.adjusted(1., 1., -1., -1.));
  }
  else
  {
    const bool low = r.height() < 24.;
    const double inset = low ? 2. : 4.;
    const auto c = r.adjusted(inset, inset, -inset, -inset);
    const double size = std::floor(std::min({6., c.height() / 3., c.width() / 3.}));
    // Seen from afar as well: never less than a pixel of the screen
    const double scale = p.deviceTransform().m11();
    const double line = scale > 0. && scale < 1. ? 1.001 / scale : 1.;
    const double x[2]{std::round(c.left()), std::round(c.right()) - line};
    const double y[2]{std::round(c.top()), std::round(c.bottom()) - line};
    for(int i : {0, 1})
      for(int j : {0, 1})
      {
        p.fillRect(QRectF{i ? x[1] - size + line : x[0], y[j], size, line}, color);
        p.fillRect(QRectF{x[i], j ? y[1] - size + line : y[0], line, size}, color);
      }
  }
  p.setRenderHint(QPainter::Antialiasing, antialiased);
  return color;
}

static bool hasSign(const QRectF& place) noexcept
{
  return place.width() >= 16. && place.height() >= 14.;
}

QRectF GridStyle::emptyPlaceSign(const QRectF& in) noexcept
{
  constexpr double side = 24.;
  const auto r = emptyPlaceRect(in);
  if(!hasSign(r))
    return r;
  return QRectF{r.center() - QPointF{side / 2., side / 2.}, QSizeF{side, side}} & r;
}

void GridStyle::emptyPlace(
    QPainter& p, const QRectF& in, Place place, score::ButtonTile tile) const
{
  const auto r = emptyPlaceRect(in);
  frame(p, r, place);
  if((place == Place::Hovered || place == Place::Lands) && hasSign(r))
    add(p, r, tile);
}
}
