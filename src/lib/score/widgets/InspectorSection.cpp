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
  score::onSkinChange(this, [this] { setMargins(); });
}

Form::~Form() = default;

void Form::setDivider(bool b)
{
  m_divider = b;
  setPadding(b ? 7 : 0);
  update();
}

void Form::setPadding(int px)
{
  m_padding = px;
  setMargins();
}

void Form::setMargins()
{
  const int m = sideMargin(), v = m_padding ? score::scaledPixels(m_padding) : 0;
  m_rows->setContentsMargins(m, v, m, v);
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
  for(const auto* child : children())
    if(const auto* w = qobject_cast<const QWidget*>(child))
      if(w->isVisible() && w->property(details_property).toBool())
        p.fillRect(QRect{0, w->y(), width(), w->height()}, band);
}

Section::Section(const QString& title, QWidget* parent)
    : score::CollapsibleSection{title, parent}
    , m_form{new Form}
{
  header()->setLook(score::FlatHeaderButton::Look::Chevron);
  auto* lay = new VBoxLayout;
  setContentLayout(lay);
  score::onSkinChange(this, [this, lay] {
    header()->setFixedHeight(score::scaledPixels(26));
    lay->setContentsMargins(0, score::scaledPixels(3), 0, score::scaledPixels(7));
  });
  lay->addWidget(m_form);
}

Section::~Section() = default;

void Section::addWidget(QWidget* widget)
{
  auto* row = new QWidget{content()};
  auto* lay = new VBoxLayout{row};
  score::onSkinChange(row, [lay] {
    const int m = sideMargin();
    lay->setContentsMargins(m, 0, m, 0);
  });
  lay->addWidget(widget);
  static_cast<QVBoxLayout*>(content()->layout())->addWidget(row);
}
}
