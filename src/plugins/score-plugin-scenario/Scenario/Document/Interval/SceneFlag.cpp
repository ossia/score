#include "SceneFlag.hpp"

#include <Process/Scene/Scene.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/TextInBox.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <QApplication>
#include <QDateTime>
#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace Scenario
{
namespace
{
constexpr double pole_width = 2.;
constexpr double band_height = 3.;
constexpr double wait_width = 26.;

bool lit(SceneLook look)
{
  return look == SceneLook::Playing || (look == SceneLook::Waiting && sceneBlink());
}

QColor signColor(SceneLook look, const QColor& ground)
{
  const bool on = look == SceneLook::Playing || look == SceneLook::Waiting;
  return Process::iconColor(on ? Process::IconState::On : Process::IconState::Off, ground);
}
}

QString sceneShortText(int index, const QString& name)
{
  return Process::sceneText(index, name) == name ? name : patternTabText(index, name);
}

void drawSceneText(QPainter& p, const QRectF& in, const QString& text, bool centred)
{
  score::drawTextIn(p, in, centred ? Qt::AlignHCenter : Qt::AlignLeft, text);
}

QColor sceneBackground()
{
  return score::Skin::instance().Background2.color();
}

bool sceneBlink()
{
  return (QDateTime::currentMSecsSinceEpoch() / scene_blink_period) % 2 == 0;
}

void paintSceneLaunch(
    QPainter& p, QPointF c, const QColor& over, SceneLook look, score::ButtonTile tile)
{
  score::paintButtonTile(
      p, {std::round(c.x() - 7.5), std::round(c.y() - 7.5), 15., 15.},
      score::Skin::instance().WidgetPalette, tile);
  p.setRenderHint(QPainter::Antialiasing, true);
  const auto color = signColor(look, over);
  if(look == SceneLook::Waiting && !sceneBlink())
  {
    // Its line stays in the filled one
    const QPointF t[3]{
        {c.x() - 3.4, c.y() - 4.}, {c.x() - 3.4, c.y() + 4.}, {c.x() + 3.8, c.y()}};
    p.setPen(QPen{color, 1.2});
    p.setBrush(Qt::NoBrush);
    p.drawPolygon(t, 3);
  }
  else
  {
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    const QPointF t[3]{
        {c.x() - 4., c.y() - 5.}, {c.x() - 4., c.y() + 5.}, {c.x() + 5., c.y()}};
    p.drawPolygon(t, 3);
  }
  p.setRenderHint(QPainter::Antialiasing, false);
}

void paintOnPlay(QPainter& p, const QRectF& scene, const QColor& ink)
{
  if(scene.width() < 14. || scene.height() < 14.)
    return;
  // Not under the border of what is selected
  const double top = scene.height() > 22. ? 2. : 1.;
  // Over the triangle, or over the number when there is nothing else
  const bool alone = scene.width() < 28.;
  const double w = alone ? 6. : 10.;
  const double x = alone ? pole_width + std::floor((scene.width() - pole_width - w) / 2.)
                         : pole_width + 4.;
  p.fillRect(QRectF{std::round(scene.x()) + x, std::round(scene.y()) + top, w, 2.}, ink);
}

SceneFlag::SceneFlag(
    const QRectF& where, int i, const QString& name, const QColor& c, SceneLook l,
    TriggerLook t, const QString& w)
    : place{where.x(), where.y(), std::max(pole_width, where.width()), where.height()}
    , width{pole_width}
    , color{c}
    , index{i}
    , look{l}
{
  const QFontMetricsF font{score::Skin::instance().Medium8Pt};
  const auto widthOf
      = [&](const QString& s) { return std::ceil(font.horizontalAdvance(s)); };
  const double room = place.width() - pole_width;
  const auto number = QString::number(index);
  const double number_width = widthOf(number);
  if(room < number_width + 2.)
    return;

  text = number;
  width = pole_width + std::min(room, number_width + 2. * scene_text_margin);
  double left = room - scene_launch_width - scene_text_margin;
  if(left < number_width)
    return;

  launches = true;
  if(t != TriggerLook::None && left >= number_width + trigger_mark_width)
  {
    trigger = t;
    left -= trigger_mark_width;
  }
  if(!w.isEmpty() && look == SceneLook::Waiting && left >= number_width + wait_width)
  {
    wait = w;
    left -= wait_width;
  }
  if(const auto whole = sceneShortText(index, name); widthOf(whole) <= left)
    text = whole;
  else if(const auto part = font.elidedText(whole, Qt::ElideRight, left);
          part.size() > number.size() + 3)
    text = part;
  width = pole_width + scene_launch_width + widthOf(text) + scene_text_margin;
}

QRectF SceneFlag::nameRect() const noexcept
{
  return {place.x(), place.y(), width, place.height()};
}

QRectF SceneFlag::launchRect() const noexcept
{
  if(!launches)
    return {};
  return {place.x(), place.y(), pole_width + scene_launch_width, place.height()};
}

SceneFlag::Part SceneFlag::hit(QPointF pos) const noexcept
{
  if(launches && launchRect().contains(pos))
    return Part::Launch;
  if(nameRect().contains(pos))
    return Part::Name;
  return place.contains(pos) ? Part::Band : Part::None;
}

QColor SceneFlag::ground() const
{
  const bool current = look == SceneLook::Playing || look == SceneLook::Current;
  return score::mix(sceneBackground(), color, current ? 0.38 : 0.22);
}

QRectF SceneFlag::editRect() const
{
  const QFontMetricsF font{score::Skin::instance().Medium8Pt};
  // Inside the border of what is selected
  auto r = place.adjusted(
      launches ? launchRect().width() : pole_width, 2., -2., -band_height - 2.);
  r.setLeft(
      r.left() + font.horizontalAdvance(sceneShortText(index, QStringLiteral("a")))
      - font.horizontalAdvance('a'));
  if(trigger != TriggerLook::None)
    r.setRight(r.right() - trigger_mark_width);
  if(!wait.isEmpty())
    r.setRight(r.right() - wait_width);
  return r;
}

void SceneFlag::paint(QPainter& p, score::ButtonTile tile) const
{
  const auto& skin = score::Skin::instance();
  const auto palette = QApplication::palette();
  const auto back = sceneBackground();
  const auto fill = ground();
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(place, fill);
  p.fillRect(
      QRectF{place.x(), place.bottom() - band_height, place.width(), band_height},
      score::mix(back, color, 0.65));
  p.fillRect(QRectF{place.x(), place.y(), pole_width, place.height()}, color);
  if(text.isEmpty())
    return;

  p.setFont(skin.Medium8Pt);
  // In the middle of a pixel, as capitals of 7 pixels are
  const double middle
      = place.y() + std::floor((place.height() - band_height) / 2.) + 0.5;
  const QRectF line{
      place.x() + pole_width, middle - 8., width - pole_width, 16.};
  const auto ink = score::inkOn(palette, fill);
  if(!launches)
  {
    p.setPen(lit(look) ? signColor(look, fill) : ink);
    drawSceneText(p, line, text, true);
    return;
  }
  paintSceneLaunch(
      p, {place.x() + pole_width + scene_launch_width / 2. - 0.5, middle}, fill, look,
      tile);
  p.setPen(ink);
  drawSceneText(p, line.adjusted(scene_launch_width, 0., 0., 0.), text);
  double right = place.right();
  if(trigger != TriggerLook::None)
  {
    right -= trigger_mark_width;
    paintTriggerMark(p, {right + trigger_mark_width / 2., middle}, trigger);
  }
  if(!wait.isEmpty())
  {
    const QRectF where{
        right - wait_width + 2., place.y() + 1., wait_width - 4.,
        place.height() - band_height - 2.};
    p.fillRect(where, skin.Dark.main.brush);
    p.setPen(Process::Style::instance().EventPending().main.pen_cosmetic);
    drawSceneText(p, where, wait, true);
  }
}
}
