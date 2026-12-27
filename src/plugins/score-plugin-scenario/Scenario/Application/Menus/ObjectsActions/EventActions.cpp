// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "EventActions.hpp"

#include <Process/ProcessContext.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/Event/SetCondition.hpp>
#include <Scenario/Commands/TimeSync/AddTrigger.hpp>
#include <Scenario/Commands/TimeSync/RemoveTrigger.hpp>
#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactoryList.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioSelection.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/actions/MenuManager.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/tools/ObjectMatches.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/Document.hpp>

#include <QAction>
#include <QMenu>
#include <QSet>
#include <QToolBar>

namespace Scenario
{
namespace
{
//! The states of a clip are selected in its full view, which is not focused as
//! a scenario is.
const ScenarioInterface* scenarioOfSelection(const score::DocumentContext& ctx)
{
  for(const auto& obj : ctx.selectionStack.currentSelection())
    if(qobject_cast<const StateModel*>(obj.data())
       || qobject_cast<const EventModel*>(obj.data())
       || qobject_cast<const TimeSyncModel*>(obj.data()))
      if(const auto scenario = dynamic_cast<const ScenarioInterface*>(obj->parent()))
        return scenario;
  return focusedScenarioInterface(ctx);
}
}

EventActions::EventActions(ScenarioApplicationPlugin* parent)
    : m_parent{parent}
    , m_triggerCommandFactory{
          parent->context.interfaces<Command::TriggerCommandFactoryList>()}
{
  if(!parent->context.applicationSettings.gui)
    return;
  using namespace score;

  /// Add Trigger ///
  m_addTrigger = new QAction{tr("Enable trigger"), this};
  connect(m_addTrigger, &QAction::triggered, this, &EventActions::addTriggerToTimeSync);
  m_addTrigger->setEnabled(false);

  score::setHelp(m_addTrigger, tr("Enable trigger"));
  setIcons(
      m_addTrigger, QStringLiteral(":/icons/trigger_on.png"),
      QStringLiteral(":/icons/trigger_hover.png"),
      QStringLiteral(":/icons/trigger_off.png"),
      QStringLiteral(":/icons/trigger_disabled.png"));

  /// Remove Trigger ///
  m_removeTrigger = new QAction{tr("Disable trigger"), this};
  score::setHelp(m_removeTrigger, tr("Remove trigger"));
  connect(
      m_removeTrigger, &QAction::triggered, this,
      &EventActions::removeTriggerFromTimeSync);
  m_removeTrigger->setEnabled(false);

  /// Add Condition ///
  m_addCondition = new QAction{tr("Add Condition"), this};
  connect(m_addCondition, &QAction::triggered, this, &EventActions::addCondition);
  m_addCondition->setEnabled(false);

  score::setHelp(m_addCondition, tr("Add Condition"));
  setIcons(
      m_addCondition, QStringLiteral(":/icons/condition_on.png"),
      QStringLiteral(":/icons/condition_hover.png"),
      QStringLiteral(":/icons/condition_off.png"),
      QStringLiteral(":/icons/condition_disabled.png"));

  /// Remove Condition ///
  m_removeCondition = new QAction{tr("Remove Condition"), this};
  score::setHelp(m_removeCondition, tr("Remove Condition"));
  connect(m_removeCondition, &QAction::triggered, this, &EventActions::removeCondition);
  m_removeCondition->setEnabled(false);
}

void EventActions::makeGUIElements(score::GUIElements& ref)
{
  using namespace score;

  Menu& object = m_parent->context.menus.get().at(Menus::Object());
  object.menu()->addAction(m_addTrigger);
  object.menu()->addAction(m_removeTrigger);
  object.menu()->addAction(m_addCondition);
  object.menu()->addAction(m_removeCondition);

  ref.actions.add<Actions::AddTrigger>(m_addTrigger);
  ref.actions.add<Actions::RemoveTrigger>(m_removeTrigger);
  ref.actions.add<Actions::AddCondition>(m_addCondition);
  ref.actions.add<Actions::RemoveCondition>(m_removeCondition);

  auto& cond
      = m_parent->context.actions.condition<EnableWhenScenarioInterfaceInstantObject>();
  cond.add<Actions::AddTrigger>();
  cond.add<Actions::RemoveTrigger>();
  cond.add<Actions::AddCondition>();
  cond.add<Actions::RemoveCondition>();
}

void EventActions::setupContextMenu(Process::LayerContextMenuManager& ctxm)
{
  using namespace Process;
  Process::LayerContextMenu cm = MetaContextMenu<ContextMenus::EventContextMenu>::make();
  Process::LayerContextMenu st = MetaContextMenu<ContextMenus::StateContextMenu>::make();
  st.functions.push_back(
      [](QMenu& menu, QPoint, QPointF, const Process::LayerContext& ctx) {
    using namespace score;

    auto sel = ctx.context.selectionStack.currentSelection();
    if(sel.empty())
      return;

    if(ossia::any_of(sel, matches<Scenario::StateModel>{}))
    {
      auto submenu = menu.addMenu(tr("State"));
      submenu->setObjectName("State");
    }
  });

  ctxm.insert(std::move(cm));
  ctxm.insert(std::move(st));
}

void EventActions::addTriggerToTimeSync()
{

  auto& ctx = m_parent->currentDocument()->context();
  auto si = scenarioOfSelection(ctx);
  if(!si)
    return;

  auto selectedTimeSyncs = selectedElements(si->getTimeSyncs());

  if(selectedTimeSyncs.empty())
  {
    // take tn from a selected event
    auto selectedEvents = selectedElements(si->getEvents());
    if(selectedEvents.empty())
    {
      auto selectedStates = selectedElements(si->getStates());
      if(!selectedStates.empty())
      {
        auto& tn = Scenario::parentTimeSync(*selectedStates.front(), *si);
        selectedTimeSyncs.push_back(&tn);
      }
      else
      {
        return;
      }
    }
    else
    {
      auto ev = selectedEvents.front();
      auto& tn = Scenario::parentTimeSync(*ev, *si);
      selectedTimeSyncs.push_back(&tn);
    }
  }

  ossia::remove_duplicates(selectedTimeSyncs);

  auto& selectedSync = *selectedTimeSyncs.begin();

  auto cmd = m_triggerCommandFactory.make(
      &Scenario::Command::TriggerCommandFactory::make_addTriggerCommand, *selectedSync);

  if(cmd)
  {
    dispatcher().submit(cmd);
    if(selectedSync->active())
    {
      score::SelectionDispatcher disp{ctx.selectionStack};
      disp.select(*selectedSync);
    }
  }
}

void EventActions::addCondition()
{
  auto si = scenarioOfSelection(m_parent->currentDocument()->context());
  if(!si)
    return;

  auto selectedEvents = selectedElements(si->getEvents());
  if(selectedEvents.empty())
  {
    auto selectedStates = selectedElements(si->getStates());
    if(!selectedStates.empty())
    {
      auto& ev = Scenario::parentEvent(*selectedStates.front(), *si);
      selectedEvents.push_back(&ev);
    }
    else
    {
      return;
    }
  }

  const EventModel& ev = *selectedEvents.front();
  if(!ev.active())
  {
    auto cmd = new Scenario::Command::SetCondition{ev, State::defaultTrueExpression()};
    dispatcher().submit(cmd);
  }
}

void EventActions::removeCondition()
{
  auto si = scenarioOfSelection(m_parent->currentDocument()->context());
  if(!si)
    return;

  auto selectedEvents = selectedElements(si->getEvents());
  if(selectedEvents.empty())
  {
    auto selectedStates = selectedElements(si->getStates());
    if(!selectedStates.empty())
    {
      auto& ev = Scenario::parentEvent(*selectedStates.front(), *si);
      selectedEvents.push_back(&ev);
    }
    else
    {
      return;
    }
  }

  const EventModel& ev = *selectedEvents.front();
  if(ev.active())
  {
    auto cmd = new Scenario::Command::SetCondition{ev, State::Expression{}};
    dispatcher().submit(cmd);
  }
}

void EventActions::removeTriggerFromTimeSync()
{
  auto si = scenarioOfSelection(m_parent->currentDocument()->context());
  if(!si)
    return;

  auto selectedTimeSyncs = selectedElements(si->getTimeSyncs());
  if(selectedTimeSyncs.empty())
  {
    auto selectedEvents = selectedElements(si->getEvents());
    if(selectedEvents.empty())
    {
      auto selectedStates = selectedElements(si->getStates());
      if(selectedStates.empty())
      {
        return;
      }
      else
      {
        auto st = selectedStates.front();
        auto& tn = Scenario::parentTimeSync(*st, *si);
        selectedTimeSyncs.push_back(&tn);
      }
    }
    else
    {
      auto ev = selectedEvents.front();
      auto& tn = Scenario::parentTimeSync(*ev, *si);
      selectedTimeSyncs.push_back(&tn);
    }
  }

  const auto& sync = *selectedTimeSyncs.front();
  if(!sync.active())
    return;

  auto cmd = m_triggerCommandFactory.make(
      &Scenario::Command::TriggerCommandFactory::make_removeTriggerCommand, sync);

  if(cmd)
    dispatcher().submit(cmd);
}

CommandDispatcher<> EventActions::dispatcher()
{
  CommandDispatcher<> disp{m_parent->currentDocument()->context().commandStack};
  return disp;
}
}
