// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ProcessInspectorWidgetDelegateFactory.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Effect/EffectLayer.hpp>
#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorLayout.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>

#include <score/model/Skin.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/FormColumns.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <QLineEdit>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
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
  }

  //! Without a horizontal scroll bar, a narrower column would cut its rows
  QSize minimumSizeHint() const override
  {
    QSize s = QScrollArea::minimumSizeHint();
    if(auto w = widget())
      s.setWidth(std::max(
          s.width(), Inspector::minimumPanelWidth(
                         *this, w->minimumSizeHint().width()
                                    + verticalScrollBar()->sizeHint().width()
                                    + 2 * frameWidth())));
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

//! The process follows the field; an edit is one step, or none if it ends as it began
template <typename Command>
void editTime(
    score::TimeSpinBox& field, ProcessModel& process,
    TimeVal (ProcessModel::*value)() const noexcept, const score::DocumentContext& doc)
{
  const auto before = std::make_shared<std::optional<TimeVal>>();
  const auto submit = [&field, &process, value, &doc, before] {
    const TimeVal now = (process.*value)();
    const TimeVal t = field.time();
    if(t == now)
      return;
    if(!*before)
      *before = now;
    doc.dispatcher.submit<Command>(process, t);
  };
  QObject::connect(&field, &score::TimeSpinBox::timeChanged, &field, submit);
  QObject::connect(
      &field, &score::TimeSpinBox::editingFinished, &field,
      [submit, before, &process, value, &doc] {
    // The button can be released further than the last move
    submit();
    const auto start = std::exchange(*before, std::nullopt);
    if(!start)
      return;
    if((process.*value)() == *start)
      doc.dispatcher.rollback();
    else
      doc.dispatcher.commit();
  });
}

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
    Inspector::setupColumns(*this);
    auto lay = new Inspector::VBoxLayout{this};
    lay->setSpacing(0);

    const auto& process_factories = doc.app.interfaces<Process::ProcessFactoryList>();
    const auto fact = process_factories.get(process.concreteKey());

    // What it is, by the icon of its category and its type
    auto band = new Inspector::Header{tr("Process"), this};
    band->setIcon(Process::getCategoryIcon(process.category()));
    band->setDetail(fact ? fact->prettyName() : process.prettyShortName());
    lay->addWidget(band);
    m_buttons = band->buttons();

    // Everything else scrolls together
    auto body = new QWidget;
    lay->addWidget(new InspectorColumn{body}, 1);
    auto contents = new Inspector::VBoxLayout{body};
    contents->setSpacing(0);
    auto top = new Inspector::Form;
    top->setPadding(8);
    contents->addWidget(top);

    if(!(process.flags() & ProcessFlags::TimeIndependent))
    {
      auto timing = new Inspector::Section{tr("Timing")};
      timing->setObjectName(QStringLiteral("Timing"));
      auto& loop_lay = timing->rows();
      contents->addWidget(timing);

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
        editTime<SetStartOffset>(*so, process, &ProcessModel::startOffset, doc);
        con(process, &ProcessModel::startOffsetChanged, this, [so](TimeVal t) {
          if(t != so->time())
            so->setTime(t);
        });
        score::setHelp(
            so, tr("Start offset"),
            tr("Start offset\nWhere the content of the process starts. Negative: it "
               "starts that long after the process."));
        loop_lay.addRow(tr("Start offset"), so);
      }

      // Loop duration
      {
        auto so = new score::TimeSpinBox;
        so->setMinimumTime(TimeVal::fromMsecs(10));
        so->setTime(process.loopDuration());
        editTime<SetLoopDuration>(*so, process, &ProcessModel::loopDuration, doc);
        con(process, &ProcessModel::loopDurationChanged, this, [so](TimeVal t) {
          if(t != so->time())
            so->setTime(t);
        });
        score::setHelp(
            so, tr("Loop length"),
            tr("Loop length\nHow much of the content is repeated when the process "
               "loops."));
        loop_lay.addRow(tr("Loop length"), so);
      }
    }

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
      auto check = Inspector::Header::makeScriptableButton();
      check->setObjectName(QStringLiteral("ProcessScriptable"));
      const QString help
          = tr("Scriptable\nPublish this process and all its controls in the local "
               "device, under score:/controls, with a state parameter for what it "
               "holds beyond them, such as a script or a shader. Its name is the "
               "process's.");
      score::setHelp(check, tr("Scriptable"), help);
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
      // A long name shows its beginning
      name->setCursorPosition(0);
      {
        auto f = name->font();
        f.setBold(true);
        name->setFont(f);
      }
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
      connect(name, &QLineEdit::editingFinished, this, [this, name, &process, &doc] {
        const auto txt = name->text();
        if(txt.isEmpty())
        {
          name->setText(process.metadata().getName());
        }
        else
        {
          if(txt != process.metadata().getName())
            CommandDispatcher<>{doc.commandStack}.submit<RenameProcess>(process, txt);
        }
      });
      con(process.metadata(), &score::ModelMetadata::NameChanged, this,
          [this, name, showAddress](const QString& n) {
        if(n != name->text())
        {
          name->setText(n);
          name->setCursorPosition(0);
        }
        showAddress();
      });
      con(process, &ProcessModel::scriptableChanged, this,
          [showAddress](bool) { showAddress(); });
      top->rows().addRow(tr("Name"), name);
    }

    auto& layer_factories = doc.app.interfaces<Process::LayerFactoryList>();

    if(auto fact = layer_factories.get(process.concreteKey()))
    {
      if(process.flags() & ProcessFlags::ScriptEditingSupported)
      {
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
    {
      // Named after the process, unless the widget says better
      const auto title = w->windowTitle();
      auto section = new Inspector::Section{title.isEmpty() ? band->detail() : title};
      section->setObjectName(QStringLiteral("ProcessSettings"));
      Inspector::alignForms(*w);
      section->addWidget(w);
      contents->addWidget(section);
    }

    // List of ports
    contents->addWidget(new PortListWidget{process, doc, this});
    contents->addStretch(1);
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
  return widg;
}

}
