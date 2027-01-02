// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "StatePresenter.hpp"

#include "StateModel.hpp"

#include <State/Message.hpp>
#include <State/MessageListSerialization.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/Drops/AutomationDropHandler.hpp>
#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/DropProcessOnState.hpp>
#include <Scenario/Application/Drops/PresetDrop.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/State/SnapshotProcess.hpp>
#include <Scenario/Document/Event/ExecutionStatus.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Library/Snippets.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/model/IdentifiedObject.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/Selectable.hpp>
#include <score/serialization/MimeVisitor.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QPointer>
#include <QUrl>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::StatePresenter)
namespace Scenario
{
StatePresenter::StatePresenter(
    const StateModel& model, const score::DocumentContext& ctx,
    QGraphicsItem* parentview, QObject* parent)
    : QObject{parent}
    , m_model{model}
    , m_view{new StateView{*this, parentview}}
    , m_ctx{ctx}
{
  // The scenario catches this :
  con(m_model.selection, &Selectable::changed, m_view, &StateView::setSelected);
  // It may be made anew while its state is selected
  if(m_model.selection.get())
    m_view->setSelected(true);

  con(m_model, &StateModel::sig_statesUpdated, this, &StatePresenter::updateStateView);

  con(m_model, &StateModel::statusChanged, m_view, &StateView::setStatus);

  if(auto tree = ctx.findPlugin<LocalTree::ScriptableTreeBase>())
  {
    m_view->setEmphasized(tree->emphasized(model));
    con(*tree, &LocalTree::ScriptableTreeBase::emphasisChanged, this,
        [this, tree] { m_view->setEmphasized(tree->emphasized(m_model)); });
    // The presenter can be deleted later than its state
    con(*tree, &LocalTree::ScriptableTreeBase::referencesChanged, this,
        [this, model = QPointer<const StateModel>{&model}](QObject* referrer) {
      if(model && (!referrer || referrer == model.data()))
      {
        updateBrokenReferences();
        updateScene();
      }
    });
  }
  m_view->setStatus(m_model.status());

  connect(m_view, &StateView::startCreateMode, this, [=] {
    auto& plug = score::GUIAppContext()
                     .guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>();
    plug.editionSettings().setTool(Scenario::Tool::Create);
  });
  connect(m_view, &StateView::startCreateGraphalMode, this, [=] {
    auto& plug = score::GUIAppContext()
                     .guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>();
    plug.editionSettings().setTool(Scenario::Tool::CreateGraph);
  });
  connect(m_view, &StateView::startCreateSequence, this, [=] {
    auto& plug = score::GUIAppContext()
                     .guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>();
    plug.editionSettings().setTool(Scenario::Tool::CreateSequence);
  });
  connect(m_view, &StateView::dropReceived, this, &StatePresenter::handleDrop);

  model.stateProcesses.added.connect<&StatePresenter::on_processAdded>(this);
  model.stateProcesses.removed.connect<&StatePresenter::on_processRemoved>(this);
  updateStateView();
}

StatePresenter::~StatePresenter() { }

const Id<StateModel>& StatePresenter::id() const
{
  return m_model.id();
}

StateView* StatePresenter::view() const
{
  return m_view;
}

const StateModel& StatePresenter::model() const
{
  return m_model;
}

void StatePresenter::select() const
{
  score::SelectionDispatcher disp{m_ctx.selectionStack};
  disp.select(m_model);
}

bool StatePresenter::isSelected() const
{
  return m_model.selection.get();
}

void StatePresenter::handleDrop(const QMimeData& mime)
{
  // If the mime data has states in it we can handle it.
  const auto& fmt = mime.formats();
  if(fmt.contains(score::mime::messagelist()))
  {
    Mime<State::MessageList>::Deserializer des{mime};
    State::MessageList ml = des.deserialize();

    auto cmd = new Command::AddMessagesToState{m_model, ml};

    CommandDispatcher<>{m_ctx.commandStack}.submit(cmd);
  }
  else if(fmt.contains(score::mime::port()))
  {
    if(auto item = Dataflow::PortItem::clickedPort)
      if(auto control = qobject_cast<const Process::ControlInlet*>(&item->port()))
        if(score::IDocument::try_documentFromObject(*control) == &m_ctx.document)
          Command::snapshotControlInState(m_model, *control, m_ctx);
  }
  else if(fmt.contains(score::mime::layerdata()))
  {
    auto json = readJson(mime.data(score::mime::layerdata()));
    auto processes = draggedProcesses(json, m_ctx);
    if(processes.empty() && !draggedCopy(json) && json.HasMember("Path"))
    {
      const auto path = JsonValue{json["Path"]}.to<Path<Process::ProcessModel>>();
      if(auto proc = path.try_find(m_ctx))
        processes.push_back(proc);
    }
    if(!processes.empty())
      if(auto choice = choosePresetDrop(processes, false))
        Command::snapshotProcessesInState(
            m_model, processes, m_ctx, *choice == PresetDrop::ControlsAndState);
  }
  else if(mime.hasUrls())
  {
    auto scenario = dynamic_cast<ScenarioPresenter*>(parent());
    if(ossia::all_of(mime.urls(), [](const QUrl& u) {
         return QFileInfo{u.toLocalFile()}.suffix() == "cues";
       }))
    {
      State::MessageList ml;
      for(const auto& u : mime.urls())
      {
        auto path = u.toLocalFile();
        if(QFile f{path}; f.open(QIODevice::ReadOnly))
        {
          ossia::insert_at_end(
              ml, JsonValue{readJson(f.readAll())}.to<State::MessageList>());
        }
      }
      if(!ml.empty())
      {
        auto cmd = new Command::AddMessagesToState{m_model, ml};
        CommandDispatcher<>{m_ctx.commandStack}.submit(cmd);
      }
    }
    else if(scenario && ossia::all_of(mime.urls(), [](const QUrl& u) {
              return QFileInfo{u.toLocalFile()}.suffix() == "layer";
            }))
    {
      if(m_model.nextInterval())
        return;

      auto path = mime.urls().first().toLocalFile();
      const auto& ctx = scenario->context().context;
      if(const auto json = readContentFile(path, ctx); json.IsObject())
      {
        Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};

        // Create a box.
        const Scenario::ProcessModel& scenar = scenario->model();

        const TimeVal t = TimeVal::fromMsecs(json["Duration"].GetDouble());

        auto& interval = m.createIntervalAfter(
            scenar, m_model.id(), Scenario::Point{t, m_model.heightPercentage()});

        if(DropLayerInInterval::perform(interval, ctx, m, json))
          m.commit();
      }
    }
    else if(auto scenar = qobject_cast<Scenario::ProcessModel*>(m_model.parent()))
    {
      DropProcessOnState{}.drop(this->m_model, *scenar, mime, m_ctx);
    }
  }
  else
  {
    if(auto scenar = qobject_cast<Scenario::ProcessModel*>(m_model.parent()))
    {
      DropProcessOnState{}.drop(this->m_model, *scenar, mime, m_ctx);
    }
  }
}

void StatePresenter::on_processAdded(const Process::ProcessModel&)
{
  updateStateView();
}
void StatePresenter::on_processRemoved(const Process::ProcessModel&)
{
  updateStateView();
}

void StatePresenter::updateStateView()
{
  m_view->setContainMessage(m_model.messages().rootNode().hasChildren());
  updateBrokenReferences();
  updateScene();
  m_view->setContainProcess(!m_model.stateProcesses.empty());
}

namespace
{
struct LaunchedScene
{
  const IntervalModel* interval{};
  const Process::Scene* scene{};
};

//! By the first of its messages which goes to the scenes of an interval
LaunchedScene launchedScene(const StateModel& state, const score::DocumentContext& ctx)
{
  LaunchedScene res;
  const auto look = [&](const auto& self, const Process::MessageNode& n) -> bool {
    if(n.values.userValue)
      if(auto itv = launchedInterval(Process::address(n).address, ctx))
        if(auto s = itv->scenes())
        {
          res = {itv, s->find(*n.values.userValue)};
          return true;
        }
    return ossia::any_of(n, [&](const Process::MessageNode& c) { return self(self, c); });
  };
  look(look, state.messages().rootNode());
  return res;
}

bool hasBrokenReferences(const StateModel& state, const score::DocumentContext& ctx)
{
  const auto broken = [&](const auto& self, const Process::MessageNode& n) -> bool {
    if(n.values.userValue && LocalTree::broken(Process::address(n).address, ctx))
      return true;
    return ossia::any_of(n, [&](const Process::MessageNode& c) { return self(self, c); });
  };
  return broken(broken, state.messages().rootNode());
}
}

QColor messagesColor(const StateModel& state, const score::DocumentContext& ctx)
{
  if(hasBrokenReferences(state, ctx))
    return score::Skin::instance().Warn2.color();
  if(const auto scene = launchedScene(state, ctx).scene)
    return scene->color.getBrush().color();
  return Process::Style::instance().StateOutline().color();
}

void StatePresenter::updateScene()
{
  QObject::disconnect(m_scenes);
  const auto [itv, scene] = launchedScene(m_model, m_ctx);
  if(itv)
    m_scenes = connect(
        itv, &IntervalModel::scenesChanged, this,
        [this, model = QPointer<const StateModel>{&m_model}] {
      if(model)
        updateScene();
    });
  if(scene)
    m_view->setScene(
        Process::sceneText(*itv->scenes(), scene->id), &scene->color.getBrush().main);
  else
    m_view->setScene({}, nullptr);
}

void StatePresenter::updateBrokenReferences()
{
  m_view->setBrokenReferences(hasBrokenReferences(m_model, m_ctx));
}
}
