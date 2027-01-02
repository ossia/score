#include "ScenarioPreset.hpp"

#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Process.hpp>

#include <Scenario/Commands/LoadPresetCommand.hpp>
#include <Scenario/Commands/SameContent.hpp>
#include <Scenario/Commands/Scenario/ScenarioPaste.hpp>
#include <Scenario/Commands/Scenario/ScenarioPasteElements.hpp>
#include <Scenario/Document/CommentBlock/CommentBlockModel.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Palette/ScenarioPoint.hpp>
#include <Scenario/Process/Algorithms/ProcessPolicy.hpp>
#include <Scenario/Process/Algorithms/StandardCreationPolicy.hpp>
#include <Scenario/Process/Algorithms/StandardRemovalPolicy.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <ossia/detail/algorithms.hpp>

#include <memory>

namespace Scenario::Command
{
namespace
{
using Content = ReplaceScenarioContent::Content;

template <typename T>
const std::pair<Id<T>, QByteArray>*
savedIn(const Content::Saved<T>& saved, const Id<T>& id) noexcept
{
  const auto it = ossia::find_if(saved, [&](const auto& s) { return s.first == id; });
  return it != saved.end() ? &*it : nullptr;
}

template <typename T>
T* objectIn(const std::vector<T*>& objects, const Id<T>& id) noexcept
{
  const auto it = ossia::find_if(objects, [&](const T* o) { return o->id() == id; });
  return it != objects.end() ? *it : nullptr;
}

template <typename T>
std::vector<T*> pointers(const score::EntityMap<T>& map)
{
  std::vector<T*> res;
  res.reserve(map.size());
  for(auto& o : map)
    res.push_back(&o);
  return res;
}

//! An end of the scenario that it always has: a preset without it leaves it there.
template <typename T>
bool staysThere(const T& object, const std::vector<T*>& others) noexcept
{
  return object.id() == Scenario::startId<T>() && !objectIn(others, object.id());
}

template <typename T>
void saveDifferent(
    Content::Saved<T>& to, const std::vector<T*>& objects, const std::vector<T*>& others,
    const auto& moved)
{
  for(const T* o : objects)
  {
    const T* other = objectIn(others, o->id());
    if(staysThere(*o, others))
      continue;
    if(!other || moved(*o) || playedContent(*o) != playedContent(*other))
      to.emplace_back(o->id(), score::marshall<DataStream>(*o));
  }
}

void saveComments(
    Content::Saved<CommentBlockModel>& to, const std::vector<CommentBlockModel*>& objects)
{
  for(const auto o : objects)
    to.emplace_back(o->id(), score::marshall<DataStream>(*o));
}

void assign(TimeSyncModel& to, const TimeSyncModel& from)
{
  copyMetadata(to.metadata(), from.metadata());
  to.setDate(from.date());
  to.setMusicalSync(from.musicalSync());
  to.setExpression(from.expression());
  to.setAutotrigger(from.autotrigger());
  to.setLatchTrigger(from.latchTrigger());
  to.setStartPoint(from.isStartPoint());
  to.setScriptable(from.scriptable());
  to.setActive(from.active());
}

void assign(EventModel& to, const EventModel& from)
{
  copyMetadata(to.metadata(), from.metadata());
  to.setDate(from.date());
  to.setCondition(from.condition());
  to.setOffsetBehavior(from.offsetBehavior());
  to.setScriptable(from.scriptable());
}

void assign(StateModel& to, const StateModel& from, const score::DocumentContext& ctx)
{
  copyMetadata(to.metadata(), from.metadata());
  to.setHeightPercentage(from.heightPercentage());

  if(playedContent(to.stateProcesses) == playedContent(from.stateProcesses))
    return;
  while(!to.stateProcesses.empty())
  {
    auto& proc = *to.stateProcesses.begin();
    ctx.selectionStack.pruneRecursively(&proc);
    to.stateProcesses.remove(proc);
  }
  auto& factories = ctx.app.interfaces<Process::ProcessFactoryList>();
  for(const auto& proc : from.stateProcesses)
  {
    DataStream::Deserializer s{score::marshall<DataStream>(proc)};
    if(const auto copy = deserialize_interface(factories, s, ctx, &to))
      to.stateProcesses.add(copy);
  }
}

template <typename T, typename... Args>
std::vector<std::unique_ptr<T>>
loadAll(const Content::Saved<T>& saved, Args&&... args)
{
  std::vector<std::unique_ptr<T>> res;
  res.reserve(saved.size());
  for(const auto& [id, data] : saved)
    res.push_back(std::make_unique<T>(DataStream::Deserializer{data}, args...));
  return res;
}

void replace(
    ProcessModel& scenario, const Content& from, const Content& to,
    const score::DocumentContext& ctx)
{
  scenario.replacingContent(true);
  Dataflow::removeCables(Dataflow::existingCables(from.cables, ctx), ctx);

  auto timeSyncs = loadAll(to.timeSyncs, &scenario);
  auto events = loadAll(to.events, &scenario);
  auto states = loadAll(to.states, scenario.context(), &scenario);

  const auto remains = [](const auto& objects, const auto& id, const auto& sameParent) {
    return ossia::any_of(
        objects, [&](const auto& o) { return o->id() == id && sameParent(*o); });
  };

  const auto eventRemains = [&](const Id<EventModel>& id) {
    return !savedIn(from.events, id) || remains(events, id, [&](const EventModel& e) {
      return e.timeSync() == scenario.event(id).timeSync();
    });
  };

  for(const auto& [id, data] : from.intervals)
    StandardRemovalPolicy::removeInterval(scenario, id);
  for(const auto& [id, data] : from.comments)
    ScenarioCreate<CommentBlockModel>::undo(id, scenario);
  for(const auto& [id, data] : from.states)
    if(!remains(states, id, [&, &id = id](const StateModel& s) {
         return s.eventId() == scenario.state(id).eventId() && eventRemains(s.eventId());
       }))
      ScenarioCreate<StateModel>::undo(id, scenario);
  for(const auto& [id, data] : from.events)
    if(!eventRemains(id))
      ScenarioCreate<EventModel>::undo(id, scenario);
  for(const auto& [id, data] : from.timeSyncs)
    if(!savedIn(to.timeSyncs, id))
      ScenarioCreate<TimeSyncModel>::undo(id, scenario);

  std::vector<QObject*> added;
  for(auto& ts : timeSyncs)
  {
    if(const auto there = scenario.findTimeSync(ts->id()))
    {
      assign(*there, *ts);
      continue;
    }
    auto& t = *new TimeSyncModel{
        DataStream::Deserializer{savedIn(to.timeSyncs, ts->id())->second}, &scenario};
    added.push_back(&t);
    scenario.timeSyncs.add(&t);
  }
  for(auto& ev : events)
  {
    if(const auto there = scenario.findEvent(ev->id()))
    {
      assign(*there, *ev);
      continue;
    }
    auto& e = *new EventModel{
        DataStream::Deserializer{savedIn(to.events, ev->id())->second}, &scenario};
    added.push_back(&e);
    scenario.events.add(&e);
    if(auto& ts = scenario.timeSync(e.timeSync()); !ossia::contains(ts.events(), e.id()))
      ts.addEvent(e.id());
  }
  for(auto& st : states)
  {
    if(const auto there = scenario.findState(st->id()))
    {
      assign(*there, *st, ctx);
      continue;
    }
    auto& s = *new StateModel{
        DataStream::Deserializer{savedIn(to.states, st->id())->second},
        scenario.context(), &scenario};
    added.push_back(&s);
    scenario.states.add(&s);
    if(auto& ev = scenario.event(s.eventId()); !ossia::contains(ev.states(), s.id()))
      ev.addState(s.id());
  }
  for(const auto& ts : timeSyncs)
    if(auto& there = scenario.timeSync(ts->id()); there.events() != ts->events())
      there.setEvents(ts->events());
  for(const auto& ev : events)
  {
    auto& there = scenario.event(ev->id());
    if(there.states() == ev->states())
      continue;
    there.clearStates();
    for(const auto& id : ev->states())
      there.addState(id);
  }
  for(auto& interval : loadAll(to.intervals, scenario.context(), &scenario))
  {
    auto& itv = *interval.release();
    added.push_back(&itv);
    scenario.intervals.add(&itv);
    SetNextInterval(scenario.state(itv.startState()), itv);
    SetPreviousInterval(scenario.state(itv.endState()), itv);
  }
  // Last: the intervals give their own messages to the states around them.
  for(const auto& st : states)
  {
    auto& s = scenario.state(st->id());
    s.messages() = st->messages().rootNode();
    s.sig_statesUpdated();
  }
  for(auto& cmt : loadAll(to.comments, &scenario))
    scenario.comments.add(cmt.release());

  Dataflow::SerializedCables cables;
  cables.reserve(to.cables.size());
  for(const auto& c : to.cables)
    if(Dataflow::isValidCable(c.second, ctx))
      cables.push_back(c);
  (void)Dataflow::restoreCables(cables, ctx);
  followPasted(ctx, added);
  scenario.replacingContent(false);
}

DataStreamInput& operator<<(DataStreamInput& s, const Content& c)
{
  return s << c.timeSyncs << c.events << c.states << c.intervals << c.comments
           << c.cables;
}

DataStreamOutput& operator>>(DataStreamOutput& s, Content& c)
{
  return s >> c.timeSyncs >> c.events >> c.states >> c.intervals >> c.comments
         >> c.cables;
}
}

bool ReplaceScenarioContent::canLoad(const rapidjson::Value& preset)
{
  return preset.IsObject()
         && ossia::all_of(
             std::initializer_list<const char*>{
                 "Intervals", "TimeNodes", "Events", "States"},
             [&](const char* key) {
    const auto it = preset.FindMember(key);
    return it != preset.MemberEnd() && it->value.IsArray();
         });
}

ReplaceScenarioContent::ReplaceScenarioContent(
    const ProcessModel& scenario, const rapidjson::Value& preset, bool cablesOfHost)
    : m_path{scenario}
{
  auto& ctx = score::IDocument::documentContext(scenario);
  ScenarioBeingCopied copied{preset, scenario, ctx, CopiedIds::Keep};
  const auto parent = const_cast<ProcessModel*>(&scenario);

  std::vector<CommentBlockModel*> comments;
  if(const auto it = preset.FindMember("Comments");
     it != preset.MemberEnd() && it->value.IsArray())
    for(const auto& json : it->value.GetArray())
      comments.push_back(new CommentBlockModel{JSONObject::Deserializer{json}, parent});

  const bool saysCables = preset.HasMember("Cables");
  const auto placed = mapCopiedCables(
      ctx, copied.cables, copied.intervals, copied.interval_ids, scenario);

  const auto timeSyncs = pointers(scenario.timeSyncs);
  const auto events = pointers(scenario.events);
  const auto states = pointers(scenario.states);
  const auto intervals = pointers(scenario.intervals);
  const auto oldComments = pointers(scenario.comments);

  const auto stays = [](const auto&) { return false; };
  // In another parent: made again there, and what is on it too
  const auto eventMoves = [&](const EventModel& e) {
    const auto a = objectIn(events, e.id()), b = objectIn(copied.events, e.id());
    return a && b && a->timeSync() != b->timeSync();
  };
  const auto stateMoves = [&](const StateModel& s) {
    const auto a = objectIn(states, s.id()), b = objectIn(copied.states, s.id());
    return a && b
           && (a->eventId() != b->eventId() || eventMoves(scenario.event(a->eventId())));
  };
  const auto endMoves = [&](const IntervalModel& itv) {
    for(const auto& id : {itv.startState(), itv.endState()})
      if(const auto s = objectIn(states, id); !s || stateMoves(*s))
        return true;
    return false;
  };

  saveDifferent(m_old.timeSyncs, timeSyncs, copied.timesyncs, stays);
  saveDifferent(m_new.timeSyncs, copied.timesyncs, timeSyncs, stays);
  saveDifferent(m_old.events, events, copied.events, eventMoves);
  saveDifferent(m_new.events, copied.events, events, eventMoves);
  saveDifferent(m_old.states, states, copied.states, stateMoves);
  saveDifferent(m_new.states, copied.states, states, stateMoves);
  saveDifferent(m_old.intervals, intervals, copied.intervals, endMoves);
  saveDifferent(m_new.intervals, copied.intervals, intervals, endMoves);
  if(const auto a = playedContent(oldComments), b = playedContent(comments); a != b)
  {
    saveComments(m_old.comments, oldComments);
    saveComments(m_new.comments, comments);
  }

  if(cablesOfHost)
  {
    copied.clear();
    qDeleteAll(comments);
    return;
  }

  QObjectList gone;
  for(const auto itv : intervals)
    if(savedIn(m_old.intervals, itv->id()))
      gone.push_back(itv);
  m_buses = saveBuses(gone, ctx);

  const auto replaced = [&](const Path<Process::Port>& port) {
    const QObject* obj = port.try_find(ctx);
    while(obj && obj->parent() != parent)
      obj = obj->parent();
    if(const auto itv = qobject_cast<const IntervalModel*>(obj))
      return savedIn(m_old.intervals, itv->id()) != nullptr;
    if(const auto st = qobject_cast<const StateModel*>(obj))
      return savedIn(m_old.states, st->id()) != nullptr;
    return false;
  };
  QObjectList inside{intervals.begin(), intervals.end()};
  inside.append(QObjectList{states.begin(), states.end()});
  const auto old = Dataflow::saveCables(inside, ctx);
  const auto isInside = [&](const Path<Process::Port>& port) {
    const auto& here = m_path.unsafePath().vec();
    const auto& vec = port.unsafePath().vec();
    return vec.size() > here.size() && std::equal(here.begin(), here.end(), vec.begin());
  };
  std::vector<bool> kept(placed.size());
  for(const auto& c : old)
  {
    const auto& cable = c.second;
    const bool goes = replaced(cable.source) || replaced(cable.sink);
    if(!isInside(cable.source) || !isInside(cable.sink))
    {
      // To the rest of the document: it is put back if its port is there again
      if(goes)
      {
        m_old.cables.push_back(c);
        m_new.cables.push_back(c);
      }
      continue;
    }
    if(goes)
    {
      m_old.cables.push_back(c);
      continue;
    }
    if(!saysCables)
      continue;
    std::size_t i = 0;
    const auto it = ossia::find_if(placed, [&](const auto& p) {
      const auto& o = p.second;
      return !kept[i++] && o.source == cable.source && o.sink == cable.sink
             && o.type == cable.type && o.order == cable.order
             && o.enabled == cable.enabled;
    });
    if(it != placed.end())
      kept[i - 1] = true;
    else
      m_old.cables.push_back(c);
  }
  std::size_t i = 0;
  for(const auto& c : placed)
    if(!kept[i++])
      m_new.cables.push_back(c);

  copied.clear();
  qDeleteAll(comments);
}

std::vector<ObjectPath> ReplaceScenarioContent::replaced() const
{
  std::vector<ObjectPath> res;
  res.reserve(m_old.intervals.size() + m_old.states.size());
  for(const auto& [id, data] : m_old.intervals)
    res.push_back(m_path.extend(id).unsafePath());
  for(const auto& [id, data] : m_old.states)
    res.push_back(m_path.extend(id).unsafePath());
  return res;
}

void ReplaceScenarioContent::undo(const score::DocumentContext& ctx) const
{
  const SoloMuteScope solos{ctx, &m_buses};
  replace(m_path.find(ctx), m_new, m_old, ctx);
  restoreBuses(m_buses, ctx);
}

void ReplaceScenarioContent::redo(const score::DocumentContext& ctx) const
{
  const SoloMuteScope solos{ctx};
  replace(m_path.find(ctx), m_old, m_new, ctx);
}

void ReplaceScenarioContent::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_old << m_new << m_buses;
}

void ReplaceScenarioContent::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_old >> m_new >> m_buses;
}

//! Only what every scenario has
static bool isEmpty(const ProcessModel& scenario)
{
  return scenario.intervals.empty() && scenario.comments.empty()
         && scenario.states.size() == 1 && scenario.states.begin()->empty()
         && scenario.states.begin()->stateProcesses.empty()
         && !scenario.startTimeSync().active()
         && !scenario.startEvent().active();
}

score::Command* loadScenarioPreset(
    const ProcessModel& scenario, Process::Preset preset, ScenarioPresetContent content,
    const score::DocumentContext& ctx)
{
  const Process::ProcessModel& process = scenario;
  preset.enterProject(score::pathRoots(score::IDocument::documentContext(scenario)));
  const auto json = readJson(preset.data);
  if(preset.key.key != process.concreteKey() || !ReplaceScenarioContent::canLoad(json))
    return nullptr;
  auto res = std::make_unique<LoadScenarioPreset>();
  if(isEmpty(scenario))
    content = ScenarioPresetContent::Replace;

  if(content != ScenarioPresetContent::Add || scenario.forwardedPorts().empty())
  {
    preset.data = ProcessModel::portsOfPreset(json);
    if(scenario.presetChangesPorts(preset))
      res->addCommand(new LoadPresetWithCablesBackup{scenario, std::move(preset), ctx});
    else if(preset.data != ProcessModel::portsOfPreset(readJson(process.savePreset().data)))
      res->addCommand(new LoadPreset{scenario, std::move(preset), ctx});
  }

  if(content == ScenarioPresetContent::Replace)
    res->addCommand(new ReplaceScenarioContent{scenario, json});
  else
    res->addCommand(new ScenarioPasteElements{
        scenario, json, Scenario::Point{}, ScenarioPasteElements::Start::Merge});
  return res.release();
}

bool LoadScenarioPresetFactory::matches(
    const Process::ProcessModel& obj, unused_t,
    const score::DocumentContext& ctx) const noexcept
{
  return qobject_cast<const Scenario::ProcessModel*>(&obj);
}

score::Command* LoadScenarioPresetFactory::make(
    const Process::ProcessModel& obj, Process::Preset preset,
    const score::DocumentContext& ctx) const
{
  return loadScenarioPreset(
      static_cast<const Scenario::ProcessModel&>(obj), std::move(preset),
      ScenarioPresetContent::Load, ctx);
}

std::vector<std::string_view> LoadScenarioPresetFactory::contentKeys() const
{
  return {"Constraints", "TimeNodes", "Events", "States", "Comments"};
}

LoadScenarioPresetFactory::Content LoadScenarioPresetFactory::makeContent(
    const Process::ProcessModel& obj, const Process::Preset& preset,
    const score::DocumentContext& ctx) const
{
  const auto json = readJson(preset.data);
  if(!ReplaceScenarioContent::canLoad(json))
    return {};
  auto cmd = std::make_unique<ReplaceScenarioContent>(
      static_cast<const Scenario::ProcessModel&>(obj), json, true);
  auto replaced = cmd->replaced();
  return {std::move(cmd), std::move(replaced)};
}
}
