// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ProcessInspectorWidgetDelegateFactory.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Effect/EffectLayer.hpp>
#include <Inspector/InspectorLayout.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>

#include <score/model/Skin.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/CollapsibleSection.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/TextLabel.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <QFormLayout>
#include <QLineEdit>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
namespace Process
{
InspectorWidgetDelegateFactory::~InspectorWidgetDelegateFactory() = default;
void InspectorWidgetDelegateFactory::addButtons(
    const Process::ProcessModel&, const score::DocumentContext& doc, QBoxLayout* layout,
    QWidget* parent) const
{
}

bool InspectorWidgetDelegateFactory::matchesProcess(
    const ProcessModel& proc, const score::DocumentContext& doc, QWidget* parent) const
{
  return matchesProcess(proc);
}

QWidget* InspectorWidgetDelegateFactory::make(
    const InspectedObjects& objects, const score::DocumentContext& doc,
    QWidget* parent) const
{
  if(objects.empty())
    return nullptr;

  auto obj = objects.first();
  if(auto p = qobject_cast<const Process::ProcessModel*>(obj))
  {
    return makeProcess(*p, doc, parent);
  }
  return nullptr;
}

bool InspectorWidgetDelegateFactory::matches(const InspectedObjects& objects) const
{
  if(objects.empty())
    return false;

  auto obj = objects.first();
  if(auto p = qobject_cast<const Process::ProcessModel*>(obj))
  {
    return matchesProcess(*p);
  }
  return false;
}
namespace
{
/**
 * The inspector of a process is one column that scrolls as a whole: each of
 * its sections, the process's own and the list of its ports, keeps the
 * height it asks for. Sections given less than that overlap their rows.
 */
class InspectorColumn final : public QScrollArea
{
public:
  explicit InspectorColumn(QWidget* content)
  {
    setObjectName(QStringLiteral("ProcessInspectorColumn"));
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setWidgetResizable(true);
    setWidget(content);
    content->installEventFilter(this);
    // While it scrolls, its bar keeps apart from the fields
    const int right = content->layout() ? content->layout()->contentsMargins().right() : 0;
    connect(
        verticalScrollBar(), &QScrollBar::rangeChanged, this, [this, right](int min, int max) {
      if(auto l = widget() ? widget()->layout() : nullptr)
      {
        QMargins m = l->contentsMargins();
        m.setRight(right + (max > min ? score::scaledPixels(4) : 0));
        if(m != l->contentsMargins())
          l->setContentsMargins(m);
      }
    });
  }

  //! Without a horizontal scroll bar, a narrower column would cut its rows
  QSize minimumSizeHint() const override
  {
    QSize s = QScrollArea::minimumSizeHint();
    if(auto w = widget())
      s.setWidth(std::max(
          s.width(), w->minimumSizeHint().width()
                         + verticalScrollBar()->sizeHint().width() + 2 * frameWidth()));
    return s;
  }

private:
  bool eventFilter(QObject* o, QEvent* e) override
  {
    if(o == widget() && e->type() == QEvent::LayoutRequest)
      updateGeometry();
    return QScrollArea::eventFilter(o, e);
  }
};

class InspectorWidget : public QWidget
{
  QPointer<ProcessModel> m_proc;

public:
  QHBoxLayout* m_buttons{};
  InspectorWidget(
      ProcessModel& process, const score::DocumentContext& doc, QWidget* w,
      QWidget* parent)
      : QWidget{parent}
      , m_proc{&process}
  {
    setObjectName("Process::InspectorWidget");
    auto outer = new Inspector::VBoxLayout{this};
    auto content = new QWidget;
    auto lay = new Inspector::VBoxLayout{content};

    const auto& process_factories = doc.app.interfaces<Process::ProcessFactoryList>();
    const auto fact = process_factories.get(process.concreteKey());

    auto label = new TextLabel{QString{}, this};
    label->setObjectName(QStringLiteral("ProcessTitle"));
    const auto showTitle = [label, &process, type_name = fact->prettyName()] {
      const auto proc_name = process.prettyName();
      label->setText(
          proc_name.contains(type_name)
              ? QStringLiteral("Process (%1)").arg(proc_name)
              : QStringLiteral("Process (%1: %2)").arg(type_name, proc_name));
    };
    showTitle();
    con(process, &ProcessModel::prettyNameChanged, label, showTitle);
    score::onSkinChange(label, [label] {
      label->setFont(score::Skin::instance().SectionTitleFont);
    });
    outer->addWidget(label);
    outer->addWidget(new InspectorColumn{content});

    QWidget* loop_w{};
    QFormLayout* loop_lay{};

    auto initButtonsLayout = [&] {
      m_buttons = new QHBoxLayout;
      m_buttons->setContentsMargins(0, 0, 0, 0);
      lay->addLayout(m_buttons);

      loop_w = new QWidget;
      loop_lay = new QFormLayout(loop_w);
      // Indented as the rows of the sections below, under their triangle
      loop_lay->setContentsMargins(score::FlatHeaderButton::arrowX, 1, 1, 1);
      loop_lay->setSpacing(2);
      lay->addWidget(loop_w);
    };

    if(!(process.flags() & ProcessFlags::TimeIndependent))
    {
      initButtonsLayout();

      // Loops
      {
        auto loop_btn = new QToolButton;
        loop_btn->setIcon(makeIcons(
            QStringLiteral(":/icons/loop_on.png"),
            QStringLiteral(":/icons/loop_hover.png"),
            QStringLiteral(":/icons/loop_off.png"),
            QStringLiteral(":/icons/loop_off.png")));
        score::setHelp(loop_btn, tr("Enable looping for this process"));
        loop_btn->setToolTip(tr("Loop"));

        loop_btn->setAutoRaise(true);
        score::setSkinIconSize(loop_btn, 28);
        loop_btn->setCheckable(true);
        loop_btn->setChecked(process.loops());
        connect(loop_btn, &QToolButton::toggled, this, [&](bool b) {
          if(b != process.loops())
            CommandDispatcher<>{doc.commandStack}.submit<SetLoop>(process, b);
        });
        con(process, &ProcessModel::loopsChanged, this, [loop_btn](bool b) {
          if(b != loop_btn->isChecked())
            loop_btn->setChecked(b);
        });
        m_buttons->addWidget(loop_btn);
      }

      // Start offset
      {
        auto so = new score::TimeSpinBox;
        // Negative: the content starts that long after the process.
        so->setMinimumTime(ossia::time_value{-ossia::time_value::infinite_min});
        so->setTime(process.startOffset());
        connect(
            so, &score::TimeSpinBox::timeChanged, this, [&](const ossia::time_value& t) {
              if(t != process.startOffset())
                CommandDispatcher<>{doc.commandStack}.submit<SetStartOffset>(process, t);
            });
        con(process, &ProcessModel::startOffsetChanged, this, [so](TimeVal t) {
          if(t != so->time())
            so->setTime(t);
        });
        loop_lay->addRow(tr("Start offset"), so);
      }

      // Loop duration
      {
        auto so = new score::TimeSpinBox;
        so->setMinimumTime(TimeVal::fromMsecs(10));
        so->setTime(process.loopDuration());
        connect(
            so, &score::TimeSpinBox::timeChanged, this,
            [&](const ossia::time_value& t) {
          if(t != process.loopDuration())
            CommandDispatcher<>{doc.commandStack}.submit<SetLoopDuration>(process, t);
            });
        con(process, &ProcessModel::loopDurationChanged, this, [so](TimeVal t) {
          if(t != so->time())
            so->setTime(t);
        });
        loop_lay->addRow(tr("Loop duration"), so);
      }
    }

    if(!loop_lay)
      initButtonsLayout();

    // Bypassed: the process does not run. Undoable, as choosing between the
    // alternative takes of a recording is. Drawn as the interval's own mute:
    // the power sign in the accent while it runs.
    {
      auto mute = new QToolButton;
      mute->setObjectName(QStringLiteral("ProcessMuted"));
      mute->setIcon(makeIcons(
          QStringLiteral(":/icons/process_interval_off.png"),
          QStringLiteral(":/icons/process_interval_off.png"),
          QStringLiteral(":/icons/process_interval_on.png"),
          QStringLiteral(":/icons/process_interval_off.png")));
      score::setHelp(
          mute, tr("Bypass"),
          tr("Bypass\nThe process does not run at all while bypassed: it produces "
             "nothing."));
      mute->setAutoRaise(true);
      score::setSkinIconSize(mute, 28);
      mute->setCheckable(true);
      mute->setChecked(process.muted());
      connect(mute, &QToolButton::toggled, this, [&](bool b) {
        if(b != process.muted())
          CommandDispatcher<>{doc.commandStack}.submit<SetProcessMuted>(process, b);
      });
      con(process, &ProcessModel::mutedChanged, this, [mute](bool b) {
        if(b != mute->isChecked())
          mute->setChecked(b);
      });
      m_buttons->addWidget(mute);
    }

    // Scriptable: published in the local device under its name
    {
      auto check = new QToolButton;
      check->setObjectName(QStringLiteral("ProcessScriptable"));
      check->setIcon(makeIcons(
          QStringLiteral(":/icons/script_on.png"), QStringLiteral(":/icons/script_on.png"),
          QStringLiteral(":/icons/script_off.png"),
          QStringLiteral(":/icons/script_off.png")));
      const QString help
          = tr("Scriptable\nPublish this process and all its controls in the local "
               "device, under score:/controls, with a state parameter for what it "
               "holds beyond them, such as a script or a shader. Its name is the "
               "process's.");
      score::setHelp(check, tr("Scriptable"), help);
      check->setAutoRaise(true);
      score::setSkinIconSize(check, 28);
      check->setCheckable(true);
      check->setChecked(process.scriptable());
      connect(check, &QToolButton::toggled, this, [&](bool b) {
        if(b != process.scriptable())
          CommandDispatcher<>{doc.commandStack}.submit<SetProcessScriptable>(process, b);
      });
      con(process, &ProcessModel::scriptableChanged, this, [check](bool b) {
        if(b != check->isChecked())
          check->setChecked(b);
      });
      m_buttons->addWidget(check);

      auto name = new QLineEdit{process.metadata().getName()};
      name->setObjectName(QStringLiteral("ProcessName"));
      // Where it is published, while it is
      auto showAddress = [name, &process] {
        const QString base = tr("Name\nThe process's name: in the score, and in the "
                                "local device while it is scriptable.");
        score::setHelp(
            name, process.scriptable() ? LocalTree::scriptableAddress(process).toString()
                                       : tr("Name"),
            base);
      };
      showAddress();
      connect(name, &QLineEdit::editingFinished, this, [name, &process, &doc] {
        const auto txt = name->text();
        if(!txt.isEmpty() && txt != process.metadata().getName())
          CommandDispatcher<>{doc.commandStack}.submit<RenameProcess>(process, txt);
      });
      con(process.metadata(), &score::ModelMetadata::NameChanged, this,
          [name, showAddress](const QString& n) {
        if(n != name->text())
          name->setText(n);
        showAddress();
      });
      con(process, &ProcessModel::scriptableChanged, this,
          [showAddress](bool) { showAddress(); });
      // First: what the process is called comes before how it loops
      loop_lay->insertRow(0, tr("Name"), name);
    }

    auto& layer_factories = doc.app.interfaces<Process::LayerFactoryList>();

    if(auto fact = layer_factories.get(process.concreteKey()))
    {
      if(process.flags() & ProcessFlags::ScriptEditingSupported)
      {
        if(!loop_lay)
          initButtonsLayout();

        auto uiToggle = new QToolButton{};
        uiToggle->setIcon(makeIcons(
            QStringLiteral(":/icons/console_on.png"),
            QStringLiteral(":/icons/console_on.png"),
            QStringLiteral(":/icons/console_off.png"),
            QStringLiteral(":/icons/console_off.png")));
        score::setHelp(uiToggle, tr("Edit this plug-in script"));
        uiToggle->setToolTip(tr("Open script editor"));
        uiToggle->setAutoRaise(true);
        score::setSkinIconSize(uiToggle, 28);
        uiToggle->setCheckable(true);
        uiToggle->setChecked(bool(process.scriptUI));

        connect(
            uiToggle, &QToolButton::toggled, this, [&process, fact, &doc](bool state) {
          Process::setupScriptUI(process, *fact, doc, state);
        });
        connect(&process, &ProcessModel::scriptUIVisible, uiToggle, [=](bool v) {
          QSignalBlocker block{uiToggle};
          uiToggle->setChecked(v);
        });
        uiToggle->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(
            uiToggle, &QWidget::customContextMenuRequested, uiToggle,
            [uiToggle, &process, &doc](QPoint pos) {
          QMenu menu;
          Process::fillPlacementMenu(
              menu, process, doc, Process::ProcessUIKind::ScriptEditor);
          menu.exec(uiToggle->mapToGlobal(pos));
        });

        m_buttons->addWidget(uiToggle);
      }

      if(fact->hasExternalUI(process, doc))
      {
        if(!loop_lay)
          initButtonsLayout();

        auto uiToggle = new QToolButton{};
        uiToggle->setIcon(makeIcons(
            QStringLiteral(":/icons/new_window_on.png"),
            QStringLiteral(":/icons/new_window_hover.png"),
            QStringLiteral(":/icons/new_window_off.png"),
            QStringLiteral(":/icons/new_window_off.png")));
        score::setHelp(uiToggle, tr("Show the custom user interface of this plug-in"));
        uiToggle->setToolTip(tr("Open plug-in"));
        uiToggle->setAutoRaise(true);
        score::setSkinIconSize(uiToggle, 28);
        uiToggle->setCheckable(true);
        uiToggle->setChecked(bool(process.externalUI));

        connect(
            uiToggle, &QToolButton::toggled, this, [&process, fact, &doc](bool state) {
          Process::setupExternalUI(process, *fact, doc, state);
        });
        connect(&process, &ProcessModel::externalUIVisible, uiToggle, [=](bool v) {
          QSignalBlocker block{uiToggle};
          uiToggle->setChecked(v);
        });
        uiToggle->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(
            uiToggle, &QWidget::customContextMenuRequested, uiToggle,
            [uiToggle, &process, &doc](QPoint pos) {
          QMenu menu;
          Process::fillPlacementMenu(
              menu, process, doc, Process::ProcessUIKind::ExternalUI);
          menu.exec(uiToggle->mapToGlobal(pos));
        });

        m_buttons->addWidget(uiToggle);
      }
    }

    if(process.flags() & ProcessFlags::ExternalSourceRefreshable)
    {
      if(!loop_lay)
        initButtonsLayout();

      auto update = new QToolButton{};
      update->setIcon(makeIcons(
          QStringLiteral(":/icons/refresh_on.png"),
          QStringLiteral(":/icons/refresh_hover.png"),
          QStringLiteral(":/icons/refresh_off.png"),
          QStringLiteral(":/icons/refresh_disabled.png")));
      update->setText(tr("Update"));
      update->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
      score::setHelp(
          update, tr("The file this process was taken from has a new version. Updating "
                     "replaces the process's contents with it, including any changes "
                     "made to them since; Undo brings them back."));
      update->setToolTip(tr("Update to the new version of the file"));
      update->setAutoRaise(true);
      score::setSkinIconSize(update, 28);
      update->setVisible(process.externalSourceOutOfDate());
      connect(update, &QToolButton::clicked, this, [&process, &doc] {
        if(auto cmd = process.refreshFromExternalSource(doc))
          CommandDispatcher<>{doc.commandStack}.submit(cmd);
      });
      con(process, &ProcessModel::externalSourceOutOfDateChanged, this,
          [update](bool v) { update->setVisible(v); });

      m_buttons->addWidget(update);
    }

    if(process.flags() & ProcessFlags::CanCreateControls)
    {
      if(!loop_lay)
        initButtonsLayout();
      auto controlsToggle = new QToolButton{};
      controlsToggle->setIcon(makeIcons(
          QStringLiteral(":/icons/control_record_on.png"),
          QStringLiteral(":/icons/control_record_hover.png"),
          QStringLiteral(":/icons/control_record_off.png"),
          QStringLiteral(":/icons/control_record_off.png")));
      score::setHelp(
          controlsToggle, tr("Enable the controls changed in the plug-in ui to appear "
                             "in the main window"));
      controlsToggle->setToolTip(tr("Edit controls"));
      controlsToggle->setAutoRaise(true);
      score::setSkinIconSize(controlsToggle, 28);
      controlsToggle->setCheckable(true);
      controlsToggle->setChecked(false);
      connect(controlsToggle, &QToolButton::toggled, this, [&process](bool state) {
        auto& p = const_cast<Process::ProcessModel&>(process);
        p.setCreatingControls(state);
      });
      m_buttons->addWidget(controlsToggle);
    }

    // Custom widget
    // FIXME to be removed, eventually
    if(w)
      lay->addWidget(w);

    // List of ports
    lay->addWidget(new PortListWidget{process, doc, content});
    lay->addStretch(1);
  }

  ~InspectorWidget()
  {
    if(m_proc)
    {
      m_proc->setCreatingControls(false);
    }
  }
};
}

QWidget* InspectorWidgetDelegateFactory::wrap(
    ProcessModel& process, const score::DocumentContext& doc, QWidget* w,
    QWidget* parent) const
{
  auto widg = new InspectorWidget{process, doc, w, parent};
  addButtons(process, doc, widg->m_buttons, widg);
  if(widg->m_buttons)
    widg->m_buttons->addStretch(1);
  return widg;
}

}
