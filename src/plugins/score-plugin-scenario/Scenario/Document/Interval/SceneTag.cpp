#include "SceneTag.hpp"

#include <Process/Style/Pixmaps.hpp>

#include <score/graphics/GraphicsItem.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <QApplication>
#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace Scenario
{
namespace
{
constexpr double tag_line = 2.;
//! A number alone
constexpr double number_margin = 3.;
constexpr double least_tag = 4.;
constexpr double least_on_play = 12.;
constexpr double icon_gap = 7.;
constexpr double cross_width = 13.;

void paintTriangle(QPainter& p, QPointF left, const QColor& color, bool hollow)
{
  constexpr double half = 3.5;
  p.setRenderHint(QPainter::Antialiasing, true);
  if(hollow)
  {
    p.setPen(QPen{color, 1.});
    p.setBrush(Qt::NoBrush);
    const QPointF t[3]{
        {left.x() + 0.5, left.y() - half + 0.4},
        {left.x() + 0.5, left.y() + half - 0.4},
        {left.x() + 5.8, left.y()}};
    p.drawPolygon(t, 3);
  }
  else
  {
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    const QPointF t[3]{
        {left.x(), left.y() - half},
        {left.x(), left.y() + half},
        {left.x() + 6.5, left.y()}};
    p.drawPolygon(t, 3);
  }
  p.setRenderHint(QPainter::Antialiasing, false);
}

void paintCross(QPainter& p, QPointF c, const QColor& color)
{
  constexpr double k = 2.5;
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen{color, 1.3, Qt::SolidLine, Qt::FlatCap});
  p.drawLine(QPointF{c.x() - k, c.y() - k}, QPointF{c.x() + k, c.y() + k});
  p.drawLine(QPointF{c.x() - k, c.y() + k}, QPointF{c.x() + k, c.y() - k});
  p.setRenderHint(QPainter::Antialiasing, false);
}

QColor signColor(bool on, const QColor& ground)
{
  return Process::iconColor(on ? Process::IconState::On : Process::IconState::Off, ground);
}

//! Behind a sign of the row, whose middle is that of a pixel
void paintSignTile(QPainter& p, QPointF c, double width, score::ButtonTile tile)
{
  score::paintButtonTile(
      p, {c.x() - width / 2., c.y() - 5.5, width, 11.},
      score::Skin::instance().WidgetPalette, tile);
}

void paintFrame(QPainter& p, const QRectF& r, const QColor& color)
{
  p.fillRect(QRectF{r.x(), r.y(), r.width(), 1.}, color);
  p.fillRect(QRectF{r.x(), r.bottom() - 1., r.width(), 1.}, color);
  p.fillRect(QRectF{r.x(), r.y(), 1., r.height()}, color);
  p.fillRect(QRectF{r.right() - 1., r.y(), 1., r.height()}, color);
}
}

const SceneTag::Style SceneTag::row{
    .height = 14., .lead = 3., .launch = 10., .margin = 4., .playing = 0.34};
const SceneTag::Style SceneTag::button{
    .height = 20., .lead = 5., .launch = 11., .margin = 5., .playing = 0.4};

double SceneTag::textWidth(const QString& text)
{
  return std::ceil(
      QFontMetricsF{score::Skin::instance().Medium8Pt}.horizontalAdvance(text));
}

void SceneTag::layOut(
    const Style& s, QPointF at, double room, const QString& name, double covered,
    const QString& quantization)
{
  style = &s;
  reserved = covered;
  text.clear();
  wait.clear();
  launchRect = waitRect = removeRect = {};

  const auto number = QString::number(index);
  const auto whole = sceneShortText(index, name);
  const double content = s.height - tag_line;
  const double mark = trigger != TriggerLook::None ? trigger_mark_width : 0.;
  double x = at.x() + reserved + s.lead;
  const double least = reserved + s.lead + s.launch;
  double width = 0.;
  if(least + textWidth(whole) + mark + s.margin <= room)
    text = whole;
  else if(least + textWidth(number) + number_margin <= room)
    text = number;
  if(!text.isEmpty())
  {
    launchRect = {x - s.lead, at.y(), s.lead + s.launch, content};
    x += s.launch;
    const double after = text == whole ? mark : 0.;
    width = least + textWidth(text) + after + s.margin;
    textX = x;
    x += textWidth(text) + after;
    if(const double w = textWidth(quantization);
       selected && !quantization.isEmpty() && width + w + 8. + cross_width + 3. <= room)
    {
      wait = quantization;
      waitRect = {x + icon_gap - 3., at.y(), w + 6., content};
      removeRect = {waitRect.right(), at.y(), cross_width, content};
      width += w + 8. + cross_width + 3.;
    }
  }
  else if(reserved + number_margin + textWidth(number) + 1. <= room)
  {
    text = number;
    textX = at.x() + reserved + number_margin;
    width = std::min(room, reserved + textWidth(number) + 2. * number_margin);
  }
  else
  {
    width = std::clamp(room, tag_line, least_tag);
  }
  rect = {at.x(), at.y(), width, s.height};
}

void SceneTag::layOutPlain(const Style& s, const QRectF& r, const QString& t)
{
  style = &s;
  text = t;
  reserved = 0.;
  wait.clear();
  launchRect = waitRect = removeRect = {};
  rect = r;
  const QFontMetricsF font{score::Skin::instance().Medium8Pt};
  textX = r.x() + std::round((r.width() - font.horizontalAdvance(t)) / 2.);
}

SceneTag::Part SceneTag::hit(QPointF pos) const noexcept
{
  if(launchRect.contains(pos))
    return Part::Launch;
  if(waitRect.contains(pos))
    return Part::Quantization;
  if(removeRect.contains(pos))
    return Part::Remove;
  return rect.contains(pos) ? Part::Name : Part::None;
}

void SceneTag::paint(
    QPainter& p, const QColor& ground, Part hovered, score::ButtonTile tile) const
{
  const auto& skin = score::Skin::instance();
  const auto palette = QApplication::palette();
  const double content = rect.height() - tag_line;
  const double middle = rect.y() + std::floor((content - 1.) / 2.) + 0.5;
  const bool plays = look == SceneLook::Playing;
  const bool waits = look == SceneLook::Waiting;
  const auto fill = plays ? score::mix(ground, color, style->playing) : ground;
  const auto quiet = [&](const QColor& c) { return muted ? score::mix(fill, c, 0.5) : c; };

  p.setRenderHint(QPainter::Antialiasing, false);
  if(plays || style == &button)
    p.fillRect(
        QRectF{rect.x() + reserved, rect.y(), rect.width() - reserved, content}, fill);
  if(hovered != Part::None && style == &button)
    score::paintButtonTile(
        p, {rect.x(), rect.y(), rect.width(), content}, skin.WidgetPalette, tile);
  p.fillRect(
      QRectF{rect.x(), rect.bottom() - tag_line, rect.width(), tag_line},
      muted ? score::mix(ground, color, 0.45) : color);

  if(!text.isEmpty())
  {
    if(!launchRect.isEmpty())
    {
      const QPointF left{launchRect.x() + style->lead, middle};
      if(hovered == Part::Launch && style == &row)
        paintSignTile(p, {launchRect.x() + 6.5, middle}, 13., tile);
      if(plays || (waits && sceneBlink()))
        paintTriangle(p, left, signColor(true, fill), false);
      else if(waits)
        paintTriangle(p, left, signColor(true, fill), true);
      else
        paintTriangle(p, left, quiet(signColor(false, fill)), false);
    }
    else if(waits && sceneBlink())
    {
      paintFrame(
          p, QRectF{rect.x(), rect.y(), rect.width(), content}, signColor(true, ground));
    }
    if(onPlay && rect.width() >= least_on_play)
      p.fillRect(
          QRectF{launchRect.isEmpty() ? textX : launchRect.x() + style->lead, rect.y(), 6., 1.},
          quiet(skin.Light.color()));
    p.setFont(skin.Medium8Pt);
    p.setPen(
        trigger == TriggerLook::Broken ? skin.Warn3.color()
                                       : quiet(score::inkOn(palette, fill)));
    const QRectF line{textX, middle - 8., rect.right() - textX, 16.};
    drawSceneText(p, line, text);
    if(trigger != TriggerLook::None && !launchRect.isEmpty()
       && textX + textWidth(text) + trigger_mark_width + style->margin <= rect.right() + 0.5)
      paintTriggerMark(
          p, {textX + textWidth(text) + trigger_mark_width / 2., middle}, trigger);
    if(!wait.isEmpty())
    {
      const QPointF cross{std::floor(removeRect.center().x()) + 0.5, middle};
      if(hovered == Part::Quantization)
        paintSignTile(p, {waitRect.center().x(), middle}, waitRect.width(), tile);
      else if(hovered == Part::Remove)
        paintSignTile(p, cross, 13., tile);
      const auto color = signColor(true, fill);
      p.setPen(color);
      drawSceneText(p, {waitRect.x() + 3., middle - 8., waitRect.width(), 16.}, wait);
      paintCross(p, cross, color);
    }
  }
  if(selected)
    paintFrame(p, rect, skin.Base2.color());
}

void paintScenePower(
    QPainter& p, QPointF c, bool on, const QColor& ground, score::ButtonTile tile)
{
  paintSignTile(p, c, 15., tile);
  constexpr double r = 3.5;
  const auto color = signColor(on, ground);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen{color, 1.2, Qt::SolidLine, Qt::FlatCap});
  p.setBrush(Qt::NoBrush);
  p.drawArc(QRectF{c.x() - r, c.y() - r, 2. * r, 2. * r}, 130 * 16, 280 * 16);
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(QRectF{c.x() - 0.5, c.y() - 4.5, 1., 4.}, color);
}

void paintSceneAdd(
    QPainter& p, QPointF c, const QColor& ground, score::ButtonTile tile)
{
  paintSignTile(p, c, 13., tile);
  const auto color = signColor(true, ground);
  p.fillRect(QRectF{c.x() - 3.5, c.y() - 0.5, 7., 1.}, color);
  p.fillRect(QRectF{c.x() - 0.5, c.y() - 3.5, 1., 7.}, color);
}
}
