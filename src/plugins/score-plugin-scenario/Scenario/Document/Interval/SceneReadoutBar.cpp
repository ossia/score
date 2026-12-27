#include "SceneReadoutBar.hpp"

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/model/Skin.hpp>

#include <QGuiApplication>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Scenario
{
SceneReadoutBar::SceneReadoutBar(QWidget* parent)
    : QWidget{parent}
{
  setObjectName(QStringLiteral("SceneReadout"));
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  m_blinking.setInterval(scene_blink_period);
  connect(&m_blinking, &QTimer::timeout, this, [this] { update(); });
  hide();
}

void SceneReadoutBar::setInterval(const IntervalModel* interval)
{
  if(m_interval == interval && bool(m_readout) == bool(interval))
    return;
  if(m_interval)
  {
    disconnect(m_interval, nullptr, this, nullptr);
    disconnect(&m_interval->duration, nullptr, this, nullptr);
  }
  m_interval = interval;
  m_readout.reset();
  if(interval)
  {
    m_readout.emplace(*interval);
    for(auto signal :
        {&IntervalModel::sceneStatusChanged, &IntervalModel::sceneWaitChanged,
         &IntervalModel::scenesChanged, &IntervalModel::followsMarkersChanged})
      connect(interval, signal, this, &SceneReadoutBar::refresh);
    connect(
        &interval->duration, &IntervalDurations::playPercentageChanged, this, [this] {
      if(m_readout && m_readout->isLate())
        refresh();
    });
    connect(interval, &QObject::destroyed, this, [this] {
      m_readout.reset();
      refresh();
    });
  }
  refresh();
}

double SceneReadoutBar::room()
{
  const auto tools = parentWidget();
  const auto row = tools ? tools->parentWidget() : nullptr;
  if(row != m_row)
  {
    if(m_row)
      m_row->removeEventFilter(this);
    m_row = row;
    if(m_row)
      m_row->installEventFilter(this);
  }
  if(!m_row)
    return 300.;
  constexpr int views = 110;
  int others = 0;
  for(const auto* w : tools->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
    if(w != this)
      others += w->sizeHint().width() + 2;
  return std::clamp(m_row->width() / 2 - views - others, 0, 480);
}

bool SceneReadoutBar::eventFilter(QObject* watched, QEvent* event)
{
  if(event->type() == QEvent::Resize && watched == m_row)
    QTimer::singleShot(0, this, [this] { refresh(); });
  return QWidget::eventFilter(watched, event);
}

void SceneReadoutBar::refresh()
{
  if(m_readout && !m_readout->refresh(room()))
    return;
  const bool shown = m_readout && m_readout->width() > 0.;
  const bool blinks = shown && m_readout->blinks();
  if(blinks != m_blinking.isActive())
    blinks ? m_blinking.start() : m_blinking.stop();
  setVisible(shown);
  updateGeometry();
  update();
}

QSize SceneReadoutBar::sizeHint() const
{
  return {
      m_readout ? int(std::ceil(m_readout->width())) + 4 : 0, int(SceneReadout::Height)};
}

void SceneReadoutBar::paintEvent(QPaintEvent*)
{
  if(!m_readout)
    return;
  QPainter p{this};
  const bool pressed = QGuiApplication::mouseButtons() & Qt::LeftButton;
  m_readout->paint(
      p, m_hovered, pressed ? score::ButtonTile::Pressed : score::ButtonTile::Hovered);
}

void SceneReadoutBar::hover(SceneReadout::Part part)
{
  if(std::exchange(m_hovered, part) == part)
    return;
  const auto& skin = score::Skin::instance();
  const bool acts = part == SceneReadout::Part::Timeline
                        ? m_readout && m_readout->displaced()
                        : part != SceneReadout::Part::None;
  acts ? setCursor(skin.CursorPointingHand) : unsetCursor();
  update();
}

bool SceneReadoutBar::event(QEvent* event)
{
  if(event->type() == QEvent::ToolTip && m_readout)
  {
    const auto& help = static_cast<const QHelpEvent&>(*event);
    QToolTip::showText(help.globalPos(), m_readout->help(m_readout->hit(help.pos())), this);
    return true;
  }
  return QWidget::event(event);
}

void SceneReadoutBar::mouseMoveEvent(QMouseEvent* event)
{
  if(m_readout)
    hover(m_readout->hit(event->position()));
}

void SceneReadoutBar::mousePressEvent(QMouseEvent* event)
{
  update();
}

void SceneReadoutBar::mouseReleaseEvent(QMouseEvent* event)
{
  update();
  if(!m_readout || event->button() != Qt::LeftButton)
    return;
  if(const auto part = m_readout->hit(event->position()); part != SceneReadout::Part::None)
    m_readout->click(part, event->globalPosition().toPoint(), this);
}

void SceneReadoutBar::leaveEvent(QEvent*)
{
  hover(SceneReadout::Part::None);
}
}
