// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MidiNoteView.hpp"

#include <score/model/Skin.hpp>

#include <Process/Focus/FocusDispatcher.hpp>

#include <Midi/MidiPresenter.hpp>
#include <Midi/MidiStyle.hpp>
#include <Midi/MidiView.hpp>

#include <score/document/DocumentContext.hpp>

#include <QCursor>
#include <QGraphicsSceneMouseEvent>
#include <QApplication>
#include <QGuiApplication>
#include <QPainter>
namespace Midi
{

NoteView::NoteView(const Note& n, Presenter& p, View* parent)
    : QGraphicsItem{parent}
    , note{n}
    , m_presenter{p}
    , m_action{None}
{
  this->setToolTip(QStringLiteral("MIDI note."));
  this->setFlag(QGraphicsItem::ItemIsSelectable, true);
  this->setFlag(QGraphicsItem::ItemIsMovable, true);
  this->setFlag(QGraphicsItem::ItemSendsGeometryChanges, true);
  this->setAcceptHoverEvents(true);
}

void NoteView::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  const MidiStyle& s = MidiStyle::instance();

  painter->setRenderHint(QPainter::Antialiasing, false);

  // Inside the note: an outline on its edge spills half its width out of
  // what is repainted when it moves, and leaves a trail behind
  const QPen& pen = this->isSelected() ? s.noteSelectedBasePen : s.noteBasePen;
  const double half = 0.5 * (pen.isCosmetic() ? pen.widthF() / std::max(1e-6, painter->transform().m11()) : pen.widthF());
  if(m_width <= 1.2)
  {
    painter->setPen(pen);
    const double x = std::min(half, m_width / 2.);
    painter->drawLine(QPointF{x, half}, QPointF{x, m_height - half});
  }
  else
  {
    painter->setPen(this->isSelected() ? pen : QPen{Qt::NoPen});
    painter->setBrush(s.paintedNoteBrush[note.velocity()]);
    const QRectF r = rect();
    if(this->isSelected())
      painter->drawRect(r.adjusted(
          half, half, -std::min(half, r.width() / 2.), -std::min(half, r.height() / 2.)));
    else
      painter->drawRect(r);
  }
  if(m_lit != Lit::None)
  {
    const auto& lit = s.noteSelectedBasePen.brush();
    const auto r = rect();
    painter->fillRect(
        QRectF{r.right() - 2., r.top(), 2., r.height()} & r, lit);
    if(m_lit == Lit::Note)
    {
      painter->fillRect(QRectF{r.left(), r.top(), r.width(), 1.}, lit);
      painter->fillRect(QRectF{r.left(), r.bottom() - 1., r.width(), 1.}, lit);
      painter->fillRect(QRectF{r.left(), r.top(), 1., r.height()}, lit);
    }
  }
}

QRectF NoteView::boundingRect() const
{
  // Its end is also taken from the right of it.
  return m_presenter.contentFirst() ? rect().adjusted(0., 0., 8., 0.) : rect();
}

QPainterPath NoteView::shape() const
{
  QPainterPath res;
  res.addRect(rect());
  return res;
}

bool NoteView::contains(const QPointF& pos) const
{
  return m_presenter.contentFirst() ? m_presenter.pick(mapToParent(pos)).note == this
                                    : QGraphicsItem::contains(pos);
}

bool NoteView::collidesWithPath(const QPainterPath& path, Qt::ItemSelectionMode mode) const
{
  // The mouse, for the scene, is a square of one pixel
  if(m_presenter.contentFirst())
    if(const auto r = path.controlPointRect(); r.width() <= 2. && r.height() <= 2.)
      return contains(r.center());
  return QGraphicsItem::collidesWithPath(path, mode);
}

bool NoteView::atEnd(QPointF pos) const
{
  if(m_presenter.contentFirst())
  {
    const auto picked = m_presenter.pick(mapToParent(pos));
    return picked.note == this && picked.end;
  }
  return pos.x() >= rect().width() - 2;
}

void NoteView::light(Lit lit)
{
  if(m_presenter.contentFirst() && std::exchange(m_lit, lit) != lit)
    update();
}

QPointF NoteView::closestPos(QPointF newPos) const noexcept
{
  auto& view = *(View*)parentItem();
  const auto [min, max] = view.range();
  const double count = view.visibleCount();
  const QRectF rect = view.boundingRect();
  const auto height = rect.height();
  const auto note_height = height / count;

  newPos.setX(qMin(rect.right(), qMax(newPos.x(), rect.left())));
  // Snap to grid : we round y to the closest multiple of 127
  auto bounded
      = (qBound(rect.top(), newPos.y() - note_height * 0.45, rect.bottom())) / height;
  int note = qBound(min, int(max - bounded * count), max);

  newPos.setY(height - (note - min + 1) * note_height);
  return newPos;
}

double NoteView::snappedX(double x) const noexcept
{
  auto& view = *(View*)parentItem();
  return std::max(0., view.snap(x));
}

double NoteView::snappedWidth(double width) const noexcept
{
  // The end of the note is what lands on the grid, on a line after its start:
  // one at or before it would leave nothing of the note
  auto& view = *(View*)parentItem();
  const double dragged = pos().x() + std::max(2., width);
  const double end = view.snap(dragged);
  return std::max(2., (end > pos().x() + 1. ? end : dragged) - pos().x());
}

QRectF NoteView::computeRect() const noexcept
{
  auto& view = *(View*)parentItem();
  const auto h = view.height();
  const auto w = view.defaultWidth();
  const auto [min, max] = view.range();
  const auto note_height = h / view.visibleCount();
  const QRectF rect{
      note.start() * w, h - std::ceil((note.pitch() - min + 1) * note_height),
      note.duration() * w, note_height};

  return rect;
}

QVariant
NoteView::itemChange(QGraphicsItem::GraphicsItemChange change, const QVariant& value)
{
  switch(change)
  {
    case QGraphicsItem::ItemSelectedChange: {
      const bool b = value.toBool();
      this->m_presenter.on_noteSelectionChanged(this, b);
      this->setZValue(10 * (int)b);
      break;
    }
    default:
      break;
  }

  return QGraphicsItem::itemChange(change, value);
}

void NoteView::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  light(atEnd(event->pos()) ? Lit::End : Lit::Note);
  if(atEnd(event->pos()))
  {
    auto& skin = score::Skin::instance();
    this->setCursor(skin.CursorScaleH);
  }
  else
  {
    this->setCursor(score::Skin::instance().cursor(Qt::ArrowCursor));
  }

  QGraphicsItem::hoverEnterEvent(event);
}

void NoteView::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  light(atEnd(event->pos()) ? Lit::End : Lit::Note);
  if(atEnd(event->pos()))
  {
    auto& skin = score::Skin::instance();
    this->setCursor(skin.CursorScaleH);
  }
  else
  {
    if(qApp->keyboardModifiers() == Qt::ShiftModifier)
    {
      auto& skin = score::Skin::instance();
      this->setCursor(skin.CursorSpin);
    }
    else
    {
      this->setCursor(score::Skin::instance().cursor(Qt::ArrowCursor));
    }
  }

  QGraphicsItem::hoverMoveEvent(event);
}

void NoteView::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  light(Lit::None);
  this->setCursor(score::Skin::instance().cursor(Qt::ArrowCursor));

  QGraphicsItem::hoverEnterEvent(event);
}

bool NoteView::canEdit() const
{
  return rect().height() > 5;
}

static QPointF noteview_origpoint;
//! The height of a row when the drag started: the drag's height is counted in
//! those, so that the range growing under the drag does not change what it
//! means.
static double noteview_rowheight = 1.;

//! How many semitones a vertical drag from the press to `event` is.
//! How far the mouse went since the press, in the coordinates of the piano
//! roll: the scene's are scaled by the zoom of a node view
static QPointF dragDelta(const QGraphicsItem& view, QGraphicsSceneMouseEvent* event)
{
  return view.mapFromScene(event->scenePos())
         - view.mapFromScene(event->buttonDownScenePos(Qt::LeftButton));
}

static int dragSemitones(const QGraphicsItem& view, QGraphicsSceneMouseEvent* event)
{
  const QPointF d = view.mapFromScene(event->scenePos())
                    - view.mapFromScene(event->buttonDownScenePos(Qt::LeftButton));
  return qRound(-d.y() / noteview_rowheight);
}
void NoteView::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  const auto mods = QGuiApplication::keyboardModifiers();
  if(!(mods & Qt::ControlModifier) && !isSelected())
    m_presenter.on_deselectOtherNotes();

  m_presenter.context().context.focusDispatcher.focus(&m_presenter);

  setSelected(true);

  m_action = None;
  m_dragging = false;
  if(canEdit())
  {
    if(atEnd(event->pos()))
    {
      m_action = Scale;
    }
    else if(mods & Qt::ShiftModifier)
    {
      m_action = ChangeVelocity;
    }
    else if(mods & Qt::AltModifier)
    {
      m_action = Duplicate;
    }
    else
    {
      m_action = Move;
      noteview_origpoint = this->pos();
      auto& view = *(View*)parentItem();
      noteview_rowheight = std::max(1e-3, view.height() / view.visibleCount());
    }
  }
  event->accept();
}

void NoteView::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  // A click is no drag: nothing moves, nothing snaps, until the pointer goes
  // as far as a drag starts
  if(!m_dragging
     && (event->screenPos() - event->buttonDownScreenPos(Qt::LeftButton)).manhattanLength()
            < QApplication::startDragDistance())
  {
    event->accept();
    return;
  }
  m_dragging = true;
  if(canEdit())
  {
    switch(m_action)
    {
      case Move:
        // The time here; the pitch from the model once the move is applied.
        this->setX(snappedX(
            closestPos(noteview_origpoint + dragDelta(*parentItem(), event)).x()));
        m_presenter.on_noteChanged(*this, dragSemitones(*parentItem(), event));
        break;
      case Scale:
        this->setWidth(snappedWidth(event->pos().x()));
        break;
      case Duplicate:
        m_presenter.on_duplicate();
        break;
      case ChangeVelocity:
        m_presenter.on_requestVelocityChange(note, -dragDelta(*parentItem(), event).y());
        break;
      case None:
        break;
    }
  }
  event->accept();
}

void NoteView::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  if(canEdit())
  {
    switch(m_action)
    {
      case Move: {
        // Dragged: what was moved is one undo step, even back where it was
        if(m_dragging)
        {
          auto delta = dragDelta(*parentItem(), event);
          this->setX(snappedX(closestPos(noteview_origpoint + delta).x()));
          const int semitones = dragSemitones(*parentItem(), event);
          m_presenter.on_noteChanged(*this, semitones);
          m_presenter.on_noteChangeFinished(*this, semitones);
        }
        break;
      }
      case Scale: {
        if(m_dragging)
        {
          this->setWidth(snappedWidth(event->pos().x()));
          m_presenter.on_noteScaled(
              note, m_width / ((View*)parentItem())->defaultWidth());
        }
        break;
      }
      case Duplicate:
        m_presenter.on_duplicate();
        break;
      case ChangeVelocity:
        m_presenter.on_requestVelocityChange(note, -dragDelta(*parentItem(), event).y());
        m_presenter.on_velocityChangeFinished();
        break;
      case None:
        break;
    }
  }
  event->accept();
  m_action = None;
}
}
