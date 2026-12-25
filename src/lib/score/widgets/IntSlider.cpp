// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "IntSlider.hpp"

#include "DoubleSpinBox.hpp"

#include <score/model/Skin.hpp>
#include <score/widgets/DoubleSlider.hpp>
#include <score/tools/Clamp.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QTimer>

#include <memory>
#include <utility>

#include <wobjectimpl.h>

W_OBJECT_IMPL(score::IntSlider)
namespace score
{
IntSlider::~IntSlider() = default;

IntSlider::IntSlider(Qt::Orientation ort, QWidget* widg)
    : QWidget{widg}
    , m_orientation(ort)
{
  setFocusPolicy(Qt::FocusPolicy(style()->styleHint(QStyle::SH_Button_FocusPolicy)));
  QSizePolicy sp(QSizePolicy::Expanding, QSizePolicy::Fixed, QSizePolicy::Slider);
  if(ort == Qt::Vertical)
    sp.transpose();
  setSizePolicy(sp);
  setAttribute(Qt::WA_WState_OwnSizePolicy, false);

  updateSkinMetrics();
  connect(
      &score::Skin::instance(), &score::Skin::changed, this,
      &IntSlider::updateSkinMetrics);
}

int IntSlider::skinExtent() const noexcept
{
  // One line, its border both sides, and the air that puts the default
  // skin's 14 px line on the 20 px these are drawn at.
  return QFontMetrics{score::Skin::instance().SliderFont}.height()
         + 2 * qRound(m_borderWidth) + 4;
}

void IntSlider::updateSkinMetrics()
{
  auto& skin = score::Skin::instance();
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

IntSlider::IntSlider(QWidget* widg)
    : IntSlider{Qt::Horizontal, widg}
{
}

void IntSlider::setValue(int val)
{
  if(m_value == val)
    return;

  m_value = clamp(val, m_min, m_max);
  repaint();
  valueChanged(m_value);
}

void IntSlider::updateValue(QPointF mousePos)
{
  if(m_orientation == Qt::Horizontal)
  {
    double clamped = clamp(mousePos.x(), m_borderWidth, width() - m_borderWidth);
    double ratio = (clamped - m_borderWidth) / (width() - 2 * m_borderWidth);
    m_value = m_min + (m_max - m_min) * ratio;
  }
  else
  {
    double clamped = clamp(mousePos.y(), m_borderWidth, height() - m_borderWidth);
    double ratio = (clamped - m_borderWidth) / (height() - 2 * m_borderWidth);
    m_value = m_min + (m_max - m_min) * (1. - ratio);
  }
  repaint();
  valueChanged(m_value);
}

void IntSlider::mousePressEvent(QMouseEvent* event)
{
  if(event->button() == Qt::MouseButton::RightButton)
  {
    createPopup(event->globalPosition().toPoint());
  }
  else if(event->button() == Qt::MouseButton::LeftButton)
  {
    m_grab = true;
    const int before = m_value;
    updateValue(event->position());
    if(m_value != before)
      sliderMoved(m_value);
  }
}

void IntSlider::mouseMoveEvent(QMouseEvent* event)
{
  if(!m_grab || !(event->buttons() & Qt::LeftButton))
    return;
  updateValue(event->position());
  sliderMoved(m_value);
}

void IntSlider::mouseReleaseEvent(QMouseEvent* event)
{
  if(event->button() == Qt::LeftButton && std::exchange(m_grab, false))
    sliderReleased();
}

void IntSlider::mouseDoubleClickEvent(QMouseEvent* event)
{
  // See DoubleSlider::mouseDoubleClickEvent: reset to the declared default.
  if(m_max == m_min)
  {
    event->ignore();
    return;
  }
  event->accept();
  m_grab = false;
  const int before = std::exchange(m_value, clamp(m_init, m_min, m_max));
  if(before == m_value)
    return;
  repaint();
  valueChanged(m_value);
  sliderMoved(m_value);
  sliderReleased();
}
void IntSlider::createPopup(QPoint pos)
{
  auto w = new score::SpinboxWithEnter;
  w->setWindowFlag(Qt::Tool);
  w->setWindowFlag(Qt::FramelessWindowHint);
  w->setRange(m_min, m_max);
  w->setValue(m_value);

  // Typing a value is one gesture: every value is submitted as it changes and
  // the edit is committed once, when the spin box is done (Enter, Escape or
  // focus loss, each of which may emit editingFinished more than once, and
  // Enter valueChanged again after it).
  auto edited = std::make_shared<bool>(false);
  auto typing = QObject::connect(
      w, SignalUtils::QSpinBox_valueChanged_int(), this, [this, edited](int v) {
    *edited = true;
    this->setValue(v);
    sliderMoved(this->value());
  });
  w->show();
  placeEditor(*w, *this, pos, m_orientation);
  QTimer::singleShot(5, w, [w] { w->setFocus(); });
  QObject::connect(w, &SpinboxWithEnter::editingFinished, this, [this, edited, typing] {
    QObject::disconnect(typing);
    if(std::exchange(*edited, false))
      sliderReleased();
  });
  QObject::connect(w, &SpinboxWithEnter::editingFinished, w, &QObject::deleteLater);
}
void IntSlider::paintEvent(QPaintEvent* e)
{
  QPainter p{this};
  paint(p);
}

void IntSlider::paint(QPainter& p)
{
  const double ratio = m_max == m_min ? 0. : double(m_value - m_min) / double(m_max - m_min);
  paintSlider(p, rect(), ratio, m_orientation);
}

void IntSlider::paintWithText(const QString& s)
{
  QPainter p{this};
  const double ratio = m_max == m_min ? 0. : double(m_value - m_min) / double(m_max - m_min);
  paintSliderWithText(p, rect(), ratio, m_orientation, s);
}

}
