#include "ClipRow.hpp"

#include <Process/Dataflow/CableItem.hpp>
#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/Thumbnail.hpp>

#include <Scenario/Document/Interval/FullView/TimeSignatureItem.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentViewConstants.hpp>

#include <Clips/ClipModel.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/LauncherView.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Clips/Track/TrackView.hpp>

#include <ossia/detail/algorithms.hpp>

#include <Magnetism/MagnetismAdjuster.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <QApplication>
#include <QCursor>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QStyleOptionGraphicsItem>

#include <algorithm>
#include <cmath>

namespace Clips
{
namespace
{
constexpr double reach = 4.;
constexpr double flag_width = 8.;
constexpr double flag_height = 7.;
//! How far the signatures go over the row
constexpr double sign_height = 6.;
//! At its default value, a flag is only taken near the line
constexpr double default_height = 8.;
constexpr double loop_top = Scenario::IntervalRow::Height - 6.;
constexpr double loop_height = 3.;
constexpr double loop_end = 2.;
//! That of an interval
constexpr double line_width = 3.;
constexpr double line_top = Scenario::IntervalRow::Height + 2. - line_width / 2.;
//! The points at the top of the slots are whole
constexpr double line_margin = 6.;

double distance(const QRectF& r, QPointF p) noexcept
{
  const double x = std::max({r.left() - p.x(), 0., p.x() - r.right()});
  const double y = std::max({r.top() - p.y(), 0., p.y() - r.bottom()});
  return std::hypot(x, y);
}

//! Of the clip in its track or its launcher
const Selectable* selectionOf(const ClipModel& clip) noexcept
{
  if(auto c = qobject_cast<const TrackClip*>(clip.parent()))
    return &c->selection;
  if(auto c = qobject_cast<const LauncherClip*>(clip.parent()))
    return &c->selection;
  return nullptr;
}
}

ClipRow::ClipRow(const ClipModel& clip, QGraphicsItem* parent)
    : IntervalRow{parent}
    , m_clip{clip}
    , m_edit{clip.context(), [this] { release(); }}
{
  m_over = new ClipOverSlots{*this, parent};
  // Over the signatures
  setZValue(201.);
  setAcceptHoverEvents(true);
  setAcceptedMouseButtons(Qt::LeftButton);

  const auto changed = [this] {
    prepareGeometryChange();
    update();
    m_over->changed();
    m_over->updateLine();
  };
  con(clip, &ClipModel::settingsChanged, this, changed);
  con(clip, &ClipModel::contentChanged, this, changed);
  con(clip.content(), &Scenario::IntervalModel::unplayedChanged, this, changed);
  for(const Selectable* s :
      std::initializer_list<const Selectable*>{&clip.content().selection, selectionOf(clip)})
    if(s)
      con(*s, &Selectable::changed, this, [this] {
        m_over->updateLine();
        // Once all of the selection has changed
        QMetaObject::invokeMethod(this, [this] {
          const auto own = selectionOf(m_clip);
          if(!m_clip.content().selection.get() && !(own && own->get()))
            m_over->setPicked(FadePoint::None);
        }, Qt::QueuedConnection);
      });
  con(clip.content().metadata(), &score::ModelMetadata::ColorChanged, this,
      [this] { update(); });
}

ClipRow::~ClipRow()
{
  release();
}

void ClipRow::setZoomRatio(ZoomRatio ratio)
{
  prepareGeometryChange();
  m_ratio = ratio;
  update();
  m_over->changed();
}

void ClipRow::setSlots(std::vector<SlotArea> areas)
{
  m_over->setSlots(std::move(areas));
  if(auto s = scene())
    s->installEventFilter(this);
}

void ClipRow::setFloating(bool floating)
{
  if(std::exchange(m_floating, floating) != floating)
    update();
}

bool ClipRow::eventFilter(QObject* watched, QEvent* event)
{
  switch(event->type())
  {
    case QEvent::GraphicsSceneMouseMove:
      m_over->setMouse(static_cast<QGraphicsSceneMouseEvent*>(event)->scenePos());
      break;
    case QEvent::GraphicsSceneMousePress: {
      const auto mouse = static_cast<QGraphicsSceneMouseEvent*>(event);
      m_pressed.reset();
      m_over->setPicked(FadePoint::None);
      if(mouse->button() == Qt::LeftButton && !mouse->modifiers()
         && isBackground(mouse->scenePos()))
        m_pressed = mouse->screenPos();
      break;
    }
    case QEvent::GraphicsSceneMouseRelease:
      if(const auto from = std::exchange(m_pressed, std::nullopt);
         from
         && (static_cast<QGraphicsSceneMouseEvent*>(event)->screenPos() - *from)
                    .manhattanLength()
                < QApplication::startDragDistance())
        // The view of the nodes deselects them first
        QMetaObject::invokeMethod(this, [this] { selectClip(); }, Qt::QueuedConnection);
      break;
    case QEvent::GraphicsSceneLeave:
      m_over->setMouse({});
      break;
    case QEvent::KeyPress:
    case QEvent::ShortcutOverride: {
      const auto key = static_cast<QKeyEvent*>(event);
      if(m_dragged && key->key() == Qt::Key_Escape && event->type() == QEvent::KeyPress)
      {
        cancel();
        return true;
      }
      const bool removes
          = (key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace)
            && removable() != FadePoint::None;
      if((key->key() != Qt::Key_L && !removes)
         || (key->modifiers() & ~Qt::KeypadModifier) || m_dragged)
        break;
      // Those have an L of their own, and something else is text
      const auto focus = scene()->focusItem();
      const bool typed
          = focus && (focus->flags() & QGraphicsItem::ItemAcceptsInputMethod);
      // What is under the slope got the focus by the click on it
      if(removes ? typed
                 : focus
                       && (!dynamic_cast<const Process::LayerView*>(focus)
                           || dynamic_cast<const Track::View*>(focus)
                           || dynamic_cast<const Launcher::View*>(focus)))
        break;
      key->accept();
      if(event->type() == QEvent::KeyPress && !key->isAutoRepeat())
      {
        if(removes)
        {
          reset(removable());
          m_over->setPicked(FadePoint::None);
        }
        else
          toggleLoop();
      }
      return true;
    }
    default:
      break;
  }
  return QObject::eventFilter(watched, event);
}

bool ClipRow::isBackground(QPointF scenePos) const
{
  using Scenario::ItemType;
  // Its line stands for what it plays
  if(!m_floating && std::abs(parentItem()->mapFromScene(scenePos).y()) <= line_width)
    return false;
  const auto items = scene()->items(scenePos);
  return ossia::all_of(items, [](const QGraphicsItem* item) {
    switch(item->type())
    {
      case ItemType::FullViewInterval:
      case ItemType::IntervalHeader:
      case ItemType::NodalIntervalView:
      case Scenario::TimeSignatureItem::Type:
      case Scenario::LightBars::Type:
      case Scenario::LighterBars::Type:
        return true;
      default:
        return item->acceptedMouseButtons() == Qt::NoButton || !item->parentItem();
    }
  });
}

void ClipRow::selectClip()
{
  if(const auto clip = qobject_cast<const IdentifiedObjectAbstract*>(m_clip.parent()))
    score::SelectionDispatcher{m_clip.context().selectionStack}.select(*clip);
}

void ClipRow::toggleLoop()
{
  auto p = placement();
  if(p.settings.end == EndMode::Loop)
    p.settings.end = EndMode::Stop;
  else
    m_clip.startLooping(p.settings);
  EditBuilder edit{m_clip.context()};
  place(edit, p);
  if(auto res = edit.finish(); !res.empty())
    CommandDispatcher<>{m_clip.context().commandStack}.submit(
        new Command::SetClipsEnd{std::move(res)});
}

bool ClipRow::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::UngrabMouse)
    ungrabbed();
  return QGraphicsItem::sceneEvent(event);
}

void ClipRow::setWidth(double width)
{
  prepareGeometryChange();
  m_width = width;
}

TimeVal ClipRow::lastDate() const
{
  const auto& s = m_clip.settings();
  return s.contentStart + TimeVal{s.length * m_clip.content().duration.speed()};
}

QRectF ClipRow::window() const
{
  const auto& s = m_clip.settings();
  const double from = s.contentStart.toPixelsRaw(m_ratio);
  const double length
      = TimeVal{s.length * m_clip.content().duration.speed()}.toPixelsRaw(m_ratio);
  return {from, 0., std::max(0., length), Height};
}

QRectF ClipRow::boundingRect() const
{
  const auto all = QRectF{0., 0., m_width, Height} | window();
  return all.adjusted(-flag_width - 1., -sign_height, flag_width + 1., 1. + line_width);
}

bool ClipRow::contains(const QPointF& pos) const
{
  return hit(pos) != Part::None;
}

bool ClipRow::collidesWithPath(const QPainterPath& path, Qt::ItemSelectionMode) const
{
  // The mouse, for the scene, is a square of one pixel
  const auto r = path.controlPointRect();
  return r.width() <= 2. && r.height() <= 2. && contains(r.center());
}

bool ClipRow::marked(Part part) const
{
  const auto& s = m_clip.settings();
  switch(part)
  {
    case Part::Start:
      return s.contentStart != TimeVal::zero();
    case Part::End:
      return !s.length.infinite() && lastDate() != m_clip.contentDuration();
    case Part::LoopStart:
    case Part::LoopEnd:
    case Part::Loop:
      return s.end == EndMode::Loop;
    default:
      return false;
  }
}

bool ClipRow::anyMark() const
{
  return marked(Part::Start) || marked(Part::End) || marked(Part::Loop);
}

QRectF ClipRow::handle(Part part) const
{
  switch(part)
  {
    case Part::Loop:
    case Part::LoopStart:
    case Part::LoopEnd: {
      if(!marked(part))
        return {};
      const auto l = m_clip.loop();
      // Whole pixels, and the ends are inside: as those of the flags
      const double from = std::round(l.start.toPixelsRaw(m_ratio));
      const double to = std::round(l.end.toPixelsRaw(m_ratio));
      if(part == Part::Loop)
        return {from, loop_top, to - from, line_top - loop_top};
      return {
          part == Part::LoopStart ? from : to - loop_end, loop_top, loop_end,
          line_top - loop_top};
    }
    case Part::Start:
    case Part::End: {
      if(part == Part::End && m_clip.settings().length.infinite())
        return {};
      const auto w = window();
      const double top = marked(part) ? 0. : Height - default_height;
      const double x = part == Part::Start ? std::round(w.left())
                                           : std::round(w.right()) - flag_width;
      return {x, top, flag_width, line_top - top};
    }
    default:
      return {};
  }
}

template <typename F>
bool ClipRow::anySignature(const F& f) const
{
  for(const auto item : parentItem()->childItems())
    if(item->type() == Scenario::TimeSignatureItem::Type)
      return ossia::any_of(
          item->childItems(), [&](const QGraphicsItem* sign) { return f(*sign); });
  return false;
}

bool ClipRow::signatureAt(double x) const
{
  return anySignature([x](const QGraphicsItem& sign) { return std::abs(sign.x() - x) < 1.; });
}

bool ClipRow::signAt(QPointF pos) const
{
  const auto view = parentItem()->parentItem();
  if(m_floating || !view)
    return false;
  using Scenario::ItemType;
  for(const auto end : view->childItems())
    if(end->type() == ItemType::Event || end->type() == ItemType::TimeSync)
      for(const auto sign : end->childItems())
        if((sign->type() == ItemType::Condition || sign->type() == ItemType::Trigger)
           && sign->isVisible() && sign->contains(sign->mapFromItem(this, pos)))
          return true;
  return false;
}

ClipRow::Part ClipRow::hit(QPointF pos) const
{
  const bool overSlots = m_floating && !m_over->boundingRect().isEmpty();
  if(pos.y() < 0. || pos.y() > line_top || (overSlots && !anyMark()) || signAt(pos))
    return Part::None;
  auto best = Part::None;
  double nearest = reach;
  const auto within = [&](Part part) {
    const auto r = handle(part);
    if(r.isNull())
      return;
    if(const double d = distance(r, pos); d < nearest)
    {
      nearest = d;
      best = part;
    }
  };
  // What is thin is over what is wide
  within(Part::LoopStart);
  within(Part::LoopEnd);
  if(best == Part::LoopStart && distance(handle(Part::LoopEnd), pos) == nearest
     && pos.x() > handle(Part::Loop).center().x())
    best = Part::LoopEnd;
  if(best != Part::None && pos.y() >= loop_top - 1.)
    return best;
  best = Part::None;
  nearest = reach;
  within(Part::Start);
  within(Part::End);
  // Both ends of a short clip: the one on the side where the mouse is
  if(best == Part::Start && distance(handle(Part::End), pos) == nearest
     && pos.x() > window().center().x())
    return Part::End;
  if(best != Part::None)
    return best;
  if(handle(Part::Loop).adjusted(0., -1., 0., 1.).contains(pos))
    return Part::Loop;
  if(!anyMark() || !window().contains(pos))
    return Part::None;
  // The signatures are in the ruler too
  const bool onSign = !m_floating && anySignature([&](const QGraphicsItem& sign) {
    return sign.contains(sign.mapFromItem(this, pos));
  });
  return onSign ? Part::None : Part::Content;
}

void ClipRow::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*)
{
  auto& p = *painter;
  const auto& skin = score::Skin::instance();
  const auto accent = skin.Tender2.color();
  // As the line which they are on
  const auto& metadata = m_clip.content().metadata();
  const auto color
      = hasOwnColor(metadata) ? metadata.getColor().getBrush().color() : skin.Base1.color();

  p.setRenderHint(QPainter::Antialiasing, false);
  if(m_floating && (anyMark() || m_over->boundingRect().isEmpty()))
  {
    // Over the dot of the start, which scrolls away, too
    const auto all = boundingRect();
    p.fillRect(
        QRectF{all.left(), 0., all.width(), all.bottom()}, skin.Background1.main.brush);
    p.fillRect(
        QRectF{0., line_top, std::round(m_clip.contentDuration().toPixelsRaw(m_ratio)), line_width}, color);
  }

  if(const auto bar = handle(Part::Loop); !bar.isNull())
  {
    const auto ink = score::accentInk(QApplication::palette());
    p.fillRect(
        QRectF{bar.x(), bar.y(), bar.width(), loop_height},
        m_lit == Part::Loop ? accent : ink);
    for(const auto part : {Part::LoopStart, Part::LoopEnd})
      p.fillRect(handle(part), m_lit == part ? accent : ink);
  }

  const auto flag = [&](Part part, double date, double side) {
    const bool lit = m_lit == part;
    if(!lit && !marked(part))
      return;
    const auto ink = lit ? accent : color;
    const double x = std::round(date);
    p.setRenderHint(QPainter::Antialiasing, false);
    // It stands in place of the mark of a signature, whose text stays
    if(!m_floating && side > 0. && signatureAt(x))
      p.fillRect(
          QRectF{x, -sign_height, 10., sign_height + flag_height},
          skin.Background1.main.brush);
    p.fillRect(QRectF{side < 0. ? x - 1. : x, 0., 1., line_top}, ink);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPointF t[3]{
        {x + side, 0.}, {x + side * flag_width, flag_height / 2.}, {x + side, flag_height}};
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.drawPolygon(t, 3);
  };
  const auto w = window();
  flag(Part::Start, w.left(), 1.);
  if(!m_clip.settings().length.infinite())
    flag(Part::End, w.right(), -1.);
  p.setRenderHint(QPainter::Antialiasing, false);
}

Placement ClipRow::placement() const
{
  if(auto clip = qobject_cast<const TrackClip*>(m_clip.parent()))
    return clip->placement();
  const auto& s = m_clip.settings();
  // Its start can go back to that of the content
  return {.start = std::max(TimeVal::zero(), played(s.contentStart)), .settings = s};
}

void ClipRow::place(EditBuilder& edit, const Placement& p) const
{
  if(auto clip = qobject_cast<const TrackClip*>(m_clip.parent()))
  {
    edit.place(*clip, p);
    return;
  }
  if(auto clip = qobject_cast<const LauncherClip*>(m_clip.parent()))
  {
    auto cell = clip->placement();
    cell.settings = p.settings;
    edit.place(*clip, cell);
  }
}

TimeVal ClipRow::played(TimeVal content) const noexcept
{
  const double speed = m_clip.content().duration.speed();
  return speed > 0. ? content * (1. / speed) : content;
}

TimeVal ClipRow::snapped(TimeVal date) const
{
  auto& magnetism = const_cast<Process::MagnetismAdjuster&>(
      m_clip.context().app.interfaces<Process::MagnetismAdjuster>());
  return magnetism.follow(&m_clip.content(), date).time;
}

void ClipRow::drag(QPointF pos)
{
  const auto& from = m_dragged->from;
  const auto& s = from.settings;
  const double speed = m_clip.content().duration.speed();
  const auto by = TimeVal::fromPixels(pos.x() - m_dragged->origin.x(), m_ratio);
  // How far something at this date of the content goes, where the clip is
  const auto moved
      = [&](TimeVal date) { return played(snapped(date + by) - date); };
  const auto end = s.contentStart + s.length * speed;

  EditBuilder edit{m_clip.context()};
  switch(m_dragged->part)
  {
    case Part::Start:
    case Part::End: {
      const bool atStart = m_dragged->part == Part::Start;
      auto delta = moved(atStart ? s.contentStart : end);
      if(atStart ? delta >= s.length : s.length + delta <= TimeVal::zero())
        delta = played(by);
      const auto p = atStart ? trimmedStart(from, from.start + delta, m_clip)
                             : trimmedEnd(from, from.end() + delta);
      place(edit, p);
      if(auto clip = qobject_cast<const TrackClip*>(m_clip.parent());
         clip && p.settings.length > s.length)
        placeAbove(edit, *safe_cast<const Track::Model*>(clip->parent()), {clip->id()});
      m_edit.update<Command::TrimClips>(edit);
      break;
    }
    case Part::Content: {
      auto p = from;
      // The content does not move here: the flags follow the mouse
      auto delta = TimeVal::zero() - played(by);
      if(!(QApplication::keyboardModifiers() & Qt::ControlModifier))
        delta = withinContent(m_clip, s, delta);
      p.settings = slipped(s, delta, m_clip);
      place(edit, p);
      m_edit.update<Command::SlipClips>(edit);
      break;
    }
    case Part::Fade: {
      const double down = pos.y() - m_dragged->origin.y();
      const auto& line = m_dragged->line;
      FadeDrag drag{.point = m_dragged->fade};
      switch(drag.point)
      {
        case FadePoint::In:
        case FadePoint::Out:
          drag.time = played(by);
          break;
        case FadePoint::InBend:
        case FadePoint::OutBend:
          drag.bend = line.bend(drag.point, down);
          break;
        case FadePoint::Volume:
          drag.gain = -down / line.area().height();
          break;
        case FadePoint::None:
          return;
      }
      auto p = from;
      p.settings = dragged(s, drag);
      place(edit, p);
      if(drag.point == FadePoint::Volume)
        m_edit.update<Command::SetClipsGain>(edit);
      else
        m_edit.update<Command::FadeClips>(edit);
      break;
    }
    case Part::LoopStart:
    case Part::LoopEnd:
    case Part::Loop: {
      auto p = from;
      auto l = m_clip.loop(s);
      const auto whole = m_clip.contentDuration();
      const bool atEnd = m_dragged->part == Part::LoopEnd;
      const auto date = atEnd ? l.end : l.start;
      const auto delta = snapped(date + by) - date;
      if(m_dragged->part == Part::Loop)
      {
        const auto length = l.length();
        l.start = std::clamp(l.start + delta, TimeVal::zero(), whole - length);
        l.end = l.start + length;
      }
      else
      {
        // It would be automatic again if it were empty
        const auto least = std::min(TimeVal::fromPixels(1., m_ratio), l.length());
        if(atEnd)
          l.end = std::clamp(l.end + delta, l.start + least, whole);
        else
          l.start = std::clamp(l.start + delta, TimeVal::zero(), l.end - least);
      }
      m_clip.setLoop(p.settings, l);
      place(edit, p);
      m_edit.update<Command::SetClipsLoop>(edit);
      break;
    }
    case Part::None:
      break;
  }
}

void ClipRow::reset(FadePoint point)
{
  auto p = placement();
  p.settings = withFirstValue(p.settings, point);
  EditBuilder edit{m_clip.context()};
  place(edit, p);
  if(point == FadePoint::Volume)
    m_edit.update<Command::SetClipsGain>(edit);
  else
    m_edit.update<Command::FadeClips>(edit);
  m_edit.commit();
}

FadePoint ClipRow::removable() const
{
  const auto point = removedWith(m_over->picked());
  const auto& s = m_clip.settings();
  return withFirstValue(s, point) == s ? FadePoint::None : point;
}

QString ClipRow::help(Part part) const
{
  switch(part)
  {
    case Part::Start:
      return tr("Start of the clip\nDrag to move it.");
    case Part::End:
      return tr("End of the clip\nDrag to move it.");
    case Part::LoopStart:
      return tr("Start of the loop\nDrag to move it. L turns the loop on or off.");
    case Part::LoopEnd:
      return tr("End of the loop\nDrag to move it. L turns the loop on or off.");
    case Part::Loop:
      return tr("Loop\nDrag to move it. L turns it on or off.");
    case Part::Content:
      return tr("Drag to play another part of the content.");
    case Part::Fade:
    case Part::None:
      break;
  }
  return {};
}

void ClipRow::hover(QPointF pos)
{
  const auto part = m_dragged ? m_dragged->part : hit(pos);
  const auto& skin = score::Skin::instance();
  switch(part)
  {
    case Part::Start:
    case Part::End:
    case Part::LoopStart:
    case Part::LoopEnd:
      setCursor(skin.CursorScaleH);
      break;
    case Part::Content:
    case Part::Loop:
      setCursor(skin.CursorMove);
      break;
    case Part::Fade:
    case Part::None:
      unsetCursor();
      break;
  }
  setToolTip(help(part));
  light(part);
}

void ClipRow::light(Part part)
{
  if(std::exchange(m_lit, part) == part)
    return;
  update();
  m_over->changed();
}

void ClipRow::press(Part part, QPointF pos, FadePoint fade)
{
  if(part != Part::None)
    m_dragged = Dragged{
        .from = placement(), .origin = pos, .line = m_over->line(), .part = part,
        .fade = fade};
}

void ClipRow::move(QGraphicsSceneMouseEvent* event)
{
  if(!m_dragged)
    return;
  if(!m_dragged->moved)
  {
    const auto distance = event->screenPos() - event->buttonDownScreenPos(Qt::LeftButton);
    if(distance.manhattanLength() < QApplication::startDragDistance())
      return;
    m_dragged->moved = true;
  }
  drag(event->pos());
}

void ClipRow::release()
{
  if(const auto dragged = std::exchange(m_dragged, std::nullopt); dragged && dragged->moved)
    m_edit.commit();
}

void ClipRow::cancel()
{
  if(std::exchange(m_dragged, std::nullopt))
    m_edit.revert();
}

void ClipRow::ungrabbed()
{
  if(scene() && isVisible())
    cancel();
  else
    release();
}

void ClipRow::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  hover(event->pos());
}

void ClipRow::hoverLeaveEvent(QGraphicsSceneHoverEvent*)
{
  light(Part::None);
}

void ClipRow::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  press(hit(event->pos()), event->pos());
  hover(event->pos());
}

void ClipRow::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  move(event);
}

void ClipRow::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  release();
  hover(event->pos());
}

void ClipRow::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  mousePressEvent(event);
}

ClipOverSlots::ClipOverSlots(ClipRow& row, QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_row{row}
{
  setZValue(Scenario::ZPos::Header - 0.4);
  setFlag(ItemUsesExtendedStyleOption);
  setAcceptHoverEvents(true);
  setAcceptedMouseButtons(Qt::LeftButton);
}

void ClipOverSlots::setSlots(std::vector<Scenario::IntervalRow::SlotArea> areas)
{
  m_areas = std::move(areas);
  changed();
  // Opened under a mouse that did not move yet
  if(!m_mouse && scene())
    for(const auto view : scene()->views())
      if(const auto at = QCursor::pos(); QApplication::widgetAt(at) == view->viewport())
        m_mouse = view->mapToScene(view->viewport()->mapFromGlobal(at));
  updateLine();
}

void ClipOverSlots::changed()
{
  prepareGeometryChange();
  const auto w = m_row.window();
  QRectF all;
  for(const auto& area : m_areas)
    all |= area.rect;
  if(!all.isEmpty())
    all |= QRectF{w.left(), all.top(), w.width(), all.height()};
  m_rect = all;
  update();
}

FadeLine ClipOverSlots::line() const
{
  const auto w = m_row.window();
  const auto& clip = m_row.m_clip;
  const double speed = clip.content().duration.speed();
  auto s = clip.settings();
  // In a launcher it fades out once it is stopped, whenever that is
  if(!qobject_cast<const TrackClip*>(clip.parent()))
    s.setFadeOut(TimeVal::zero());
  return FadeLine{
      s, QRectF{w.left(), m_rect.top(), w.width(), m_rect.height()}.adjusted(
             0., std::min(line_margin, m_rect.height() / 2.), 0., 0.),
      speed > 0. ? m_row.m_ratio / speed : m_row.m_ratio};
}

bool ClipOverSlots::contentAt(QPointF scenePos) const
{
  const auto pos = mapFromScene(scenePos);
  const auto area
      = ossia::find_if(m_areas, [&](const auto& a) { return a.rect.contains(pos); });
  if(area == m_areas.end())
    return false;
  if(area->layer && area->layer->takesMouse(scenePos))
    return true;
  m_looking = true;
  const auto items = scene()->items(scenePos);
  m_looking = false;
  return ossia::any_of(items, [](const QGraphicsItem* item) {
    return item->type() == Dataflow::CableItem::Type;
  });
}

void ClipOverSlots::setMouse(std::optional<QPointF> pos)
{
  m_mouse = pos;
  updateLine();
}

void ClipOverSlots::updateLine()
{
  const bool shown = [&] {
    if(m_areas.empty() || !m_row.m_clip.canFade())
      return false;
    if(m_row.m_dragged)
      return m_row.m_dragged->part == ClipRow::Part::Fade;
    if(m_mouse && contentAt(*m_mouse))
      return false;
    const bool pointed = m_mouse && m_rect.contains(mapFromScene(*m_mouse));
    const auto own = selectionOf(m_row.m_clip);
    const bool selected
        = m_row.m_clip.content().selection.get() || (own && own->get());
    return pointed || m_picked != FadePoint::None || (selected && !line().flat());
  }();
  if(std::exchange(m_shown, shown) != shown)
    update();
}

FadePoint ClipOverSlots::pick(QPointF pos, bool bends) const
{
  if(!m_row.m_clip.canFade() || m_areas.empty() || !m_rect.contains(pos))
    return FadePoint::None;
  const auto l = line();
  auto res = l.hit(pos, fadePoints(l.area().size()));
  if(res == FadePoint::Out && !qobject_cast<const TrackClip*>(m_row.m_clip.parent()))
    res = FadePoint::None;
  if(bends && res != FadePoint::Volume)
    res = res == FadePoint::In && l.point(FadePoint::In)->x() > l.area().left() + 8.
              ? FadePoint::InBend
          : res == FadePoint::Out && l.point(FadePoint::Out)->x() < l.area().right() - 8.
              ? FadePoint::OutBend
              : l.slope(pos);
  else if(res == FadePoint::None)
    res = l.slope(pos);
  return res != FadePoint::None && contentAt(mapToScene(pos)) ? FadePoint::None : res;
}

std::optional<double> ClipOverSlots::turnsFrom() const
{
  const auto& clip = m_row.m_clip;
  if(clip.settings().end != EndMode::Loop)
    return std::nullopt;
  // What follows the loop in the content can be edited
  const double from = clip.contentDuration().toPixelsRaw(m_row.m_ratio);
  if(from >= m_row.window().right() || clip.loop().length().toPixelsRaw(m_row.m_ratio) < 1.)
    return std::nullopt;
  return from;
}

bool ClipOverSlots::contains(const QPointF& pos) const
{
  return !m_looking && pick(pos, QApplication::keyboardModifiers() & Qt::ShiftModifier)
         != FadePoint::None;
}

bool ClipOverSlots::collidesWithPath(
    const QPainterPath& path, Qt::ItemSelectionMode) const
{
  // The mouse, for the scene, is a square of one pixel
  const auto r = path.controlPointRect();
  return r.width() <= 2. && r.height() <= 2. && contains(r.center());
}

void ClipOverSlots::setPicked(FadePoint point)
{
  if(std::exchange(m_picked, point) == point)
    return;
  updateLine();
  update();
}

void ClipOverSlots::light(FadePoint point)
{
  if(std::exchange(m_lit, point) != point)
    update();
}

void ClipOverSlots::paintTurns(QPainter& p, const QRectF& seen) const
{
  const auto from = turnsFrom();
  if(!from)
    return;
  const auto& clip = m_row.m_clip;
  const auto w = m_row.window();
  const auto loop = clip.loop();
  const double begin = loop.end.toPixelsRaw(m_row.m_ratio);
  const double length = loop.length().toPixelsRaw(m_row.m_ratio);
  const auto& skin = score::Skin::instance();
  const auto& painters
      = clip.context().app.interfaces<Process::ThumbnailPainterList>();
  for(const auto& area : m_areas)
  {
    const auto after
        = QRectF{QPointF{*from, area.rect.top()}, QPointF{w.right(), area.rect.bottom()}}
          & seen;
    if(!area.layer || after.isEmpty())
      continue;
    p.save();
    p.setClipRect(after, Qt::IntersectClip);
    const auto& proc = area.layer->model();
    const auto painter = painters.find(proc);
    const auto first = std::max(0., std::floor((after.left() - begin) / length));
    for(double x = begin + first * length; x < after.right(); x += length)
    {
      p.setOpacity(0.22);
      // Closer than that, they would all look the same.
      if(painter && length >= 4.)
        painter->paint(
            p, proc, QRectF{x, area.rect.top(), length, area.rect.height()}, loop.start,
            loop.end, skin.Light.main.brush);
      p.setOpacity(0.35);
      if(length >= 6. && x >= *from)
        p.fillRect(
            QRectF{std::round(x), area.rect.top(), 1., area.rect.height()},
            skin.Light.main.brush);
    }
    p.restore();
  }
}

void ClipOverSlots::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget*)
{
  auto& p = *painter;
  const auto seen = option->exposedRect & m_rect;
  if(seen.isEmpty())
    return;
  paintTurns(p, seen);

  using enum ClipRow::Part;
  const auto w = m_row.window();
  const auto lit = m_row.m_lit;
  const auto accent = score::Skin::instance().Tender2.color();
  const auto guide = [&](const QRectF& r, double x) {
    p.fillRect(QRectF{std::round(x), r.top(), 1., r.height()}, accent);
  };
  const auto fades = line();
  const double from = std::max(w.left(), seen.left() - 2.);
  const double to = std::min(w.right(), seen.right() + 2.);
  for(const auto& area : m_areas)
  {
    if(lit == Start)
      guide(area.rect, w.left());
    if(lit == End)
      guide(area.rect, w.right() - 1.);
    if(lit == LoopStart || lit == Loop)
      guide(area.rect, m_row.m_clip.loop().start.toPixelsRaw(m_row.m_ratio));
    if(lit == LoopEnd || lit == Loop)
      guide(area.rect, m_row.m_clip.loop().end.toPixelsRaw(m_row.m_ratio) - 1.);
    if(!m_shown || to <= from)
      continue;
    p.save();
    p.setClipRect(
        QRectF{w.left() - 8., area.rect.top(), w.width() + 16., area.rect.height()},
        Qt::IntersectClip);
    fades.paintSilence(p, from, to);
    fades.paintLine(p, from, to);
    fades.paintLit(p, m_lit, from, to);
    if(m_picked != m_lit)
      fades.paintLit(p, m_picked, from, to);
    for(const auto point : {FadePoint::In, FadePoint::Out, FadePoint::Volume})
      if(point != FadePoint::Out || qobject_cast<const TrackClip*>(m_row.m_clip.parent()))
        if(const auto at = fades.point(point, fadePoints(fades.area().size())))
          FadeLine::paintPoint(p, *at, m_lit == point || m_picked == point);
    p.restore();
  }
}

bool ClipOverSlots::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::UngrabMouse)
    m_row.ungrabbed();
  return QGraphicsItem::sceneEvent(event);
}

void ClipOverSlots::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  const auto point = pick(event->pos(), event->modifiers() & Qt::ShiftModifier);
  if(point == FadePoint::None)
  {
    event->ignore();
    return;
  }
  event->accept();
  light(point);
  setPicked(point);
  // As in the track. The views deselect it first
  QMetaObject::invokeMethod(&m_row, [this, point] {
    m_row.selectClip();
    setPicked(point);
  }, Qt::QueuedConnection);
  m_row.press(ClipRow::Part::Fade, event->pos(), point);
  updateLine();
}

void ClipOverSlots::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  m_row.move(event);
}

void ClipOverSlots::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  m_row.release();
  light(pick(event->pos(), event->modifiers() & Qt::ShiftModifier));
  updateLine();
}

void ClipOverSlots::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  // As the points of a track
  if(const auto point = pick(event->pos(), event->modifiers() & Qt::ShiftModifier);
     point != FadePoint::None)
    m_row.reset(point);
}

void ClipOverSlots::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  const auto point = pick(event->pos(), event->modifiers() & Qt::ShiftModifier);
  const auto& skin = score::Skin::instance();
  if(point == FadePoint::None)
    unsetCursor();
  else if(point == FadePoint::InBend || point == FadePoint::OutBend)
    setCursor(skin.CursorScaleV);
  else
    setCursor(skin.cursor(Qt::CrossCursor));
  setToolTip(helpOf(point));
  light(point);
}

void ClipOverSlots::hoverLeaveEvent(QGraphicsSceneHoverEvent*)
{
  light(FadePoint::None);
}

Scenario::IntervalRow*
ClipRowFactory::make(const Scenario::IntervalModel& interval, QGraphicsItem* parent) const
{
  const auto clip = qobject_cast<const ClipModel*>(interval.parent());
  return clip ? new ClipRow{*clip, parent} : nullptr;
}
}
