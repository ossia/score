#include "SceneLaunchBar.hpp"

#include <Process/Scene/Scene.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneButton.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QHelpEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include <algorithm>
#include <utility>

namespace Scenario
{
namespace
{
constexpr double bar_left = 3.;
constexpr double bar_top = 2.;
constexpr double bar_gap = 2.;
constexpr double least_button = 18.;
constexpr double more_button = 18.;

QColor buttonGround()
{
  return score::mix(
      sceneBackground(), score::inkOn(QApplication::palette(), sceneBackground()), 0.07);
}
}

SceneLaunchBar::SceneLaunchBar(QWidget* parent)
    : QWidget{parent}
{
  setObjectName(QStringLiteral("SceneLaunchBar"));
  setMouseTracking(true);
  setFocusPolicy(Qt::NoFocus);
  setFixedHeight(Height);
  m_blinking.setInterval(scene_blink_period);
  connect(&m_blinking, &QTimer::timeout, this, [this] {
    for(const auto& t : m_tags)
      if(t.look == SceneLook::Waiting)
        update(t.rect.toAlignedRect());
  });
  con(score::Skin::instance(), &score::Skin::changed, this, [this] { refresh(); });
  hide();
}

void SceneLaunchBar::setInterval(const IntervalModel* interval)
{
  if(m_interval == interval)
    return;
  if(m_interval)
    disconnect(m_interval, nullptr, this, nullptr);
  m_interval = interval;
  if(interval)
  {
    connect(interval, &IntervalModel::scenesChanged, this, &SceneLaunchBar::refresh);
    connect(
        interval, &IntervalModel::sceneStatusChanged, this,
        &SceneLaunchBar::updateLooks);
    connect(interval, &QObject::destroyed, this, [this] { refresh(); });
  }
  refresh();
}

void SceneLaunchBar::refresh()
{
  m_hovered = m_pressed = -1;
  layOut();
  setVisible(!m_tags.empty());
}

void SceneLaunchBar::layOut()
{
  m_tags.clear();
  m_more = {};
  const auto s = m_interval ? m_interval->scenes() : nullptr;
  if(s)
  {
    const auto& scenes = s->scenes;
    const int count = int(scenes.size());
    const auto& style = SceneTag::button;
    const double room = width() - 2. * bar_left;
    const auto whole = [&](bool names, bool triangles) {
      double w = (count - 1) * bar_gap;
      for(int i = 0; i < count; i++)
      {
        const double text
            = Process::NumberedLabel{i, names ? scenes[i].name : QString{}}.width;
        w += s->onPlay == scenes[i].id ? scene_on_play_width : 0.;
        w += triangles ? style.lead + style.launch + text + style.margin
                       : std::max(least_button, text + 2. * style.margin);
      }
      return w;
    };
    const bool triangles = whole(true, true) <= room;
    const bool names = triangles || whole(true, false) <= room;

    m_tags.reserve(count);
    double x = bar_left;
    for(int i = 0; i < count; i++)
    {
      SceneTag t{
          .index = i,
          .color = scenes[i].color.getBrush().color(),
          .onPlay = s->onPlay == scenes[i].id};
      Process::NumberedLabel label{i, names ? scenes[i].name : QString{}};
      if(triangles)
        t.layOut(style, {x, bar_top}, room, scenes[i].name);
      else
        t.layOutPlain(
            style,
            {x, bar_top,
             std::max(least_button, label.width + 2. * style.margin)
                 + (t.onPlay ? scene_on_play_width : 0.),
             style.height},
            std::move(label));
      const bool last = i + 1 == count;
      if(t.rect.right() + (last ? 0. : bar_gap + more_button) > width() - bar_left)
      {
        m_more = {x, bar_top, more_button, style.height};
        break;
      }
      x = t.rect.right() + bar_gap;
      m_tags.push_back(std::move(t));
    }
  }
  updateLooks();
}

void SceneLaunchBar::updateLooks()
{
  bool waits = false;
  if(m_interval && m_interval->scenes())
  {
    const auto& scenes = m_interval->scenes()->scenes;
    const auto& status = m_interval->sceneStatus();
    for(auto& t : m_tags)
    {
      if(!ossia::valid_index(t.index, scenes))
        continue;
      const auto& id = scenes[t.index].id;
      const auto look = status.pending == id                      ? SceneLook::Waiting
                        : status.running && status.current == id ? SceneLook::Playing
                                                                  : SceneLook::None;
      waits |= look == SceneLook::Waiting;
      if(std::exchange(t.look, look) != look)
        update(t.rect.toAlignedRect());
    }
  }
  if(waits != m_blinking.isActive())
    waits ? m_blinking.start() : m_blinking.stop();
}

void SceneLaunchBar::resizeEvent(QResizeEvent* event)
{
  layOut();
  update();
  QWidget::resizeEvent(event);
}

void SceneLaunchBar::paintEvent(QPaintEvent* event)
{
  QPainter p{this};
  const auto& skin = score::Skin::instance();
  p.fillRect(rect(), score::surfaces(QApplication::palette()).header);
  const auto ground = buttonGround();
  const auto tile = [this](int i) {
    return i != m_hovered    ? score::ButtonTile::None
           : i == m_pressed ? score::ButtonTile::Pressed
                            : score::ButtonTile::Hovered;
  };
  for(const auto& t : m_tags)
    if(t.rect.intersects(event->rect()))
      t.paint(
          p, ground, t.index == m_hovered ? SceneTag::Part::Launch : SceneTag::Part::None,
          tile(t.index));
  if(!m_more.isEmpty())
  {
    p.fillRect(m_more, ground);
    score::paintButtonTile(
        p, m_more, skin.WidgetPalette, tile(int(std::ssize(m_tags))));
    p.setFont(skin.Medium8Pt);
    p.setPen(score::inkOn(QApplication::palette(), ground));
    p.drawText(m_more, Qt::AlignCenter, QStringLiteral("\u2026"));
  }
}

int SceneLaunchBar::tagAt(QPointF pos) const noexcept
{
  for(int i = 0; i < std::ssize(m_tags); i++)
    if(m_tags[i].rect.contains(pos))
      return i;
  return m_more.contains(pos) ? int(std::ssize(m_tags)) : -1;
}

void SceneLaunchBar::openMenu(QPoint global, int tag)
{
  if(!m_interval)
    return;
  auto menu = new QMenu{this};
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setObjectName(QStringLiteral("ScenesMenu"));
  const auto s = m_interval->scenes();
  if(s && ossia::valid_index(tag, m_tags)
     && ossia::valid_index(m_tags[tag].index, s->scenes))
  {
    const auto id = s->scenes[m_tags[tag].index].id;
    addLaunchAndMove(*menu, *m_interval, id);
    menu->addSeparator();
  }
  addScenesToMenu(*menu, *m_interval, true);
  menu->popup(global);
}

void SceneLaunchBar::mousePressEvent(QMouseEvent* event)
{
  if(event->button() == Qt::LeftButton)
    m_pressed = tagAt(event->position());
  update();
}

void SceneLaunchBar::mouseReleaseEvent(QMouseEvent* event)
{
  if(event->button() != Qt::LeftButton || !m_interval)
    return;
  const int pressed = std::exchange(m_pressed, -1);
  update();
  if(pressed < 0 || pressed != tagAt(event->position()))
    return;
  if(pressed == std::ssize(m_tags))
    openMenu(event->globalPosition().toPoint());
  else
    launchOrStartScene(*m_interval, m_tags[pressed].index);
}

void SceneLaunchBar::mouseMoveEvent(QMouseEvent* event)
{
  if(const int at = tagAt(event->position()); std::exchange(m_hovered, at) != at)
    update();
}

void SceneLaunchBar::leaveEvent(QEvent*)
{
  if(std::exchange(m_hovered, -1) != -1)
    update();
}

void SceneLaunchBar::contextMenuEvent(QContextMenuEvent* event)
{
  openMenu(event->globalPos(), tagAt(event->pos()));
}

bool SceneLaunchBar::event(QEvent* event)
{
  if(event->type() == QEvent::ToolTip && m_interval)
  {
    const auto& help = static_cast<const QHelpEvent&>(*event);
    const int at = tagAt(help.pos());
    const auto s = m_interval->scenes();
    if(s && ossia::valid_index(at, m_tags) && ossia::valid_index(m_tags[at].index, s->scenes))
      QToolTip::showText(
          help.globalPos(),
          Process::sceneText(*s, s->scenes[m_tags[at].index].id) + QLatin1Char('\n')
              + sceneStatusHelp(*m_interval),
          this);
    else
      QToolTip::hideText();
    return true;
  }
  return QWidget::event(event);
}
}
