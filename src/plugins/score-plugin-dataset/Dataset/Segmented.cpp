#include "Segmented.hpp"

#include <score/model/Skin.hpp>

#include <QButtonGroup>
#include <QMenu>
#include <QPainter>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QToolButton>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataset::Segmented)

namespace Dataset
{
ChipButton::ChipButton(const QString& text, QWidget* parent)
    : QToolButton{parent}
{
  setText(text);
  setAutoRaise(true);
  setAttribute(Qt::WA_Hover);
}

void ChipButton::setTextAlignment(Qt::Alignment a)
{
  m_align = a;
  update();
}

QColor ChipButton::restFrame()
{
  return score::Skin::instance().Gray.main.brush.color();
}

QColor ChipButton::restFill()
{
  return score::Skin::instance().Background2.lighter.brush.color();
}

QSize ChipButton::sizeHint() const
{
  const QFontMetrics fm{font()};
  const int arrow
      = (popupMode() == QToolButton::InstantPopup && menu() && text().size() > 1) ? 10 : 0;
  const int mark = m_closeMark ? closeMarkRoom : 0;
  return {fm.horizontalAdvance(text()) + 14 + arrow + mark, fm.height() + 8};
}

void ChipButton::setCloseMark(bool on)
{
  if(m_closeMark == on)
    return;
  m_closeMark = on;
  updateGeometry();
  update();
}

QRectF ChipButton::closeMarkRect() const noexcept
{
  // Centred on the text's line, as far from the right edge as the text is
  // from the left one
  const double right = width() - 7.;
  const double cy = height() / 2.;
  return {right - closeMarkSide, cy - closeMarkSide / 2., closeMarkSide, closeMarkSide};
}

QSize ChipButton::minimumSizeHint() const
{
  const QFontMetrics fm{font()};
  return {std::min(sizeHint().width(), 40), fm.height() + 8};
}

void ChipButton::paintEvent(QPaintEvent*)
{
  auto& skin = score::Skin::instance();
  const bool on = isDown() || isChecked();
  const bool hovered = underMouse() && isEnabled();
  QPainter p{this};
  p.setRenderHint(QPainter::Antialiasing, true);
  // Framed at rest too: an option not chosen still reads as one to click
  p.setPen(
      on        ? QPen{Qt::NoPen}
      : hovered ? QPen{skin.Gray.main.brush.color(), 1.}
                : QPen{restFrame(), 1.});
  p.setBrush(
      on        ? skin.Base4.main.brush.color()
      : hovered ? skin.Emphasis2.main.brush.color()
                : restFill());
  p.drawRoundedRect(QRectF{rect()}.adjusted(0.5, 0.5, -0.5, -0.5), 2., 2.);
  p.setPen(
      !isEnabled() ? skin.Gray.main.brush.color()
      : on         ? skin.Dark.main.brush.color()
                   : skin.Light.main.brush.color());
  p.setFont(font());
  // A symbol, as "⋯", says it opens a menu by itself
  const bool menuArrow
      = popupMode() == QToolButton::InstantPopup && menu() && text().size() > 1;
  QRect textRect = rect().adjusted(4, 0, menuArrow ? -12 : -4, 0);
  if(m_closeMark)
  {
    // The stroke of PhantomStyle's tab close mark: 1.5 px, round ends; light
    // at rest as score's close_off icon, the accent under the mouse as its
    // close_on one
    const QRectF m = closeMarkRect();
    QPen pen{
        !isEnabled() ? skin.Gray.main.brush.color()
        : on         ? skin.Dark.main.brush.color()
        : hovered    ? skin.Emphasis1.main.brush.color()
                     : skin.HalfLight.main.brush.color(),
        1.5};
    pen.setCapStyle(Qt::RoundCap);
    p.save();
    p.setPen(pen);
    p.drawLine(m.topLeft(), m.bottomRight());
    p.drawLine(m.bottomLeft(), m.topRight());
    p.restore();
    textRect.setRight(int(m.left()) - 6);
  }
  p.drawText(
      textRect, m_align, fontMetrics().elidedText(text(), Qt::ElideMiddle, textRect.width()));
  if(menuArrow)
  {
    const QPointF c{width() - 8., height() / 2. + 1.};
    p.setPen(Qt::NoPen);
    p.setBrush(isEnabled() ? skin.Light.main.brush.color() : skin.Gray.main.brush.color());
    p.drawPolygon(QPolygonF{
        {QPointF{c.x() - 3.5, c.y() - 2.}, QPointF{c.x() + 3.5, c.y() - 2.},
         QPointF{c.x(), c.y() + 2.}}});
  }
}

Segmented::Segmented(const QStringList& labels, QWidget* parent)
    : QWidget{parent}
    , m_group{new QButtonGroup{this}}
{
  auto* lay = new QHBoxLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(1);
  m_buttons.reserve(labels.size());
  for(int i = 0; i < labels.size(); i++)
  {
    auto* b = new ChipButton{labels[i], this};
    b->setCheckable(true);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_group->addButton(b, i);
    lay->addWidget(b);
    m_buttons.push_back(b);
  }
  if(!m_buttons.empty())
    m_buttons.front()->setChecked(true);
  connect(m_group, &QButtonGroup::idClicked, this, [this](int i) {
    if(onChanged)
      onChanged(i);
  });
}

Segmented::~Segmented() = default;

int Segmented::currentIndex() const noexcept
{
  return m_group->checkedId();
}

void Segmented::setCurrentIndex(int i)
{
  if(i < 0 || i >= count())
    return;
  const QSignalBlocker b{m_group};
  m_buttons[i]->setChecked(true);
}

void Segmented::setItemEnabled(int i, bool enabled)
{
  if(i >= 0 && i < count())
    m_buttons[i]->setEnabled(enabled);
}

bool Segmented::itemEnabled(int i) const
{
  return i >= 0 && i < count() && m_buttons[i]->isEnabled();
}
}
