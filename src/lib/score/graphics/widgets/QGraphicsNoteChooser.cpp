#include <score/graphics/InfiniteScroller.hpp>
#include <score/graphics/TextInBox.hpp>
#include <score/graphics/widgets/QGraphicsNoteChooser.hpp>
#include <score/model/Skin.hpp>

#include <ossia/detail/math.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QPainter>

#include <wobjectimpl.h>
namespace score
{
namespace
{
constexpr double pixelsPerNote = 10.;

double dragValue(QGraphicsSceneMouseEvent* event, int min, int max) noexcept
{
  InfiniteScroller::move_free(event);

  double v
      = InfiniteScroller::origValue - InfiniteScroller::currentDelta / pixelsPerNote;
  if(v <= min)
  {
    InfiniteScroller::currentDelta = (InfiniteScroller::origValue - min) * pixelsPerNote;
    v = min;
  }
  else if(v >= max)
  {
    InfiniteScroller::currentDelta = (InfiniteScroller::origValue - max) * pixelsPerNote;
    v = max;
  }
  return v;
}
}

QRectF QGraphicsNoteChooser::boundingRect() const
{
  return {0, 0, m_width, m_height};
}

QGraphicsNoteChooser::QGraphicsNoteChooser(QGraphicsItem* parent)
    : QGraphicsItem{parent}
{
  auto& skin = score::Skin::instance();
  setCursor(skin.CursorScaleV);
  // Right-click is for the owner's context menu: a drag started by it would
  // hide the cursor under the menu.
  this->setAcceptedMouseButtons(Qt::LeftButton);
}

void QGraphicsNoteChooser::setValue(int v)
{
  switch(v)
  {
    case 255:
      m_value = -1;
      break;
    case 254:
      m_value = -2;
      break;
    default:
      m_value = ossia::clamp(v, m_min, m_max);
      break;
  }

  update();
}

int QGraphicsNoteChooser::value() const
{
  return m_value;
}

void QGraphicsNoteChooser::setSize(QSizeF sz)
{
  if(sz.width() != m_width || sz.height() != m_height)
  {
    prepareGeometryChange();
    m_width = sz.width();
    m_height = sz.height();
    update();
  }
}

void QGraphicsNoteChooser::setFormatter(std::function<QString(int)> f)
{
  m_format = std::move(f);
  update();
}

void QGraphicsNoteChooser::setFont(const QFont& f)
{
  m_font = f;
  update();
}

void QGraphicsNoteChooser::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  const auto srect = boundingRect();
  if(srect.contains(event->pos()))
  {
    m_grab = true;
    m_curValue = m_value;
    InfiniteScroller::start(*this, m_value);
  }

  event->accept();
}

void QGraphicsNoteChooser::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  if(m_grab)
  {
    m_curValue = dragValue(event, m_min, m_max);

    if(int res = std::round(m_curValue); res != m_value)
    {
      m_value = res;
      sliderMoved();
      update();
    }
  }
  event->accept();
}

void QGraphicsNoteChooser::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  if(m_grab)
  {
    m_curValue = dragValue(event, m_min, m_max);
    if(int res = std::round(m_curValue); res != m_value)
    {
      m_value = res;
      update();
    }

    InfiniteScroller::stop(*this, event);

    m_grab = false;
    sliderReleased();

    setCursor(score::Skin::instance().CursorScaleV);
  }
  event->accept();
}

//! QEvent::UngrabMouse: the scene took the implicit grab away and there will be
//! no release to end the drag on. See DefaultGraphicsSliderImpl for what goes
//! wrong if the edit is left open.
bool QGraphicsNoteChooser::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::UngrabMouse)
  {
    if(m_grab)
    {
      m_grab = false;
      InfiniteScroller::abort(*this);
      sliderReleased();

      setCursor(score::Skin::instance().CursorScaleV);
    }
  }
  return QGraphicsItem::sceneEvent(event);
}

QString noteName(int n)
{
  static constexpr QStringView lit[12]{u"C",  u"C#", u"D",  u"D#", u"E",  u"F",
                                       u"F#", u"G",  u"G#", u"A",  u"A#", u"B"};
  return QString{"%1%2"}.arg(lit[n % 12]).arg(n / 12 - 1);
}

static QString noteText(int n)
{
  switch(n)
  {
    case -1:
      return "AC";
    case -2:
      return "SL";
    default:
      return noteName(n);
  }
}

void QGraphicsNoteChooser::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  auto& style = score::Skin::instance();
  //const QPen& text = style.Gray.main.pen1;
  const QFont& textFont = m_font ? *m_font : style.MonoFontSmall;
  const QPen& currentText = style.Base4.lighter180.pen1;
  // const QBrush& bg = style.SliderBrush;
  // const QPen& noPen = style.NoPen;

  painter->setFont(textFont);
  //painter->setPen(noPen);
  //painter->setBrush(bg);

  //painter->drawRect(boundingRect());
  painter->setPen(currentText);
  if(m_format)
  {
    const QRectF r = boundingRect();
    // With dots only where enough is left to read
    static constexpr double min_elided = 40.;
    QString text = m_format(m_value);
    if(r.width() >= min_elided)
      text = painter->fontMetrics().elidedText(text, Qt::ElideRight, r.width());
    drawTextIn(*painter, r, Qt::AlignLeft, text);
  }
  else
  {
    painter->drawText(
        boundingRect(), QString{"%1\n%2"}.arg(noteText(m_value)).arg(m_value),
        QTextOption(Qt::AlignLeft));
  }
}
}

W_OBJECT_IMPL(score::QGraphicsNoteChooser)
