// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ToolMenuActions.hpp"

#include <Process/ExpandMode.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Application/ScenarioEditionSettings.hpp>
#include <Scenario/Palette/Tool.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/actions/Menu.hpp>
#include <score/actions/MenuManager.hpp>
#include <score/actions/Toolbar.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/Document.hpp>

#include <QAction>
#include <QActionGroup>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMenu>
#include <QString>
#include <QToolBar>
#include <QVariant>
#include <QWindow>
#include <qnamespace.h>

class QObject;
namespace Scenario
{
class ScenarioPresenter;

template <typename Data>
QAction* makeToolbarAction(
    const QString& name, QObject* parent, const Data& data, const QKeySequence& shortcut)
{
  auto act = new QAction{name, parent};

  act->setCheckable(true);
  act->setData(QVariant::fromValue((int)data));
  act->setShortcut(shortcut);
  act->setShortcutContext(Qt::WindowShortcut);
  QString toolTip = name;
  QString sequence = shortcut.toString(QKeySequence::NativeText);
  if(!sequence.isEmpty())
  {
    toolTip += " (" + sequence + ")";
  }
  act->setToolTip(toolTip);

  return act;
}

ToolMenuActions::ToolMenuActions(ScenarioApplicationPlugin* parent)
    : m_parent{parent}
{
  if(!parent->context.applicationSettings.gui)
    return;
  m_scenarioToolActionGroup = new QActionGroup{this};

  // NOTE : if a scenario isn't focused, they shouldn't event be clickable.

  // SELECT AND MOVE
  m_selecttool = makeToolbarAction(
      tr("Select and Move"), m_scenarioToolActionGroup, Scenario::Tool::Select, tr("S"));
  score::setHelp(m_selecttool, tr("Select and Move"));
  m_selecttool->setObjectName("Select");
  m_selecttool->setChecked(true);

  setIcons(
      m_selecttool, QStringLiteral(":/icons/select_and_move_on.png"),
      QStringLiteral(":/icons/select_and_move_hover.png"),
      QStringLiteral(":/icons/select_and_move_off.png"),
      QStringLiteral(":/icons/select_and_move_disabled.png"));

  connect(m_selecttool, &QAction::toggled, this, [this](bool b) {
    if(b && m_parent->editionSettings().tool() != Scenario::Tool::Select)
      m_parent->editionSettings().setTool(Scenario::Tool::Select);
  });

  // CREATE
  m_createtool = makeToolbarAction(
      tr("Create"), m_scenarioToolActionGroup, Scenario::Tool::Create, tr("A"));

  setIcons(
      m_createtool, QStringLiteral(":/icons/create_on.png"),
      QStringLiteral(":/icons/create_hover.png"),
      QStringLiteral(":/icons/create_off.png"),
      QStringLiteral(":/icons/create_disabled.png"));

  connect(m_createtool, &QAction::triggered, this, [this](bool b) {
    if(b && m_parent->editionSettings().tool() != Scenario::Tool::Create)
      m_parent->editionSettings().setTool(Scenario::Tool::Create);
  });

  // PLAY
  m_playtool = makeToolbarAction(
      tr("Play"), m_scenarioToolActionGroup, Scenario::Tool::Play, tr("P"));
  setIcons(
      m_playtool, QStringLiteral(":/icons/play_to_on.png"),
      QStringLiteral(":/icons/play_to_hover.png"),
      QStringLiteral(":/icons/play_to_off.png"),
      QStringLiteral(":/icons/play_to_disabled.png"));

  connect(m_playtool, &QAction::triggered, this, [this](bool b) {
    if(b && m_parent->editionSettings().tool() != Scenario::Tool::Play)
      m_parent->editionSettings().setTool(Scenario::Tool::Play);
  });

  // SPLIT
  m_splittool = makeToolbarAction(
      tr("Split"), m_scenarioToolActionGroup, Scenario::Tool::Split, {});
  score::setHelp(
      m_splittool, tr("Split"),
      tr("Split\nClick a clip of a track to cut it in two on the grid, with Shift "
         "anywhere. S and Shift+S do the same under the mouse."));
  setIcons(
      m_splittool, QStringLiteral(":/icons/split_on.png"),
      QStringLiteral(":/icons/split_hover.png"),
      QStringLiteral(":/icons/split_off.png"),
      QStringLiteral(":/icons/split_disabled.png"));

  connect(m_splittool, &QAction::triggered, this, [this](bool b) {
    if(b && m_parent->editionSettings().tool() != Scenario::Tool::Split)
      m_parent->editionSettings().setTool(Scenario::Tool::Split);
  });
  connect(m_splittool, &QAction::enabledChanged, this, [this](bool b) {
    if(!b && m_parent->editionSettings().tool() == Scenario::Tool::Split)
      m_parent->editionSettings().setDefault();
  });

  m_lockAction = makeToolbarAction(tr("Lock"), this, ExpandMode::CannotExpand, {});
  score::setHelp(m_lockAction, tr("Lock (Shift)"));
  setIcons(
      m_lockAction, QStringLiteral(":/icons/clip_duration_on.png"),
      QStringLiteral(":/icons/clip_duration_hover.png"),
      QStringLiteral(":/icons/clip_duration_off.png"),
      QStringLiteral(":/icons/clip_duration_disabled.png"));

  connect(m_lockAction, &QAction::toggled, this, [this](bool val) {
    m_parent->editionSettings().setLockMode(
        val ? LockMode::Constrained : LockMode::Free);
  });
  if(parent->context.mainWindow)
    parent->context.mainWindow->addAction(m_lockAction);

  // RECORD PLAYBACK
  m_recordAction = new QAction{tr("Record playback"), this};
  m_recordAction->setCheckable(true);
  score::setHelp(
      m_recordAction, tr("Record playback"),
      tr("Keep in the document what playback writes into published controls. "
         "When off, states, automations and scripts only drive the execution "
         "and the controls return to their values at stop."));
  setIcons(
      m_recordAction, QStringLiteral(":/icons/control_record_on.png"),
      QStringLiteral(":/icons/control_record_hover.png"),
      QStringLiteral(":/icons/control_record_off.png"),
      QStringLiteral(":/icons/control_record_disabled.png"));
  connect(m_recordAction, &QAction::toggled, this, [this](bool b) {
    m_parent->editionSettings().setRecordPlayback(b);
  });
  con(parent->editionSettings(), &Scenario::EditionSettings::recordPlaybackChanged, this,
      [this](bool b) {
    if(m_recordAction->isChecked() != b)
      m_recordAction->setChecked(b);
  });

  m_keepAction = new QAction{tr("Keep played values"), this};
  m_keepAction->setEnabled(false);
  score::setHelp(
      m_keepAction,
      tr("Keep in the document what the last playback wrote into published "
         "controls, as if Record playback had been on."));

  // SCALEMODE
  m_scaleAction = makeToolbarAction(tr("Scale"), this, ExpandMode::Scale, {});
  m_scaleAction->setCheckable(true);
  m_scaleAction->setChecked(false);
#if defined(Q_OS_MACOS)
  score::setHelp(m_scaleAction, tr("Scale mode (Cmd)"));
#else
  score::setHelp(m_scaleAction, tr("Scale mode (Ctrl)"));
#endif

  connect(m_scaleAction, &QAction::toggled, this, [this](bool b) {
    if(b)
      m_parent->editionSettings().setExpandMode(ExpandMode::Scale);
    else
      m_parent->editionSettings().setExpandMode(ExpandMode::GrowShrink);
  });

  if(auto mainw = parent->context.documentTabWidget)
  {
    mainw->addAction(m_lockAction);
    mainw->addAction(m_scaleAction);
  }

  connect(
      parent, &ScenarioApplicationPlugin::keyReleased, this,
      &ToolMenuActions::keyReleased);

  // Every key event of the application is looked at, whichever widget or item
  // has the focus, and the state is read again when the application or the
  // window changes: a Shift or Ctrl release that the scenario does not get
  // (focus in another item or widget, in another window) leaves no lock or
  // scale behind.
  if(auto app = qobject_cast<QGuiApplication*>(QCoreApplication::instance()))
  {
    app->installEventFilter(this);
    connect(app, &QGuiApplication::applicationStateChanged, this, [this] {
      followModifiers(QGuiApplication::queryKeyboardModifiers());
    });
    connect(app, &QGuiApplication::focusWindowChanged, this, [this] {
      followModifiers(QGuiApplication::queryKeyboardModifiers());
    });
  }

  con(parent->editionSettings(), &Scenario::EditionSettings::toolChanged, this,
      [this](Scenario::Tool t) {
    switch(t)
    {
      case Scenario::Tool::Create:
      case Scenario::Tool::CreateGraph:
      case Scenario::Tool::CreateSequence:
        if(!m_createtool->isChecked())
          m_createtool->setChecked(true);
        break;
      case Scenario::Tool::Play:
        if(!m_playtool->isChecked())
          m_playtool->setChecked(true);
        break;
      case Scenario::Tool::Split:
        if(!m_splittool->isChecked())
          m_splittool->setChecked(true);
        break;
      case Scenario::Tool::Disabled:
        break;
      case Scenario::Tool::Playing:
        m_createtool->setChecked(false);
        m_playtool->setChecked(false);
        m_splittool->setChecked(false);
        m_selecttool->setChecked(false);
        break;
      case Scenario::Tool::Select:
        if(!m_selecttool->isChecked())
          m_selecttool->setChecked(true);
        break;
      default:
        break;
    }
  });

  con(parent->editionSettings(), &Scenario::EditionSettings::lockModeChanged, this,
      [this](LockMode lm) {
    if(lm)
    {
      if(!m_lockAction->isChecked())
        m_lockAction->setChecked(true);
    }
    else
    {
      if(m_lockAction->isChecked())
        m_lockAction->setChecked(false);
    }
  });

  con(parent->editionSettings(), &Scenario::EditionSettings::expandModeChanged, this,
      &ToolMenuActions::setExpandMode);

  setExpandMode(ExpandMode::GrowShrink); // Called here just to set the icons
}

void ToolMenuActions::makeGUIElements(score::GUIElements& ref)
{
  auto& scenario_proc_cond
      = m_parent->context.actions
            .condition<Process::EnableWhenFocusedProcessIs<Scenario::ProcessModel>>();
  auto& scenario_iface_cond = m_parent->context.actions.condition<
      Process::EnableWhenFocusedProcessIs<Scenario::ScenarioInterface>>();
  auto& scenario_doc_cond
      = m_parent->context.actions
            .condition<score::EnableWhenDocumentIs<ScenarioDocumentModel>>();

  score::Menu& menu = m_parent->context.menus.get().at(score::Menus::Edit());

  // Tools
  {
    auto bar = new QToolBar{tr("Tools")};
    bar->addAction(m_selecttool);
    bar->addAction(m_createtool);
    bar->addAction(m_playtool);
    bar->addAction(m_splittool);
    bar->addSeparator();
    bar->addAction(m_lockAction);
    bar->addAction(m_scaleAction);
    score::setSkinIconSize(bar, 24);

    // A document toolbar: beside the timeline, which these tools edit
    for(auto act : bar->actions())
      score::setShownInViews(act, 1u << 0);
    ref.toolbars.emplace_back(
        bar, StringKey<score::Toolbar>("Tools"), Qt::NoToolBarArea, 800);

    // What playback writes: with the transport
    auto rec = new QToolBar{tr("Record playback")};
    rec->addAction(m_recordAction);
    score::setSkinIconSize(rec, 24);
    ref.toolbars.emplace_back(
        rec, StringKey<score::Toolbar>("RecordPlayback"), Qt::BottomToolBarArea, 215);

    menu.menu()->addSeparator();
    menu.menu()->addAction(m_selecttool);
    menu.menu()->addAction(m_createtool);
    menu.menu()->addAction(m_playtool);
    menu.menu()->addAction(m_splittool);

    ref.actions.add<Actions::SelectTool>(m_selecttool);
    ref.actions.add<Actions::CreateTool>(m_createtool);
    ref.actions.add<Actions::PlayTool>(m_playtool);
    ref.actions.add<Actions::SplitTool>(m_splittool);

    m_parent->context.actions.condition<EnableWhenFocusHasTools>()
        .add<Actions::SelectTool>();
    m_parent->context.actions
        .condition<Process::EnableWhenFocusedProcessIs<SplittableProcess>>()
        .add<Actions::SplitTool>();
    scenario_iface_cond.add<Actions::PlayTool>();
    scenario_proc_cond.add<Actions::CreateTool>();
  }

  // Scale modes
  {
    menu.menu()->addSeparator();
    menu.menu()->addAction(m_lockAction);
    menu.menu()->addAction(m_scaleAction);
    menu.menu()->addAction(m_recordAction);
    menu.menu()->addAction(m_keepAction);

    ref.actions.add<Actions::LockMode>(m_lockAction);
    scenario_proc_cond.add<Actions::LockMode>();

    ref.actions.add<Actions::Scale>(m_scaleAction);
    scenario_doc_cond.add<Actions::Scale>();
  }
}

void ToolMenuActions::setDocument(score::Document* doc)
{
  QObject::disconnect(m_playedConnection);
  if(!m_keepAction)
    return;
  m_keepAction->disconnect(this);
  m_keepAction->setEnabled(false);
  if(!doc)
    return;
  auto tree = doc->context().findPlugin<LocalTree::ScriptableTreeBase>();
  if(!tree)
    return;
  QPointer<LocalTree::ScriptableTreeBase> ptr{tree};
  m_playedConnection = connect(
      tree, &LocalTree::ScriptableTreeBase::playedValuesChanged, this,
      [this, ptr] { m_keepAction->setEnabled(ptr && ptr->hasPlayedValues()); });
  connect(m_keepAction, &QAction::triggered, this, [ptr] {
    if(ptr)
      ptr->keepPlayedValues();
  });
  m_keepAction->setEnabled(tree->hasPlayedValues());
}

void ToolMenuActions::keyReleased(int key)
{
  m_selecttool->trigger();
}

void ToolMenuActions::followModifiers(Qt::KeyboardModifiers mods)
{
  m_parent->editionSettings().setLockHeld(mods & Qt::ShiftModifier);
  m_scaleAction->setChecked(mods & Qt::ControlModifier);
}

bool ToolMenuActions::eventFilter(QObject* watched, QEvent* event)
{
  const auto type = event->type();
  if(type == QEvent::KeyPress || type == QEvent::KeyRelease)
  {
    // Only the modifiers' own keys: a lock or scale set from the toolbar stays
    // until Shift or Ctrl is used. Whether such an event counts its own key in
    // modifiers() depends on the platform: the key says which one changed.
    const auto& ev = static_cast<const QKeyEvent&>(*event);
    Qt::KeyboardModifier changed{};
    switch(ev.key())
    {
      case Qt::Key_Shift:
        changed = Qt::ShiftModifier;
        break;
      case Qt::Key_Control:
        changed = Qt::ControlModifier;
        break;
      default:
        break;
    }
    if(changed != Qt::NoModifier && !ev.isAutoRepeat())
    {
      auto mods = ev.modifiers();
      mods.setFlag(changed, type == QEvent::KeyPress);
      followModifiers(mods);
    }
  }
  return QObject::eventFilter(watched, event);
}

void ToolMenuActions::setExpandMode(ExpandMode mode)
{
  // Full when what is in the box is scaled with it, else empty
  const bool scale = mode == ExpandMode::Scale;
  setIcons(
      m_scaleAction, QStringLiteral(":/icons/scale_content_on.png"),
      scale ? QStringLiteral(":/icons/scale_content_hover.png")
            : QStringLiteral(":/icons/scale_hover.png"),
      QStringLiteral(":/icons/scale_tool_off.png"),
      scale ? QStringLiteral(":/icons/scale_content_disabled.png")
            : QStringLiteral(":/icons/scale_disabled.png"));
  switch(mode)
  {
    case ExpandMode::Scale: {
      if(!m_scaleAction->isChecked())
        m_scaleAction->setChecked(true);
      break;
    }
    case ExpandMode::GrowShrink:
    case ExpandMode::ForceGrow: {
      if(m_scaleAction->isChecked())
        m_scaleAction->setChecked(false);
      break;
    }
    case ExpandMode::CannotExpand:
      break;
      /*
    case ExpandMode::Fixed:
        if(!fixed->isChecked())
            fixed->setChecked(true);
        break;
        */
  }
}
}
