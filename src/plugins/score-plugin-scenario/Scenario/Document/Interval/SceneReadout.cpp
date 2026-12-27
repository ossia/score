#include "SceneReadout.hpp"

#include <Process/Scene/Scene.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneButton.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/MusicalGrid.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flicks.hpp>

#include <QApplication>
#include <QFontMetricsF>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace Scenario
{
namespace
{
constexpr double sign_width = 13.;
constexpr double readout_wait_width = 34.;
constexpr double timeline_width = 20.;
constexpr double between = 4.;
constexpr double longest_name = 160.;

double textWidth(const QString& s)
{
  return std::ceil(
      QFontMetricsF{score::Skin::instance().Medium8Pt}.horizontalAdvance(s));
}

//! A hand which points up
void paintHand(QPainter& p, QPointF c, const QColor& color)
{
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.drawRoundedRect(QRectF{c.x() - 1.75, c.y() - 5.5, 2., 8.}, 1., 1.);
  p.drawRoundedRect(QRectF{c.x() - 1.75, c.y() - 1., 6., 6.}, 1.5, 1.5);
  p.drawRoundedRect(QRectF{c.x() - 4.25, c.y() + 0.5, 4., 2.}, 1., 1.);
}

//! An arrow that comes in
void paintOutside(QPainter& p, QPointF c, const QColor& color)
{
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen{color, 1.3, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin});
  p.drawPolyline(
      QPolygonF{{c.x() + 1., c.y() - 4.5}, {c.x() + 4., c.y() - 4.5},
                {c.x() + 4., c.y() + 4.5}, {c.x() + 1., c.y() + 4.5}});
  p.drawLine(QPointF{c.x() - 4.5, c.y()}, QPointF{c.x() + 1., c.y()});
  p.drawPolyline(
      QPolygonF{{c.x() - 1.5, c.y() - 2.5}, {c.x() + 1., c.y()}, {c.x() - 1.5, c.y() + 2.5}});
}

//! A quarter note, by its middle
void paintQuarter(QPainter& p, QPointF c, const QColor& color)
{
  p.setPen(QPen{color, 1.});
  p.drawLine(QPointF{c.x() + 1.5, c.y() - 4.}, QPointF{c.x() + 1.5, c.y() + 2.5});
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.drawEllipse(QPointF{c.x() - 0.25, c.y() + 2.75}, 2.25, 1.75);
}

//! A date, and time which goes on from it
void paintTimeline(QPainter& p, QPointF c, const QColor& color)
{
  p.fillRect(QRectF{c.x() - 5., c.y() - 0.5, 9., 1.}, color);
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.drawEllipse(QPointF{c.x() - 4.5, c.y()}, 2.5, 2.5);
  const QPointF head[3]{
      {c.x() + 2.5, c.y() - 3.5}, {c.x() + 7., c.y()}, {c.x() + 2.5, c.y() + 3.5}};
  p.drawPolygon(head, 3);
}
}

double SceneReadout::margins(const Chip& c) noexcept
{
  return scene_launch_width + scene_text_margin + (c.sign != Chip::Marker ? sign_width : 0.)
         + (c.wait.isEmpty() ? 0. : readout_wait_width);
}

int SceneReadout::markersPassed() const noexcept
{
  const auto& markers = m_interval->sceneMarkers();
  const auto& status = m_interval->sceneStatus();
  if(markers.empty() || !status.running || !(status.current || m_interval->executing()))
    return -1;
  return int(
      std::ranges::upper_bound(
          markers, playDate(*m_interval), {}, &Process::SceneMarker::date)
      - markers.begin());
}

bool SceneReadout::refresh(double room)
{
  m_passed = markersPassed();
  const auto before
      = std::tuple{m_playing, m_waiting, m_timeline, m_next, m_held, m_displaced};
  m_playing = m_waiting = {};
  m_timeline = {};
  m_next.clear();
  m_width = 0.;
  m_held = m_displaced = false;

  const auto s = m_interval->scenes();
  const auto& status = m_interval->sceneStatus();
  if(s && (status.running || status.pending))
  {
    const auto chip = [&](const std::optional<Id<Process::Scene>>& id,
                          Process::SceneAsker asker) {
      using enum Process::SceneAsker;
      Chip c;
      c.scene = id ? s->indexOf(*id) : -1;
      if(c.scene < 0)
        return c;
      c.color = s->scenes[c.scene].color.getBrush().color();
      c.text = sceneShortText(c.scene, s->scenes[c.scene].name);
      c.sign = asker == Marker || asker == None               ? Chip::Marker
               : asker == Interface || asker == Launcher      ? Chip::Hand
                                                              : Chip::Outside;
      return c;
    };
    if(status.running)
      m_playing = chip(status.current, status.asker);
    m_waiting = chip(status.pending, status.pendingAsker);
    if(m_waiting.scene >= 0 && status.wait)
      m_waiting.wait = QString::number(
          double(status.wait->impl) / ossia::quarter_duration<double>, 'f', 1);

    const bool timeline = m_passed >= 0;
    if(timeline)
    {
      m_held = !m_interval->followsMarkers();
      const auto next = s->markers.begin() + m_passed;
      m_displaced
          = m_held || m_waiting.scene >= 0
            || (next != s->markers.begin()
                && (status.asker != Process::SceneAsker::Marker
                    || (next - 1)->scene != status.current));
      if(!m_held && next != s->markers.end() && m_interval->reaches(next->date))
        m_next = QStringLiteral("%1 \u00b7 %2")
                     .arg(s->indexOf(next->scene))
                     .arg(positionText(*m_interval, next->date));
    }

    // The names give way first, then what is the furthest in time
    Chip* const chips[2]{&m_playing, &m_waiting};
    const auto fixed = [&] {
      double w = 0.;
      for(const auto c : chips)
        if(c->scene >= 0)
          w += margins(*c) + between;
      if(timeline)
        w += timeline_width + (m_next.isEmpty() ? 0. : textWidth(m_next) + scene_text_margin);
      return w;
    };
    const auto numbers = [&] {
      double w = 0.;
      for(const auto c : chips)
        if(c->scene >= 0)
          w += textWidth(QString::number(c->scene));
      return w;
    };
    if(fixed() + numbers() > room)
      m_next.clear();
    if(fixed() + numbers() > room)
      m_waiting.wait.clear();
    const QFontMetricsF font{score::Skin::instance().Medium8Pt};
    double left = room - fixed();
    int count = (m_playing.scene >= 0) + (m_waiting.scene >= 0);
    double x = 0.;
    for(const auto c : chips)
    {
      if(c->scene < 0)
        continue;
      const auto number = QString::number(c->scene);
      const double most
          = std::clamp(left / count, textWidth(number), longest_name);
      if(textWidth(c->text) > most)
      {
        c->text = font.elidedText(c->text, Qt::ElideRight, most);
        if(c->text.size() < number.size() + 4)
          c->text = number;
      }
      const double w = textWidth(c->text);
      left -= w;
      count--;
      if(x + margins(*c) + w > room)
      {
        *c = {};
        continue;
      }
      c->rect = {x, 0., margins(*c) + w, Height};
      x = c->rect.right() + between;
    }
    if(timeline)
    {
      const double w
          = timeline_width + (m_next.isEmpty() ? 0. : textWidth(m_next) + scene_text_margin);
      if(x + w <= room)
      {
        m_timeline = {x, 0., w, Height};
        x += w + between;
      }
    }
    m_width = std::max(0., x - between);
  }
  return before
         != std::tuple{m_playing, m_waiting, m_timeline, m_next, m_held, m_displaced};
}

QString SceneReadout::text() const
{
  QStringList res;
  if(m_playing.scene >= 0)
    res << m_playing.text;
  if(m_waiting.scene >= 0)
    res << QStringLiteral("> ") + m_waiting.text
               + (m_waiting.wait.isEmpty() ? QString{} : ' ' + m_waiting.wait);
  if(!m_next.isEmpty())
    res << m_next;
  return res.join(QStringLiteral(" | "));
}

QRectF SceneReadout::rect(Part part) const noexcept
{
  switch(part)
  {
    case Part::Playing:
      return m_playing.rect;
    case Part::Waiting:
      return m_waiting.rect;
    case Part::Timeline:
      return m_timeline;
    default:
      return {};
  }
}

SceneReadout::Part SceneReadout::hit(QPointF pos) const noexcept
{
  for(auto part : {Part::Playing, Part::Waiting, Part::Timeline})
    if(rect(part).contains(pos))
      return part;
  return Part::None;
}

QString SceneReadout::help(Part part) const
{
  const auto status = sceneStatusHelp(*m_interval);
  if(part == Part::Timeline)
  {
    const auto what
        = m_held ? QObject::tr("The markers are off\nClick to go back to them.")
          : m_displaced
              ? QObject::tr("Back to timeline\nClick to play the scene of the last marker.")
              : QObject::tr("Markers\nThey start their scenes.");
    return status.isEmpty() ? what : what + QLatin1Char('\n') + status;
  }
  return status.isEmpty()
             ? status
             : QObject::tr("Scenes\nClick to launch one.\n%1").arg(status);
}

void SceneReadout::click(Part part, QPoint screenPos, QWidget* widget) const
{
  if(part == Part::Timeline)
  {
    if(m_displaced)
      backToTimeline(*m_interval);
    return;
  }
  auto menu = new QMenu{widget};
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setObjectName(QStringLiteral("ScenesMenu"));
  addScenesToMenu(*menu, *m_interval);
  menu->popup(screenPos);
}

void SceneReadout::paint(
    QPainter& p, const Chip& c, bool waits, score::ButtonTile tile) const
{
  if(c.rect.isEmpty())
    return;
  const auto& skin = score::Skin::instance();
  const auto palette = QApplication::palette();
  const auto look = waits ? SceneLook::Waiting : SceneLook::Playing;
  const auto fill
      = waits ? sceneBackground() : score::mix(sceneBackground(), c.color, 0.45);
  const auto ink = score::inkOn(palette, fill);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(waits ? QPen{score::mix(sceneBackground(), c.color, 0.8), 1.} : Qt::NoPen);
  p.setBrush(fill);
  const double edge = waits ? 0.5 : 0.;
  p.drawRoundedRect(c.rect.adjusted(edge, edge, -edge, -edge), 2., 2.);

  double x = c.rect.x();
  const double middle = c.rect.center().y();
  if(c.sign != Chip::Marker)
  {
    const QPointF at{x + sign_width / 2. + 1., middle};
    c.sign == Chip::Hand ? paintHand(p, at, ink) : paintOutside(p, at, ink);
    x += sign_width;
  }
  paintSceneLaunch(p, {x + scene_launch_width / 2. - 0.5, middle}, fill, look, tile);
  x += scene_launch_width;
  p.setFont(skin.Medium8Pt);
  p.setPen(ink);
  const double text = textWidth(c.text);
  drawSceneText(p, {x, c.rect.y(), text, c.rect.height()}, c.text);
  if(!c.wait.isEmpty())
  {
    const QRectF where{
        c.rect.right() - readout_wait_width + 2., c.rect.y() + 2., readout_wait_width - 4.,
        c.rect.height() - 4.};
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(where, skin.Dark.main.brush);
    const auto& pen = Process::Style::instance().EventPending().main.pen_cosmetic;
    p.setPen(pen);
    drawSceneText(p, where.adjusted(0., 0., -9., 0.), c.wait, true);
    p.setRenderHint(QPainter::Antialiasing, true);
    paintQuarter(p, {where.right() - 5.5, where.center().y()}, pen.color());
  }
}

void SceneReadout::paint(QPainter& p, Part hovered, score::ButtonTile tile) const
{
  const auto of = [&](Part part) { return hovered == part ? tile : score::ButtonTile::None; };
  paint(p, m_playing, false, of(Part::Playing));
  paint(p, m_waiting, true, of(Part::Waiting));
  if(m_timeline.isEmpty())
    return;
  const auto& skin = score::Skin::instance();
  const auto palette = QApplication::palette();
  const auto back = skin.Background1.color();
  if(m_displaced)
    score::paintButtonTile(
        p, {m_timeline.topLeft(), QSizeF{timeline_width, m_timeline.height()}},
        skin.WidgetPalette, of(Part::Timeline));
  p.setRenderHint(QPainter::Antialiasing, true);
  paintTimeline(
      p, {m_timeline.x() + timeline_width / 2., m_timeline.center().y()},
      Process::iconColor(
          m_held ? Process::IconState::Off : Process::IconState::On, back));
  if(m_next.isEmpty())
    return;
  p.setFont(skin.Medium8Pt);
  p.setPen(score::inkOn(palette, back));
  drawSceneText(p, m_timeline.adjusted(timeline_width, 0., 0., 0.), m_next);
}
}
