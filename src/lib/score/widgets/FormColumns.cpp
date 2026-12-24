#include "FormColumns.hpp"

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/Layout.hpp>

#include <ossia/detail/hash_map.hpp>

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

//! Under it, the labels are the narrow ones
int narrowPanel() noexcept
{
  return score::scaledPixels(240);
}

void setColumn(QWidget& label, bool compact)
{
  const int w = labelWidth(compact);
  if(label.minimumWidth() != w || label.maximumWidth() != w)
    label.setFixedWidth(w);
  // On two lines: the row is as high as both
  if(label.hasHeightForWidth())
    label.setMinimumHeight(label.heightForWidth(w));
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
    // The width under which it is narrow depends on the font
    score::onSkinChange(this, [this] {
      if(m_frame.testAttribute(Qt::WA_Resized))
        layOut();
    });
  }

  bool eventFilter(QObject* watched, QEvent* event) override
  {
    if(watched == &m_frame && event->type() == QEvent::Resize)
      if(isNarrow() != m_frame.property(compact_property).toBool())
        layOut();
    return false;
  }

private:
  bool isNarrow() const { return m_frame.width() < narrowPanel(); }

  void layOut()
  {
    const bool compact = isNarrow();
    m_frame.setProperty(compact_property, compact);
    // The layouts around the labels too, at once: with the widths they had, the
    // panel would be held wider than it has to be
    ossia::hash_set<QWidget*> around;
    for(auto* w : m_frame.findChildren<QLabel*>())
      if(w->property(label_property).toBool())
      {
        setColumn(*w, compact);
        for(auto* p = w->parentWidget(); p && p != &m_frame; p = p->parentWidget())
        {
          if(!around.insert(p).second)
            break;
          p->updateGeometry();
        }
      }
  }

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
      setMinimumHeight(score::scaledPixels(22));
      placeControl();
      break;
    case QEvent::ToolTip:
      if(isElided())
      {
        const auto help = toolTip();
        QToolTip::showText(
            static_cast<QHelpEvent*>(event)->globalPos(),
            help.isEmpty() ? text() : text() + QLatin1Char('\n') + help, this);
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

ChoiceButton::ChoiceButton(
    const QString& text, const QString& shortText, QWidget* parent)
    : QToolButton{parent}
    , m_short{shortText}
{
  setText(text);
  setCheckable(true);
}

ChoiceButton::~ChoiceButton() = default;

void ChoiceButton::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  QColor back = palette().color(QPalette::Button);
  QColor ink = palette().color(
      isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::ButtonText);
  if(isChecked())
  {
    // Skins whose checked buttons are not told by their colour get that of a
    // selection
    const auto chosen = palette().color(QPalette::Midlight);
    if(score::contrast(chosen, back) >= 1.2)
    {
      back = chosen;
    }
    else
    {
      const auto colors = score::selection(palette(), back);
      back = colors.fill;
      ink = colors.ink;
    }
  }
  else if(underMouse() || isDown())
    back = raised(*this, 0.12);
  p.fillRect(rect(), back);
  p.setPen(hasFocus() ? palette().color(QPalette::Highlight) : raised(*this, 0.12));
  p.drawRect(rect().adjusted(0, 0, -1, -1));
  p.setPen(ink);
  const bool fits = fontMetrics().horizontalAdvance(text()) <= width() - 4;
  p.drawText(rect(), Qt::AlignCenter, fits || m_short.isEmpty() ? text() : m_short);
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
  setFocusProxy(field);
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

void setupColumns(QWidget& frame)
{
  new ColumnsFilter{frame};
}

int minimumPanelWidth(const QWidget& widget, int width)
{
  // Wider than that, the labels are still the wide ones when the rows get cut
  if(isCompact(widget) || width > narrowPanel())
    return width;
  return width - (labelWidth(false) - labelWidth(true));
}

void alignForms(QWidget& root)
{
  fitInInspector(&root);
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
        fitField(f->widget());

      const auto* item = form->itemAt(i, QFormLayout::LabelRole);
      auto* label = item ? qobject_cast<QLabel*>(item->widget()) : nullptr;
      if(!label || label->property(label_property).toBool())
        continue;
      label->setProperty(label_property, true);
      // Whatever the width: the column is narrower in a narrow panel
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
