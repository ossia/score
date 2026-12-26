#include "CollapsibleSection.hpp"

#include <QLayout>
#include <QPainter>
#include <QVBoxLayout>

#include <wobjectimpl.h>

W_OBJECT_IMPL(score::FlatHeaderButton)
W_OBJECT_IMPL(score::CollapsibleSection)
namespace score
{
void FlatHeaderButton::paintEvent(QPaintEvent*)
{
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
