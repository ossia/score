#include "QGraphicsTimeChooser.hpp"

#include <score/graphics/DefaultGraphicsKnobImpl.hpp>
#include <score/model/Skin.hpp>

#include <ossia/detail/math.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QMenu>
#include <string_view>
#include <QPainter>

#include <wobjectimpl.h>

W_OBJECT_IMPL(score::QGraphicsTimeChooser)
namespace score
{
namespace
{
using note_values::feelOf;
using note_values::nearest;
using note_values::straightLength;
using note_values::withFeel;
constexpr auto& divisions = note_values::table;
constexpr int division_count = note_values::count;
constexpr int default_sync_index = note_values::eighth;

double snapSyncPosition(double v01, note_values::Feel feel, bool fullTable) noexcept
{
  return note_values::snapPosition(v01, feel, fullTable);
}
int nearestDivision(float frac) noexcept
{
  return nearest(frac);
}
int nearestDivision(float frac, note_values::Feel feel) noexcept
{
  return nearest(frac, feel);
}
}

QGraphicsTimeChooser::QGraphicsTimeChooser(QGraphicsItem* parent)
    : QGraphicsItem{parent}
{
  auto& skin = score::Skin::instance();
  setCursor(skin.CursorPointingHand);
  this->setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
  this->setAcceptHoverEvents(true);
  m_other01 = default_sync_index / double(division_count - 1);
}

QGraphicsTimeChooser::~QGraphicsTimeChooser()
{
  if(m_grab)
    sliderReleased();
}

void QGraphicsTimeChooser::setRange(double min, double max, double init)
{
  this->min = min;
  this->max = max;
  this->init = init;
  update();
}

void QGraphicsTimeChooser::setRect(const QRectF& r)
{
  prepareGeometryChange();
  m_rect = r;
  update();
}

double QGraphicsTimeChooser::map(double position) const noexcept
{
  return positionToSeconds ? positionToSeconds(position) : min + position * (max - min);
}

double QGraphicsTimeChooser::unmap(double seconds) const noexcept
{
  return secondsToPosition ? ossia::clamp(secondsToPosition(seconds), 0., 1.)
         : max != min      ? ossia::clamp((seconds - min) / (max - min), 0., 1.)
                           : 0.;
}

int QGraphicsTimeChooser::syncIndex() const noexcept
{
  return ossia::clamp(
      int(std::lround(m_value * (division_count - 1))), 0, division_count - 1);
}

double QGraphicsTimeChooser::position(ossia::vec2f v) const noexcept
{
  // Only a value in the division domain can be put on a detent: anything else
  // is already a 0..1 position.
  if(m_sync && v[1] != 0.f)
    return nearestDivision(v[0]) / double(division_count - 1);
  return ossia::clamp(double(v[0]), 0., 1.);
}

void QGraphicsTimeChooser::setValue(ossia::vec2f v)
{
  m_sync = v[1] != 0.f;
  m_value = position(v);
  if(m_sync)
  {
    m_feel = feelOf(syncIndex());
    m_syncMode = (v[1] == 2.f || v[1] == 3.f) ? v[1] : 1.f;
  }
  update();
}

ossia::vec2f QGraphicsTimeChooser::value() const noexcept
{
  if(m_sync)
    return {divisions[syncIndex()].fraction, m_syncMode};
  else
    return {float(m_value), 0.f};
}

bool QGraphicsTimeChooser::barSync() const noexcept
{
  if(m_syncMode == 2.f)
    return true;
  if(m_syncMode == 3.f)
    return false;
  return barSyncDefault;
}

void QGraphicsTimeChooser::setBarSync(bool restart)
{
  m_syncMode = restart ? 2.f : 3.f;
  if(!m_sync)
    return;
  sliderMoved();
  sliderReleased();
  update();
}

QMenu* QGraphicsTimeChooser::makeSyncMenu()
{
  auto menu = new QMenu;
  auto act = menu->addAction(QObject::tr("Restart at bar lines"));
  act->setCheckable(true);
  act->setChecked(barSync());
  connect(act, &QAction::triggered, this, [this](bool on) { setBarSync(on); });
  return menu;
}

void QGraphicsTimeChooser::setExecutionValue(ossia::vec2f v)
{
  m_hasExec = true;
  m_execValue = position(v);
  update();
}

void QGraphicsTimeChooser::resetExecution()
{
  m_hasExec = false;
  update();
}

void QGraphicsTimeChooser::syncChanged(bool sync)
{
  if(sync == m_sync)
    return;

  // Per-mode memory: come back to where that mode was left
  std::swap(m_value, m_other01);
  m_sync = sync;
  if(m_sync)
    m_feel = feelOf(syncIndex());

  sliderMoved();
  sliderReleased();
  update();
}

void QGraphicsTimeChooser::cycleMode()
{
  if(!m_sync)
  {
    // Back to the synced value last left, straight
    std::swap(m_value, m_other01);
    m_sync = true;
    const int idx = syncIndex();
    m_feel = Feel::Straight;
    m_value = nearestDivision(straightLength(idx), Feel::Straight)
              / double(division_count - 1);
  }
  else if(m_feel != Feel::Triplet)
  {
    // The same note, dotted then triplet
    const float straight = straightLength(syncIndex());
    m_feel = m_feel == Feel::Straight ? Feel::Dotted : Feel::Triplet;
    m_value = nearestDivision(withFeel(straight, m_feel), m_feel)
              / double(division_count - 1);
  }
  else
  {
    std::swap(m_value, m_other01);
    m_sync = false;
  }

  sliderMoved();
  sliderReleased();
  update();
}

QRectF QGraphicsTimeChooser::boundingRect() const
{
  // The same footprint as a knob (QGraphicsKnob: the dial, and 7 below for
  // its value), so that the two line up in a row whose items are centered.
  return QRectF{m_rect.x(), m_rect.y(), m_rect.width(), m_rect.height() + 7.};
}

QString QGraphicsTimeChooser::freeText() const
{
  const double secs = map(m_value);
  // A few milliseconds matter in an envelope: 0.4 ms is not "0 ms". Decided on
  // the rounded value: 0.01f is 9.99999977 ms, and "10.0 ms" is too wide for
  // the knob, which would cut the unit off.
  if(secs * 1000. < 9.95)
    return QString::number(secs * 1000., 'f', 1) + QStringLiteral(" ms");
  else if(secs < 0.9995)
    return QString::number(secs * 1000., 'f', 0) + QStringLiteral(" ms");
  else if(secs < 10.)
    return QString::number(secs, 'f', 2) + QStringLiteral(" s");
  else
    return QString::number(secs, 'f', 1) + QStringLiteral(" s");
}

void QGraphicsTimeChooser::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  auto& skin = score::Skin::instance();
  DefaultGraphicsKnobImpl::paint(*this, skin, QString{}, painter, widget, option);

  // Readout chip: looks like a small button so the free / sync toggle is
  // discoverable. Filled with a note glyph when synced, outlined when free;
  // highlighted on hover.
  const QString text
      = m_sync ? QString::fromLatin1(divisions[syncIndex()].label) : freeText();

  painter->setFont(skin.Medium8Pt);
  const double tw = painter->fontMetrics().horizontalAdvance(text);
  const double glyph_w = m_sync ? 7. : 0.;
  // The knob chord's flat bottom sits at y ~= 24.9: start just below it
  // The outline is stroked on the chip's edge, and antialiased: a pixel clear
  // of the item's sides.
  const double chip_w = std::min(m_rect.width() - 2., tw + glyph_w + 8.);
  const QRectF chip{
      m_rect.x() + (m_rect.width() - chip_w) / 2., m_rect.y() + 25.5, chip_w, 9.5};

  painter->setRenderHint(QPainter::Antialiasing, true);
  if(m_sync)
  {
    painter->setPen(skin.NoPen);
    painter->setBrush(
        m_hover ? skin.Emphasis2.lighter.brush : skin.Emphasis2.main.brush);
  }
  else
  {
    painter->setPen(m_hover ? skin.Emphasis2.lighter.pen1 : skin.Emphasis2.main.pen1);
    painter->setBrush(Qt::NoBrush);
  }
  painter->drawRoundedRect(chip, 2., 2.);

  if(m_sync)
  {
    // Note glyph, drawn (sharper than a font glyph at this size)
    const double gx = chip.x() + 3.;
    const double gy = chip.center().y() + 3.;
    painter->setPen(skin.NoPen);
    painter->setBrush(skin.Base4.lighter180.brush);
    painter->drawEllipse(QRectF{gx, gy - 2.5, 3.5, 2.75});
    painter->setPen(skin.Base4.lighter180.pen1);
    painter->drawLine(QPointF{gx + 3.5, gy - 1.5}, QPointF{gx + 3.5, gy - 7.});
  }

  painter->setPen(skin.Base4.lighter180.pen1);
  painter->drawText(
      chip.adjusted(glyph_w, 0., 0., 0.), text, QTextOption(Qt::AlignCenter));
  painter->setRenderHint(QPainter::Antialiasing, false);
}

void QGraphicsTimeChooser::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  m_hover = true;
  update();
  QGraphicsItem::hoverEnterEvent(event);
}

void QGraphicsTimeChooser::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  m_hover = false;
  update();
  QGraphicsItem::hoverLeaveEvent(event);
}

bool QGraphicsTimeChooser::onReadout(QPointF pos) const noexcept
{
  return pos.y() >= defaultKnobSize.height() - 10.;
}

void QGraphicsTimeChooser::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  switch(event->button())
  {
    case Qt::LeftButton:
      // The readout row below the knob cycles: free, straight, dotted, triplet
      if(onReadout(event->pos()))
      {
        cycleMode();
        event->accept();
        return;
      }
      break;
    case Qt::RightButton:
      // Typing a time in: seconds only, a note value is picked on the knob.
      // A synced time has the bar lines menu instead, if the object reads it.
      if(m_sync)
      {
        event->setAccepted(offersBarSync);
        return;
      }
      break;
    default:
      break;
  }
  DefaultGraphicsKnobImpl::mousePressEvent(*this, event);
}

void QGraphicsTimeChooser::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  // Not DefaultGraphicsKnobImpl::mouseMoveEvent: in sync mode the position
  // snaps onto the division detents before anything is emitted, so the
  // knob angle always matches a division (and thus the execution feedback).
  if((event->buttons() & Qt::LeftButton) && m_grab)
  {
    double v = InfiniteScroller::move(event);
    if(m_sync)
      v = snapSyncPosition(
          v, m_feel, event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier));
    if(v != m_value)
    {
      m_value = v;
      sliderMoved();
      update();
    }
  }
  event->accept();
}

void QGraphicsTimeChooser::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  // Not DefaultGraphicsKnobImpl::mouseReleaseEvent: the value snaps in sync
  // mode, and only a drag has an edit to end here -- a click on the readout
  // or a double-click ended its own, and a second sliderReleased() would be a
  // second command.
  if(m_grab)
  {
    double v = InfiniteScroller::move(event);
    if(m_sync)
      v = snapSyncPosition(
          v, m_feel, event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier));
    if(v != m_value)
    {
      m_value = v;
      sliderMoved();
      update();
    }
    InfiniteScroller::stop(*this, event);
    m_grab = false;
    sliderReleased();
  }
  else if(event->button() == Qt::RightButton && !m_sync)
  {
    DefaultGraphicsKnobImpl::contextMenuEvent(*this, event->scenePos());
  }
  else if(event->button() == Qt::RightButton && offersBarSync)
  {
    auto menu = makeSyncMenu();
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->popup(event->screenPos());
  }
  event->accept();
}

void QGraphicsTimeChooser::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  // Free: the right-click types the time in. Synced: the bar lines menu if
  // the object reads it, else whatever is below handles it.
  event->setAccepted(!m_sync || offersBarSync);
}

//! QEvent::UngrabMouse: the scene took the implicit grab away and there will be
//! no release to end the drag on. See DefaultGraphicsSliderImpl for what goes
//! wrong if the edit is left open.
bool QGraphicsTimeChooser::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::UngrabMouse)
  {
    if(m_grab)
    {
      m_grab = false;
      InfiniteScroller::abort(*this);
      sliderReleased();
    }
  }
  return QGraphicsItem::sceneEvent(event);
}

void QGraphicsTimeChooser::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  // Clicking through the modes quickly makes every second click a double-click:
  // on the readout it is one more click, not a reset.
  if(event->button() != Qt::LeftButton || onReadout(event->pos()))
  {
    mousePressEvent(event);
    return;
  }

  event->accept();
  const double before = m_value;
  if(m_sync)
  {
    m_value = default_sync_index / double(division_count - 1);
    m_feel = feelOf(default_sync_index);
  }
  else
    m_value = unmap(init);
  if(!DefaultControlImpl::differs(before, m_value))
    return;

  m_grab = true;
  sliderMoved();
  sliderReleased();
  m_grab = false;

  update();
}
}
