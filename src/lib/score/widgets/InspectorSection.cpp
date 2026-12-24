#include "InspectorSection.hpp"

#include <score/model/Skin.hpp>

#include <QEvent>
#include <QPainter>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Inspector::Form)
W_OBJECT_IMPL(Inspector::Section)
namespace Inspector
{
Form::Form(QWidget* parent)
    : QWidget{parent}
    , m_rows{new Layout{this}}
{
  const int m = sideMargin();
  m_rows->setContentsMargins(m, 0, m, 0);
}

Form::~Form() = default;

void Form::setDivider(bool b)
{
  m_divider = b;
  const int m = sideMargin(), v = b ? score::scaledPixels(7) : 0;
  m_rows->setContentsMargins(m, v, m, v);
  update();
}

bool Form::event(QEvent* event)
{
  // Details shown, hidden or moved: their band goes with them
  if(event->type() == QEvent::LayoutRequest)
    update();
  return QWidget::event(event);
}

void Form::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  if(m_divider)
    p.fillRect(QRect{0, 0, width(), 1}, raised(*this, 0.12));
  const QColor band = raised(*this, 0.035);
  for(const auto* w : findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
    if(w->isVisible() && w->property(details_property).toBool())
      p.fillRect(QRect{0, w->y(), width(), w->height()}, band);
}

Section::Section(const QString& title, QWidget* parent)
    : score::CollapsibleSection{title, parent}
    , m_form{new Form}
{
  header()->setLook(score::FlatHeaderButton::Look::Chevron);
  header()->setFixedHeight(score::scaledPixels(26));
  auto* lay = new VBoxLayout;
  setContentLayout(lay);
  lay->setContentsMargins(0, score::scaledPixels(3), 0, score::scaledPixels(7));
  lay->addWidget(m_form);
}

Section::~Section() = default;

void Section::addWidget(QWidget* widget)
{
  auto* row = new QWidget{content()};
  auto* lay = new VBoxLayout{row};
  const int m = sideMargin();
  lay->setContentsMargins(m, 0, m, 0);
  lay->addWidget(widget);
  static_cast<QVBoxLayout*>(content()->layout())->addWidget(row);
}
}
