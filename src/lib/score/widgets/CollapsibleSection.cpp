#include "CollapsibleSection.hpp"

#include <score/model/Skin.hpp>
#include <score/widgets/FormColumns.hpp>

#include <QLayout>
#include <QPainter>
#include <QVBoxLayout>

#include <wobjectimpl.h>

W_OBJECT_IMPL(score::FlatHeaderButton)
W_OBJECT_IMPL(score::CollapsibleSection)
namespace score
{
void FlatHeaderButton::setLook(Look look)
{
  m_look = look;
  update();
}

void FlatHeaderButton::paintChevron()
{
  QPainter p{this};
  p.setRenderHint(QPainter::Antialiasing);
  p.fillRect(QRect{0, 0, width(), 1}, Inspector::raised(*this, 0.12));

  const int margin = Inspector::sideMargin();
  if(hasFocus())
  {
    p.setPen(palette().color(QPalette::Highlight));
    p.drawRect(rect().adjusted(0, 1, -1, -1));
  }

  auto f = font();
  f.setBold(true);
  p.setFont(f);
  p.setPen(palette().color(QPalette::ButtonText));
  p.drawText(
      rect().adjusted(margin, 1, -2 * margin, 0), Qt::AlignLeft | Qt::AlignVCenter,
      text());

  const double half = score::scaledPixels(8) / 2.;
  const QPointF c{width() - margin - half, (height() + 1) / 2.};
  p.setPen(QPen{Inspector::raised(*this, underMouse() ? 1. : 0.6), 1.3});
  if(isChecked())
    p.drawPolyline(
        QPolygonF{{c + QPointF{-half, -half / 2.}, c + QPointF{0., half / 2.},
                   c + QPointF{half, -half / 2.}}});
  else
    p.drawPolyline(
        QPolygonF{{c + QPointF{-half / 2., -half}, c + QPointF{half / 2., 0.},
                   c + QPointF{-half / 2., half}}});
}

void FlatHeaderButton::paintEvent(QPaintEvent*)
{
  if(m_look == Look::Chevron)
    return paintChevron();

  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);

  const auto& pal = palette();

  if(underMouse())
    p.fillRect(rect(), pal.color(QPalette::Midlight));
  else if(hasFocus())
    p.fillRect(rect(), pal.color(QPalette::Midlight).darker(110));

  if(hasFocus())
  {
    p.setPen(pal.color(QPalette::Highlight));
    p.drawRect(rect().adjusted(0, 0, -1, -1));
  }

  const int arrowSize = 6;
  const int arrowY = (height() - arrowSize) / 2;

  p.setPen(Qt::NoPen);
  p.setBrush(pal.color(QPalette::WindowText));

  QPolygonF arrow;
  if(isChecked())
  {
    arrow << QPointF(arrowX, arrowY) << QPointF(arrowX + arrowSize, arrowY)
          << QPointF(arrowX + arrowSize / 2.0, arrowY + arrowSize);
  }
  else
  {
    arrow << QPointF(arrowX, arrowY)
          << QPointF(arrowX + arrowSize, arrowY + arrowSize / 2.0)
          << QPointF(arrowX, arrowY + arrowSize);
  }
  p.drawPolygon(arrow);

  p.setPen(pal.color(QPalette::WindowText));
  const int textLeft = arrowX + arrowSize + 8;
  QRect textRect(textLeft, 0, width() - textLeft, height());
  p.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, text());
}

CollapsibleSection::CollapsibleSection(const QString& title, QWidget* parent)
    : QWidget(parent)
{
  m_header = new FlatHeaderButton(this);
  m_header->setText(title);
  m_header->setCheckable(true);
  m_header->setChecked(true);
  m_header->setFocusPolicy(Qt::TabFocus);
  m_header->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_header->setFixedHeight(24);

  m_contentWidget = new QWidget(this);

  auto* mainLayout = new QVBoxLayout(this);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(0);
  mainLayout->addWidget(m_header);
  mainLayout->addWidget(m_contentWidget);

  connect(m_header, &QToolButton::toggled, this, [this](bool checked) {
    m_contentWidget->setVisible(checked);
    m_header->update();
    expandedChanged(checked);
  });
}

CollapsibleSection::~CollapsibleSection() = default;

void CollapsibleSection::addHeaderWidget(QWidget* widget)
{
  auto* lay = static_cast<QHBoxLayout*>(m_header->layout());
  if(!lay)
  {
    lay = new QHBoxLayout{m_header};
    lay->setContentsMargins(0, 1, 2 * Inspector::sideMargin() + score::scaledPixels(4), 0);
    lay->setSpacing(score::scaledPixels(4));
    lay->addStretch(1);
  }
  lay->addWidget(widget, 0, Qt::AlignVCenter);
}

void CollapsibleSection::setContentLayout(QLayout* layout, Margins margins)
{
  if(m_contentWidget->layout())
  {
    qWarning(
        "CollapsibleSection::setContentLayout: content layout already set, ignoring.");
    return;
  }
  switch(margins)
  {
    case Margins::Panel:
      layout->setContentsMargins(10, 8, 10, 8);
      break;
    case Margins::Column:
      layout->setContentsMargins(FlatHeaderButton::arrowX, 2, 0, 6);
      break;
  }
  m_contentWidget->setLayout(layout);
}

void CollapsibleSection::setExpanded(bool expanded)
{
  m_header->setChecked(expanded);
}

bool CollapsibleSection::isExpanded() const
{
  return m_header->isChecked();
}
}
