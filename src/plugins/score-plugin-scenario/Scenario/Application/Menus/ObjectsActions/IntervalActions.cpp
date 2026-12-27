// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "IntervalActions.hpp"

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/Cohesion/CreateCurves.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/CreateProcessInNewSlot.hpp>
#include <Scenario/Commands/Scenario/HideRackInViewModel.hpp>
#include <Scenario/Commands/Scenario/ShowRackInViewModel.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Inspector/Scene/SceneLevelWidget.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/actions/MenuManager.hpp>
#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/StringFactoryKeySerialization.hpp>
#include <score/selection/Selectable.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAction>
#include <QMainWindow>
#include <QMenu>
#include <QPointer>
#include <QToolBar>

#include <utility>
#include <vector>
namespace Scenario
{
// TODO you're better than this
auto selectedIntervalsInCurrentDocument(const score::GUIApplicationContext& appContext);
auto selectedIntervalsInCurrentDocument(const score::GUIApplicationContext& appContext)
{
  QList<const Scenario::IntervalModel*> selected_elements;
  auto doc = appContext.documents.currentDocument();
  if(!doc)
    return selected_elements;

  auto sel = doc->selectionStack().currentSelection();
  for(auto obj : sel)
  {
    if(auto casted_obj = dynamic_cast<const Scenario::IntervalModel*>(obj.data()))
    {
      selected_elements.push_back(casted_obj);
    }
  }

  return selected_elements;
}

IntervalActions::IntervalActions(ScenarioApplicationPlugin* parent)
    : m_parent{parent}
{
  if(!parent->context.applicationSettings.gui)
    return;
  const auto& appContext = parent->context;

  m_addProcess = new QAction{tr("Add Process in interval"), this};
  score::setHelp(
      m_addProcess,
      tr("Add a process\nIn the selected interval. Pressing Tab in the score does it too."));
  connect(m_addProcess, &QAction::triggered, [&]() {
    if(selectedIntervalsInCurrentDocument(appContext).isEmpty())
      return;

    pickProcess(
        appContext, Process::ProcessFlags::SupportsTemporal,
        [this](const Library::PickedProcess& p) { addProcessInInterval(p); });
  });

  m_showRacks = new QAction{tr("Show Racks"), this};
  score::setHelp(m_showRacks, tr("Show racks"));
  connect(m_showRacks, &QAction::triggered, this, &IntervalActions::on_showRacks);

  m_hideRacks = new QAction{tr("Hide Racks"), this};
  score::setHelp(m_hideRacks, tr("Hide racks"));
  connect(m_hideRacks, &QAction::triggered, this, &IntervalActions::on_hideRacks);

  m_toggleRacks = new QAction{tr("Show or hide processes"), this};
  score::setHelp(
      m_toggleRacks,
      tr("Show or hide processes\nHides those of the selected intervals, or shows them "
         "if all are hidden."));
  connect(m_toggleRacks, &QAction::triggered, this, &IntervalActions::on_toggleRacks);
}

IntervalActions::~IntervalActions() { }

void IntervalActions::makeGUIElements(score::GUIElements& ref)
{
  using namespace score;

  Menu& object = m_parent->context.menus.get().at(Menus::Object());
  object.menu()->addAction(m_addProcess);
  object.menu()->addAction(m_showRacks);
  object.menu()->addAction(m_hideRacks);
  object.menu()->addAction(m_toggleRacks);

  ref.actions.add<Actions::AddProcess>(m_addProcess);
  ref.actions.add<Actions::ShowRacks>(m_showRacks);
  ref.actions.add<Actions::HideRacks>(m_hideRacks);
  ref.actions.add<Actions::ToggleRacks>(m_toggleRacks);

  auto& cond
      = m_parent->context.actions
            .condition<score::EnableWhenSelectionContains<Scenario::IntervalModel>>();
  cond.add<Actions::AddProcess>();
  cond.add<Actions::ShowRacks>();
  cond.add<Actions::HideRacks>();
  cond.add<Actions::ToggleRacks>();
}

void IntervalActions::setupContextMenu(Process::LayerContextMenuManager& ctxm)
{
  using namespace Process;
  Process::LayerContextMenu cm
      = MetaContextMenu<ContextMenus::IntervalContextMenu>::make();

  cm.functions.push_back(
      [this](QMenu& menu, QPoint, QPointF, const Process::LayerContext& ctx) {
    using namespace score;
    auto sel = ctx.context.selectionStack.currentSelection();
    if(sel.empty())
      return;

    auto selectedIntervals = filterSelectionByType<IntervalModel>(sel);

    if(selectedIntervals.size() >= 1)
    {
      auto cstrSubmenu = menu.addMenu(tr("Interval"));
      cstrSubmenu->setObjectName("Interval");
      if(m_addProcess)
      {
        cstrSubmenu->addAction(m_addProcess);
      }
      cstrSubmenu->addAction(m_showRacks);
      cstrSubmenu->addAction(m_hideRacks);
      cstrSubmenu->addAction(m_toggleRacks);

      std::vector<QPointer<const IntervalModel>> nested;
      nested.reserve(selectedIntervals.size());
      for(const IntervalModel* itv : selectedIntervals)
        if(!itv->graphal() && itv->parent() && closestParentInterval(itv->parent()))
          nested.emplace_back(itv);
      if(!nested.empty())
        addSceneLevels(
            *cstrSubmenu->addMenu(tr("Scenes")), std::move(nested), ctx.context);
    }
  });

  ctxm.insert(std::move(cm));
}

void IntervalActions::addProcessInInterval(const Library::PickedProcess& picked)
{
  auto selectedIntervals = selectedIntervalsInCurrentDocument(m_parent->context);
  if(selectedIntervals.isEmpty())
    return;

  using namespace Scenario::Command;

  addPickedProcessAndSelect(
      m_parent->currentDocument()->context(), new AddProcessInNewSlot,
      **selectedIntervals.begin(), picked);
}

void IntervalActions::on_showRacks()
{
  if(auto doc = m_parent->currentDocument())
  {
    auto selected_intervals = filterSelectionByType<IntervalModel>(
        doc->context().selectionStack.currentSelection());
    for(const IntervalModel* c : selected_intervals)
    {
      if(!c->processes.empty())
        const_cast<IntervalModel*>(c)->setSmallViewVisible(true);
    }
  }
}

void IntervalActions::on_hideRacks()
{
  if(auto doc = m_parent->currentDocument())
  {
    auto selected_intervals = filterSelectionByType<IntervalModel>(
        doc->context().selectionStack.currentSelection());
    for(const IntervalModel* c : selected_intervals)
    {
      if(!c->processes.empty())
        const_cast<IntervalModel*>(c)->setSmallViewVisible(false);
    }
  }
}

void IntervalActions::on_toggleRacks()
{
  const auto doc = m_parent->currentDocument();
  if(!doc)
    return;

  const auto selected_intervals = filterSelectionByType<IntervalModel>(
      doc->context().selectionStack.currentSelection());
  const bool shown = ossia::any_of(selected_intervals, [](const IntervalModel* c) {
    return !c->processes.empty() && c->smallViewVisible();
  });
  if(shown)
    on_hideRacks();
  else
    on_showRacks();
}

}
