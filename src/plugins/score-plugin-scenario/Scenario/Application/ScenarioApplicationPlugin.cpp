// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioApplicationPlugin.hpp"

#include "Menus/TransportActions.hpp"

#include <Process/ApplicationPlugin.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/Process.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Explorer/Commands/Update/RenameDevice.hpp>
#include <Scenario/Application/Drops/AutomationDropHandler.hpp>
#include <Scenario/Application/Menus/ObjectMenuActions.hpp>
#include <Scenario/Application/Menus/ScenarioContextMenuManager.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Application/ScenarioEditionSettings.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ReplaceAddresses.hpp>
#include <Scenario/Document/CommentBlock/CommentBlockModel.hpp>
#include <Scenario/Document/DisplayedElements/DisplayedElementsPresenter.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/Slot.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Palette/Tool.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioSelection.hpp>

#include <Inspector/InspectorWidgetList.hpp>

#include <score/widgets/HelpInteraction.hpp>
#include <score/actions/Menu.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/IdentifiedObjectMap.hpp>
#include <score/model/Identifier.hpp>
#include <score/plugins/application/GUIApplicationPlugin.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateModel.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateView.hpp>
#include <score/tools/std/Optional.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentPresenter.hpp>
#include <core/document/DocumentView.hpp>
#include <core/presenter/Presenter.hpp>
#include <core/view/CentralViewStack.hpp>
#include <core/view/Window.hpp>

#include <QAction>
#include <QActionGroup>
#include <QMenu>
#include <qnamespace.h>

#include <string.h>
#include <wobjectimpl.h>

W_OBJECT_IMPL(Scenario::ScenarioExecution)
W_OBJECT_IMPL(Scenario::ScenarioApplicationPlugin)
namespace Scenario
{
ScenarioExecution::ScenarioExecution() { }
ScenarioExecution::~ScenarioExecution() { }

void addPlayFromHereActions(QMenu& menu, const IntervalModel& interval, TimeVal date)
{
  auto& ctx = score::IDocument::documentContext(interval);
  auto& exec = ctx.app.guiApplicationPlugin<ScenarioApplicationPlugin>().execution();
  const auto add = [&](const QString& text, const IntervalModel& itv, TimeVal t) {
    return menu.addAction(text, &itv, [&exec, &itv, t = std::max(t, TimeVal::zero())] {
      exec.playIntervalAtDate(const_cast<IntervalModel*>(&itv), t);
    });
  };
  add(QObject::tr("Play from here"), interval, date);
  auto& root = score::IDocument::get<ScenarioDocumentModel>(ctx.document).baseInterval();
  if(&interval == &root)
    return;
  const auto there = dateInParent(interval, date, root);
  add(QObject::tr("Play the score from here"), root, there.value_or(TimeVal::zero()))
      ->setEnabled(there.has_value());
}
void test_parse_expr_full();

ScenarioApplicationPlugin::ScenarioApplicationPlugin(
    const score::GUIApplicationContext& ctx)
    : GUIApplicationPlugin{ctx}
{
  auto app = QCoreApplication::instance();
  if(auto guiapp = qobject_cast<QGuiApplication*>(app))
  {
    connect(
        guiapp, &QGuiApplication::applicationStateChanged, this,
        [&](Qt::ApplicationState st) { editionSettings().setDefault(); });
  }

  auto& addresses = Explorer::DeviceAddresses::instance();
  addresses.used = [](const score::DocumentContext& ctx, const QString& device) {
    return usesAddresses(ctx, State::Address{device, {}});
  };
  addresses.replace = [](const score::DocumentContext& ctx, const QString& before,
                         const QString& after,
                         const Explorer::DeviceAddresses::Edit& rename) {
    Command::Macro m{new Command::ReplaceAddresses, ctx};
    rename([&](score::Command* cmd) { m.submit(cmd); });
    auto all = ctx.document.findChildren<QObject*>();
    m.findAndReplace(
        {all.data(), std::size_t(all.size())}, State::Address{before, {}},
        State::Address{after, {}});
  };

  // Register conditions for the actions enablement
  using namespace score;
  using namespace Process;
  ctx.actions.onFocusChange(
      std::make_shared<EnableWhenFocusedProcessIs<ProcessModel>>());
  ctx.actions.onFocusChange(
      std::make_shared<EnableWhenFocusedProcessIs<ScenarioInterface>>());
  ctx.actions.onFocusChange(
      std::make_shared<EnableWhenFocusedProcessIs<SplittableProcess>>());
  ctx.actions.onFocusChange(std::make_shared<EnableWhenFocusHasTools>());
  ctx.actions.onDocumentChange(
      std::make_shared<EnableWhenDocumentIs<ScenarioDocumentModel>>());

  ctx.actions.onSelectionChange(
      std::make_shared<EnableWhenSelectionContains<IntervalModel>>());
  ctx.actions.onSelectionChange(
      std::make_shared<EnableWhenSelectionContains<EventModel>>());
  ctx.actions.onSelectionChange(
      std::make_shared<EnableWhenSelectionContains<StateModel>>());
  ctx.actions.onSelectionChange(
      std::make_shared<EnableWhenSelectionContains<TimeSyncModel>>());

  auto on_sm = std::make_shared<EnableWhenScenarioModelObject>();
  ctx.actions.onSelectionChange(on_sm);
  ctx.actions.onFocusChange(on_sm);
  auto on_instant_si = std::make_shared<EnableWhenScenarioInterfaceInstantObject>();
  ctx.actions.onSelectionChange(on_instant_si);
  ctx.actions.onFocusChange(on_instant_si);
  auto on_si = std::make_shared<EnableWhenScenarioInterfaceObject>();
  ctx.actions.onSelectionChange(on_si);
  ctx.actions.onFocusChange(on_si);

  if(context.applicationSettings.gui)
  {
    auto& proc = context.applicationPlugin<Process::ApplicationPlugin>();
    m_objectActions.setupContextMenu(proc.m_layerCtxMenuManager);

    {
      // Dataflow
      m_showCables = new QAction{this};
      m_showCables->setCheckable(true);
      m_showCables->setChecked(true);
      setIcons(
          m_showCables, QStringLiteral(":/icons/show_cables_on.png"),
          QStringLiteral(":/icons/show_cables_hover.png"),
          QStringLiteral(":/icons/show_cables_off.png"),
          QStringLiteral(":/icons/show_cables_disabled.png"));
      connect(m_showCables, &QAction::toggled, this, [this](bool c) {
        auto doc = this->currentDocument();
        if(doc)
        {
          Dataflow::CableItem::g_cables_enabled = c;

          ScenarioDocumentPresenter* plug
              = score::IDocument::try_get<ScenarioDocumentPresenter>(*doc);
          if(plug)
          {
            for(const auto& port : plug->context().dataflow.ports())
            {
              if(port.second)
                port.second->resetPortVisible();
            }

            for(auto& cable : plug->context().dataflow.cables())
            {
              if(cable.second)
                cable.second->check();
            }
          }
        }
      });
    }

  {
    // Dataflow
    m_autoScroll = new QAction{this};
    m_autoScroll->setObjectName("AutoScroll");
    m_autoScroll->setCheckable(true);
    m_autoScroll->setChecked(false);
    /*
    setIcons(
          m_autoScroll,
          QStringLiteral(":/icons/show_cables_on.png"),
          QStringLiteral(":/icons/show_cables_hover.png"),
          QStringLiteral(":/icons/show_cables_off.png"),
          QStringLiteral(":/icons/show_cables_disabled.png"));
    */
    // TODO initialize new document correctly
    connect(m_autoScroll, &QAction::toggled, this, [this](bool c) {
      for(auto doc : this->context.documents.documents())
      {
        if(doc)
        {
          ScenarioDocumentPresenter* plug
              = score::IDocument::try_get<ScenarioDocumentPresenter>(*doc);
          if(plug)
          {
            plug->setAutoScroll(c);
          }
        }
      }
    });
  }

  {
    // Fold / unfold intervals
    m_foldIntervals = new QAction{this};
    connect(m_foldIntervals, &QAction::triggered, this, [this] {
      auto doc = this->currentDocument();
      if(!doc)
        return;
      auto scenario = focusedScenarioInterface(doc->context());
      if(!scenario)
        return;
      for(IntervalModel& itv : scenario->getIntervals())
      {
        itv.setSmallViewVisible(false);
      }
    });
    m_unfoldIntervals = new QAction{this};
    connect(m_unfoldIntervals, &QAction::triggered, this, [this] {
      auto doc = this->currentDocument();
      if(!doc)
        return;
      auto scenario = focusedScenarioInterface(doc->context());
      if(!scenario)
        return;
      for(IntervalModel& itv : scenario->getIntervals())
      {
        itv.setSmallViewVisible(true);
      }
    });
  }

  {
    m_levelUp = new QAction{this};
    connect(m_levelUp, &QAction::triggered, this, [this] {
      auto doc = this->currentDocument();
      if(!doc)
        return;

      ScenarioDocumentPresenter* pres
          = IDocument::presenterDelegate<ScenarioDocumentPresenter>(*doc);
      if(!pres)
        return;
      pres->goUpToInterval();
    });
  }

  {
    // Timeline | Nodes for the current document, as its header's selector
    // As a click on the selector: the score comes back if another view
    // (a code editor...) is shown
    const auto setNodal = [this](bool nodal) {
      auto doc = this->currentDocument();
      if(!doc)
        return;
      auto pres = IDocument::try_presenterDelegate<ScenarioDocumentPresenter>(*doc);
      if(!pres)
        return;
      if(auto view = doc->view())
        view->centralViews().showView(view->centralViews().mainView());
      pres->setNodalMode(nodal);
    };
    auto group = new QActionGroup{this};
    m_timelineView = new QAction{this};
    m_timelineView->setCheckable(true);
    m_timelineView->setChecked(true);
    m_nodesView = new QAction{this};
    m_nodesView->setCheckable(true);
    group->addAction(m_timelineView);
    group->addAction(m_nodesView);
    connect(m_timelineView, &QAction::triggered, this, [setNodal] { setNodal(false); });
    connect(m_nodesView, &QAction::triggered, this, [setNodal] { setNodal(true); });

    m_switchView = new QAction{this};
    connect(m_switchView, &QAction::triggered, this, [this, setNodal] {
      if(auto doc = this->currentDocument())
        if(auto pres = IDocument::try_presenterDelegate<ScenarioDocumentPresenter>(*doc))
          setNodal(!pres->isNodal());
    });
  }
  }
}

void ScenarioApplicationPlugin::initialize()
{
  // Needs a delayed init because it scans all the registered factories
  {
    auto& droppers = context.interfaces<Scenario::DropHandlerList>();
    auto dropper = (DropProcessInScenario*)droppers.get(
        DropProcessInScenario::static_concreteKey());
    SCORE_ASSERT(dropper);
    dropper->init();
  }

  // Add a default factory for process inspectors, after everything else is
  // done
  {
    auto& pw = const_cast<Inspector::InspectorWidgetList&>(
        context.interfaces<Inspector::InspectorWidgetList>());

    class DefaultInspectorWidgetDelegateFactory final
        : public Process::InspectorWidgetDelegateFactory
    {
      SCORE_CONCRETE("07c0f07b-f996-4aa9-88b9-664486ddbb00")
    private:
      QWidget* makeProcess(
          const Process::ProcessModel& process, const score::DocumentContext& doc,
          QWidget* parent) const override
      {
        return wrap(const_cast<Process::ProcessModel&>(process), doc, nullptr, parent);
      }

      bool matchesProcess(const Process::ProcessModel& process) const override
      {
        return true;
      }
    };

    pw.insert(std::make_unique<DefaultInspectorWidgetDelegateFactory>());
  }
}

auto ScenarioApplicationPlugin::makeGUIElements() -> GUIElements
{
  using namespace score;
  GUIElements e;

  m_objectActions.makeGUIElements(e);
  m_toolActions.makeGUIElements(e);
  m_transportActions.makeGUIElements(e);

  // Dataflow
  auto& actions = e.actions;
  actions.add<Actions::ShowCables>(m_showCables);
  // With its keys, which adding it sets
  score::setHelp(
      m_showCables, score::withShortcut(tr("Show cables"), m_showCables->shortcut()),
      score::withShortcut(tr("Show cables"), m_showCables->shortcut())
          + tr("\nShow the cables and the ports, in every document."));
  actions.add<Actions::AutoScroll>(m_autoScroll);
  actions.add<Actions::FoldIntervals>(m_foldIntervals);
  actions.add<Actions::UnfoldIntervals>(m_unfoldIntervals);
  actions.add<Actions::LevelUp>(m_levelUp);
  actions.add<Actions::TimelineView>(m_timelineView);
  actions.add<Actions::NodesView>(m_nodesView);
  actions.add<Actions::SwitchView>(m_switchView);
  score::setHelp(
      m_timelineView, score::withShortcut(tr("Timeline"), m_timelineView->shortcut()),
      score::withShortcut(tr("Timeline"), m_timelineView->shortcut())
          + tr("\nThe shown interval in time: its processes as layers, one above the "
               "other."));
  score::setHelp(
      m_nodesView, score::withShortcut(tr("Nodes"), m_nodesView->shortcut()),
      score::withShortcut(tr("Nodes"), m_nodesView->shortcut())
          + tr("\nThe shown interval's processes as nodes, joined by their cables."));
  score::setHelp(
      m_switchView,
      score::withShortcut(tr("Switch between timeline and nodes"), m_switchView->shortcut()),
      score::withShortcut(tr("Switch between timeline and nodes"), m_switchView->shortcut())
          + tr("\nFrom the timeline to the nodes, or back."));

  score::Menu& menu = context.menus.get().at(score::Menus::View());
  menu.menu()->addAction(m_timelineView);
  menu.menu()->addAction(m_nodesView);
  menu.menu()->addAction(m_switchView);
  menu.menu()->addSeparator();
  menu.menu()->addAction(m_showCables);
  menu.menu()->addAction(m_autoScroll);
  menu.menu()->addAction(m_foldIntervals);
  menu.menu()->addAction(m_unfoldIntervals);
  menu.menu()->addAction(m_levelUp);

  return e;
}

ScenarioApplicationPlugin::~ScenarioApplicationPlugin() = default;

void ScenarioApplicationPlugin::on_presenterDefocused(Process::LayerPresenter* pres)
{
  // We set the currently focused view model to a "select" state
  // to prevent problems. The Split tool goes from a track to another one: it is
  // left when what has the focus cannot be split.
  if(editionSettings().tool() != Scenario::Tool::Split)
    editionSettings().setDefault();

  disconnect(m_contextMenuConnection);
  disconnect(m_keyPressConnection);
  disconnect(m_keyReleaseConnection);
}

void ScenarioApplicationPlugin::on_presenterFocused(Process::LayerPresenter* pres)
{
  // Generic stuff
  disconnect(m_contextMenuConnection);
  disconnect(m_keyPressConnection);
  disconnect(m_keyReleaseConnection);
  if(!pres)
    return;

  // A node opens the menu of its layer itself
  if(!qobject_cast<Process::NodeItem*>(pres->parent()))
  {
    // If a layer is right-clicked,
    // this is called and will create a context menu with slot & process
    // information.
    m_contextMenuConnection = QObject::connect(
        pres, &Process::LayerPresenter::contextMenuRequested, this,
        [this, pres](const QPoint& pos, const QPointF& pt2) {
      auto& proc = context.applicationPlugin<Process::ApplicationPlugin>();
      QMenu menu(qApp->activeWindow());
      pres->fillContextMenu(menu, pos, pt2, proc.m_layerCtxMenuManager);
      score::showHelpOfEntries(menu);
      menu.exec(pos);
      menu.close();
        });
  }

  auto s_pres = dynamic_cast<ScenarioPresenter*>(pres);
  if(s_pres)
  {
    m_keyPressConnection = connect(
        s_pres, &ScenarioPresenter::keyPressed, this,
        &ScenarioApplicationPlugin::keyPressed);

    m_keyReleaseConnection = connect(
        s_pres, &ScenarioPresenter::keyReleased, this,
        &ScenarioApplicationPlugin::keyReleased);

    auto& select_act = context.actions.action<Actions::SelectTool>();
    select_act.action()->trigger();
  }
}

void ScenarioApplicationPlugin::on_documentChanged(
    score::Document* olddoc, score::Document* newdoc)
{
  using namespace score;
  // TODO the context menu connection should be reviewed, too.
  this->disconnect(m_focusConnection);
  this->disconnect(m_defocusConnection);

  m_editionSettings.setDefault();
  m_editionSettings.setExecution(false);
  m_toolActions.setDocument(newdoc);

  // The View menu's Timeline | Nodes follow the current document
  QObject::disconnect(m_viewModeConnection);
  if(newdoc && m_timelineView)
  {
    if(auto pres = IDocument::try_presenterDelegate<ScenarioDocumentPresenter>(*newdoc))
    {
      const auto follow = [this](bool nodal) {
        (nodal ? m_nodesView : m_timelineView)->setChecked(true);
      };
      follow(pres->isNodal());
      m_viewModeConnection
          = connect(pres, &ScenarioDocumentPresenter::viewModeChanged, this, follow);
    }
  }

  if(!newdoc)
  {
    m_transportActions.setStartSync(nullptr);
    return;
  }

  // Load cables
  auto& model
      = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(*newdoc);

  // FIXME : this causes problems when we are reloading from a loaded document
  // as the commands are executed before the cables are reloaded
  model.finishLoading();
  // TODO do this on restore

  // Setup ui
  if(!newdoc->context().app.mainWindow)
    return;

  if(auto pres = score::IDocument::try_presenterDelegate<ScenarioDocumentPresenter>(*newdoc))
  {
    m_transportActions.setLocalPlayShown(
        pres->displayedElements.initialized()
        && &pres->displayedInterval() != &model.baseInterval());
    m_transportActions.setStartSync(
        pres->displayedElements.initialized() ? &pres->displayedElements.startTimeSync()
                                              : nullptr);
  }
  else
  {
    m_transportActions.setLocalPlayShown(false);
    m_transportActions.setStartSync(nullptr);
  }

  auto focusManager = processFocusManager();

  if(!focusManager)
    return;

  m_focusConnection = connect(
      focusManager, &Process::ProcessFocusManager::sig_focusedPresenter, this,
      &ScenarioApplicationPlugin::on_presenterFocused);
  m_defocusConnection = connect(
      focusManager, &Process::ProcessFocusManager::sig_defocusedPresenter, this,
      &ScenarioApplicationPlugin::on_presenterDefocused);

  if(focusManager->focusedPresenter())
  {
    // Used when switching between documents
    on_presenterFocused(focusManager->focusedPresenter());
  }
  else
  {
    // We focus by default the first process of the interval in full view
    // we're in
    if(auto pres = IDocument::presenterDelegate<ScenarioDocumentPresenter>(*newdoc))
    {
      pres->focusFrontProcess();
    }
  }

  // Finally we focus the View widget.
  if(auto v = newdoc->view())
  {
    auto bev = dynamic_cast<ScenarioDocumentView*>(&v->viewDelegate());
    if(bev)
      bev->view().setFocus();
  }
}

void ScenarioApplicationPlugin::on_activeWindowChanged()
{
  editionSettings().setDefault(); // NOTE maybe useless now ?
}

ScenarioPresenter* ScenarioApplicationPlugin::focusedPresenter() const
{
  if(auto focusManager = processFocusManager())
  {
    return dynamic_cast<ScenarioPresenter*>(focusManager->focusedPresenter());
  }
  return nullptr;
}

void ScenarioApplicationPlugin::on_initDocument(score::Document& doc) { }

void ScenarioApplicationPlugin::on_createdDocument(score::Document& doc) { }

void ScenarioApplicationPlugin::prepareNewDocument()
{
  if(context.applicationSettings.gui)
  {
    auto& stop_action = context.actions.action<Actions::Stop>();
    stop_action.action()->trigger();
  }
}

Process::ProcessFocusManager* ScenarioApplicationPlugin::processFocusManager() const
{
  if(auto doc = currentDocument())
  {
    if(auto pres = doc->presenter())
    {
      auto bem = dynamic_cast<ScenarioDocumentPresenter*>(pres->presenterDelegate());
      if(bem)
      {
        return &bem->focusManager();
      }
    }
  }

  return nullptr;
}
}

namespace Scenario
{
ExpandMode pasteExpandMode(const score::DocumentContext& ctx)
{
  if(auto* plug
     = score::GUIAppContext().findGuiApplicationPlugin<ScenarioApplicationPlugin>())
    if(plug->editionSettings().expandMode() == ExpandMode::Scale)
      return ExpandMode::Scale;
  return ExpandMode::GrowShrink;
}
}
