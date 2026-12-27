#include "ScenarioEditor.hpp"
#include <Scenario/Application/ScenarioEditionSettings.hpp>

#include <Process/Dataflow/CableCopy.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Effect/EffectLayer.hpp>
#include <Scenario/Commands/Interval/CreateProcessInNewSlot.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/InsertContentInInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateCommentBlock.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateEvent_State.hpp>
#include <Scenario/Commands/Scenario/PasteAnchors.hpp>
#include <Scenario/Commands/Scenario/ScenarioPaste.hpp>
#include <Scenario/Commands/Scenario/ScenarioPasteElements.hpp>
#include <Scenario/Commands/Scene/SceneProcessCommands.hpp>
#include <Scenario/Commands/State/RemoveStateProcess.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioGlobalCommandManager.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/Outputs.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/model/path/ObjectIdentifier.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/tools/SafeCast.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QClipboard>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QLineF>

#include <algorithm>

namespace Scenario
{

bool ScenarioEditor::copy(
    JSONReader& r, const Selection& s, const score::DocumentContext& ctx)
{
  if(auto si = focusedScenarioInterface(ctx))
  {
    Scenario::copySelectedElementsToJson(r, *const_cast<ScenarioInterface*>(si), ctx);
    return true;
  }
  else
  {
    return Scenario::copySelectedProcesses(r, ctx);
  }
  return false;
}

std::vector<ObjectPath> loadCopiedProcesses(
    Scenario::Command::Macro& m, const Scenario::IntervalModel& interval,
    const rapidjson::Value& copy, std::vector<std::pair<int32_t, int32_t>>& proc_id_map,
    const score::DocumentContext& ctx)
{
  std::vector<ObjectPath> pasted;
  auto proc_it = copy.FindMember("Processes");
  if(proc_it == copy.MemberEnd() || !proc_it->value.IsArray())
    return pasted;
  const auto processes = proc_it->value.GetArray();

  if(hasAnchors(proc_it->value))
  {
    // The anchors are remapped on instances of the copies
    ProcessesBeingCopied copied{processes, interval, ctx};
    copied.remapAnchors(copy, interval, ctx);
    std::vector<Scenario::Command::DuplicateOnlyProcessToInterval*> loads;
    for(std::size_t i = 0; i < copied.processes.size(); i++)
    {
      auto proc = copied.processes[i];
      for(auto port : proc->findChildren<Process::Port*>())
        while(!port->cables().empty())
          port->removeCable(port->cables().back());

      loads.push_back(new Scenario::Command::DuplicateOnlyProcessToInterval{
          interval, copied.processes_ids[i], *proc});
      proc_id_map.emplace_back(proc->id().val(), copied.processes_ids[i].val());
      delete proc;
    }

    for(auto load : loads)
    {
      const auto id = load->processId();
      m.submit(load);
      auto& new_proc = interval.processes.at(id);
      m.createViewForNewProcess(interval, new_proc);
      pasted.push_back(score::IDocument::unsafe_path(new_proc));
    }
  }
  else
  {
    for(auto& proc : processes)
    {
      if(!proc.IsObject() || !proc.HasMember(score::StringConstant().uuid))
        continue;
      auto id_it = proc.FindMember("id");
      if(id_it == proc.MemberEnd() || !id_it->value.IsInt())
        continue;
      int32_t old_id = id_it->value.GetInt();
      if(auto* new_proc = m.loadProcessInSlot(interval, proc))
      {
        proc_id_map.emplace_back(old_id, new_proc->id().val());
        pasted.push_back(score::IDocument::unsafe_path(*new_proc));
      }
    }
  }
  return pasted;
}

rapidjson::Document
copyOfProcesses(const rapidjson::Value& processes, const ObjectPath& from)
{
  rapidjson::Document copy;
  copy.SetObject();
  auto& alloc = copy.GetAllocator();
  copy.AddMember("Processes", rapidjson::Value(processes, alloc), alloc);
  JSONReader r;
  r.readFrom(from);
  const auto parent = readJson(r.toByteArray());
  copy.AddMember("ProcessesParent", rapidjson::Value(parent, alloc), alloc);
  return copy;
}

std::vector<ObjectPath> loadIntervalProcesses(
    Command::Macro& m, const IntervalModel& interval, const rapidjson::Value& processes,
    const ObjectPath& from, std::vector<std::pair<int32_t, int32_t>>& proc_id_map,
    const score::DocumentContext& ctx)
{
  const auto copy = copyOfProcesses(processes, from);
  return loadCopiedProcesses(m, interval, copy, proc_id_map, ctx);
}

void duplicateProcess(
    const IntervalModel& interval, const Process::ProcessModel& proc,
    const score::DocumentContext& ctx)
{
  JSONReader r;
  r.stream.StartObject();
  Process::copyProcesses(r, {&proc}, ctx);
  r.stream.EndObject();
  const auto copy = readJson(r.toByteArray());

  Scenario::Command::Macro m{new Scenario::Command::DuplicateProcess, ctx};
  std::vector<std::pair<int32_t, int32_t>> ids;
  auto pasted = loadCopiedProcesses(m, interval, copy, ids, ctx);
  if(pasted.empty())
    return;
  m.submit(new Scenario::Command::FollowPasted{std::move(pasted)});
  m.commit();
}

//! makeBox(macro, duration) gives the interval they go in
template <typename F>
static bool pasteProcessesInBox(
    const rapidjson::Value& obj, const score::DocumentContext& ctx, F makeBox)
{
  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};

  auto proc_it = obj.FindMember("Processes");
  if(proc_it == obj.MemberEnd() || !proc_it->value.IsArray())
    return false;

  auto cables_it = obj.FindMember("Cables");
  if(cables_it == obj.MemberEnd() || !cables_it->value.IsArray())
    return false;

  const auto processes = proc_it->value.GetArray();
  if(processes.Empty())
    return true;

  // Find max duration
  TimeVal t = TimeVal::fromMsecs(10);
  for(auto& proc : processes)
  {
    if(!proc.IsObject())
      return false;

    auto dur = proc.FindMember("Duration");
    if(dur == proc.MemberEnd())
      return false;
    if(!dur->value.IsNumber())
      return false;
    auto d = dur->value.GetDouble();
    if(d > t.impl)
      t.impl = d;
  }

  const IntervalModel& interval = makeBox(m, t);

  // Load each process into a slot, collecting old→new ID mapping for cable remapping.
  std::vector<std::pair<int32_t, int32_t>> proc_id_map;
  const auto pasted = loadCopiedProcesses(m, interval, obj, proc_id_map, ctx);

  // The cables between them, moved to the copies
  {
    auto& document
        = score::IDocument::get<Scenario::ScenarioDocumentModel>(ctx.document);
    m.loadCables(
        score::IDocument::path(interval).unsafePath(),
        Dataflow::keepCopiedCables(
            JsonValue{cables_it->value}.to<Dataflow::SerializedCables>(),
            [&](ObjectPath& p) { return Dataflow::relocateToCopy(p, proc_id_map); },
            document.cables));
  }
  m.submit(new Scenario::Command::FollowPasted{std::move(pasted)});

  m.commit();

  return true;
}

bool pasteProcessesInNewBox(
    const Scenario::ProcessModel& sm, Scenario::Point origin, rapidjson::Value& obj,
    const score::DocumentContext& ctx, bool startsOnPlay)
{
  return pasteProcessesInBox(
      obj, ctx, [&](Command::Macro& m, TimeVal duration) -> const IntervalModel& {
    auto& interval = m.createBox(sm, origin.date, origin.date + duration, origin.y);
    if(startsOnPlay)
      addStartOnPlayTrigger(m, Scenario::startTimeSync(interval, sm));
    return interval;
  });
}

bool pasteProcessesAfter(
    const Scenario::ProcessModel& sm, const TimeSyncModel& sync, const StateModel* state,
    const rapidjson::Value& obj, const score::DocumentContext& ctx)
{
  return pasteProcessesInBox(
      obj, ctx, [&](Command::Macro& m, TimeVal duration) -> const IntervalModel& {
    const auto end = sync.date() + duration;
    if(state && !state->nextInterval())
      return m.createIntervalAfter(sm, state->id(), {end, state->heightPercentage()});

    // As the elements that are pasted there: below what the sync has
    double y = 0.;
    for(const auto& ev : sync.events())
      for(const auto& st : sm.events.at(ev).states())
        y = std::max(y, sm.states.at(st).heightPercentage());
    y = std::clamp(y * 1.1, 0., 1.);

    auto start = new Command::CreateEvent_State{sm, sync.id(), y};
    m.submit(start);
    return m.createIntervalAfter(sm, start->createdState(), {end, y});
  });
}

static bool pasteInScenario(
    QPoint pos, ScenarioPresenter& pres, const QMimeData& mime,
    const score::DocumentContext& ctx)
{
  auto& sm = static_cast<const Scenario::ProcessModel&>(pres.model());
  ScenarioView& sv = pres.view();

  auto sv_pt = mapPointToItem(pos, sv);
  if(!sv_pt)
    return false;

  // TODO this is a bit lazy.. find a better positioning algorithm
  if(!sv.contains(*sv_pt))
    sv_pt = sv.boundingRect().center();

  // Read the copy json. TODO: give it a better mime type
  auto origin = pres.toScenarioPoint(*sv_pt);
  auto obj = readJson(mime.data("text/plain"));

  if(!obj.IsObject() || obj.MemberCount() == 0)
    return false;
  if(obj.HasMember("TimeNodes"))
  {

    // TODO check json validity
    // Submit the paste command
    auto cmd = new Command::ScenarioPasteElements(sm, obj, origin);
    CommandDispatcher<>{ctx.commandStack}.submit(cmd);
    return true;
  }
  else if(obj.HasMember("Processes") && obj.HasMember("Cables"))
  {
    return pasteProcessesInNewBox(sm, origin, obj, ctx);
  }
  else
  {
    return false;
  }
}

static bool pasteInInterval(
    Scenario::IntervalModel& itv, QPointF item_pt, const QMimeData& mime,
    const score::DocumentContext& ctx)
{
  auto obj = readJson(mime.data("text/plain"));
  if(!obj.IsObject())
    return false;

  auto proc_it = obj.FindMember("Processes");
  if(proc_it == obj.MemberEnd() || !proc_it->value.IsArray())
    return false;

  auto cables_it = obj.FindMember("Cables");
  if(cables_it == obj.MemberEnd() || !cables_it->value.IsArray())
    return false;

  {
    auto processes = proc_it->value.GetArray();
    if(processes.Empty())
      return true;

    // As the toolbar's Scale mode says: scaled to the box, or keeping its
    // length and its content's dates (a shorter one grows to the box)
    Command::Macro m{new Command::PasteProcessesMacro, ctx};
    m.pasteProcesses(itv, obj, pasteExpandMode(ctx), item_pt);
    m.commit();

    // FIXME paste all cables recursively ! e.g. check copy-pasting a scenario
    return true;
  }
  return false;
}

static bool pasteInCurrentInterval(
    QPoint pos, const QMimeData& mime, const score::DocumentContext& ctx)
{
  auto pres
      = score::IDocument::presenterDelegate<ScenarioDocumentPresenter>(ctx.document);
  if(!pres)
    return false;
  auto& itv = pres->displayedInterval();

  // Get the QGraphicsView
  auto view = &pres->view().view();

  // Find where to paste in the scenario
  auto view_pt = view->mapFromGlobal(pos);
  auto scene_pt = view->mapToScene(view_pt);

  // We may have to paste in the nodal view or in the temporal view,
  // with different outcomes
  struct NodalPositionVisitor
  {
    QPointF& p;
    QPointF operator()(const NodalIntervalView& nodal) const
    {
      return nodal.pastePosition(p);
    }

    QPointF operator()(const CentralIntervalDisplay& disp) const
    {
      auto itv_pres = disp.presenter.intervalPresenter();
      const auto& slots = itv_pres->getSlots();
      auto nodal_it = ossia::find_if(
          slots, [](const SlotPresenter& slot) { return bool(slot.getNodalSlot()); });
      if(nodal_it == slots.end())
        return QPointF{};

      auto nodal = nodal_it->getNodalSlot();
      if(nodal && nodal->view)
        return (*this)(*nodal->view);

      return QPointF{};
    }

    QPointF operator()(const CentralNodalDisplay& disp) const
    {
      return (*this)(*disp.presenter);
    }

    QPointF operator()(const CentralProcessDisplay&) const { return QPointF{}; }
    QPointF operator()(ossia::monostate) const { return QPointF{}; }
  };

  auto item_pt = ossia::visit(NodalPositionVisitor{scene_pt}, pres->display());

  return pasteInInterval(itv, item_pt, mime, ctx);
}

namespace
{
enum class PasteKind
{
  None,
  //! Processes and the cables between them: go in an interval or in a new
  //! scenario box.
  Processes,
  //! Intervals, states, events, syncs: only go in a scenario.
  Elements
};

PasteKind pasteKind(const QMimeData& mime)
{
  auto obj = readJson(mime.data("text/plain"));
  if(!obj.IsObject() || obj.MemberCount() == 0)
    return PasteKind::None;
  if(obj.HasMember("TimeNodes"))
    return PasteKind::Elements;
  if(obj.HasMember("Processes") && obj.HasMember("Cables"))
    return PasteKind::Processes;
  return PasteKind::None;
}

//! Center for processes pasted in an interval without a pointer position: the
//! first row of its nodal canvas, after the existing nodes, so they are visible
//! even in a small slot.
QPointF pastePositionInInterval(const IntervalModel& itv, const QMimeData& mime)
{
  QSizeF size{75., 42.};
  auto obj = readJson(mime.data("text/plain"));
  if(obj.IsObject())
    if(auto it = obj.FindMember("Processes");
       it != obj.MemberEnd() && it->value.IsArray() && !it->value.Empty())
      size = Command::copiedProcessesRect(obj).size();

  const QPointF topLeft = freeProcessPosition(itv, QPointF{40., 40.}, size);
  return topLeft + QPointF{size.width() / 2., size.height() / 2.};
}

//! The nodal canvas that shows `itv` in `view`, if one is visible: a child
//! interval's slot in the small view.
const NodalIntervalView*
shownNodalView(const QGraphicsView& view, const IntervalModel& itv)
{
  for(QGraphicsItem* item : view.scene()->items())
    if(item->type() == ItemType::Type::NodalIntervalView && item->isVisible())
      if(auto nodal = static_cast<const NodalIntervalView*>(item);
         &nodal->model() == &itv)
        return nodal;
  return nullptr;
}

//! Where in a host's node view to centre what is pasted: where it was
//! copied from, a step aside so that a copy in the same host shows, and a
//! step further while that is where children already are (a second paste).
QPointF pasteCenterInHost(const Process::ProcessHost& host, rapidjson::Value& copy)
{
  auto procs = copy["Processes"].GetArray();
  std::vector<QPointF> copied;
  for(const auto& p : procs)
    if(p.IsObject() && p.HasMember("Pos") && p["Pos"].IsArray() && p["Pos"].Size() == 2)
      copied.emplace_back(p["Pos"][0].GetDouble(), p["Pos"][1].GetDouble());
  const auto taken = [&](QPointF offset) {
    for(const auto& child : host.childProcesses())
      for(const auto& c : copied)
        if(QLineF{child.position(), c + offset}.length() < 1.)
          return true;
    return false;
  };
  constexpr QPointF step{40., 40.};
  QPointF offset = step;
  for(int i = 0; i < 64 && taken(offset); i++)
    offset += step;
  return Command::copiedProcessesRect(copy).center() + offset;
}

//! The host whose children are all of `sel`, if any.
Process::ProcessHost* hostOfAll(const Selection& sel)
{
  Process::ProcessHost* host{};
  for(const auto& obj : sel)
  {
    auto proc = qobject_cast<Process::ProcessModel*>(obj.data());
    auto h = proc ? Process::asHost(proc->parent()) : nullptr;
    if(!h || (host && h != host))
      return nullptr;
    host = h;
  }
  return host;
}

//! For a host whose children are graphs, the one whose nodes are shown
Process::ProcessHost*
shownGraph(const QGraphicsView& view, const Process::ProcessHost& host)
{
  for(QGraphicsItem* item : view.scene()->items())
    if(item->type() == Process::NodeItem::Type && item->isVisible())
      if(QObject* graph = static_cast<const Process::NodeItem*>(item)->model().parent();
         graph && graph->parent() == &host.hostProcess())
        return Process::asHost(graph);
  return nullptr;
}

//! An empty process that is only there to hold others. The type says it,
//! whatever an older document saved.
bool isEmptyPatch(const Process::ProcessHost& host, const score::DocumentContext& ctx)
{
  if(!ossia::all_of(
         host.childProcesses(), [](const auto& p) { return p.madeByParent(); }))
    return false;
  auto fact = ctx.app.interfaces<Process::ProcessFactoryList>().get(
      host.hostProcess().concreteKey());
  return fact && (fact->flags() & Process::ProcessFlags::HoldsProcesses);
}

//! Where in a scenario to put what is pasted next to one of its children.
Scenario::Point pointNextTo(const Scenario::ProcessModel& sc, const QObject* child)
{
  if(auto itv = qobject_cast<const IntervalModel*>(child))
    return {itv->date(), std::min(itv->heightPercentage() + 0.05, 0.95)};
  if(auto st = qobject_cast<const StateModel*>(child))
  {
    auto& ev = Scenario::parentEvent(*st, sc);
    return {ev.date(), std::min(st->heightPercentage() + 0.05, 0.95)};
  }
  if(auto ev = qobject_cast<const EventModel*>(child))
    return {ev->date(), 0.1};
  return {TimeVal::zero(), 0.1};
}
}

QObject* pasteStart(QObject* focusedObject, const score::DocumentContext& ctx)
{
  auto focusedLayer = qobject_cast<Process::LayerPresenter*>(focusedObject);
  QObject* focused
      = focusedLayer ? const_cast<Process::ProcessModel*>(&focusedLayer->model())
                     : nullptr;
  QObject* selected{};
  if(auto sel = ctx.selectionStack.currentSelection(); sel.size() == 1)
    selected = sel.at(0);

  if(!focused)
    return selected;
  if(selected && selected != focused)
  {
    auto focusManager = Process::ProcessFocusManager::get(ctx);
    if(focusManager && focusManager->selectionNewerThanFocus())
      return selected;
  }
  return focused;
}

bool ScenarioEditor::paste(
    QPoint pos, QObject* focusedObject, const QMimeData& mime,
    const score::DocumentContext& ctx)
{
  // Pasting in a host needs no view: the rest does.
  auto pres
      = score::IDocument::try_presenterDelegate<ScenarioDocumentPresenter>(ctx.document);

  const auto kind = pasteKind(mime);
  if(kind == PasteKind::None)
    return false;

  QObject* const start = pasteStart(focusedObject, ctx);

  auto pasteInHost = [&](Process::ProcessHost& to) {
    // A lane or a pad: beside the graphs, nobody would see it nor hear it
    const auto target = !to.mixesGraphs() ? &to
                        : pres            ? shownGraph(pres->view().view(), to)
                                          : nullptr;
    if(!target)
      return false;
    auto& host = *target;
    auto json = readJson(mime.data("text/plain"));
    if(!json.IsObject() || !json.HasMember("Processes") || !json["Processes"].IsArray())
      return false;
    auto cmd = std::make_unique<Command::PasteChildProcesses>(
        json, host.hostProcess(), pasteCenterInHost(host, json));
    // Nothing that loads here: nothing pasted, nothing to undo.
    if(cmd->processIds().empty())
      return false;
    const auto ids = cmd->processIds();
    Command::Macro m{new Command::PasteProcessesMacro, ctx};
    m.submit(cmd.release());

    // The pasted processes are selected, as in the timeline
    Selection pasted;
    std::vector<const Process::ProcessModel*> added;
    added.reserve(ids.size());
    for(const auto& id : ids)
      if(auto it = host.childProcesses().find(id); it != host.childProcesses().end())
      {
        pasted.append(&*it);
        added.push_back(&*it);
      }
    clearPortNodes(m, host.childProcesses(), added, ctx);
    m.commit();
    ctx.selectionStack.pushNewSelection(pasted);
    return true;
  };

  // Several children of a host selected, e.g. those just pasted: that host,
  // which their layer may have the focus of.
  if(kind == PasteKind::Processes)
    if(auto host = hostOfAll(ctx.selectionStack.currentSelection());
       host && (!start || start == &host->hostProcess()))
      return pasteInHost(*host);

  // While a process is shown alone, its interval is not drawn: what would go
  // there goes in the process if it hosts others, else nowhere.
  auto pasteInDisplayed = [&] {
    auto proc = pres->displayedProcess();
    if(!proc)
      return pasteInCurrentInterval(pos, mime, ctx);
    auto host = Process::asHost(const_cast<Process::ProcessModel*>(proc));
    return host && pasteInHost(*host);
  };

  // The clip whose content is shown: it is not next to it that it is pasted.
  if(start && kind == PasteKind::Processes && pres)
    for(auto p = pres->displayedInterval().parent();
        p && !qobject_cast<Process::ProcessModel*>(p); p = p->parent())
      if(p == start)
        return pasteInDisplayed();

  // The first ancestor that can take what was copied receives it, next to the
  // child it was reached from.
  QObject* child{};
  for(QObject* obj = start; obj; child = obj, obj = obj->parent())
  {
    if(auto sc = qobject_cast<Scenario::ProcessModel*>(obj))
    {
      if(!pres)
        return false;
      // Processes go in a new box at the pointer, which needs the scenario's
      // view; a scenario that is not shown gets them next to the child.
      auto scenarioPres = qobject_cast<ScenarioPresenter*>(focusedObject);
      const bool shown = scenarioPres && &scenarioPres->model() == sc;
      if(kind == PasteKind::Elements || shown)
      {
        if(shown && obj == start)
          return pasteInScenario(pos, *scenarioPres, mime, ctx);

        auto json = readJson(mime.data("text/plain"));
        const auto origin = pointNextTo(*sc, child);
        if(kind == PasteKind::Elements)
        {
          CommandDispatcher<>{ctx.commandStack}.submit(
              new Command::ScenarioPasteElements(*sc, json, origin));
          return true;
        }
        return pasteProcessesInNewBox(*sc, origin, json, ctx);
      }
    }
    else if(auto itv = qobject_cast<IntervalModel*>(obj); itv && kind == PasteKind::Processes)
    {
      if(!pres)
        return false;
      if(itv == &pres->displayedInterval())
        return pasteInDisplayed();
      const auto& view = pres->view().view();
      if(auto nodal = shownNodalView(view, *itv))
        return pasteInInterval(
            *itv, nodal->pastePosition(view.mapToScene(view.mapFromGlobal(pos))), mime,
            ctx);
      return pasteInInterval(*itv, pastePositionInInterval(*itv, mime), mime, ctx);
    }
    else if(auto host = Process::asHost(obj);
            host && kind == PasteKind::Processes
            && (child || (pres && obj == pres->displayedProcess())
                || isEmptyPatch(*host, ctx)))
    {
      // A host takes what is pasted from one of its children or in its own
      // node view; selected from outside, the copy goes next to it instead,
      // unless it is an empty patch.
      return pasteInHost(*host);
    }
    else if(qobject_cast<ScenarioDocumentModel*>(obj))
    {
      break;
    }
  }

  if(kind == PasteKind::Processes && pres)
    return pasteInDisplayed();
  return false;
}

static std::span<const Process::PortType>
chainedSignals(const Process::ProcessModel& p) noexcept
{
  const auto host = Process::asHost(static_cast<const QObject*>(p.parent()));
  return host ? host->chainedSignals() : std::span<const Process::PortType>{};
}

//! The cabled one, else the first. A process that can be given inlets hears
//! nothing by those it has by itself: the given ones come first.
template <typename Control, typename Ports>
static auto chainPort(
    const Process::ProcessModel& p, const Ports& ports, Process::PortType type) noexcept
    -> typename Ports::value_type
{
  constexpr bool input = std::is_same_v<Control, Process::ControlInlet>;
  const auto user = p.userPorts();
  const auto given = user && user->canAdd(true, type) ? user : nullptr;
  typename Ports::value_type first{}, first_given{};
  for(auto* port : ports)
  {
    if(port->type() != type || qobject_cast<const Control*>(port))
      continue;
    if(!port->cables().empty())
      return port;
    if(given && given->contains(*port))
      first_given = first_given ? first_given : port;
    else if(!first && !(input && given))
      first = port;
  }
  return first_given ? first_given : first;
}

static bool hasFirstPorts(const Process::ProcessModel& p, Process::PortType type) noexcept
{
  const auto& is = p.inlets();
  const auto& os = p.outlets();
  return !is.empty() && !os.empty() && is[0]->type() == type && os[0]->type() == type;
}

const Process::Inlet*
chainInlet(const Process::ProcessModel& p, Process::PortType type) noexcept
{
  if(!chainedSignals(p).empty())
    return chainPort<Process::ControlInlet>(p, p.inlets(), type);
  return hasFirstPorts(p, type) ? p.inlets()[0] : nullptr;
}

const Process::Outlet*
chainOutlet(const Process::ProcessModel& p, Process::PortType type) noexcept
{
  if(!chainedSignals(p).empty())
    return chainPort<Process::ControlOutlet>(p, p.outlets(), type);
  return hasFirstPorts(p, type) ? p.outlets()[0] : nullptr;
}

namespace
{
//! The types of ports through which a process is in a chain, whether it is in
//! the one of its host or cabled by its first ports.
ossia::small_vector<Process::PortType, 5>
chainTypes(const Process::ProcessModel& p) noexcept
{
  const auto signals = chainedSignals(p);
  if(!signals.empty())
    return {signals.begin(), signals.end()};
  if(!p.inlets().empty() && hasFirstPorts(p, p.inlets()[0]->type()))
    return {p.inlets()[0]->type()};
  return {};
}

struct RemovalGraph
{
  const score::DocumentContext& ctx;
  const std::vector<const Process::ProcessModel*>& removed;

  bool isRemoved(const Process::ProcessModel* p) const noexcept
  {
    return ossia::contains(removed, p);
  }

  //! Whether the object goes away with one of the removed processes, as a
  //! port of it or of a process it contains.
  bool goesAway(const QObject* obj) const noexcept
  {
    for(; obj; obj = obj->parent())
      if(auto p = qobject_cast<const Process::ProcessModel*>(obj); p && isRemoved(p))
        return true;
    return false;
  }

  //! The removed process whose chain inlet this is.
  const Process::ProcessModel* removedThroughInlet(const Process::Port& port) const noexcept
  {
    auto p = qobject_cast<const Process::ProcessModel*>(port.parent());
    return p && isRemoved(p) && chainInlet(*p, port.type()) == &port ? p : nullptr;
  }

  const Process::ProcessModel* removedThroughOutlet(const Process::Port& port) const noexcept
  {
    auto p = qobject_cast<const Process::ProcessModel*>(port.parent());
    return p && isRemoved(p) && chainOutlet(*p, port.type()) == &port ? p : nullptr;
  }

  struct Sink
  {
    const Process::Inlet* inlet{};
    Process::CableType type{};
  };

  //! The inlets that stay and that `p` fed, through the removed processes
  //! chained after it.
  void sinksAfter(
      const Process::ProcessModel& p, Process::PortType type,
      std::vector<const Process::ProcessModel*>& visited, std::vector<Sink>& out) const
  {
    const auto outlet = chainOutlet(p, type);
    if(!outlet)
      return;
    for(auto& path : outlet->cables())
    {
      auto& cbl = path.find(ctx);
      auto& sink = cbl.sink().find(ctx);
      if(auto next = removedThroughInlet(sink))
      {
        if(!ossia::contains(visited, next))
        {
          visited.push_back(next);
          sinksAfter(*next, type, visited, out);
        }
      }
      else if(!goesAway(&sink))
      {
        if(auto in = qobject_cast<const Process::Inlet*>(&sink))
          if(!ossia::any_of(out, [in](const Sink& s) { return s.inlet == in; }))
            out.push_back({in, cbl.type()});
      }
    }
  }

  //! The outlets that stay and that fed `p`, through the removed processes
  //! chained before it.
  void sourcesBefore(
      const Process::ProcessModel& p, Process::PortType type,
      std::vector<const Process::ProcessModel*>& visited,
      std::vector<const Process::Outlet*>& out) const
  {
    const auto inlet = chainInlet(p, type);
    if(!inlet)
      return;
    for(auto& path : inlet->cables())
    {
      auto& src = path.find(ctx).source().find(ctx);
      if(auto prev = removedThroughOutlet(src))
      {
        if(!ossia::contains(visited, prev))
        {
          visited.push_back(prev);
          sourcesBefore(*prev, type, visited, out);
        }
      }
      else if(!goesAway(&src))
      {
        if(auto o = qobject_cast<const Process::Outlet*>(&src))
          if(!ossia::contains(out, o))
            out.push_back(o);
      }
    }
  }

  //! Whether a cable from `src` to `sink` stays once the processes are gone.
  bool linked(const Process::Outlet& src, const Process::Inlet& sink) const
  {
    for(auto& path : src.cables())
      if(&path.find(ctx).sink().find(ctx) == &sink)
        return true;
    return false;
  }

  //! Whether `src` still has a cable once the processes are gone.
  bool keepsACable(const Process::Outlet& src) const
  {
    for(auto& path : src.cables())
      if(!goesAway(&path.find(ctx).sink().find(ctx)))
        return true;
    return false;
  }
};
}

score::Command* closeChain(
    const Process::ProcessModel& removed, const score::DocumentContext& ctx,
    std::optional<Process::PortType> only)
{
  const std::vector<const Process::ProcessModel*> procs{&removed};
  const RemovalGraph graph{ctx, procs};
  for(const auto type : chainedSignals(removed))
  {
    if(only && type != *only)
      continue;
    const auto in = chainInlet(removed, type);
    const auto out = chainOutlet(removed, type);
    if(!in || !out || in->cables().size() != 1 || out->cables().size() != 1)
      continue;
    const auto& after = out->cables()[0].find(ctx);
    auto source = qobject_cast<const Process::Outlet*>(
        &in->cables()[0].find(ctx).source().find(ctx));
    auto sink = qobject_cast<const Process::Inlet*>(&after.sink().find(ctx));
    if(!source || !sink || source->parent() == &removed || graph.linked(*source, *sink))
      continue;
    auto& doc = score::IDocument::get<ScenarioDocumentModel>(ctx.document);
    return new Dataflow::CreateCable{
        doc, getStrongId(doc.cables), after.type(), *source, *sink};
  }
  return nullptr;
}

bool isPortFree(
    const Process::Port* end, const Process::Port* other,
    const score::DocumentContext& ctx)
{
  return !end || ossia::all_of(end->cables(), [&](const Path<Process::Cable>& path) {
    auto& cable = path.find(ctx);
    return other
           && (&cable.source().find(ctx) == other || &cable.sink().find(ctx) == other);
  });
}

namespace
{
//! What a type of port goes through in its host, in and out.
struct ChainEnds
{
  const Process::Port* from{};
  const Process::Port* to{};

  ChainEnds(const Process::ProcessHost& host, Process::PortType type) noexcept
      : from{host.chainEnd(type, true)}
      , to{host.chainEnd(type, false)}
  {
  }
};

//! Makes the cables of a type of port of a process that was just added.
struct ChainInsertion
{
  Command::Macro& m;
  const Process::ProcessModel& added;
  const Process::ProcessHost& host;
  const score::DocumentContext& ctx;
  ScenarioDocumentModel& doc = score::IDocument::get<ScenarioDocumentModel>(ctx.document);
  static constexpr auto glutton = Process::CableType::ImmediateGlutton;

  bool insert(Process::PortType type, ChainPlace place)
  {
    auto in = chainInlet(added, type);
    auto out = chainOutlet(added, type);
    if(in && !in->cables().empty())
      in = nullptr;
    if(out && !out->cables().empty())
      out = nullptr;
    if(!in && !out)
      return false;
    if(place == ChainPlace::IfFree)
      return insertIfFree(type, in, out);

    while(auto cmd = host.makeChainPort(type))
      m.submit(cmd);
    const ChainEnds ends{host, type};
    if((in && !ends.from) || (out && !ends.to))
      return false;
    if(in && out)
      return last(ends, *in, *out);
    if(out)
    {
      removeWayThrough(ends);
      m.createCable(doc, *out, *ends.to, glutton);
      return true;
    }
    bool heard = false;
    if(ends.to)
    {
      const auto cables = ends.to->cables();
      for(auto& path : cables)
      {
        auto& source = path.find(ctx).source().find(ctx);
        if(source.parent() == &added)
          continue;
        m.createCable(doc, source, *in, glutton);
        heard = true;
      }
    }
    if(!heard)
      m.createCable(doc, *ends.from, *in, glutton);
    return true;
  }

  //! The cable from the input to the output of the host
  void removeWayThrough(const ChainEnds& ends)
  {
    // By value: the port loses them in the loop.
    const auto cables = ends.to->cables();
    for(auto& path : cables)
      if(auto& cable = path.find(ctx); &cable.source().find(ctx) == ends.from)
        m.removeCable(doc, cable);
  }

  //! Each side where nothing is yet
  bool insertIfFree(
      Process::PortType type, const Process::Inlet* in, const Process::Outlet* out)
  {
    const ChainEnds before{host, type};
    const bool takes = in && isPortFree(before.from, before.to, ctx);
    const bool gives = out && isPortFree(before.to, before.from, ctx);
    if(!takes && !gives)
      return false;
    while(auto cmd = host.makeChainPort(type))
      m.submit(cmd);
    const ChainEnds ends{host, type};
    if((takes && !ends.from) || (gives && !ends.to))
      return false;
    if(gives && (takes || !in))
      removeWayThrough(ends);
    if(takes)
      m.createCable(doc, *ends.from, *in, glutton);
    if(gives)
      m.createCable(doc, *out, *ends.to, glutton);
    return true;
  }

  //! After what goes out; else before what takes the input.
  bool
  last(const ChainEnds& ends, const Process::Inlet& in, const Process::Outlet& out)
  {
    if(const auto cables = ends.to->cables(); !cables.empty())
    {
      auto type = glutton;
      for(auto& path : cables)
      {
        auto& cable = path.find(ctx);
        auto& source = cable.source().find(ctx);
        type = cable.type();
        m.removeCable(doc, cable);
        m.createCable(doc, source, in, glutton);
      }
      m.createCable(doc, out, *ends.to, type);
      return true;
    }

    const auto cables = ends.from->cables();
    m.createCable(doc, *ends.from, in, glutton);
    if(cables.empty())
      m.createCable(doc, out, *ends.to, glutton);
    for(auto& path : cables)
    {
      auto& cable = path.find(ctx);
      auto& sink = cable.sink().find(ctx);
      const auto type = cable.type();
      m.removeCable(doc, cable);
      m.createCable(doc, out, sink, type);
    }
    return true;
  }
};
}

bool insertInChain(
    Command::Macro& m, const Process::ProcessModel& added,
    const score::DocumentContext& ctx, ChainPlace place)
{
  const auto host = Process::asHost(static_cast<const QObject*>(added.parent()));
  if(!host)
    return false;
  bool done = false;
  for(const auto type : host->chainedSignals())
    done |= ChainInsertion{m, added, *host, ctx}.insert(type, place);
  if(done)
    if(auto cmd = host->chainStarted())
      m.submit(cmd);
  return done;
}

QRectF nodeRect(const Process::ProcessModel& added, const score::DocumentContext& ctx)
{
  if(auto p = score::IDocument::try_presenterDelegate<ScenarioDocumentPresenter>(
         ctx.document))
    return Process::NodeItem::measure(added, p->context());
  // Enough for most
  return {QPointF{}, added.size().expandedTo({280., 0.})};
}

void clearPortNodes(
    Command::Macro& m, const score::EntityMap<Process::ProcessModel, true>& siblings,
    std::span<const Process::ProcessModel* const> added, const score::DocumentContext& ctx)
{
  constexpr double gap = 50.;
  if(ossia::none_of(siblings, [](auto& p) { return p.madeByParent(); }))
    return;
  std::vector<std::pair<const Process::ProcessModel*, QRectF>> nodes;
  nodes.reserve(siblings.size());
  const auto rectOf = [&](const Process::ProcessModel& p) {
    if(ossia::contains(added, &p))
      return nodeRect(p, ctx);
    // About what the node of a few ports takes
    const QSizeF size = p.madeByParent() && p.size() == constructedSize
                            ? QSizeF{100., 40.}
                            : p.size();
    return QRectF{QPointF{}, size}.adjusted(
        0., -Process::NodeItemGeometry::TitleHeight, Process::NodeItemGeometry::SideWidth,
        0.);
  };
  for(auto& p : siblings)
    nodes.emplace_back(&p, rectOf(p).translated(p.position()));

  for(auto& [node, rect] : nodes)
  {
    if(!node->madeByParent() || ossia::contains(added, node))
      continue;
    if(ossia::none_of(nodes, [&](const auto& other) {
         return ossia::contains(added, other.first) && other.second.intersects(rect);
       }))
      continue;
    // The outputs go on the right, the inputs on the left
    const bool right = !node->inlets().empty();
    // Until there is nothing in the way: each time it goes past one more
    for(std::size_t i = 0; i < nodes.size(); i++)
    {
      const auto in_way = ossia::find_if(nodes, [&](const auto& other) {
        return other.first != node && other.second.intersects(rect);
      });
      if(in_way == nodes.end())
        break;
      if(right)
        rect.moveLeft(in_way->second.right() + gap);
      else
        rect.moveRight(in_way->second.left() - gap);
    }
    m.setProperty<Process::ProcessModel::p_position>(
        *node, QPointF{rect.left(), node->position().y()});
  }
}

void makeRoom(
    Command::Macro& m, const Process::ProcessModel& added,
    const score::DocumentContext& ctx)
{
  const auto parent = Process::asHost(static_cast<const QObject*>(added.parent()));
  if(!parent)
    return;
  const auto clear = [&] {
    const Process::ProcessModel* const only[]{&added};
    clearPortNodes(m, parent->childProcesses(), only, ctx);
  };
  if(chainedSignals(added).empty())
    return clear();
  namespace Geometry = Process::NodeItemGeometry;
  constexpr double margin = 40.;
  const auto host = Process::asHost(static_cast<const QObject*>(added.parent()));
  const QRectF covered = nodeRect(added, ctx).translated(added.position());

  std::vector<const Process::ProcessModel*> next;
  next.reserve(host->childProcesses().size());
  double shift = 0.;
  for(auto& p : host->childProcesses())
  {
    if(&p == &added || p.position().x() < added.position().x())
      continue;
    next.push_back(&p);
    const QRectF r = QRectF{p.position(), p.size()}.adjusted(
        -Geometry::SideWidth, -Geometry::TitleHeight, Geometry::SideWidth, 0.);
    if(r.intersects(covered))
      shift = std::max(shift, covered.right() + margin - r.left());
  }
  if(shift > 0.)
    for(auto p : next)
      m.setProperty<Process::ProcessModel::p_position>(
          *p, p->position() + QPointF{shift, 0.});
  clear();
}

void removeIntervalProcesses(
    const std::vector<const Process::ProcessModel*>& selected, RemovalLinks links,
    const score::DocumentContext& ctx)
{
  // A process inside another removed one goes away with it
  std::vector<const Process::ProcessModel*> procs;
  for(auto* p : selected)
  {
    bool nested = false;
    for(auto* o = p->parent(); o && !nested; o = o->parent())
      nested = ossia::contains(selected, qobject_cast<const Process::ProcessModel*>(o));
    if(!nested && !ossia::contains(procs, p))
      procs.push_back(p);
  }
  if(procs.empty())
    return;

  auto& doc = score::IDocument::get<ScenarioDocumentModel>(ctx.document);
  const bool reconnect = links == RemovalLinks::Reconnect;
  const RemovalGraph g{ctx, procs};

  struct NewCable
  {
    const Process::Outlet* source{};
    const Process::Inlet* sink{};
    Process::CableType type{};
  };
  std::vector<NewCable> cables;
  std::vector<std::pair<const Process::Inlet*, State::AddressAccessor>> addresses;
  std::vector<std::pair<const Process::Outlet*, OutletRouting>> routings;

  if(reconnect)
  {
    const auto reconnectType = [&](const Process::ProcessModel* p, Process::PortType type) {
      auto* in = chainInlet(*p, type);
      if(!in)
        return;

      std::vector<const Process::ProcessModel*> visited{p};
      std::vector<RemovalGraph::Sink> sinks;
      g.sinksAfter(*p, type, visited, sinks);
      if(sinks.empty())
        return;

      if(in->cables().empty())
      {
        // The head of a chain gives its address to what it fed
        if(in->address().isSet())
          for(auto& s : sinks)
            if(!ossia::any_of(addresses, [&](auto& a) { return a.first == s.inlet; }))
              addresses.emplace_back(s.inlet, in->address());
        return;
      }

      // What fed the removed sub-chain now feeds what it fed
      for(auto& path : in->cables())
      {
        auto& src_port = path.find(ctx).source().find(ctx);
        auto* src = qobject_cast<const Process::Outlet*>(&src_port);
        if(!src || g.goesAway(src))
          continue;
        for(auto& s : sinks)
        {
          if(g.linked(*src, *s.inlet))
            continue;
          if(ossia::any_of(cables, [&](const NewCable& c) {
               return c.source == src && c.sink == s.inlet;
             }))
            continue;
          cables.push_back({src, s.inlet, s.type});
        }
      }
    };
    for(auto* p : procs)
      for(const auto type : chainTypes(*p))
        reconnectType(p, type);
  }

  // The tail of a chain going away hands its routing back to what fed it.
  const auto handRouting = [&](const Process::ProcessModel* p, Process::PortType type) {
    auto* out = chainOutlet(*p, type);
    const bool leaves = out && !reconnect && Process::isCabledToOutputs(*out)
                        && chainedSignals(*p).empty();
    if(!out || (!out->cables().empty() && !leaves))
      return;

    auto routing = outletRouting(*out);
    if(leaves && type == Process::PortType::Audio)
      routing.propagate = true;
    if(!reconnect)
      routing.address = State::AddressAccessor{};
    if(routing.address == State::AddressAccessor{} && !routing.propagate)
      return;

    std::vector<const Process::ProcessModel*> visited{p};
    std::vector<const Process::Outlet*> sources;
    g.sourcesBefore(*p, type, visited, sources);
    for(auto* src : sources)
    {
      if(g.keepsACable(*src))
        continue;
      if(ossia::any_of(cables, [src](const NewCable& c) { return c.source == src; }))
        continue;
      if(ossia::any_of(routings, [src](auto& r) { return r.first == src; }))
        continue;
      routings.emplace_back(src, routing);
    }
  };
  for(auto* p : procs)
    for(const auto type : chainTypes(*p))
      handRouting(p, type);

  // From its interval, or from the process that hosts it.
  auto removal = [](const Process::ProcessModel& p) -> score::Command* {
    if(auto itv = qobject_cast<IntervalModel*>(p.parent()))
      return new Command::RemoveProcessFromInterval{*itv, p.id()};
    auto host = safe_cast<Process::ProcessModel*>(p.parent());
    return new Command::RemoveChildProcess{*host, p};
  };

  const auto forgotten = [](const Process::ProcessModel& p) -> score::Command* {
    const auto host = Process::asHost(p.parent());
    return host ? host->forgetChild(p) : nullptr;
  };

  std::unique_ptr<score::Command> first{forgotten(*procs.front())};
  if(procs.size() == 1 && cables.empty() && addresses.empty() && routings.empty()
     && !first)
  {
    CommandDispatcher<> d{ctx.commandStack};
    d.submit(removal(*procs.front()));
    return;
  }
  first.reset();

  Command::Macro m{
      procs.size() == 1
          ? static_cast<score::AggregateCommand*>(new Command::RemoveProcessAndKeepLinked)
          : new Command::RemoveMultipleProcessesFromInterval,
      ctx};
  for(auto& c : cables)
    m.createCable(doc, *c.source, *c.sink, c.type);
  for(auto& [inlet, addr] : addresses)
    m.setProperty<Process::Port::p_address>(*inlet, addr);
  for(auto& [outlet, routing] : routings)
  {
    applyOutletRouting(m, *outlet, routing);
    if(const auto process = qobject_cast<const Process::ProcessModel*>(outlet->parent());
       outlet->propagate() && process && Dataflow::outputsAround(*process)
       && ossia::any_of(procs, [&](const auto* p) {
            return ossia::any_of(p->outlets(), [](const Process::Outlet* o) {
              return Process::isCabledToOutputs(*o);
            });
          }))
      Dataflow::cableToOutputs(m, *outlet);
  }
  // Each removal is built once the previous one is done: it saves the cables
  // that are left.
  for(auto* p : procs)
  {
    if(auto cmd = forgotten(*p))
      m.submit(cmd);
    m.submit(removal(*p));
  }
  m.commit();
}

bool ScenarioEditor::remove(
    const Selection& s, const score::DocumentContext& ctx, RemovalLinks links)
{
  if(s.size() > 1)
  {
    std::vector<const Process::ProcessModel*> procs;
    procs.reserve(s.size());
    // Processes of intervals and children of process hosts (Nodal, Javascript).
    bool only_removable_processes = true;
    for(auto& elt : s)
    {
      auto proc = qobject_cast<const Process::ProcessModel*>(elt.data());
      if(!proc
         || !(qobject_cast<IntervalModel*>(proc->parent())
              || Process::asHost(proc->parent())))
      {
        only_removable_processes = false;
        break;
      }
      if(!Process::ownedByHost(*proc))
        procs.push_back(proc);
    }

    if(only_removable_processes)
    {
      if(!procs.empty())
        removeIntervalProcesses(procs, links, ctx);
      return true;
    }
  }

  if(s.size() == 1)
  {
    auto first = s.begin()->data();
    if(auto c = qobject_cast<const Process::Cable*>(first))
    {
      CommandDispatcher<> d{ctx.commandStack};
      auto& doc = score::IDocument::get<ScenarioDocumentModel>(ctx.document);
      d.submit<Dataflow::RemoveCable>(doc, *c);
      return true;
    }
    else if(auto proc = qobject_cast<const Process::ProcessModel*>(first))
    {
      using namespace Command;
      auto p = proc->parent();
      if(Process::ownedByHost(*proc))
        return false;
      if(qobject_cast<IntervalModel*>(p) || Process::asHost(p))
      {
        removeIntervalProcesses({proc}, links, ctx);
        return true;
      }
      else if(auto st = qobject_cast<StateModel*>(p))
      {
        CommandDispatcher<> d{ctx.commandStack};
        d.submit<RemoveStateProcess>(*st, proc->id());
        return true;
      }
      else if(qobject_cast<SceneModel*>(p))
      {
        CommandDispatcher<> d{ctx.commandStack};
        d.submit<RemoveSceneProcess>(*proc);
        return true;
      }
      else
      {
        return false;
      }
    }
  }

  if(auto sm = focusedScenarioModel(ctx))
  {
    if(s.size() == 1)
    {
      auto first = s.begin()->data();
      if(auto cb = qobject_cast<const Scenario::CommentBlockModel*>(first);
         cb && cb->parent() == sm)
      {
        CommandDispatcher<> d{ctx.commandStack};
        d.submit<Command::RemoveCommentBlock>(*sm, *cb);
        return true;
      }
    }

    Scenario::removeSelection(*sm, ctx);
    return true;
  }

  auto si = focusedScenarioInterface(ctx);
  if(si)
  {
    Scenario::clearContentFromSelection(*si, ctx);
    return true;
  }

  return false;
}

const Process::ProcessModel* addChildProcess(
    const score::DocumentContext& ctx, const Process::ProcessModel& parent,
    const UuidKey<Process::ProcessModel>& key, const QString& data, QPointF pos,
    const Process::Preset* preset, const QString& pickedName)
{
  auto host = parent.asHost();
  if(!host)
    return nullptr;
  Command::Macro m{new Command::DropChildProcesses, ctx};
  const auto created = preset ? m.loadChildProcessFromPreset(parent, *preset, pos)
                              : m.createChildProcess(parent, key, data, pos);
  if(!created)
    return nullptr;
  score::Dispatcher_T disp{m};
  keepPickedName(*created, pickedName, ctx.app, disp);
  const auto id = created->id();
  auto& children = host->childProcesses();
  if(auto child = children.find(id); child != children.end())
  {
    insertInChain(m, *child, ctx);
    makeRoom(m, *child, ctx);
  }
  m.commit();
  // Looked up again: loading a preset may have remade the child
  const auto it = children.find(id);
  if(it == children.end())
    return nullptr;
  ctx.selectionStack.pushNewSelection({&*it});
  return &*it;
}
}
