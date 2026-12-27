#include "SceneButton.hpp"

#include <Process/Scene/Scene.hpp>

#include <Scenario/Document/Interval/IntervalHeader.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <ossia/detail/algorithms.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QIcon>
#include <QMenu>
#include <QPainter>
#include <QPixmap>

#include <utility>

namespace Scenario
{
QIcon sceneIcon(const QColor& color)
{
  QPixmap p{12, 12};
  p.fill(color);
  QIcon icon{p};
  icon.addPixmap(p, QIcon::Disabled);
  return icon;
}

void addScenesToMenu(QMenu& menu, const IntervalModel& interval, bool startsInterval)
{
  const auto s = interval.scenes();
  if(!s)
    return;
  const auto& status = interval.sceneStatus();
  if(!status.running && !startsInterval)
  {
    menu.addAction(QObject::tr("Play the interval to launch its scenes"))
        ->setEnabled(false);
    menu.addSeparator();
  }
  for(int i = 0; i < std::ssize(s->scenes); i++)
  {
    const auto& scene = s->scenes[i];
    auto name = Process::sceneText(i, scene.name);
    name.replace('&', QStringLiteral("&&"));
    if(status.running && status.current == scene.id)
      name = QObject::tr("%1 (playing)").arg(name);
    else if(status.pending == scene.id)
      name = QObject::tr("%1 (next)").arg(name);
    auto act = menu.addAction(sceneIcon(scene.color.getBrush().color()), name);
    act->setEnabled(status.running || startsInterval);
    QObject::connect(
        act, &QAction::triggered, &interval,
        [&interval, id = scene.id, launch = startsInterval ? launchOrStartScene : launchScene] {
      if(auto s = interval.scenes())
        launch(interval, s->indexOf(id));
    });
  }

  menu.addSeparator();
  if(auto next = status.pending ? s->find(*status.pending) : nullptr)
  {
    auto name = Process::sceneText(*s, next->id);
    QObject::connect(
        menu.addAction(QObject::tr("Do not launch %1")
                           .arg(name.replace('&', QStringLiteral("&&")))),
        &QAction::triggered, &interval, [&interval] { cancelScene(interval); });
  }
  if(!s->markers.empty())
  {
    auto follow = menu.addAction(QObject::tr("Follow the markers"));
    follow->setCheckable(true);
    follow->setChecked(interval.followsMarkers());
    QObject::connect(follow, &QAction::triggered, &interval, [&interval](bool on) {
      followMarkers(interval, on);
    });
    if(status.running)
      QObject::connect(
          menu.addAction(QObject::tr("Back to timeline")), &QAction::triggered,
          &interval, [&interval] { backToTimeline(interval); });
    menu.addSeparator();
  }
  QObject::connect(
      menu.addAction(QObject::tr("Edit the scenes")), &QAction::triggered, &interval,
      [&interval] {
    score::SelectionDispatcher{interval.context().selectionStack}.select(interval);
  });
}

SceneButton::SceneButton(const IntervalModel& interval, QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_interval{interval}
    , m_readout{interval}
{
  setAcceptHoverEvents(true);
  setAcceptedMouseButtons(Qt::LeftButton);
  setVisible(false);
  m_blinking.setInterval(scene_blink_period);
  // The timer lives as long as this
  QObject::connect(&m_blinking, &QTimer::timeout, &m_blinking, [this] {
    update(m_readout.rect(SceneReadout::Part::Waiting));
  });
  QObject::connect(
      &interval, &IntervalModel::sceneWaitChanged, &m_blinking, [this] { refresh(); });
  QObject::connect(
      &interval, &IntervalModel::followsMarkersChanged, &m_blinking,
      [this] { refresh(); });
  QObject::connect(
      &interval.duration, &IntervalDurations::playPercentageChanged, &m_blinking,
      [this] {
    if(m_readout.isLate())
      refresh();
  });
  refresh();
}

void SceneButton::setRoom(double room)
{
  if(std::exchange(m_room, room) != room)
    layOut();
}

bool SceneButton::layOut()
{
  const double before = m_readout.width();
  if(!m_readout.refresh(m_room))
    return false;
  prepareGeometryChange();
  setVisible(m_readout.width() > 0.);
  if(m_readout.blinks() != m_blinking.isActive())
    m_readout.blinks() ? m_blinking.start() : m_blinking.stop();
  update();
  return before != m_readout.width();
}

void SceneButton::refresh()
{
  setToolTip(m_readout.help(m_hovered));
  if(layOut() && widthChanged)
    widthChanged();
}

double SceneButton::width() const noexcept
{
  return m_readout.width();
}

QRectF SceneButton::boundingRect() const
{
  return {0., 0., width(), IntervalHeader::headerHeight() - 2.};
}

void SceneButton::paint(
    QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
  m_readout.paint(*painter, m_hovered, score::buttonTile(*this, true));
}

void SceneButton::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  update();
}

void SceneButton::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
}

void SceneButton::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  update();
  if(const auto part = m_readout.hit(event->pos()); part != SceneReadout::Part::None)
    m_readout.click(part, event->screenPos(), event->widget());
}

void SceneButton::hover(SceneReadout::Part part)
{
  setToolTip(m_readout.help(part));
  if(std::exchange(m_hovered, part) == part)
    return;
  const auto& skin = score::Skin::instance();
  const bool acts = part == SceneReadout::Part::Timeline ? m_readout.displaced()
                                                         : part != SceneReadout::Part::None;
  acts ? setCursor(skin.CursorPointingHand) : unsetCursor();
  update();
}

void SceneButton::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  hover(m_readout.hit(event->pos()));
}

void SceneButton::hoverLeaveEvent(QGraphicsSceneHoverEvent*)
{
  hover(SceneReadout::Part::None);
}
}
