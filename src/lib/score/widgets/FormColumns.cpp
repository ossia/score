#include "FormColumns.hpp"

#include <score/model/Skin.hpp>

#include <QCheckBox>
#include <QEvent>
#include <QFormLayout>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Inspector::RowLabel)
W_OBJECT_IMPL(Inspector::ChoiceButton)
W_OBJECT_IMPL(Inspector::CheckedField)
namespace Inspector
{
namespace
{
constexpr const char* compact_property = "inspectorCompact";
constexpr const char* label_property = "inspectorLabel";

bool isCompact(const QWidget& widget)
{
  for(const QWidget* w = &widget; w; w = w->parentWidget())
    if(const auto v = w->property(compact_property); v.isValid())
      return v.toBool();
  return false;
}

int slotWidth(bool compact) noexcept
{
  return score::scaledPixels(compact ? 20 : 24);
}

int labelWidth(bool compact) noexcept
{
  return score::scaledPixels(compact ? 60 : 86) + slotWidth(compact);
}

void setColumn(QWidget& label, bool compact)
{
  const int w = labelWidth(compact);
  if(label.minimumWidth() != w || label.maximumWidth() != w)
    label.setFixedWidth(w);
}

class ColumnsFilter final : public QObject
{
public:
  explicit ColumnsFilter(QWidget& frame)
      : QObject{&frame}
      , m_frame{frame}
  {
    frame.setProperty(compact_property, false);
    frame.installEventFilter(this);
  }

  bool eventFilter(QObject* watched, QEvent* event) override
  {
    if(watched == &m_frame && event->type() == QEvent::Resize)
    {
      const bool compact = m_frame.width() < score::scaledPixels(260);
      if(compact != m_frame.property(compact_property).toBool())
      {
        m_frame.setProperty(compact_property, compact);
        for(auto* w : m_frame.findChildren<QLabel*>())
          if(w->property(label_property).toBool())
            setColumn(*w, compact);
      }
    }
    return false;
  }

private:
  QWidget& m_frame;
};
}

RowLabel::RowLabel(const QString& text, QWidget* control, QWidget* parent)
    : QLabel{parent}
{
  setTextInteractionFlags(Qt::NoTextInteraction);
  setTextFormat(Qt::PlainText);
  setText(text);
  setProperty(label_property, true);
  setColumn(*this, false);
  setMinimumHeight(score::scaledPixels(22));
  if(control)
    setControl(control);
}

RowLabel::~RowLabel()
{
  // The buddy can be the control, which is deleted with the children: by then
  // the QLabel that would be told is no more
  setBuddy(nullptr);
}

void RowLabel::setControl(QWidget* control)
{
  if(m_control != control)
    delete m_control;
  m_control = control;
  if(!control)
    return;
  control->setParent(this);
  // Read out with the name of its row
  if(control->accessibleName().isEmpty())
    control->setAccessibleName(text());
  placeControl();
  control->show();
}

bool RowLabel::isElided() const
{
  return fontMetrics().horizontalAdvance(text()) > nameWidth() - score::scaledPixels(2);
}

int RowLabel::nameWidth() const
{
  return width() - slotWidth(isCompact(*this));
}

void RowLabel::placeControl()
{
  if(!m_control)
    return;
  const int slot = slotWidth(isCompact(*this));
  const QSize hint = m_control->sizeHint()
                         .expandedTo(m_control->minimumSize())
                         .boundedTo(m_control->maximumSize());
  const QSize s{std::min(hint.width(), slot), std::min(hint.height(), height())};
  // On the line of the name: in a tall row, the first one
  const int line = std::min(height(), score::scaledPixels(22));
  m_control->setGeometry(
      nameWidth() + (slot - s.width()) / 2, (line - s.height()) / 2, s.width(),
      s.height());
}

// The name of a check box checks it, as the text of a QCheckBox does
void RowLabel::mousePressEvent(QMouseEvent* event)
{
  if(event->button() == Qt::LeftButton && qobject_cast<QCheckBox*>(m_control))
    event->accept();
  else
    QLabel::mousePressEvent(event);
}

void RowLabel::mouseReleaseEvent(QMouseEvent* event)
{
  auto* box = qobject_cast<QCheckBox*>(m_control);
  if(event->button() == Qt::LeftButton && box && rect().contains(event->pos()))
    box->click();
  else
    QLabel::mouseReleaseEvent(event);
}

void RowLabel::resizeEvent(QResizeEvent* event)
{
  QLabel::resizeEvent(event);
  placeControl();
}

bool RowLabel::event(QEvent* event)
{
  switch(event->type())
  {
    case QEvent::Show:
    case QEvent::FontChange:
    case QEvent::StyleChange:
      setColumn(*this, isCompact(*this));
      placeControl();
      break;
    case QEvent::ToolTip:
      if(toolTip().isEmpty() && isElided())
      {
        QToolTip::showText(static_cast<QHelpEvent*>(event)->globalPos(), text(), this);
        return true;
      }
      break;
    default:
      break;
  }
  return QLabel::event(event);
}

void RowLabel::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  // The box of the skin is as dark as the panel: outlined, it shows when it is
  // not checked
  if(auto* box = qobject_cast<QCheckBox*>(m_control))
  {
    p.setPen(raised(*this, box->isEnabled() ? 0.35 : 0.15));
    p.drawRoundedRect(box->geometry().adjusted(-1, -1, 0, 0), 2, 2);
  }

  const QRect r{
      0, 0, nameWidth() - score::scaledPixels(2),
      std::min(height(), score::scaledPixels(22))};
  style()->drawItemText(
      &p, r, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, palette(),
      isEnabled(), fontMetrics().elidedText(text(), Qt::ElideRight, r.width()),
      foregroundRole());
}

ChoiceButton::ChoiceButton(const QString& text, QWidget* parent)
    : QToolButton{parent}
{
  setText(text);
  setCheckable(true);
}

ChoiceButton::~ChoiceButton() = default;

void ChoiceButton::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  QColor back = palette().color(QPalette::Button);
  if(isChecked())
    back = palette().color(QPalette::Midlight);
  else if(underMouse() || isDown())
    back = raised(*this, 0.12);
  p.fillRect(rect(), back);
  p.setPen(hasFocus() ? palette().color(QPalette::Highlight) : raised(*this, 0.12));
  p.drawRect(rect().adjusted(0, 0, -1, -1));
  p.setPen(palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled,
                           QPalette::ButtonText));
  p.drawText(rect(), Qt::AlignCenter, text());
}

CheckedField::CheckedField(QWidget* field, QWidget* parent)
    : QWidget{parent}
{
  class Reason final : public QLabel
  {
  public:
    using QLabel::QLabel;

  private:
    void paintEvent(QPaintEvent* event) override
    {
      {
        QPainter p{this};
        p.fillRect(QRect{0, 0, 2, height()}, score::Skin::instance().Warn3.color());
      }
      QLabel::paintEvent(event);
    }
  };

  auto* lay = new QVBoxLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(0);
  lay->addWidget(field);
  m_reason = new Reason{this};
  m_reason->setObjectName(QStringLiteral("RefusalReason"));
  m_reason->setTextFormat(Qt::PlainText);
  m_reason->setWordWrap(true);
  m_reason->setContentsMargins(score::scaledPixels(7), 2, 0, 2);
  m_reason->hide();
  lay->addWidget(m_reason);
}

CheckedField::~CheckedField() = default;

void CheckedField::refuse(const QString& reason)
{
  m_reason->setText(reason);
  m_reason->show();
}

void CheckedField::accept()
{
  m_reason->hide();
  m_reason->clear();
}

QString CheckedField::reason() const
{
  return m_reason->text();
}

void setupColumns(QWidget& frame)
{
  new ColumnsFilter{frame};
}

void alignForms(QWidget& root)
{
  for(auto* form : root.findChildren<QFormLayout*>())
  {
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(3);
    form->setLabelAlignment(Qt::AlignLeft);
    form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    for(int i = 0; i < form->rowCount(); i++)
    {
      if(const auto* f = form->itemAt(i, QFormLayout::FieldRole))
        if(auto* box = qobject_cast<QCheckBox*>(f->widget()))
          outlineBox(*box);

      const auto* item = form->itemAt(i, QFormLayout::LabelRole);
      auto* label = item ? qobject_cast<QLabel*>(item->widget()) : nullptr;
      if(!label || label->property(label_property).toBool())
        continue;
      label->setProperty(label_property, true);
      if(label->sizeHint().width() > labelWidth(false))
        label->setWordWrap(true);
      setColumn(*label, isCompact(root));
    }
  }
}

void outlineBox(QCheckBox& box)
{
  class Outline final : public QWidget
  {
  public:
    explicit Outline(QCheckBox& box)
        : QWidget{&box}
    {
      setObjectName(QStringLiteral("BoxOutline"));
      setAttribute(Qt::WA_TransparentForMouseEvents);
      setGeometry(box.rect());
      box.installEventFilter(this);
      show();
    }

  private:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
      if(event->type() == QEvent::Resize)
        setGeometry(static_cast<QWidget*>(watched)->rect());
      return false;
    }

    void paintEvent(QPaintEvent*) override
    {
      auto& box = *static_cast<QCheckBox*>(parentWidget());
      QStyleOptionButton opt;
      opt.initFrom(&box);
      const QRect r = box.style()->subElementRect(
          QStyle::SE_CheckBoxIndicator, &opt, &box);
      QPainter p{this};
      p.setPen(raised(box, box.isEnabled() ? 0.35 : 0.15));
      p.drawRoundedRect(r.adjusted(0, 0, -1, -1), 2, 2);
    }
  };

  if(box.findChild<QWidget*>(
         QStringLiteral("BoxOutline"), Qt::FindDirectChildrenOnly))
    return;
  // As high as the row of its name
  box.setMinimumHeight(score::scaledPixels(22));
  new Outline{box};
}

int sideMargin() noexcept
{
  return score::scaledPixels(10);
}

QColor raised(const QWidget& widget, double amount)
{
  const auto& pal = widget.palette();
  const QColor a = pal.color(QPalette::Window);
  const QColor b = pal.color(QPalette::WindowText);
  auto mix = [amount](int x, int y) { return int(x + (y - x) * amount); };
  return QColor{
      mix(a.red(), b.red()), mix(a.green(), b.green()), mix(a.blue(), b.blue())};
}
}
