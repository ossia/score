// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "ScenarioModel.hpp"

#include "Algorithms/StandardCreationPolicy.hpp"

#include <Process/Process.hpp>
#include <Process/TimeValue.hpp>

#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/Scenario/Displacement/MoveEventMeta.hpp>
#include <Scenario/Commands/Scenario/ScenarioPreset.hpp>
#include <Scenario/Document/CommentBlock/CommentBlockModel.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Graph.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Process/Scene/Scene.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Palette/ScenarioPoint.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/Algorithms/ProcessPolicy.hpp>
#include <Scenario/Process/ScenarioProcessMetadata.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/selection/Selectable.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>

#include <algorithm>
#include <optional>

#include <wobjectimpl.h>

#include <vector>
W_OBJECT_IMPL(Scenario::ProcessModel)
namespace Scenario
{

ProcessModel::ProcessModel(
    const TimeVal& duration, const Id<Process::ProcessModel>& id,
    const score::DocumentContext& ctx, QObject* parent)
    : Process::
          ProcessModel{duration, id, Metadata<ObjectKey_k, Scenario::ProcessModel>::get(), parent}
    , inlet{std::make_unique<Process::AudioInlet>(
          "Audio In", Id<Process::Port>(0), this)}
    , outlet{std::make_unique<Process::AudioOutlet>(
          "Audio Out", Id<Process::Port>(0), this)}
    , m_context{ctx}
    , m_startTimeSyncId{Scenario::startId<TimeSyncModel>()}
    , m_startEventId{Scenario::startId<EventModel>()}
    , m_startStateId{Scenario::startId<StateModel>()}
{
  auto& start_tn
      = ScenarioCreate<TimeSyncModel>::redo(m_startTimeSyncId, TimeVal::zero(), *this);
  start_tn.metadata().setName("Sync.start");
  start_tn.setStartPoint(true);

  auto& start_ev = ScenarioCreate<EventModel>::redo(m_startEventId, start_tn, *this);
  start_ev.metadata().setName("Event.start");
  auto& start_st
      = ScenarioCreate<StateModel>::redo(m_startStateId, start_ev, 0.02, *this);
  start_st.metadata().setName("State.start");
  // At the end because plug-ins depend on the start/end timesync & al being
  // here
  metadata().setInstanceName(*this);

  outlet->setPropagate(true);

  init();
}

void ProcessModel::init()
{
  inlet->setName("In");
  outlet->setName("Out");
  m_inlets.push_back(inlet.get());
  m_outlets.push_back(outlet.get());
  m_userPorts.attach();

  m_graph = std::make_unique<TimenodeGraph>(*this);

  auto stopExec = [this] {
    for(EventModel& ev : events)
    {
      ev.setStatus(ExecutionStatus::Editing, *this);
    }
    for(TimeSyncModel& ts : timeSyncs)
    {
      ts.setPendingTrigger(false);
    }
  };

  auto reset = [this] {
    for(auto& interval : intervals)
    {
      interval.reset();
      interval.executionEvent(Scenario::IntervalExecutionEvent::Finished);
    }

    for(auto& ts : timeSyncs)
    {
      ts.setWaiting(false);
      ts.setAwaitingTrigger(false);
      ts.setPendingTrigger(false);
    }

    for(auto& event : events)
    {
      event.setStatus(Scenario::ExecutionStatus::Editing, *this);
    }
  };

  connect(this, &ProcessModel::stopExecution, this, stopExec);
  connect(this, &ProcessModel::resetExecution, this, reset);

  for(auto& ts : timeSyncs)
    watchTimeSync(ts);
  timeSyncs.mutable_added.connect<&ProcessModel::on_timeSyncAdded>(this);
  timeSyncs.removed.connect<&ProcessModel::on_timeSyncRemoved>(this);
  timeSyncs.replaced.connect<&ProcessModel::on_timeSyncsReplaced>(this);
}

void ProcessModel::watchTimeSync(TimeSyncModel& ts)
{
  connect(&ts, &TimeSyncModel::dateChanged, this, [this] { contentDurationChanged(); });
}

void ProcessModel::on_timeSyncAdded(TimeSyncModel& ts)
{
  watchTimeSync(ts);
  contentDurationChanged();
}

void ProcessModel::on_timeSyncRemoved(const TimeSyncModel&)
{
  contentDurationChanged();
}

void ProcessModel::on_timeSyncsReplaced()
{
  for(auto& ts : timeSyncs)
    watchTimeSync(ts);
  contentDurationChanged();
}

bool ProcessModel::hasCycles() const noexcept
{
  return m_graph->hasCycles();
}

ProcessModel::~ProcessModel()
{
  try
  {
    score::IDocument::documentContext(*parent()).selectionStack.clear();
  }
  catch(...)
  {
    // Sometimes the scenario isn't in the hierarchy, e.G. in
    // ScenarioPasteElements
  }
  // Nothing to tell about a scenario going away
  timeSyncs.removed.disconnect<&ProcessModel::on_timeSyncRemoved>(this);
  comments.clear();
  intervals.clear();
  states.clear();
  events.clear();
  timeSyncs.clear();

  identified_object_destroying(this);
}

void ProcessModel::setDurationAndScale(const TimeVal& newDuration) noexcept
{
  if(duration() == TimeVal::zero())
    return;

  double scale = newDuration / duration();

  for(auto& timesync : timeSyncs)
  {
    timesync.setDate(timesync.date() * scale);
    // Since events will also move we do not need
    // to move the timesync.
  }

  for(auto& event : events)
  {
    event.setDate(event.date() * scale);
  }
  for(auto& cmt : comments)
  {
    cmt.setDate(cmt.date() * scale);
  }

  for(auto& interval : intervals)
  {
    interval.setStartDate(interval.date() * scale);
    // Note : scale the min / max.

    auto newdur = interval.duration.defaultDuration() * scale;
    IntervalDurations::Algorithms::scaleAllDurations(interval, newdur);

    for(auto& process : interval.processes)
    {
      process.setParentDuration(ExpandMode::Scale, newdur);
    }
    scaleSceneMarkers(interval, scale);

    intervalMoved(&interval);
  }

  this->setDuration(newDuration);
}

void ProcessModel::setDurationAndGrow(const TimeVal& newDuration) noexcept
{
  this->setDuration(newDuration);
}

void ProcessModel::setDurationAndShrink(const TimeVal& newDuration) noexcept
{
  this->setDuration(newDuration);
  return; // Disabled by Asana
}

void ProcessModel::setExclusive(bool b)
{
  if(b != m_exclusive)
  {
    m_exclusive = b;
    exclusiveChanged(b);
  }
}

void ProcessModel::setExclusiveGroups(bool b)
{
  if(b != m_exclusiveGroups)
  {
    m_exclusiveGroups = b;
    exclusiveGroupsChanged(b);
  }
}

Selection ProcessModel::selectableChildren() const noexcept
{
  Selection objects;
  apply([&](const auto& m) {
    for(auto& elt : this->*m)
      objects.append(elt);
  });
  return objects;
}

template <typename InputVec, typename OutputVec>
static void copySelected(const InputVec& in, OutputVec& out)
{
  for(const auto& elt : in)
  {
    if(elt.selection.get())
      out.append(elt);
  }
}

Selection ProcessModel::selectedChildren() const noexcept
{
  Selection objects;
  apply([&](const auto& m) { copySelected(this->*m, objects); });
  return objects;
}

void ProcessModel::setSelection(const Selection& s) const noexcept
{
  // OPTIMIZEME
  apply([&](auto&& m) {
    for(auto& elt : this->*m)
      elt.selection.set(s.contains(&elt));
  });
}

const QVector<Id<IntervalModel>> intervalsBeforeTimeSync(
    const Scenario::ProcessModel& scenar, const Id<TimeSyncModel>& timeSyncId)
{
  QVector<Id<IntervalModel>> cstrs;
  const auto& tn = scenar.timeSyncs.at(timeSyncId);
  for(const auto& ev : tn.events())
  {
    const auto& evM = scenar.events.at(ev);
    for(const auto& st : evM.states())
    {
      const auto& stM = scenar.states.at(st);
      if(stM.previousInterval())
        cstrs.push_back(*stM.previousInterval());
    }
  }

  return cstrs;
}

std::optional<Process::MagneticInfo>
ProcessModel::magneticPosition(const QObject* o, const TimeVal t) const noexcept
{
  // The tools moving or creating this scenario's own elements ask with the
  // scenario or one of its events as the moved object: its syncs are what moves,
  // not a target.
  const auto event = qobject_cast<const EventModel*>(o);
  const bool own = o == this || (event && event->parent() == this);

  std::optional<TimeVal> closest;
  for(const TimeSyncModel& ts : timeSyncs)
  {
    if(own)
      break;
    if(&ts == o)
      continue;
    const TimeVal d = ts.date();
    if(!closest || std::abs(d.impl - t.impl) < std::abs(closest->impl - t.impl))
      closest = d;
  }
  if(const auto d = closestScene(o, t))
    if(!closest || std::abs(d->impl - t.impl) < std::abs(closest->impl - t.impl))
      closest = d;
  if(!closest)
    return {};
  return Process::MagneticInfo{*closest, true};
}

//! Whether an interval is moved with a sync: it starts there, or after what does.
static bool startsAfter(
    const ProcessModel& scenario, const IntervalModel& interval, const TimeSyncModel& sync)
{
  ossia::small_vector<const TimeSyncModel*, 16> seen{&startTimeSync(interval, scenario)};
  for(std::size_t i = 0; i < seen.size(); i++)
  {
    if(seen[i] == &sync)
      return true;
    for(const auto& id : previousNonGraphIntervals(*seen[i], scenario))
      if(const auto before = &startTimeSync(scenario.intervals.at(id), scenario);
         !ossia::contains(seen, before))
        seen.push_back(before);
  }
  return false;
}

std::optional<TimeVal>
ProcessModel::closestScene(const QObject* moved, const TimeVal& t) const noexcept
{
  auto sync = qobject_cast<const TimeSyncModel*>(moved);
  if(auto event = qobject_cast<const EventModel*>(moved); event && event->parent() == this)
    sync = &parentTimeSync(*event, *this);
  if(sync && sync->parent() != this)
    sync = nullptr;

  std::optional<TimeVal> closest;
  const auto distance = [&](const TimeVal& d) { return std::abs(d.impl - t.impl); };
  for(const IntervalModel& itv : intervals)
  {
    const auto& markers = itv.sceneMarkers();
    if(markers.empty() || &itv == moved)
      continue;
    std::optional<TimeVal> best;
    const auto from = itv.date();
    const auto after = std::ranges::lower_bound(
        markers, t - from, {}, &Process::SceneMarker::date);
    if(after != markers.end())
      best = from + after->date;
    if(after != markers.begin())
      if(const auto d = from + std::prev(after)->date; !best || distance(d) < distance(*best))
        best = d;
    if(closest && distance(*best) >= distance(*closest))
      continue;
    if(!sync || !startsAfter(*this, itv, *sync))
      closest = best;
  }
  return closest;
}

TimeVal ProcessModel::contentDuration() const noexcept
{
  TimeVal max_tn_pos = TimeVal::zero();
  for(TimeSyncModel& t : timeSyncs)
  {
    if(t.date() > max_tn_pos)
      max_tn_pos = t.date();
  }
  return max_tn_pos;
}

void ProcessModel::ancestorStartDateChanged()
{
  for(auto& itv : intervals)
    itv.ancestorStartDateChanged();
}

void ProcessModel::ancestorTempoChanged()
{
  for(auto& itv : intervals)
    itv.ancestorTempoChanged();
}

void ProcessModel::loadPreset(const Process::Preset& preset)
{
  const auto json = readJson(preset.data);
  if(!Command::ReplaceScenarioContent::canLoad(json))
  {
    m_userPorts.replaceFromPreset(json);
    return;
  }
  const auto& ctx = score::IDocument::documentContext(*this);
  const std::unique_ptr<score::Command> cmd{Command::loadScenarioPreset(
      *this, preset, Command::ScenarioPresetContent::Load, ctx)};
  if(cmd)
    cmd->redo(ctx);
}

QByteArray ProcessModel::portsOfPreset(const rapidjson::Value& preset)
{
  JSONReader r;
  r.stream.StartObject();
  if(preset.IsObject())
  {
    if(const auto it = preset.FindMember("Ports"); it != preset.MemberEnd())
    {
      r.stream.Key("Ports");
      it->value.Accept(r.stream);
    }
  }
  r.stream.EndObject();
  return r.toByteArray();
}

bool ProcessModel::presetChangesPorts(const Process::Preset& preset) const noexcept
{
  return !m_userPorts.sameAsPreset(readJson(preset.data));
}

std::optional<int64_t> ProcessModel::pictureRank(const QObject& object) const noexcept
{
  const auto itv = qobject_cast<const IntervalModel*>(&object);
  if(!itv)
    return std::nullopt;
  return -int64_t(itv->heightPercentage() * 1e6);
}

Process::Preset ProcessModel::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key = {this->concreteKey(), {}};

  JSONReader r;
  copyWholeScenario(r, *this);

  p.data = r.toByteArray();
  return p;
}

Scenario::ProcessModel* closestParentScenario(const QObject* parentObj) noexcept
{
  while(parentObj && !qobject_cast<const Scenario::ProcessModel*>(parentObj))
  {
    parentObj = parentObj->parent();
  }
  return static_cast<Scenario::ProcessModel*>(const_cast<QObject*>(parentObj));
}
}
