// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "DoubleSlider.hpp"

#include "DoubleSpinBox.hpp"

#include <score/model/Skin.hpp>
#include <score/tools/Clamp.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>

#include <array>
#include <cmath>
#include <memory>
#include <utility>
#include <QPainterPath>
#include <QStyleOptionSlider>
#include <QTimer>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::DoubleSlider)
namespace score
{
DoubleSlider::~DoubleSlider() = default;

DoubleSlider::DoubleSlider(Qt::Orientation ort, QWidget* widg)
    : QWidget{widg}
    , m_orientation(ort)
{
  setFocusPolicy(Qt::FocusPolicy(style()->styleHint(QStyle::SH_Button_FocusPolicy)));
  QSizePolicy sp(QSizePolicy::Ignored, QSizePolicy::Fixed, QSizePolicy::Slider);
  if(ort == Qt::Vertical)
    sp.transpose();
  setSizePolicy(sp);
  setAttribute(Qt::WA_WState_OwnSizePolicy, false);

  updateSkinMetrics();
  connect(
      &score::Skin::instance(), &score::Skin::changed, this,
      &DoubleSlider::updateSkinMetrics);
}

int DoubleSlider::skinExtent() const noexcept
{
  // One line, its border both sides, and the air that puts the default
  // skin's 14 px line on the 20 px these are drawn at.
  return QFontMetrics{score::Skin::instance().SliderFont}.height()
         + 2 * qRound(m_borderWidth) + 4;
}

void DoubleSlider::updateSkinMetrics()
{
  auto& skin = score::Skin::instance();
  if(!m_borderOverridden)
    m_borderWidth = skin.SliderPen.width();

  update();

  // Only take back a minimum this class imposed: a plain QWidget has no size
  // hint, so shrinking the minimum under a caller's setFixedSize would
  // collapse the control to it.
  if(m_skinMinimum.isValid() && minimumSize() != m_skinMinimum)
    return;

  const int line = skinExtent();
  const int span = score::scaledPixels(30);

  m_skinMinimum
      = m_orientation == Qt::Vertical ? QSize{line, span} : QSize{span, line};
  setMinimumSize(m_skinMinimum);
  updateGeometry();
}

DoubleSlider::DoubleSlider(QWidget* widg)
    : DoubleSlider{Qt::Horizontal, widg}
{
}

void DoubleSlider::setValue(double val)
{
  m_value = clamp(val, 0, 1);
  valueChanged(m_value);
  repaint();
}

double DoubleSlider::map(double v) const
{
  return min + v * (max - min);
}

double DoubleSlider::unmap(double v) const
{
  if(max == min)
    return 0.;
  return (v - min) / (max - min);
}

void DoubleSlider::updateValue(QPointF mousePos)
{
  if(m_orientation == Qt::Horizontal)
  {
    double clamped = clamp(mousePos.x(), m_borderWidth, width() - m_borderWidth);
    m_value = (clamped - m_borderWidth) / (width() - 2 * m_borderWidth);
  }
  else
  {
    double clamped = clamp(mousePos.y(), m_borderWidth, height() - m_borderWidth);
    m_value = 1 - (clamped - m_borderWidth) / (height() - 2 * m_borderWidth);
  }

  repaint();
  valueChanged(m_value);
}

void DoubleSlider::mousePressEvent(QMouseEvent* event)
{
  if(event->button() == Qt::MouseButton::RightButton)
  {
    createPopup(event->globalPosition().toPoint());
  }
  else if(event->button() == Qt::MouseButton::LeftButton)
  {
    m_grab = true;
    const double before = m_value;
    updateValue(event->position());
    if(m_value != before)
      sliderMoved(m_value);
  }
}

void DoubleSlider::mouseMoveEvent(QMouseEvent* event)
{
  if(!m_grab || !(event->buttons() & Qt::LeftButton))
    return;
  updateValue(event->position());
  sliderMoved(m_value);
}

void DoubleSlider::mouseReleaseEvent(QMouseEvent* event)
{
  if(event->button() == Qt::LeftButton && std::exchange(m_grab, false))
    sliderReleased();
}

void DoubleSlider::mouseDoubleClickEvent(QMouseEvent* event)
{
  // Same gesture as the graphics-view controls: back to the default the
  // process declared. The press that opened the double click already moved the
  // value under the cursor, so this has to overwrite it.
  if(max == min)
  {
    // No domain was ever set on this slider: there is no default to go to.
    event->ignore();
    return;
  }
  event->accept();
  m_grab = false;
  const double before = std::exchange(m_value, clamp(unmap(init), 0., 1.));
  if(std::abs(before - m_value) <= 1e-12)
    return;
  repaint();
  valueChanged(m_value);
  sliderMoved(m_value);
  sliderReleased();
}
void DoubleSlider::createPopup(QPoint pos)
{
  auto w = new score::DoubleSpinboxWithEnter;
  w->setWindowFlag(Qt::Tool);
  w->setWindowFlag(Qt::FramelessWindowHint);
  w->setDecimals(3);
  w->setRange(map(0), map(1));
  w->setValue(map(m_value));
  // Typing a value is one gesture: every value is submitted as it changes and
  // the edit is committed once, when the spin box is done (Enter, Escape or
  // focus loss, each of which may emit editingFinished more than once, and
  // Enter valueChanged again after it).
  auto edited = std::make_shared<bool>(false);
  auto typing = QObject::connect(
      w, SignalUtils::QDoubleSpinBox_valueChanged_double(), this, [this, edited](double v) {
    *edited = true;
    this->setValue(this->unmap(v));
    sliderMoved(this->value());
  });
  w->show();
  placeEditor(*w, *this, pos, m_orientation);
  QTimer::singleShot(5, w, [w] { w->setFocus(); });
  QObject::connect(w, &DoubleSpinboxWithEnter::editingFinished, this, [this, edited, typing] {
    QObject::disconnect(typing);
    if(std::exchange(*edited, false))
      sliderReleased();
  });
  QObject::connect(w, &DoubleSpinboxWithEnter::editingFinished, w, &QObject::deleteLater);
}
void DoubleSlider::setRange(double min, double max, double init) noexcept
{
  this->min = min;
  this->max = max;
  this->init = init;
  update();
}
void DoubleSlider::paintEvent(QPaintEvent* e)
{
  QPainter p{this};
  paint(p);
}

void paintSlider(
    QPainter& p, const QRectF& r, double ratio, Qt::Orientation orientation,
    const QRectF& text)
{
  // A field with the skin's edge, filled up to the value with its accent
  // faded in, and a mark of the accent at the value: inside the rounded ends,
  // and around the text rather than through it
  auto& skin = score::Skin::instance();
  constexpr qreal radius = 3.;
  ratio = std::clamp(ratio, 0., 1.);
  const QRectF box = r.adjusted(0.5, 0.5, -0.5, -0.5);
  QPainterPath shape;
  shape.addRoundedRect(box, radius, radius);

  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(skin.SliderBrush);
  p.drawPath(shape);

  p.setClipPath(shape);
  QRectF fill;
  // Two at most: above and below the text
  std::array<QRectF, 2> marks;
  int markCount = 0;
  const auto mark = [&](const QRectF& r) { marks[markCount++] = r; };
  if(orientation == Qt::Horizontal)
  {
    const qreal x = box.left() + 2. + ratio * (box.width() - 4.);
    fill = QRectF{box.topLeft(), QPointF{x, box.bottom()}};
    const QRectF line{x - 1., box.top(), 2., box.height()};
    if(text.isValid() && line.left() < text.right() + 2. && line.right() > text.left() - 2.)
    {
      if(text.top() - 1. > line.top())
        mark(QRectF{QPointF{line.left(), line.top()}, QPointF{line.right(), text.top() - 1.}});
      if(text.bottom() + 1. < line.bottom())
        mark(QRectF{QPointF{line.left(), text.bottom() + 1.}, line.bottomRight()});
    }
    else
      mark(line);
  }
  else
  {
    const qreal y = box.bottom() - 2. - ratio * (box.height() - 4.);
    fill = QRectF{QPointF{box.left(), y}, box.bottomRight()};
    mark(QRectF{box.left(), y - 1., box.width(), 2.});
  }
  p.setBrush(skin.SliderInteriorBrush);
  p.drawRect(fill);
  if(ratio > 0.)
  {
    p.setBrush(skin.SliderLine.color());
    for(int i = 0; i < markCount; i++)
      p.drawRect(marks[i]);
  }
  p.setClipping(false);

  p.setPen(QPen{skin.SliderPen.color(), 1.});
  p.setBrush(Qt::NoBrush);
  p.drawPath(shape);
  p.restore();
}

void paintSliderWithText(
    QPainter& p, const QRectF& r, double ratio, Qt::Orientation orientation,
    const QString& s)
{
  auto& skin = score::Skin::instance();
  // One line, never wrapped: elided if the field is too short for it
  const QFontMetricsF fm{skin.SliderFont};
  const qreal pad = score::scaledPixels(4);
  const QString shown = fm.elidedText(s, Qt::ElideRight, std::max(0., r.width() - 2. * pad));
  const qreal h = fm.ascent() + fm.descent();
  const QRectF text{
      r.left() + pad, r.top() + (r.height() - h) / 2., fm.horizontalAdvance(shown), h};
  paintSlider(p, r, ratio, orientation, text.adjusted(0, 1, 0, -1));

  p.save();
  p.setPen(skin.SliderTextPen);
  p.setFont(skin.SliderFont);
  QTextOption opt{Qt::AlignLeft | Qt::AlignVCenter};
  opt.setWrapMode(QTextOption::NoWrap);
  p.drawText(QRectF{r.left() + pad, r.top(), r.width() - pad, r.height()}, shown, opt);
  p.restore();
}

void placeEditor(QWidget& editor, const QWidget& field, QPoint pos, Qt::Orientation orientation)
{
  // On the field it edits, rather than next to the pointer: a second box
  // beside the first
  if(orientation == Qt::Horizontal)
  {
    editor.resize(std::max(field.width(), editor.sizeHint().width()), field.height());
    editor.move(field.mapToGlobal(QPoint{0, 0}));
  }
  else
  {
    editor.move(pos);
  }
}

void DoubleSlider::paint(QPainter& p)
{
  paintSlider(p, rect(), m_value, m_orientation);
}

void DoubleSlider::paintWithText(const QString& s)
{
  QPainter p{this};
  paintSliderWithText(p, rect(), m_value, m_orientation, s);
}

}
