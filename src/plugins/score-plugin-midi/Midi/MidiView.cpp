// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MidiView.hpp"

#include <Midi/MidiBarGrid.hpp>
#include <Midi/MidiDrop.hpp>
#include <Midi/MidiStyle.hpp>

#include <score/graphics/GraphicsItem.hpp>

#include <QApplication>
#include <QGraphicsScene>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QPainter>

#include <algorithm>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Midi::View)
namespace Midi
{

static const MidiStyle& style() noexcept
{
  return MidiStyle::instance();
}
//! The names of the rows, drawn above the notes: a note at the very start
//! does not hide them. They stay at the left edge of the slot, wherever the
//! notes start in it, and at the left edge of what is seen of the slot when
//! its start is scrolled away: drawn by the repetition of a loop there.
class NoteNames final : public QGraphicsItem
{
public:
  explicit NoteNames(View& v)
      : QGraphicsItem{&v}
      , m_view{v}
  {
    setZValue(1000.);
    setAcceptedMouseButtons(Qt::NoButton);
    setAcceptHoverEvents(false);
  }

  //! The slot's frame that holds the view, in the view's coordinates
  QRectF frame() const noexcept
  {
    const double w = m_view.parentItem() ? m_view.parentItem()->boundingRect().width()
                                         : m_view.width();
    return QRectF{-m_view.pos().x(), 0., w, m_view.height()};
  }

  //! Its frame changed with the view's place or size: the scene is told
  void relayout()
  {
    const QRectF f = frame();
    if(f != m_rect)
    {
      prepareGeometryChange();
      m_rect = f;
    }
  }
  QRectF boundingRect() const override { return m_rect; }

  void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget* widget) override
  {
    if(m_view.m_textCache.isNull())
      return;
    constexpr double column = 22.;
    const QRectF f = frame();
    double left = f.left();
    // What is seen of the scene, in this item's coordinates
    if(auto* gv = widget ? qobject_cast<QGraphicsView*>(widget->parentWidget()) : nullptr)
    {
      const QRectF seen
          = mapFromScene(gv->mapToScene(gv->viewport()->rect()).boundingRect())
                .boundingRect();
      if(seen.left() > f.left())
      {
        // The repetition the left edge of what is seen falls in draws them
        if(seen.left() >= f.right())
          return;
        left = seen.left();
      }
      else if(m_view.loopIndex > 0)
      {
        // The start of the slot is seen: the first repetition draws them
        return;
      }
    }
    else if(m_view.loopIndex > 0)
    {
      return;
    }
    const double x = std::min(left, std::max(f.left(), f.right() - column - 8.));
    // Readable over a note: the column darkens what is under it, as the edge
    // of a keyboard
    p->setOpacity(0.7);
    p->fillRect(QRectF{x, 0., column, m_view.height()}, style().blackKeyBrush);
    p->setOpacity(1.);
    p->drawPixmap(QPointF{x, 0.}, m_view.m_textCache);
  }

private:
  View& m_view;
  QRectF m_rect;
};

View::View(QGraphicsItem* parent)
    : Process::LayerView{parent}
{
  this->setAcceptHoverEvents(true);
  this->setAcceptDrops(true);
  this->setFlag(QGraphicsItem::ItemIsFocusable, true);
  this->setFlag(QGraphicsItem::ItemClipsToShape, true);

  m_fragmentCache.reserve(20);
  m_names = new NoteNames{*this};
  // The names follow where the view is in its slot
  this->setFlag(QGraphicsItem::ItemSendsGeometryChanges, true);

  // The rows are rasterised once into m_bgCache. MidiStyle must have reloaded
  // before this runs: building it first puts its own connection ahead.
  style();
  connect(&score::Skin::instance(), &score::Skin::changed, this, [this] {
    updateBackground(height());
    update();
  });
}

View::~View() { }

void View::heightChanged(qreal h)
{
  updateBackground(h);
  static_cast<NoteNames*>(m_names)->relayout();
}

QVariant View::itemChange(GraphicsItemChange change, const QVariant& value)
{
  if(change == ItemPositionHasChanged && m_names)
    static_cast<NoteNames*>(m_names)->relayout();
  return Process::LayerView::itemChange(change, value);
}

void View::updateBackground(double h)
{
  const double dpi = qApp->devicePixelRatio();
  QPixmap bg(100 * dpi, h * dpi);
  bg.setDevicePixelRatio(dpi);
  bg.fill(Qt::transparent);
  QPainter p(&bg);

  p.setRenderHint(QPainter::Antialiasing, false);
  //    1 3   6 8 10
  //   0 2 4 5 7 9  11
  const auto rect = boundingRect();
  const auto note_height = rect.height() / (visibleCount());

  const auto for_white_notes = [&](auto fun) {
    for(int i = m_min; i <= m_max; i++)
      switch(i % 12)
      {
        case 0:
        case 2:
        case 4:
        case 5:
        case 7:
        case 9:
        case 11:
          fun(i);
          break;
      }
  };
  const auto for_black_notes = [&](auto fun) {
    for(int i = m_min; i <= m_max; i++)
      switch(i % 12)
      {
        case 1:
        case 3:
        case 6:
        case 8:
        case 10:
          fun(i);
          break;
      }
  };

  p.setPen(Qt::NoPen);

  if(canEdit())
  {
    if(auto v = getView(*this))
    {
      const qreal width = std::max(v->width(), 800) * 2;

      const auto row = [&](int i) {
        return QRectF{
            0, rect.height() + note_height * (m_min - i - 1) - 1, width, note_height};
      };
      {
        QRectF* rects = (QRectF*)alloca((sizeof(QRectF) * visibleCount()));
        int count = 0;
        for_white_notes([&](int i) { rects[count++] = row(i); });
        p.setBrush(style().whiteKeyBrush);
        p.drawRects(rects, count);

        count = 0;
        for_black_notes([&](int i) { rects[count++] = row(i); });
        p.setBrush(style().blackKeyBrush);
        p.drawRects(rects, count);
        p.setBrush(Qt::NoBrush);
      }

      {
        // The line on top of each row: B's is the octave above it.
        QLineF* lines = (QLineF*)alloca((sizeof(QLineF) * visibleCount()));
        int semitones = 0;
        int octaves = visibleCount();
        for(int i = m_min; i <= m_max; i++)
        {
          const double y = row(i).top();
          if(i % 12 == 11)
            lines[--octaves] = QLineF{0, y, width, y};
          else
            lines[semitones++] = QLineF{0, y, width, y};
        }

        p.setPen(style().semitonePen);
        p.drawLines(lines, semitones);
        p.setPen(style().octavePen);
        p.drawLines(lines + octaves, visibleCount() - octaves);
      }

      if(note_height > 10)
      {
        QPixmap text(30 * dpi, h * dpi);
        text.setDevicePixelRatio(dpi);
        text.fill(Qt::transparent);
        QPainter text_painter{&text};
        static constexpr const char* texts[]{"C",  "C#", "D",  "D#", "E",  "F",
                                             "F#", "G",  "G#", "A",  "A#", "B"};
        const auto draw_text = [&](int i) {
          text_painter.drawText(
              QRectF{
                  4., rect.height() + note_height * (m_min - i - 1) - 1, width,
                  note_height},
              i % 12 == 0 ? QStringLiteral("C%1").arg(i / 12 - 1)
                          : QString::fromLatin1(texts[i % 12]),
              QTextOption{Qt::AlignVCenter});
        };

        text_painter.setPen(style().darkerBrush.color());
        for_white_notes(draw_text);
        for_black_notes(draw_text);
        m_textCache = std::move(text);
      }
      else
      {
        if(!m_textCache.isNull())
        {
          m_textCache = QPixmap{};
        }
      }
    }
  }

  m_bgCache = bg;
}

void View::widthChanged(qreal w)
{
  static_cast<NoteNames*>(m_names)->relayout();
}

void View::setDefaultWidth(double w)
{
  m_defaultW = w;
  update();
  const auto& children = childItems();
  for(auto cld : children)
    cld->update();
}

void View::setBarGrid(BarGrid* grid)
{
  if(m_barGrid)
    disconnect(m_barGrid, nullptr, this, nullptr);
  m_barGrid = grid;
  if(grid)
    connect(grid, &BarGrid::changed, this, [this] { update(); });
  update();
}

void View::setRange(int min, int max)
{
  m_min = min;
  m_max = max;

  updateBackground(this->height());
  update();
}

bool View::canEdit() const
{
  const auto rect = boundingRect();
  const auto note_height = rect.height() / (visibleCount());
  return note_height > 5;
}

void View::paint_impl(QPainter* p) const
{
  if(auto v = getView(*this))
  {
    if(canEdit())
    {
      const double dpi = p->device()->devicePixelRatioF();
      const auto view_left = v->mapToScene(0, 0);
      const auto left = std::max(0., this->mapFromScene(view_left).x());
      double x = left;
      const double text_w = 30. * dpi;
      const double next_w = m_bgCache.deviceIndependentSize().width() - text_w;
      const double proc_w = width();
      const double h = std::round(m_bgCache.height() / 2.);

      if(p->device()->devicePixelRatioF() == 1.)
      {
        m_fragmentCache.clear();
        while(x - next_w < proc_w)
        {
          m_fragmentCache.push_back(QPainter::PixmapFragment{
              x, h, text_w, 0., next_w, (double)m_bgCache.height(), 1., 1., 0., 1.});
          x += next_w;
        }

        p->drawPixmapFragments(
            m_fragmentCache.data(), m_fragmentCache.size(), m_bgCache);
      }
      else
      {
        while(x - next_w < proc_w)
        {
          p->drawPixmap(
              QPointF{x, 0}, m_bgCache,
              QRectF{text_w, 0., next_w, (double)m_bgCache.height()});
          x += next_w / dpi;
        }
      }

      if(m_barGrid)
      {
        const double right = std::min(
            proc_w, this->mapFromScene(v->mapToScene(v->viewport()->width(), 0)).x());
        const auto& lines = m_barGrid->lines(left, right - left);
        const double bottom = height();
        const auto draw = [&](const std::vector<double>& xs, const QPen& pen) {
          if(xs.empty())
            return;
          std::vector<QLineF> segs;
          segs.reserve(xs.size());
          for(double lx : xs)
            if(lx >= 0. && lx <= proc_w)
              segs.emplace_back(lx, 0., lx, bottom);
          p->setPen(pen);
          p->drawLines(segs.data(), int(segs.size()));
        };
        p->setRenderHint(QPainter::Antialiasing, false);
        draw(lines.subdivisions, style().subdivisionPen);
        draw(lines.bars, style().barPen);
      }

      // The names are drawn by m_names, above the notes
    }
  }
  if(!m_selectArea.isEmpty())
  {
    p->setBrush(style().transparentBrush);
    p->setPen(style().selectionPen);
    p->drawPath(m_selectArea);
  }
}

void View::mousePressEvent(QGraphicsSceneMouseEvent* ev)
{
  if(canEdit())
  {
    pressed(ev->scenePos());
  }
  ev->accept();
}

void View::mouseMoveEvent(QGraphicsSceneMouseEvent* ev)
{
  if(canEdit())
  {
    QPainterPath p;
    p.addRect(QRectF{ev->buttonDownPos(Qt::LeftButton), ev->pos()});
    this->scene()->setSelectionArea(mapToScene(p));

    m_selectArea = p;
    update();
  }
  ev->accept();
}

void View::mouseReleaseEvent(QGraphicsSceneMouseEvent* ev)
{
  if(canEdit())
  {
    m_selectArea = {};
    update();
  }
  ev->accept();
}

void View::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* ev)
{
  if(canEdit())
  {
    doubleClicked(ev->pos());
  }
  ev->accept();
}

void View::keyPressEvent(QKeyEvent* ev)
{
  const int step = (ev->modifiers() & Qt::ShiftModifier) ? 12 : 1;
  switch(ev->key())
  {
    case Qt::Key_Up:
      transposeRequested(step);
      break;
    case Qt::Key_Down:
      transposeRequested(-step);
      break;
    default:
      break;
  }
  ev->accept();
}

void View::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  if(acceptsDrop(*event->mimeData()))
    event->accept();
  else
    Process::LayerView::dragEnterEvent(event);
}

void View::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  if(acceptsDrop(*event->mimeData()))
  {
    dropReceived(event->pos(), *event->mimeData());
    event->accept();
  }
  else
  {
    Process::LayerView::dropEvent(event);
  }
}

NoteData View::noteAtPos(QPointF point) const
{
  const auto rect = boundingRect();

  NoteData n;
  n.m_start = std::max(0., snap(point.x()) / m_defaultW);
  n.m_duration = 0.1;
  n.m_pitch = qBound(
      m_min,
      1
          + int(
              m_max
              - (qMin(rect.bottom(), qMax(point.y(), rect.top())) / rect.height())
                    * visibleCount()),
      m_max);

  n.m_velocity = 127.;
  return n;
}

int View::visibleCount() const
{
  return m_max - m_min + 1;
}
}
