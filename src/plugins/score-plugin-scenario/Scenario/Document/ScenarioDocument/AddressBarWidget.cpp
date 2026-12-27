#include "AddressBarWidget.hpp"
#include <Process/Process.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/widgets/HelpInteraction.hpp>
#include <score/actions/ActionManager.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/model/path/ObjectIdentifier.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <core/document/Document.hpp>
#include <core/command/CommandStack.hpp>
#include <QEnterEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QStyle>
#include <QStyleOptionFocusRect>

#include <wobjectimpl.h>

#include <cmath>
#include <functional>

W_OBJECT_IMPL(Scenario::AddressBarWidget)

namespace Scenario
{
namespace
{
// Painted by hand rather than a QToolButton: the application style gives
// buttons paddings that push their text off-centre in the thin navigation bar.
class AddressBarButton final : public QWidget
{
public:
  explicit AddressBarButton(score::ModelMetadata& metadata, QWidget* parent)
      : QWidget{parent}
  {
    setCursor(score::Skin::instance().cursor(Qt::PointingHandCursor));
    setAttribute(Qt::WA_Hover, true);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    // Reached with Tab, followed with Space or Enter
    setFocusPolicy(Qt::TabFocus);
    applySkinFont();
    m_name = metadata.getName();
    setText(m_name);
    connect(
        &metadata, &score::ModelMetadata::NameChanged, this,
        [this](const QString& name) {
      m_name = name;
      updateName();
    });
    connect(
        &score::Skin::instance(), &score::Skin::changed, this,
        &AddressBarButton::applySkinFont);
  }

  //! The bar is only rebuilt on navigation. Its width comes from the font
  //! metrics, hence updateGeometry rather than a plain repaint.
  void applySkinFont()
  {
    setFont(score::Skin::instance().Bold10Pt);
    updateGeometry();
    update();
  }

  void updateName()
  {
    const QString name = nameInHost ? nameInHost() : QString{};
    setText(name.isEmpty() ? m_name : name);
  }

  std::function<void()> onClick;
  //! What the host of the process calls it, if anything
  std::function<QString()> nameInHost;

  void setText(const QString& t)
  {
    m_text = t;
    updateGeometry();
    update();
  }

  QSize sizeHint() const override
  {
    // Rounded up: a fraction of a pixel short, the text would be elided
    const QFontMetricsF fm{font()};
    return {
        int(std::ceil(fm.horizontalAdvance(m_text))) + 8,
        QFontMetrics{font()}.height() + 4};
  }
  QSize minimumSizeHint() const override
  {
    const QFontMetrics fm{font()};
    return {fm.horizontalAdvance(QStringLiteral("…")) + 8, fm.height() + 4};
  }

protected:
  void paintEvent(QPaintEvent*) override
  {
    QPainter p{this};
    p.setFont(font());
    // Of the header it sits in; under the mouse, the skin's accent
    const auto& pal = palette();
    p.setPen(m_hover ? score::accentInk(pal) : pal.color(QPalette::WindowText));
    p.drawText(
        rect(), Qt::AlignCenter,
        p.fontMetrics().elidedText(m_text, Qt::ElideRight, std::max(0, width() - 8)));
    if(hasFocus())
    {
      QStyleOptionFocusRect focus;
      focus.initFrom(this);
      focus.rect = rect().adjusted(1, 1, -1, -1);
      style()->drawPrimitive(QStyle::PE_FrameFocusRect, &focus, &p, this);
    }
  }

  // Space and Return are Play and Stop's shortcuts in the document: focused,
  // the entry takes them first
  bool event(QEvent* e) override
  {
    if(e->type() == QEvent::ShortcutOverride)
    {
      auto k = static_cast<QKeyEvent*>(e);
      if(k->modifiers() == Qt::NoModifier
         && (k->key() == Qt::Key_Space || k->key() == Qt::Key_Return
             || k->key() == Qt::Key_Enter))
      {
        e->accept();
        return true;
      }
    }
    return QWidget::event(e);
  }

  void keyPressEvent(QKeyEvent* e) override
  {
    switch(e->key())
    {
      case Qt::Key_Space:
      case Qt::Key_Return:
      case Qt::Key_Enter:
        if(onClick)
          onClick();
        e->accept();
        return;
      default:
        QWidget::keyPressEvent(e);
    }
  }

  void enterEvent(QEnterEvent*) override
  {
    m_hover = true;
    update();
  }
  void leaveEvent(QEvent*) override
  {
    m_hover = false;
    update();
  }
  void mousePressEvent(QMouseEvent* e) override
  {
    if(e->button() == Qt::LeftButton && onClick)
      onClick();
    e->accept();
  }

private:
  QString m_text;
  QString m_name;
  bool m_hover{};
};

class AddressBarSeparator final : public QWidget
{
public:
  explicit AddressBarSeparator(QWidget* parent, QString text = QStringLiteral("/"))
      : QWidget{parent}
      , m_text{std::move(text)}
  {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    applySkinFont();
    connect(
        &score::Skin::instance(), &score::Skin::changed, this,
        &AddressBarSeparator::applySkinFont);
  }

  void applySkinFont()
  {
    setFont(score::Skin::instance().Bold10Pt);
    updateGeometry();
    update();
  }

  QSize sizeHint() const override
  {
    const QFontMetrics fm{font()};
    return {fm.horizontalAdvance(m_text) + 4, fm.height() + 4};
  }

protected:
  void paintEvent(QPaintEvent*) override
  {
    QPainter p{this};
    p.setFont(font());
    const auto& pal = palette();
    p.setPen(score::mix(pal.color(QPalette::Window), pal.color(QPalette::WindowText), 0.6));
    p.drawText(rect(), Qt::AlignCenter, m_text);
  }

private:
  QString m_text;
};
}

AddressBarWidget::AddressBarWidget(const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_ctx{ctx}
{
  setObjectName("AddressBar");
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  score::setHelp(
      this, tr("Address bar"),
      tr("Address bar\nThe intervals that hold the one shown. Click one, or reach it with "
         "Tab and press Space, to show it. %1 shows the parent interval.")
          .arg(m_ctx.app.actions.action<Actions::LevelUp>()
                   .action()
                   ->shortcut()
                   .toString(QKeySequence::NativeText)));

  m_layout = new QHBoxLayout{this};
  m_layout->setContentsMargins(0, 0, 0, 0);
  m_layout->setSpacing(0);

  // The name of a lane is that of what it plays
  connect(
      &m_ctx.document.commandStack(), &score::CommandStack::stackChanged, this, [this] {
    for(auto w : m_items)
      if(auto btn = dynamic_cast<AddressBarButton*>(w); btn && btn->nameInHost)
        btn->updateName();
    elide();
  });

  m_ellipsis = new AddressBarSeparator{this, QStringLiteral("… /")};
  score::setHelp(
      m_ellipsis, tr("Parents of the interval shown: widen the row to see them"));
  m_ellipsis->hide();
  m_layout->addWidget(m_ellipsis);
}

QSize AddressBarWidget::sizeHint() const
{
  // The whole path, whatever is hidden of it now
  QSize sz{0, 0};
  for(auto w : m_items)
  {
    const QSize h = w->sizeHint();
    sz.rwidth() += h.width();
    sz.rheight() = std::max(sz.height(), h.height());
  }
  return sz;
}

QSize AddressBarWidget::minimumSizeHint() const
{
  if(m_items.empty())
    return {0, 0};
  return {
      m_ellipsis->sizeHint().width() + m_items.back()->minimumSizeHint().width(),
      m_items.back()->sizeHint().height()};
}

void AddressBarWidget::resizeEvent(QResizeEvent* ev)
{
  QWidget::resizeEvent(ev);
  elide();
}

void AddressBarWidget::showEvent(QShowEvent* ev)
{
  QWidget::showEvent(ev);
  elide();
}

void AddressBarWidget::elide()
{
  // Not laid out yet: the whole path, until the row gives it a width
  if(!isVisible())
  {
    for(auto w : m_items)
      w->setVisible(true);
    m_ellipsis->setVisible(false);
    return;
  }
  // From the interval shown back to the root, as many whole entries as fit
  int room = width();
  int first = int(m_items.size());
  for(int i = int(m_items.size()) - 1; i >= 0; i--)
  {
    const int w = m_items[i]->sizeHint().width();
    const bool reserve = i > 0;
    if(w + (reserve ? m_ellipsis->sizeHint().width() : 0) > room && first < int(m_items.size()))
      break;
    room -= w;
    first = i;
  }
  // A separator does not start the row
  if(first > 0 && first < int(m_items.size()) && dynamic_cast<AddressBarSeparator*>(m_items[first]))
    first++;
  for(int i = 0; i < int(m_items.size()); i++)
    m_items[i]->setVisible(i >= first);
  m_ellipsis->setVisible(first > 0);
}

AddressBarWidget::~AddressBarWidget() { }

void AddressBarWidget::clear()
{
  // Deferred: a click on an entry ends up here, from that entry's own
  // mouse handler.
  for(auto w : m_items)
  {
    m_layout->removeWidget(w);
    w->hide();
    w->deleteLater();
  }
  m_items.clear();
}

void AddressBarWidget::setTargetObject(ObjectPath&& path)
{
  clear();
  m_currentPath = std::move(path);

  int i = -1;
  for(auto& identifier : m_currentPath)
  {
    i++;
    const bool interval = identifier.objectName().contains("IntervalModel")
                          || identifier.objectName().contains("ConstraintModel");

    auto thisPath = m_currentPath;
    thisPath.vec().resize(i + 1);
    QObject* obj = interval ? static_cast<QObject*>(&thisPath.find<IntervalModel>(m_ctx))
                            : thisPath.findObject(m_ctx);
    // Processes hosting others (Nodal, Javascript) are steps of the path too,
    // and so are the processes they host and the process shown alone at the
    // end of it: a click shows the process alone, which for a hosted one is
    // the only place it shows. So are those whose content is opened from them:
    // a launcher, a track. The box of a scenario shows in its interval.
    const bool last = i + 1 == int(m_currentPath.vec().size());
    auto proc = interval ? nullptr : qobject_cast<Process::ProcessModel*>(obj);
    const bool hosted = proc && Process::asHost(proc->parent());
    const bool step = proc
                      && (proc->asHost() || hosted || last
                          || !dynamic_cast<ScenarioInterface*>(proc));
    if(!interval && !step)
      continue;

    if(!m_items.empty())
    {
      auto sep = new AddressBarSeparator{this};
      m_layout->addWidget(sep);
      m_items.push_back(sep);
    }

    AddressBarButton* btn{};
    if(interval)
    {
      auto& itv = *static_cast<IntervalModel*>(obj);
      btn = new AddressBarButton{itv.metadata(), this};
      btn->onClick = [this, itv = QPointer<IntervalModel>{&itv}] {
        if(itv)
          intervalSelected(itv);
      };
    }
    else
    {
      btn = new AddressBarButton{proc->metadata(), this};
      if(hosted)
        btn->nameInHost = [proc = QPointer<Process::ProcessModel>{proc}]() -> QString {
          const auto host = proc ? Process::asHost(proc->parent()) : nullptr;
          return host ? host->childName(*proc) : QString{};
        };
      btn->updateName();
      btn->onClick = [this, proc = QPointer<Process::ProcessModel>{proc}] {
        if(proc)
          processSelected(proc);
      };
    }
    score::setHelp(
        btn, interval ? static_cast<IntervalModel*>(obj)->metadata().getName()
                      : proc->metadata().getName(),
        whatsThis());
    m_layout->addWidget(btn);
    m_items.push_back(btn);
  }
  updateGeometry();
  elide();
}
}
